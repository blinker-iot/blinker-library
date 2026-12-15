#include "BleFrameTransport.h"
#include "../core/SecureMemory.h"

namespace blinker {

BleFrameTransport::BleFrameTransport(
    IBleLink& link,
    IClock& clock,
    IX25519AesGcmCryptoProvider& crypto,
    MutableByteSpan rxStorage,
    MutableByteSpan txStorage,
    MutableByteSpan packetScratch,
    MutableByteSpan plaintextScratch,
    const BleFrameTransportConfig& config)
    : records_(
          link,
          clock,
          directRecordFormat(),
          rxStorage,
          txStorage,
          packetScratch,
          recordConfig(config)),
      clock_(clock),
      crypto_(crypto),
      plaintextScratch_(
          plaintextScratch.data != nullptr &&
                  plaintextScratch.size >= config.maxFrameSize
              ? plaintextScratch.data
              : nullptr),
      maxFrameSize_(config.maxFrameSize),
      authenticationTimeoutMillis_(
          config.authenticationTimeoutMillis <= 0xFFFFUL
              ? static_cast<uint16_t>(config.authenticationTimeoutMillis)
              : 0U),
      sessionRevision_(0U),
      secure_(),
      receiver_(nullptr),
      receiverContext_(nullptr),
      sessionConnected_(nullptr),
      sessionDisconnected_(nullptr),
      sessionContext_(nullptr) {
    records_.setReceiver(&BleFrameTransport::recordThunk, this);
    records_.setSessionHandlers(
        &BleFrameTransport::connectedThunk,
        &BleFrameTransport::disconnectedThunk,
        this);
    records_.setFaultHandler(&BleFrameTransport::faultThunk, this);
}

Result BleFrameTransport::start() {
    if (records_.sendLeaseCallbackActive()) return Result::failure(ErrorCode::WouldBlock);
    if (maxFrameSize_ < bbp2::kBaseHeaderSize ||
        authenticationTimeoutMillis_ == 0U ||
        plaintextScratch_ == nullptr) {
        return Result::failure(ErrorCode::NotConfigured);
    }
    clearSessions();
    return records_.start();
}

void BleFrameTransport::stop() {
    if (records_.sendLeaseCallbackActive()) return;
    records_.stop();
    clearSessions();
}

void BleFrameTransport::poll(uint32_t budgetMicros) {
    if (records_.sendLeaseCallbackActive()) return;
    records_.poll(budgetMicros);
    expireUnauthenticatedSessions(clock_.monotonicMillis());
}

TransportState BleFrameTransport::state() const {
    return records_.state();
}

TransportCapabilities BleFrameTransport::capabilities() const {
    TransportCapabilities result;
    result.maxFrameSize = maxFrameSize_;
    result.features = TransportFeatureBinary |
                      TransportFeatureLocal |
                      TransportFeatureFragmented |
                      TransportFeaturePeerInitiatesHello;
    return result;
}

Result BleFrameTransport::send(
    ByteView frame,
    const SendTarget& target) {
    Result result = direct::validateRecord(frame);
    if (!result || frame.size > maxFrameSize_) {
        return result ? Result::failure(ErrorCode::CapacityExceeded) : result;
    }

    if (target.kind != SendTargetKind::Session) {
        return hasSecureSession()
                   ? Result::failure(ErrorCode::AuthenticationRequired)
                   : records_.send(frame, target);
    }

    SecureSlot* slot = findSecure(target.sessionId, false);
    if (slot == nullptr || !slot->active()) {
        return records_.send(frame, target);
    }
    return sendSecureFrame(frame, target, *slot, ByteView());
}

Result BleFrameTransport::canSendBoundSecure(size_t frameSize, const SendTarget& target, ByteView binding) const {
    if (frameSize < bbp2::kBaseHeaderSize || frameSize > maxFrameSize_)
        return Result::failure(ErrorCode::CapacityExceeded);
    if (target.kind != SendTargetKind::Session || binding.size != security::kDirectSecureBindingSize ||
        binding.data == nullptr || !constantTimeEqual(binding, committedSessionBinding(target.sessionId)))
        return Result::failure(ErrorCode::AuthenticationRequired);
    return records_.canQueue(security::directSecureRecordSize(frameSize), target);
}

Result BleFrameTransport::sendBoundSecure(ByteView frame, const SendTarget& target, ByteView binding) {
    bbp2::FrameView parsed;
    Result result = bbp2::parseFrame(frame, parsed);
    if (!result) return result;
    result = canSendBoundSecure(frame.size, target, binding);
    if (!result) return result;
    SecureSlot* slot = findSecure(target.sessionId, false);
    if (slot == nullptr || !slot->active()) return Result::failure(ErrorCode::NotConnected);
    return sendSecureFrame(frame, target, *slot, binding);
}

Result BleFrameTransport::sendBoundSecureGuarded(ByteView frame, const SendTarget& target,
    ByteView binding, const BleRecordSendLease& lease) {
#if BLINKER_ENABLE_ADMIN_BLE_TASK_MANAGEMENT
    bbp2::FrameView parsed;
    Result result = bbp2::parseFrame(frame, parsed);
    if (!result) return result;
    if (!lease.valid() || parsed.header.kind != lease.kind || parsed.header.sequence != lease.sequence)
        return Result::failure(ErrorCode::InvalidArgument);
    result = canSendBoundSecure(frame.size, target, binding);
    if (!result) return result;
    SecureSlot* slot = findSecure(target.sessionId, false);
    if (slot == nullptr || !slot->active()) return Result::failure(ErrorCode::NotConnected);
    return sendSecureFrame(frame, target, *slot, binding, &lease);
#else
    (void)frame; (void)target; (void)binding; (void)lease;
    return Result::failure(ErrorCode::NotConfigured);
#endif
}

Result BleFrameTransport::sendSecureFrame(ByteView frame, const SendTarget& target, SecureSlot& slot, ByteView binding,
    const BleRecordSendLease* lease) {
    const size_t recordSize = security::directSecureRecordSize(frame.size);
    if (recordSize == 0U) {
        return Result::failure(ErrorCode::CapacityExceeded);
    }
    SealContext context;
    context.owner = this;
    context.slot = &slot;
    context.frame = frame;
    context.binding = binding;
    context.sessionId = target.sessionId;
    const uint16_t packetLimit = frame.data[3] == static_cast<uint8_t>(bbp2::MessageKind::Hello)
        ? ble::kMinimumPacketSize : 0U;
    Result result = lease ? records_.sendPreparedGuarded(
        recordSize, target, &BleFrameTransport::sealThunk, &context, *lease, packetLimit)
        : records_.sendPrepared(
        recordSize,
        target,
        &BleFrameTransport::sealThunk,
        &context,
        packetLimit);
    if (!result && context.attempted) {
        if (lease) records_.revokeGuardedSendSession(target.sessionId);
        else retire(target.sessionId, result.code());
    }
    return result;
}

uint16_t BleFrameTransport::negotiatePacketSize(
    const RxContext& rx,
    uint16_t requested) {
    const SecureSlot* slot = findSecure(rx.sessionId);
    if (!rx.encrypted || slot == nullptr || !slot->active() ||
        requested < ble::kMinimumPacketSize || requested > 244U) return 0U;
    return records_.negotiatePacketSize(rx.sessionId, requested);
}

Result BleFrameTransport::disconnectSession(uint32_t sessionId) {
    if (records_.sendLeaseCallbackActive()) return Result::failure(ErrorCode::WouldBlock);
    SecureSlot* slot = findSecure(sessionId, false);
    if (slot != nullptr) slot->clear();
    return records_.disconnectSession(
        sessionId,
        ErrorCode::AuthenticationRequired);
}

void BleFrameTransport::setReceiver(
    FrameReceiver receiver,
    void* context) {
    receiver_ = receiver;
    receiverContext_ = context;
}

void BleFrameTransport::setSessionHandlers(
    FrameSessionHandler connected,
    FrameSessionHandler disconnected,
    void* context) {
    sessionConnected_ = connected;
    sessionDisconnected_ = disconnected;
    sessionContext_ = context;
}

Result BleFrameTransport::prepare(
    uint32_t sessionId,
    ByteView controllerSecret,
    const security::DirectSecureContext& context) {
    if (sessionId == 0U || !records_.hasSession(sessionId)) {
        return Result::failure(ErrorCode::NotConnected);
    }
    SecureSlot* slot = findSecure(sessionId, false);
    if (slot == nullptr) {
        return Result::failure(ErrorCode::NotConfigured);
    }
    if (slot->active()) {
        return Result::failure(ErrorCode::AlreadyExists);
    }
    if (!slot->pending()) {
        return Result::failure(ErrorCode::NotConfigured);
    }
    slot->session.clear();
    Result result = slot->session.begin(
        security::DirectSecureRole::Responder,
        controllerSecret,
        context);
    if (!result) {
        slot->session.clear();
        return result;
    }
    return Result::success();
}

void BleFrameTransport::commit(uint32_t sessionId) {
    SecureSlot* slot = findSecure(sessionId, false);
    if (slot == nullptr || !slot->prepared()) {
        retire(sessionId, ErrorCode::ProtocolError);
        return;
    }
    slot->authenticationDeadlineMillis = 0U;
}

void BleFrameTransport::cancel(uint32_t sessionId) {
    if (records_.sendLeaseCallbackActive()) return;
    SecureSlot* slot = findSecure(sessionId, false);
    if (slot != nullptr && slot->occupied()) {
        slot->session.clear();
        slot->authenticationDeadlineMillis =
            clock_.monotonicMillis() + authenticationTimeoutMillis_;
        if (slot->authenticationDeadlineMillis == 0U) {
            slot->authenticationDeadlineMillis = 1U;
        }
    }
}

ByteView BleFrameTransport::committedSessionBinding(uint32_t sessionId) const {
    const SecureSlot* slot = findSecure(sessionId);
    return slot != nullptr && slot->active() &&
           records_.state() == TransportState::Online && records_.hasSession(sessionId)
               ? slot->session.sessionBinding() : ByteView();
}

BleRecordTransportConfig BleFrameTransport::recordConfig(
    const BleFrameTransportConfig& config) {
    BleRecordTransportConfig result;
    const size_t maximum = security::directSecureRecordSize(
        config.maxFrameSize);
    result.maxRecordSize = maximum <= UINT16_MAX
                               ? static_cast<uint16_t>(maximum)
                               : 0U;
    result.initialPacketSize = config.initialPacketSize;
    result.reassemblyTimeoutMillis = config.reassemblyTimeoutMillis;
    result.maxPacketsPerPoll = config.maxPacketsPerPoll;
    return result;
}

void BleFrameTransport::recordThunk(
    void* context,
    ByteView record,
    const RxContext& rx) {
    BleFrameTransport* transport =
        static_cast<BleFrameTransport*>(context);
    if (transport != nullptr) transport->onRecord(record, rx);
}

void BleFrameTransport::connectedThunk(
    void* context,
    const RxContext& rx) {
    BleFrameTransport* transport =
        static_cast<BleFrameTransport*>(context);
    if (transport != nullptr) transport->onConnected(rx);
}

void BleFrameTransport::disconnectedThunk(
    void* context,
    const RxContext& rx) {
    BleFrameTransport* transport =
        static_cast<BleFrameTransport*>(context);
    if (transport != nullptr) transport->onDisconnected(rx);
}

void BleFrameTransport::faultThunk(
    void* context,
    ErrorCode error,
    const RxContext& rx) {
    BleFrameTransport* transport =
        static_cast<BleFrameTransport*>(context);
    if (transport != nullptr) transport->onFault(error, rx);
}

Result BleFrameTransport::sealThunk(
    void* context,
    MutableByteSpan storage,
    ByteView& record) {
    SealContext* seal = static_cast<SealContext*>(context);
    if (seal == nullptr || seal->owner == nullptr || seal->slot == nullptr) {
        return Result::failure(ErrorCode::InvalidArgument);
    }
    if (!seal->binding.empty() &&
        (!constantTimeEqual(seal->binding, seal->owner->committedSessionBinding(seal->sessionId)) ||
         seal->owner->findSecure(seal->sessionId) != seal->slot))
        return Result::failure(ErrorCode::NotConnected);
    seal->attempted = true;
    return seal->slot->session.seal(
        seal->owner->crypto_,
        seal->frame,
        storage,
        record);
}

void BleFrameTransport::onRecord(
    ByteView record,
    const RxContext& rx) {
    const bool secureRecord =
        record.data != nullptr && !record.empty() &&
        record.data[0] == security::kDirectSecureMagic;
    SecureSlot* slot = findSecure(rx.sessionId, false);
    const bool active = slot != nullptr && slot->active();
    if (active != secureRecord) {
        retire(rx.sessionId, ErrorCode::AuthenticationRequired);
        return;
    }

    ByteView frame = record;
    if (active) {
        Result result = slot->session.open(
            crypto_,
            record,
            MutableByteSpan(plaintextScratch_, maxFrameSize_),
            frame);
        if (result) result = direct::validateRecord(frame);
        if (!result || frame.size > maxFrameSize_) {
            const size_t clearSize = record.size < maxFrameSize_ ? record.size : maxFrameSize_;
            secureZero(MutableByteSpan(plaintextScratch_, clearSize));
            retire(
                rx.sessionId,
                result ? ErrorCode::CapacityExceeded : result.code());
            return;
        }
    }
    if (receiver_ != nullptr) {
        RxContext verified = rx;
        // This bit describes the frame delivered upward, not merely the
        // native BLE link. A DirectSecure record reaches this point only
        // after its AEAD tag, session binding and monotonic sequence passed.
        verified.encrypted = rx.encrypted || active;
        receiver_(receiverContext_, frame, verified);
    }
    if (active) secureZero(MutableByteSpan(plaintextScratch_, frame.size));
}

void BleFrameTransport::onConnected(const RxContext& rx) {
    ++sessionRevision_;
    if (sessionRevision_ == 0U) ++sessionRevision_;
    SecureSlot* existing = findSecure(rx.sessionId, false);
    if (existing != nullptr) existing->clear();
    SecureSlot* slot = findSecure(rx.sessionId, true);
    if (slot == nullptr) {
        (void)records_.disconnectSession(
            rx.sessionId,
            ErrorCode::CapacityExceeded);
        return;
    }
    slot->authenticationDeadlineMillis =
        clock_.monotonicMillis() + authenticationTimeoutMillis_;
    if (slot->authenticationDeadlineMillis == 0U) {
        slot->authenticationDeadlineMillis = 1U;
    }
    if (sessionConnected_ != nullptr) {
        sessionConnected_(sessionContext_, rx);
    }
}

void BleFrameTransport::onDisconnected(const RxContext& rx) {
    ++sessionRevision_;
    if (sessionRevision_ == 0U) ++sessionRevision_;
    SecureSlot* slot = findSecure(rx.sessionId, false);
    if (slot != nullptr) slot->clear();
    if (sessionDisconnected_ != nullptr) {
        sessionDisconnected_(sessionContext_, rx);
    }
}

void BleFrameTransport::onFault(
    ErrorCode error,
    const RxContext& rx) {
    SecureSlot* slot = findSecure(rx.sessionId, false);
    // Raw pre-authentication records are deliberately recoverable until the
    // bounded authentication deadline. Once key material is prepared or
    // active, any record fault retires the physical peer fail-closed.
    if (slot != nullptr && slot->session.ready()) {
        retire(rx.sessionId, error);
    }
}

void BleFrameTransport::retire(
    uint32_t sessionId,
    ErrorCode error) {
    SecureSlot* slot = findSecure(sessionId, false);
    if (slot != nullptr) slot->clear();
    if (!records_.disconnectSession(sessionId, error)) {
        records_.failSession(sessionId, error);
    }
}

void BleFrameTransport::expireUnauthenticatedSessions(uint32_t nowMillis) {
    for (size_t index = 0U; index < BLINKER_BLE_MAX_SESSIONS; ++index) {
        SecureSlot& slot = secure_[index];
        if (slot.occupied() &&
            slot.authenticationDeadlineMillis != 0U &&
            static_cast<int32_t>(
                nowMillis - slot.authenticationDeadlineMillis) >= 0) {
            const uint32_t sessionId = slot.sessionId;
            retire(sessionId, ErrorCode::AuthenticationRequired);
        }
    }
}

void BleFrameTransport::clearSessions() {
    for (size_t index = 0U; index < BLINKER_BLE_MAX_SESSIONS; ++index) {
        secure_[index].clear();
    }
}

bool BleFrameTransport::hasSecureSession() const {
    for (size_t index = 0U; index < BLINKER_BLE_MAX_SESSIONS; ++index) {
        if (secure_[index].active()) return true;
    }
    return false;
}

BleFrameTransport::SecureSlot* BleFrameTransport::findSecure(
    uint32_t sessionId,
    bool create) {
    SecureSlot* empty = nullptr;
    for (size_t index = 0U; index < BLINKER_BLE_MAX_SESSIONS; ++index) {
        if (secure_[index].occupied() &&
            secure_[index].sessionId == sessionId) {
            return &secure_[index];
        }
        if (!secure_[index].occupied() && empty == nullptr) {
            empty = &secure_[index];
        }
    }
    if (!create || empty == nullptr) return nullptr;
    empty->sessionId = sessionId;
    return empty;
}

const BleFrameTransport::SecureSlot* BleFrameTransport::findSecure(
    uint32_t sessionId) const {
    for (size_t index = 0U; index < BLINKER_BLE_MAX_SESSIONS; ++index) {
        if (secure_[index].occupied() &&
            secure_[index].sessionId == sessionId) {
            return &secure_[index];
        }
    }
    return nullptr;
}

} // namespace blinker
