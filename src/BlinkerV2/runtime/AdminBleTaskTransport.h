#ifndef BLINKER_ADMIN_BLE_TASK_TRANSPORT_H
#define BLINKER_ADMIN_BLE_TASK_TRANSPORT_H
#include "AdminBlePeerBinding.h"
#include "../provisioning/TaskCommandAdapter.h"
#include "../transport/IFrameTransport.h"
#include "../transport/BleFrameTransport.h"
#include "AdminBleTaskConfig.h"
#include "../transport/ConnectionStartGate.h"
namespace blinker {
class AdminBleTaskTransport final : public IFrameTransport, public IBleRecordSendLease {
public:
 AdminBleTaskTransport(IFrameTransport& wire,IClock& clock,TaskCommandAdapter& adapter,AdminBlePeerController& peer,IAdminBleCurrentAuthority& authority,MutableByteSpan workspace,bool enabled=false,BleFrameTransport* secureWire=nullptr):wire_(wire),clock_(clock),adapter_(adapter),peer_(peer),authority_(authority),workspace_(workspace),secureWire_(secureWire),enabled_(enabled) { wire_.setReceiver(&receiveThunk,this); wire_.setSessionHandlers(&connectedThunk,&disconnectedThunk,this); }
 ~AdminBleTaskTransport() override {stop();wire_.setReceiver(nullptr,nullptr);wire_.setSessionHandlers(nullptr,nullptr,nullptr);}
 Result start() override { if(!adminTaskHandlerInstalled() || !workspace_.data || workspace_.size!=212 || !secureWire_ || static_cast<IFrameTransport*>(secureWire_)!=&wire_ || hasReplyLeases())return Result::failure(ErrorCode::NotConfigured); auto r=wire_.start();started_=bool(r);return r; }
 void stop() override {started_=false;resetConnection();wire_.stop();}
 bool busy() const {return stage_!=Empty || hasReplyLeases();}
#if BLINKER_ENABLE_ADMIN_BLE_TASK_TYPED_GRANTS
 // A prepared session may outlive the outgoing challenge. A Commit, in turn,
 // consumes the session before both TX1 result/proof leases have drained.
 bool exchangePending() const {
     if (leaseFailed_ || !current() || rootGeneration_ != adapter_.rootGeneration()) return false;
     // A new cloud dial can block between ATT fragments, before receive()
     // knows the operation. Only defer it for the negotiated admin peer.
     // This hint never extends reassembly, grant or connect deadlines.
     if (secureWire_->secureRecordInProgress(source_.session)) return true;
     const uint32_t age = clock_.monotonicMillis() - receivedAt_;
#if defined(BLINKER_ENABLE_TASK_LIST) && BLINKER_ENABLE_TASK_LIST
        // The next page is a new challenge. Cover only the unused part of
        // this Commit's reply budget. ConnectionStartGate still caps the
        // entire run of exchanges from the first deferred dial.
        if (betweenPages_ && age < budget_) return true;
#endif
     return (busy() && age < budget_) ||
            (age < ConnectionStartGate::maxDelayMillis && adapter_.pending(source_));
 }
#endif
 bool adminTaskHandlerInstalled() const override {return BLINKER_ENABLE_ADMIN_BLE_TASKS && enabled_;}
 uint32_t protocolFeatures() const override {AdminBlePeerBinding p;return adminTaskHandlerInstalled() && peer_.observe(p) && (!leaseFailed_ || p.generation!=failedGeneration_) && authority_.matches(p,adapter_.rootGeneration()) ? (bbp2::FeatureTaskManagement | (BLINKER_ENABLE_ADMIN_BLE_TASK_DEVICE_PROOF ? bbp2::FeatureAdminBleTaskDeviceProof : 0U) | (BLINKER_ENABLE_ADMIN_BLE_TASK_TYPED_GRANTS ? bbp2::FeatureAdminBleTaskTypedGrant : 0U)):0;}
 uint32_t sessionPermissions(uint32_t s) const override{return wire_.sessionPermissions(s);}
 uint32_t sessionRevision() const override{return wire_.sessionRevision();}
 Result disconnectSession(uint32_t s) override{return wire_.disconnectSession(s);}
 TransportState state() const override{return wire_.state();}
 TransportCapabilities capabilities() const override{return wire_.capabilities();}
 Result send(ByteView b,const SendTarget& t) override {
  // Task replies may enter the native TX queue only through the bound lease path.
  if(b.data && b.size>=bbp2::kBaseHeaderSize &&
     (b.data[3]==static_cast<uint8_t>(bbp2::MessageKind::TaskManagement) ||
      b.data[3]==static_cast<uint8_t>(bbp2::MessageKind::AdminBleTaskDeviceProof)))
      return Result::failure(ErrorCode::AuthenticationRequired);
  return wire_.send(b,t);
 }
 uint16_t negotiatePacketSize(const RxContext& r,uint16_t n) override{return wire_.negotiatePacketSize(r,n);}
 void setSessionHandlers(FrameSessionHandler c,FrameSessionHandler d,void* x) override {connected_=c;disconnected_=d;sessionContext_=x;}
 void setReceiver(FrameReceiver r,void* c) override{receiver_=r;receiverContext_=c;}
 void protocolNegotiated(const RxContext& rx,uint32_t f,uint16_t n) override {
 resetConnection(); AdminBlePeerBinding p;
#if BLINKER_ENABLE_ADMIN_BLE_TASK_TYPED_GRANTS
 // This installed profile never offers a legacy-Grant task path, even if the
 // application omits the new capability. Original Cloud/v1 stays independent.
 if(!rx.encrypted || !(f & bbp2::FeatureAdminBleTaskTypedGrant) ||
    !(f & bbp2::FeatureAdminBleTaskDeviceProof))return;
#endif
 if(hasReplyLeases() || !started_ || !rx.authenticated || n<212 || !(f & bbp2::FeatureTaskManagement) || !peer_.observe(p) || p.session!=rx.sessionId || !authority_.matches(p,adapter_.rootGeneration()))return;
 if(leaseFailed_ && p.generation==failedGeneration_)return;
 leaseFailed_=false;
#if BLINKER_ENABLE_ADMIN_BLE_TASK_TYPED_GRANTS
 // The first fragmented request may precede any completed Task frame.
 rootGeneration_=adapter_.rootGeneration();
#endif
 snapshot_=p;source_.transport=rx.transportId;source_.session=rx.sessionId;source_.generation=p.generation;source_.role=TaskResultKey::Admin;negotiated_=true;proofNegotiated_=BLINKER_ENABLE_ADMIN_BLE_TASK_DEVICE_PROOF && rx.encrypted && (f & bbp2::FeatureAdminBleTaskDeviceProof);
 }
    void poll(uint32_t budgetMicros) override {
        if (!started_ || polling_) return;
        PollGuard guard(*this);
        adapter_.poll();
        // Volatile reply retention only; no durable confirmation or renewal.
        wire_.poll(budgetMicros);
        adapter_.poll();
        if (leaseFailed_) { adapter_.disconnect(source_); clear(); return; }
        if (!current()) { resetConnection(); return; }
        if (stage_ == Drain) {
            if (!hasReplyLeases()) {
#if BLINKER_ENABLE_ADMIN_BLE_TASK_TYPED_GRANTS && defined(BLINKER_ENABLE_TASK_LIST) && BLINKER_ENABLE_TASK_LIST
                // Only a successfully drained result/proof pair qualifies.
                betweenPages_ = resultSize_ != 0U && adapter_.moreAdminReads_;
#endif
                clear();
            }
            return;
        }
#if BLINKER_ENABLE_ADMIN_BLE_TASK_TYPED_GRANTS && defined(BLINKER_ENABLE_TASK_LIST) && BLINKER_ENABLE_TASK_LIST
        if (betweenPages_ && static_cast<uint32_t>(clock_.monotonicMillis() - receivedAt_) >= budget_)
            betweenPages_ = false;
#endif


        if (stage_ == Empty) return;
        if (rootGeneration_ != adapter_.rootGeneration() ||
            static_cast<uint32_t>(clock_.monotonicMillis() - receivedAt_) >= budget_) {
            adapter_.disconnect(source_); clear(); error_ = ErrorCode::StateConflict; return;
        }
        if (stage_ == Request) {
            Guard process(processing_);
            TaskWireOperation operation = TaskWireOperation::Failure; ByteView inner;
            Result result = decodeTaskCarrier(ByteView(workspace_.data + bbp2::kBaseHeaderSize, size_), operation, inner);
            // Snapshot the ACTUAL remaining original Session before Commit
            // consumes it. Conservative from RX time; never renew this budget.
            if (result && operation == TaskWireOperation::Commit) {
                const uint32_t remaining=adapter_.remainingMillis(source_);
                if (remaining < budget_) budget_=remaining;
            }
            ByteView response;
#if BLINKER_ENABLE_ADMIN_BLE_TASK_DEVICE_PROOF
            if (result && operation == TaskWireOperation::Commit && proofNegotiated_) {
                ByteView proof;
                result=adapter_.receiveAdminCommitWithDeviceProof(source_,inner,ByteView(snapshot_.binding,16),MutableByteSpan(pair_,197),response,MutableByteSpan(pair_+197,138),proof);
                if(!current() || stage_==Empty || rootGeneration_!=adapter_.rootGeneration()){clear();return;}
                if(!result || !response.size || response.size>197 || proof.size!=138){error_=result?ErrorCode::StateConflict:result.code();clear();return;}
                resultSize_=static_cast<uint16_t>(response.size);stage_=PairResult;
                result=encodePairFrame(false);if(!result){error_=result.code();clear();return;}
            } else
#endif
            if (result) result = adapter_.receive(source_, static_cast<TaskCommand>(operation), inner,
                MutableByteSpan(workspace_.data + 15U, kTaskManagementResultMaxSize), response);
            // Root/connection/stop events during storage or signer callbacks
            // suppress this response, even if the durable mutation succeeded.
            if (!current() || stage_ == Empty || rootGeneration_ != adapter_.rootGeneration()) {
                clear(); return;
            }
            if(stage_!=PairResult) {
            error_ = result.code();
            uint8_t failure[3] = {0x82U, static_cast<uint8_t>(operation), static_cast<uint8_t>(wireError(result.code()))};
            TaskWireOperation reply = operation == TaskWireOperation::Commit ? TaskWireOperation::Result : TaskWireOperation::Challenge;
            if (!result) { reply = TaskWireOperation::Failure; response = ByteView(failure, sizeof(failure)); }
            ByteView encoded;
            result = encodeTaskCarrier(reply, response, MutableByteSpan(workspace_.data + 10U, workspace_.size - 10U), encoded);
            bbp2::FrameHeader header; header.kind = static_cast<uint8_t>(bbp2::MessageKind::TaskManagement);
            header.flags = bbp2::FlagIsResponse; header.sequence = sequence_;
            header.bodyLength = static_cast<uint16_t>(encoded.size);
            if (result) result = bbp2::encodeHeader(header, workspace_);
            if (!result) { error_ = result.code(); clear(); return; }
            size_ = static_cast<uint16_t>(10U + encoded.size); stage_ = Reply;
            }
        }
        if (static_cast<uint32_t>(clock_.monotonicMillis() - receivedAt_) >= budget_) {
            adapter_.disconnect(source_); clear(); error_ = ErrorCode::StateConflict; return;
        }
        // One retryable bounded reply, no repeated Engine commit or RX queue.
        SendTarget target; target.kind = SendTargetKind::Session;
        target.transportId = source_.transport; target.sessionId = source_.session;
        ReplyLeaseSlot* slot = reserveReplyLease();
        if (!slot) { error_=ErrorCode::CapacityExceeded; return; }
        BleRecordSendLease lease;
        lease.owner=this;lease.ticket=slot->ticket;lease.kind=slot->kind;lease.sequence=slot->sequence;
        const Result sent = secureWire_->sendBoundSecureGuarded(ByteView(workspace_.data, size_), target,
            ByteView(slot->peer.binding,16U),lease);
        // A failed enqueue has no queue owner. An immediate post-enqueue
        // cancellation instead returns success and has already settled this slot.
        if(!sent) slot->active=false;
        if(leaseFailed_){adapter_.disconnect(source_);clear();return;}
        if (!sent) error_ = sent.code();
        if (!current() || rootGeneration_!=adapter_.rootGeneration() || static_cast<uint32_t>(clock_.monotonicMillis()-receivedAt_)>=budget_) { clear(); return; }
#if BLINKER_ENABLE_ADMIN_BLE_TASK_DEVICE_PROOF
        if(sent && stage_==PairResult){stage_=PairProof;const Result r=encodePairFrame(true);if(!r){error_=r.code();clear();}return;}
#endif
        if (sent) stage_=Drain;
        else if (sent.code() != ErrorCode::WouldBlock) clear();
    }
private:
 enum Stage:uint8_t {Empty,Request,Reply,PairResult,PairProof,Drain};
 struct ReplyLeaseSlot {
  AdminBlePeerBinding peer;
  TaskCommandSource source;
  uint32_t root=0U,receivedAt=0U,budget=0U,ticket=0U;
  uint16_t sequence=0U;uint8_t kind=0U;bool active=false,revoked=false;
 };
 static_assert(sizeof(ReplyLeaseSlot)<=128U,"Two reply lease slots require at most 256 bytes");
 bool hasReplyLeases() const {return replyLeases_[0].active || replyLeases_[1].active;}
 ReplyLeaseSlot* reserveReplyLease() {
  if(!secureWire_ || nextTicket_==UINT32_MAX)return nullptr;
  bbp2::FrameView frame;
  if(!bbp2::parseFrame(ByteView(workspace_.data,size_),frame))return nullptr;
  for(size_t i=0U;i<2U;++i)if(!replyLeases_[i].active){
   ReplyLeaseSlot& s=replyLeases_[i];s.peer=snapshot_;s.source=source_;
   s.root=rootGeneration_;s.receivedAt=receivedAt_;s.budget=budget_;
   s.ticket=++nextTicket_;s.sequence=frame.header.sequence;s.kind=frame.header.kind;s.revoked=false;s.active=true;
   return &s;
  }
  return nullptr;
 }
public:
 bool permits(uint32_t ticket,uint32_t sessionId,uint8_t kind,uint16_t sequence) const noexcept override {
  if(!started_ || !negotiated_ || leaseFailed_ || !adminTaskHandlerInstalled() ||
     !secureWire_ || state()!=TransportState::Online)return false;
  for(size_t i=0U;i<2U;++i){
   const ReplyLeaseSlot& s=replyLeases_[i];
   if(!s.active || s.ticket!=ticket)continue;
   if(s.revoked)return false;
   if(s.source.session!=sessionId || s.kind!=kind || s.sequence!=sequence ||
      s.root!=adapter_.rootGeneration() ||
      static_cast<uint32_t>(clock_.monotonicMillis()-s.receivedAt)>=s.budget)return false;
   AdminBlePeerBinding actual;
   return peer_.observe(actual) && memcmp(&actual,&s.peer,sizeof(actual))==0 &&
      authority_.matches(actual,s.root) &&
      constantTimeEqual(secureWire_->committedSessionBinding(sessionId),ByteView(s.peer.binding,16U));
  }
  return false;
 }
 void settled(uint32_t ticket,BleRecordSendTerminal terminal) noexcept override {
  // Queue metadata/indices and quarantine are already consistent. RAM only:
  // never call adapter, wire, callbacks, storage, stop, send or poll here.
  for(size_t i=0U;i<2U;++i)if(replyLeases_[i].active && replyLeases_[i].ticket==ticket){
   replyLeases_[i].active=false;
   if(terminal!=BleRecordSendTerminal::Sent){
    leaseFailed_=true;failedGeneration_=replyLeases_[i].peer.generation;
   }
   return;
  }
 }
private:
#if BLINKER_ENABLE_ADMIN_BLE_TASK_DEVICE_PROOF
 Result encodePairFrame(bool proof) {
  ByteView body;Result r=Result::success();
  if(proof){memcpy(workspace_.data+10,pair_+197,138);body=ByteView(workspace_.data+10,138);}
  else r=encodeTaskCarrier(TaskWireOperation::Result,ByteView(pair_,resultSize_),MutableByteSpan(workspace_.data+10,workspace_.size-10),body);
  if(!r)return r;
  bbp2::FrameHeader h;h.kind=static_cast<uint8_t>(proof?bbp2::MessageKind::AdminBleTaskDeviceProof:bbp2::MessageKind::TaskManagement);
  h.flags=bbp2::FlagIsResponse;h.sequence=sequence_;h.bodyLength=static_cast<uint16_t>(body.size);
  r=bbp2::encodeHeader(h,workspace_);if(r)size_=static_cast<uint16_t>(10+body.size);return r;
 }
#endif
 struct Guard{bool& v;Guard(bool& b):v(b){v=true;}~Guard(){v=false;}};
 struct PollGuard{AdminBleTaskTransport& s;PollGuard(AdminBleTaskTransport& v):s(v){s.polling_=true;}~PollGuard(){s.polling_=false;if(s.stage_==Empty)s.clear();}};
 bool current() const {AdminBlePeerBinding p;return started_ && negotiated_ && state()==TransportState::Online && peer_.observe(p) && memcmp(&p,&snapshot_,sizeof(p))==0 && authority_.matches(p,adapter_.rootGeneration());}
 void clear(){
  // Irreversible for each outstanding ticket. A same-peer reHello cannot
  // resurrect it, and active remains held until the queue settles exactly once.
  for(size_t i=0U;i<2U;++i)if(replyLeases_[i].active)replyLeases_[i].revoked=true;
  stage_=Empty;if(!processing_){secureZero(workspace_);
#if BLINKER_ENABLE_ADMIN_BLE_TASK_DEVICE_PROOF
secureZero(MutableByteSpan(pair_,sizeof(pair_)));resultSize_=0;
#endif
size_=0;}}
    void resetConnection(){
#if BLINKER_ENABLE_ADMIN_BLE_TASK_TYPED_GRANTS && defined(BLINKER_ENABLE_TASK_LIST) && BLINKER_ENABLE_TASK_LIST
        betweenPages_ = false;
#endif
        adapter_.disconnect(source_);negotiated_=false;proofNegotiated_=false;clear();
    }
 static TaskWireFailure wireError(ErrorCode c){return c==ErrorCode::WouldBlock?TaskWireFailure::Busy:TaskWireFailure::Unauthorized;}
 static void connectedThunk(void* c,const RxContext& r){auto& s=*static_cast<AdminBleTaskTransport*>(c);s.resetConnection();if(s.connected_)s.connected_(s.sessionContext_,r);}
 static void disconnectedThunk(void* c,const RxContext& r){auto& s=*static_cast<AdminBleTaskTransport*>(c);s.resetConnection();if(s.disconnected_)s.disconnected_(s.sessionContext_,r);}
 static void receiveThunk(void* c,ByteView b,const RxContext& r){static_cast<AdminBleTaskTransport*>(c)->receive(b,r);}
public:
    void receive(ByteView encoded, const RxContext& rx) {
        if (encoded.data == nullptr || encoded.size < bbp2::kBaseHeaderSize) return;
        // The original BLE record receiver has already validated AEAD for an
        // active Method2 slot. Promote only this installed wrapper's matching
        // committed administrator/current-root context, never HAL link flags.
        RxContext verified = rx;
        AdminBlePeerBinding peer;
        if (started_ && adminTaskHandlerInstalled() && state() == TransportState::Online &&
            rx.encrypted && peer_.observe(peer) && peer.session == rx.sessionId &&
            authority_.matches(peer, adapter_.rootGeneration()))
            verified.authenticated = true;
        if (encoded.data[3] != static_cast<uint8_t>(bbp2::MessageKind::TaskManagement)) {
            if (encoded.data[3] == static_cast<uint8_t>(bbp2::MessageKind::Hello)) resetConnection();
            if (receiver_ != nullptr) receiver_(receiverContext_, encoded, verified);
            return;
        }
        // Borrowed native buffer: no Flash, signing, sends or nested poll here.
        if (!current() || !verified.authenticated || rx.transportId != source_.transport || rx.sessionId != source_.session || processing_) return;
        if (proofNegotiated_ && !rx.encrypted) return;
        bbp2::FrameView frame; TaskWireOperation operation; ByteView body;
        if (!bbp2::parseFrame(encoded, frame) || frame.header.flags != 0U || frame.header.sequence == 0U ||
            frame.header.headerLength != bbp2::kBaseHeaderSize ||
            !decodeTaskCarrier(frame.body, operation, body)) return;
        if (hasReplyLeases() || leaseFailed_ || stage_ != Empty || !taskWireRequest(operation) || frame.body.size > 202U) return;

        memcpy(workspace_.data + 10U, frame.body.data, frame.body.size);
        size_ = static_cast<uint16_t>(frame.body.size); sequence_ = frame.header.sequence;
#if BLINKER_ENABLE_ADMIN_BLE_TASK_TYPED_GRANTS && defined(BLINKER_ENABLE_TASK_LIST) && BLINKER_ENABLE_TASK_LIST
        betweenPages_ = false;
#endif
        budget_=1000U; receivedAt_ = clock_.monotonicMillis(); rootGeneration_ = adapter_.rootGeneration(); stage_ = Request;
    }
private:
 ReplyLeaseSlot replyLeases_[2];
 uint32_t nextTicket_=0U,failedGeneration_=0U;bool leaseFailed_=false;
 IFrameTransport& wire_; IClock& clock_; TaskCommandAdapter& adapter_; AdminBlePeerController& peer_; IAdminBleCurrentAuthority& authority_; MutableByteSpan workspace_; BleFrameTransport* secureWire_;
 AdminBlePeerBinding snapshot_; TaskCommandSource source_; FrameSessionHandler connected_=nullptr,disconnected_=nullptr;void* sessionContext_=nullptr; FrameReceiver receiver_=nullptr;void* receiverContext_=nullptr;
 uint32_t budget_=1000,receivedAt_=0,rootGeneration_=0;uint16_t size_=0,sequence_=0;Stage stage_=Empty;
#if BLINKER_ENABLE_ADMIN_BLE_TASK_DEVICE_PROOF
 uint8_t pair_[335]={};uint16_t resultSize_=0;
#endif
 bool proofNegotiated_=false;
#if BLINKER_ENABLE_ADMIN_BLE_TASK_TYPED_GRANTS && defined(BLINKER_ENABLE_TASK_LIST) && BLINKER_ENABLE_TASK_LIST
    bool betweenPages_ = false;
#endif
 bool enabled_,started_=false,negotiated_=false,polling_=false,processing_=false;ErrorCode error_=ErrorCode::Ok;
};
}
#endif
