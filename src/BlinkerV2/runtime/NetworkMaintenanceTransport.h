#ifndef BLINKER_RUNTIME_NETWORK_MAINTENANCE_TRANSPORT_H
#define BLINKER_RUNTIME_NETWORK_MAINTENANCE_TRANSPORT_H
#include "../transport/IFrameTransport.h"
#include "../protocol/bbp2/Messages.h"
#include "../provisioning/ProvisioningModeMaintenance.h"
namespace blinker {
// Separate purpose from TaskManagement; never attached to a Cloud transport.
class NetworkMaintenanceTransport final:public IFrameTransport {
public:
 NetworkMaintenanceTransport(IFrameTransport&w,ProvisioningModeMaintenance&m):wire_(w),maintenance_(m){wire_.setReceiver(&receiveThunk,this);wire_.setSessionHandlers(&connectedThunk,&disconnectedThunk,this);}
 ~NetworkMaintenanceTransport()override{retireObservedSession();wire_.setReceiver(nullptr,nullptr);wire_.setSessionHandlers(nullptr,nullptr,nullptr);}
 Result start()override{return wire_.start();}void stop()override{retireObservedSession();wire_.stop();}
 void poll(uint32_t b)override{wire_.poll(b);}TransportState state()const override{return wire_.state();}
 TransportCapabilities capabilities()const override{return wire_.capabilities();}
 uint32_t protocolFeatures()const override{return wire_.protocolFeatures()|(ProvisioningNativeSessions::instance().available()?bbp2::FeatureNetworkMaintenance:0U);}
 bool adminTaskHandlerInstalled()const override{return wire_.adminTaskHandlerInstalled();}
 uint32_t sessionPermissions(uint32_t s)const override{return wire_.sessionPermissions(s);}
 uint32_t sessionRevision()const override{return wire_.sessionRevision();}
 Result disconnectSession(uint32_t s)override{return wire_.disconnectSession(s);}
 uint16_t negotiatePacketSize(const RxContext&r,uint16_t n)override{return wire_.negotiatePacketSize(r,n);}
 void protocolNegotiated(const RxContext&r,uint32_t f,uint16_t n)override{
  retireObservedSession();wire_.protocolNegotiated(r,f,n);
  if(r.encrypted&&r.authenticated&&(f&bbp2::FeatureNetworkMaintenance)&&n>=127&&(wire_.sessionPermissions(r.sessionId)&kAuthorizationPermissionProvisionNetwork)) {session_=r.sessionId;negotiated_=true;transport_=r.transportId;auto& n=ProvisioningNativeSessions::instance();n.opened(uintptr_t(this),r.sessionId);n.handshake(uintptr_t(this),r.sessionId);}
 }
 Result send(ByteView b,const SendTarget&t)override{return wire_.send(b,t);}
 void setReceiver(FrameReceiver r,void*c)override{receiver_=r;context_=c;}
 void setSessionHandlers(FrameSessionHandler c,FrameSessionHandler d,void*x)override{connected_=c;disconnected_=d;sessionContext_=x;}
private:
 void retireObservedSession(){if(negotiated_)ProvisioningNativeSessions::instance().closed(uintptr_t(this),session_);session_=0;negotiated_=false;}
 static void connectedThunk(void*c,const RxContext&r){auto&s=*static_cast<NetworkMaintenanceTransport*>(c);s.retireObservedSession();if(s.connected_)s.connected_(s.sessionContext_,r);}
 static void disconnectedThunk(void*c,const RxContext&r){auto&s=*static_cast<NetworkMaintenanceTransport*>(c);if(s.negotiated_&&s.session_==r.sessionId){s.retireObservedSession();}if(s.disconnected_)s.disconnected_(s.sessionContext_,r);}
 static void receiveThunk(void*c,ByteView b,const RxContext&r){auto&s=*static_cast<NetworkMaintenanceTransport*>(c);
  if(b.data&&b.size>=4&&b.data[3]==uint8_t(bbp2::MessageKind::Hello))s.retireObservedSession();
  if(!b.data||b.size<4||b.data[3]!=uint8_t(bbp2::MessageKind::NetworkMaintenance)){if(s.receiver_)s.receiver_(s.context_,b,r);return;}
  if(!r.encrypted||!r.authenticated||!s.negotiated_||s.session_!=r.sessionId||s.transport_!=r.transportId||!(s.wire_.sessionPermissions(r.sessionId)&kAuthorizationPermissionProvisionNetwork))return;
  bbp2::FrameView f;if(!bbp2::parseFrame(b,f)||f.header.flags!=bbp2::FlagAckRequired)return;
  uint8_t response[127]={};size_t n=0;Result result=Result::failure(ErrorCode::AuthenticationRequired);
  auto& native=ProvisioningNativeSessions::instance();native.decrypted(uintptr_t(&s),r.sessionId);
  if(!native.withCurrent(r.sessionId,[&](uint32_t generation){result=s.maintenance_.receive(r.sessionId,generation,f.body,MutableByteSpan(response+10,117),n);}))return;
  if(!result){if(result.code()!=ErrorCode::WouldBlock)return;response[10]=1;response[11]=0x80;n=2;}
  bbp2::FrameHeader h;h.kind=uint8_t(bbp2::MessageKind::NetworkMaintenance);h.flags=bbp2::FlagIsResponse;h.sequence=f.header.sequence;h.bodyLength=uint16_t(n);
  if(!bbp2::encodeHeader(h,MutableByteSpan(response,sizeof response)))return;
  SendTarget target;target.kind=SendTargetKind::Session;target.transportId=r.transportId;target.sessionId=r.sessionId;
  (void)s.wire_.send(ByteView(response,10+n),target); // Unknown enqueue never retries mutation.
 }
 IFrameTransport&wire_;ProvisioningModeMaintenance&maintenance_;uint32_t session_=0;bool negotiated_=false;uint8_t transport_=0;FrameReceiver receiver_=nullptr;void*context_=nullptr;FrameSessionHandler connected_=nullptr,disconnected_=nullptr;void*sessionContext_=nullptr;
};
}
#endif
