#ifndef BLINKER_TRANSPORT_BLEFRAMETRANSPORT_H
#define BLINKER_TRANSPORT_BLEFRAMETRANSPORT_H

#include "../protocol/bbp2/Frame.h"
#include "../protocol/DirectRecord.h"
#include "../security/DirectSecureSession.h"
#include "BleRecordTransport.h"

namespace blinker {

struct BleFrameTransportConfig {
    uint16_t maxFrameSize;
    uint16_t initialPacketSize;
    uint32_t reassemblyTimeoutMillis;
    uint32_t authenticationTimeoutMillis;
    uint8_t maxPacketsPerPoll;

    BleFrameTransportConfig()
        : maxFrameSize(512U),
          initialPacketSize(ble::kMinimumPacketSize),
          reassemblyTimeoutMillis(2000U),
          authenticationTimeoutMillis(15000U),
          maxPacketsPerPoll(4U) {}
};

// BBP/2 compatibility wrapper over the protocol-neutral BLE record transport.
// All fragment ordering, timeout, MTU and queue logic lives in one place.
class BleFrameTransport :
    public IFrameTransport,
    public security::IDirectSecureSessionController {
public:
    BleFrameTransport(
        IBleLink& link,
        IClock& clock,
        IX25519AesGcmCryptoProvider& crypto,
        MutableByteSpan rxStorage,
        MutableByteSpan txStorage,
        MutableByteSpan packetScratch,
        MutableByteSpan plaintextScratch,
        const BleFrameTransportConfig& config = BleFrameTransportConfig());

    Result start() override;
    void stop() override;
    void poll(uint32_t budgetMicros) override;
    TransportState state() const override;
    TransportCapabilities capabilities() const override;
    uint16_t negotiatePacketSize(
        const RxContext& rx,
        uint16_t requested) override;
    Result send(ByteView frame, const SendTarget& target) override;
    // Optional operation replies must never fall back to the plaintext path
    // used by the original Method 2 AuthResult. Caller snapshots the binding.
    Result canSendBoundSecure(size_t frameSize, const SendTarget& target, ByteView binding) const;
    Result sendBoundSecure(ByteView frame, const SendTarget& target, ByteView binding);
    Result sendBoundSecureGuarded(ByteView frame, const SendTarget& target,
        ByteView binding, const BleRecordSendLease& lease);
    Result disconnectSession(uint32_t sessionId) override;
    uint32_t sessionRevision() const override {
        return static_cast<uint32_t>(sessionRevision_);
    }
    void setReceiver(FrameReceiver receiver, void* context) override;
    void setSessionHandlers(
        FrameSessionHandler connected,
        FrameSessionHandler disconnected,
        void* context) override;

    Result prepare(
        uint32_t sessionId,
        ByteView controllerSecret,
        const security::DirectSecureContext& context) override;
    void commit(uint32_t sessionId) override;
    void cancel(uint32_t sessionId) override;
    ByteView committedSessionBinding(uint32_t sessionId) const override;

    size_t queuedFrameCount() const { return records_.queuedRecordCount(); }
#if BLINKER_ENABLE_ADMIN_BLE_TASK_TYPED_GRANTS
    bool secureRecordInProgress(uint32_t sessionId) const {
        return records_.assemblingRecord(sessionId, security::kDirectSecureMagic);
    }
#endif
    uint32_t droppedFragmentCount() const {
        return records_.droppedFragmentCount();
    }
    uint32_t completedFrameCount() const {
        return records_.completedRecordCount();
    }

private:
    static BleRecordFormat directRecordFormat() {
        BleRecordFormat format;
        format.minimumHeaderSize = security::kDirectSecureHeaderSize;
        format.decodeSize = &direct::decodeRecordSize;
        format.validate = &direct::validateRecord;
        return format;
    }
    struct SecureSlot {
        uint32_t sessionId;
        uint32_t authenticationDeadlineMillis;
        security::DirectSecureSession session;

        SecureSlot()
            : sessionId(0U), authenticationDeadlineMillis(0U), session() {}
        bool occupied() const { return sessionId != 0U; }
        bool pending() const {
            return occupied() && authenticationDeadlineMillis != 0U &&
                   !session.ready();
        }
        bool prepared() const {
            return occupied() && authenticationDeadlineMillis != 0U &&
                   session.ready();
        }
        bool active() const {
            return occupied() && authenticationDeadlineMillis == 0U &&
                   session.ready();
        }
        void clear() {
            session.clear();
            sessionId = 0U;
            authenticationDeadlineMillis = 0U;
        }
    };

    struct SealContext {
        BleFrameTransport* owner;
        SecureSlot* slot;
        ByteView frame;
        ByteView binding;
        uint32_t sessionId;
        bool attempted;

        SealContext()
            : owner(nullptr), slot(nullptr), frame(), binding(), sessionId(0U), attempted(false) {}
    };

    static BleRecordTransportConfig recordConfig(
        const BleFrameTransportConfig& config);
    static void recordThunk(
        void* context,
        ByteView record,
        const RxContext& rx);
    static void connectedThunk(void* context, const RxContext& rx);
    static void disconnectedThunk(void* context, const RxContext& rx);
    static void faultThunk(
        void* context,
        ErrorCode error,
        const RxContext& rx);
    static Result sealThunk(
        void* context,
        MutableByteSpan storage,
        ByteView& record);
    Result sendSecureFrame(ByteView frame, const SendTarget& target, SecureSlot& slot, ByteView binding,
        const BleRecordSendLease* lease = nullptr);

    void onRecord(ByteView record, const RxContext& rx);
    void onConnected(const RxContext& rx);
    void onDisconnected(const RxContext& rx);
    void onFault(ErrorCode error, const RxContext& rx);
    void retire(uint32_t sessionId, ErrorCode error);
    void expireUnauthenticatedSessions(uint32_t nowMillis);
    void clearSessions();
    bool hasSecureSession() const;
    SecureSlot* findSecure(uint32_t sessionId, bool create);
    const SecureSlot* findSecure(uint32_t sessionId) const;

    BleRecordTransport records_;
    IClock& clock_;
    IX25519AesGcmCryptoProvider& crypto_;
    uint8_t* plaintextScratch_;
    uint16_t maxFrameSize_;
    uint16_t authenticationTimeoutMillis_;
    uint16_t sessionRevision_;
    SecureSlot secure_[BLINKER_BLE_MAX_SESSIONS];
    FrameReceiver receiver_;
    void* receiverContext_;
    FrameSessionHandler sessionConnected_;
    FrameSessionHandler sessionDisconnected_;
    void* sessionContext_;
};

} // namespace blinker

#endif
