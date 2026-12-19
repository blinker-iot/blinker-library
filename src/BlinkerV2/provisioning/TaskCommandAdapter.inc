#include "TaskCommandAdapter.h"

namespace blinker {
namespace task_adapter_detail {
struct Guard {
    bool& busy;
    explicit Guard(bool& value) : busy(value) { busy = true; }
    ~Guard() { busy = false; }
};
bool valid(const TaskCommandSource& source) {
    uint8_t bits = 0U;
    for (size_t i = 0U; i < sizeof(source.peerId); ++i) bits |= source.peerId[i];
    return source.generation != 0U && (bits != 0U) == source.routed &&
        (source.routed ? source.peerKind <= bbp2::RoutePeerKind::Platform : source.peerKind == bbp2::RoutePeerKind::LogicalDevice) &&
        (source.role == TaskResultKey::DeviceKey || source.role == TaskResultKey::Admin);
}
} // namespace task_adapter_detail

TaskCommandAdapter::TaskCommandAdapter(TaskManagementSession& session, TaskAuthorityCache& authority,
    TaskEngine& engine, const DeviceInstanceId& instance, const TaskRootSources& roots)
    : session_(session), authority_(authority), engine_(engine), instance_(instance), roots_(roots),
      source_(), channel_(0U), active_(false), started_(false), busy_(false) {}

void TaskCommandAdapter::cancel() { session_.cancel(); active_ = false; }
void TaskCommandAdapter::stop() { started_ = false; cancel(); session_.clearListSnapshot(); }
void TaskCommandAdapter::poll() { session_.poll(); if (!session_.pending()) active_ = false; }
bool TaskCommandAdapter::sameSource(const TaskCommandSource& source) const {
    return source.generation == source_.generation && source.session == source_.session &&
        source.transport == source_.transport && source.role == source_.role &&
        source.peerKind == source_.peerKind && source.routed == source_.routed &&
        constantTimeEqual(ByteView(source.peerId, 16U), ByteView(source_.peerId, 16U));
}
bool TaskCommandAdapter::matches(const TaskCommandSource& source) const { return active_ && sameSource(source); }
void TaskCommandAdapter::disconnect(const TaskCommandSource& source) {
    if (sameSource(source)) { cancel(); session_.clearListSnapshot(); }
}
void TaskCommandAdapter::disconnectTransport(uint8_t transport, uint32_t generation) {
    if (source_.transport == transport && source_.generation == generation) {
        cancel();
        session_.clearListSnapshot();
    }
}
void TaskCommandAdapter::invalidateRoots() { cancel(); session_.clearListSnapshot(); authority_.invalidate(); }
void TaskCommandAdapter::retire() { stop(); authority_.retire(); engine_.retire(); }

Result TaskCommandAdapter::refreshRoots() {
    if (busy_) return Result::failure(ErrorCode::WouldBlock);
    task_adapter_detail::Guard guard(busy_);
    cancel();
    session_.clearListSnapshot();
    Result result = authority_.refresh(instance_, roots_);
    if (result && engine_.state() != TaskEngineState::Empty) {
        result = authority_.restore(engine_);
        // A different actual root stays Pending and can be explicitly rebound
        // with a fresh Grant. Fault/retirement never become an empty table.
    }
    return result;
}
Result TaskCommandAdapter::start() {
    if (busy_) return Result::failure(ErrorCode::WouldBlock);
    if (started_) return Result::failure(ErrorCode::AlreadyExists);
    started_ = true;
    const Result result = refreshRoots();
    // Root mismatch need not brick explicit signed Rebind. Every operation
    // still independently enforces the Session/Engine authority state.
    return result;
}

Result TaskCommandAdapter::serviceConfirmation(ByteView exactResult, uint16_t sequence, MutableByteSpan token) {
    if (busy_) return Result::failure(ErrorCode::WouldBlock);
    if (!started_) return Result::failure(ErrorCode::NotConfigured);
    task_adapter_detail::Guard guard(busy_);
    const uint32_t generation = authority_.generation();
    TaskAuthorityBinding root;
    Result result = authority_.root(root);
    if (result) result = taskServiceConfirmationForRoots(instance_, roots_, ByteView(root.rootDigest, 32U), exactResult, sequence, token);
    if (result && (!started_ || generation != authority_.generation())) result = Result::failure(ErrorCode::AuthenticationRequired);
    if (!result && token.data != nullptr) secureZero(token);
    return result;
}

Result TaskCommandAdapter::receiveAdminCommitWithDeviceProof(const TaskCommandSource& source,
 ByteView grant, ByteView binding, MutableByteSpan output, ByteView& response, MutableByteSpan proofOut, ByteView& proof) {
 response=ByteView(); proof=ByteView();
 if(output.data) secureZero(output);
 if(proofOut.data) secureZero(proofOut);
#if !BLINKER_ENABLE_ADMIN_BLE_TASK_DEVICE_PROOF
 (void)source; (void)grant; (void)binding;
 if(output.data) secureZero(output); if(proofOut.data) secureZero(proofOut);
 return Result::failure(ErrorCode::AuthenticationRequired);
#else
 if(busy_) return Result::failure(ErrorCode::WouldBlock);
 if(!started_ || !task_adapter_detail::valid(source) || source.routed || source.role!=TaskResultKey::Admin || !matches(source))
  return Result::failure(ErrorCode::AuthenticationRequired);
 if(!output.data || output.size<kTaskManagementResultMaxSize || !proofOut.data || proofOut.size<138U || (binding.data==nullptr || binding.size!=16U))
  return Result::failure(ErrorCode::InvalidArgument);
 poll();
 if(!matches(source)) return Result::failure(ErrorCode::AuthenticationRequired);
 task_adapter_detail::Guard guard(busy_);
 const uint32_t generation=authority_.generation();
 TaskManagementChallenge context; TaskManagementResult value;
 Result r=session_.commit(channel_,grant,value,&context);
 if(r && (!active_ || !started_ || !sameSource(source) || generation!=authority_.generation())) r=Result::failure(ErrorCode::AuthenticationRequired);
 if(r) r=TaskCombinedReceipt::encode(instance_,roots_,context,value,binding,output,response,proofOut,proof);
 if(r && (!active_ || !started_ || !sameSource(source) || generation!=authority_.generation())) r=Result::failure(ErrorCode::AuthenticationRequired);
 cancel();
#if BLINKER_ENABLE_ADMIN_BLE_TASK_TYPED_GRANTS && defined(BLINKER_ENABLE_TASK_LIST) && BLINKER_ENABLE_TASK_LIST
    // A snapshot reads the directory, optionally its targets, then List
    // until all rows have arrived. buildTaskListPage writes a one-byte
    // CBOR array header, as checked by TaskManagementSession::listPage.
    moreAdminReads_ = r && (value.kind == TaskManagementResultKind::Catalog ||
        value.kind == TaskManagementResultKind::Target ||
        (value.kind == TaskManagementResultKind::List && value.list.recordsLength &&
         value.list.offset + (value.list.records[0] & 0x1FU) < value.count));
#endif
 if(!r) { secureZero(output); secureZero(proofOut); response=ByteView(); proof=ByteView(); }
 return r;
#endif
}

Result TaskCommandAdapter::receive(const TaskCommandSource& source, TaskCommand command, ByteView body,
    MutableByteSpan output, ByteView& response) {
    response = ByteView();
    if (busy_) return Result::failure(ErrorCode::WouldBlock);
    if (!started_) return Result::failure(ErrorCode::NotConfigured);
    if (!task_adapter_detail::valid(source) || !taskWireRequest(command))
        return Result::failure(ErrorCode::InvalidArgument);
    if (source.role == TaskResultKey::DeviceKey ? roots_.deviceKey == nullptr : roots_.controllers == nullptr)
        return Result::failure(ErrorCode::AuthenticationRequired);
    const size_t required = command == TaskCommand::Commit ? kTaskManagementResultMaxSize : kTaskManagementChallengeMaxSize;
    // Validate output before consuming a challenge or writing Flash. Actual
    // send failure AFTER success is still an uncertain outcome, never rollback.
    if (output.data == nullptr || output.size < required) return Result::failure(ErrorCode::BufferTooSmall);
    poll();
    task_adapter_detail::Guard guard(busy_);
    TaskManagementChallenge context;
    Result result;
    if (command == TaskCommand::Commit) {
        if (!matches(source)) return Result::failure(ErrorCode::AuthenticationRequired);
        const uint32_t generation = authority_.generation();
        const TaskResultKey role = source_.role;
        TaskManagementResult value;
        result = session_.commit(channel_, body, value, &context);
        // Keep source binding during key provider callbacks: disconnect/stop
        // must also suppress a reply after an operation or pre-write rejection.
        if (result) result = encodeTaskManagementReceipt(instance_, roots_, role, context, value, output, response);
        if (result && (!active_ || !started_ || generation != authority_.generation()))
            result = Result::failure(ErrorCode::AuthenticationRequired);
        cancel();
    } else {
        if (active_ || session_.pending()) return Result::failure(ErrorCode::WouldBlock);
        if (channel_ == UINT64_MAX) return Result::failure(ErrorCode::CapacityExceeded);
        ++channel_; // Never reuse an in-process handle after disconnect/restart.
        source_ = source; active_ = true;
        if (command == TaskCommand::Authority) {
            TaskAuthorityChange change;
            result = decodeTaskAuthorityChange(body, change);
            if (result) result = session_.prepareAuthority(channel_, change, context);
        } else if (command == TaskCommand::Mutation) {
            TaskMutation mutation;
            result = decodeTaskMutationPrepare(body, mutation);
            if (result) result = session_.prepareMutation(channel_, mutation, context);
        } else if (command == TaskCommand::Read) {
            TaskReadPrepare read;
            result = decodeTaskReadPrepare(body, read);
            if (result) result = session_.prepareRead(channel_, read, context);
        } else {
            TaskRetirementPrepare request;
            result = decodeTaskRetirementPrepare(body, request);
            if (result) result = session_.prepareRetirement(channel_, request, command == TaskCommand::RetirementRead, context);
        }
        if (result && (!active_ || !started_)) result = Result::failure(ErrorCode::AuthenticationRequired);
#if BLINKER_ENABLE_ADMIN_BLE_TASK_TYPED_GRANTS
        // Source is trusted carrier metadata. The mode is fixed into the
        // original private pending/channel before publishing its challenge.
        if (result && source_.role == TaskResultKey::Admin)
            result = session_.bindTypedGrant(channel_);
#endif
        if (result) result = encodeTaskManagementChallenge(context, output, response);
        if (!result) cancel();
    }
    if (!result) {
        if (!response.empty()) secureZero(MutableByteSpan(output.data, response.size));
        response = ByteView();
    }
    return result;
}
} // namespace blinker
