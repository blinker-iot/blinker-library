#ifndef BLINKER_ADMIN_BLE_PEER_BINDING_H
#define BLINKER_ADMIN_BLE_PEER_BINDING_H
#include "../security/DirectSecureSession.h"
#include <string.h>
#include "../interface/IDeviceAccessStore.h"
#include "../identity/DeviceInstanceId.h"
namespace blinker {
struct AdminBlePeerBinding {
 uint8_t controllerId[16], binding[16];
 uint32_t session, generation, epoch, version, permissions;
 AdminBlePeerBinding():controllerId(),binding(),session(0),generation(0),epoch(0),version(0),permissions(0){}
};
// Trusted product observer must compare instance/currentAdmin/root epoch and actual
// adapter root generation. No credential material crosses this interface.
class IAdminBleCurrentAuthority { public: virtual ~IAdminBleCurrentAuthority(){}
 virtual bool matches(const AdminBlePeerBinding&, uint32_t actualRootGeneration) const =0;
};
// Publish only after the original owner lifecycle validates the selector;
// invalidate BEFORE mutation. RX/poll performs public RAM comparisons only.
class AdminBleCurrentAuthority final : public IAdminBleCurrentAuthority {
 const DeviceInstanceId& actual_; DeviceInstanceId published_; DeviceAccessAdminSelector selector_;
 uint32_t root_=0,version_=0; bool valid_=false;
public:
 explicit AdminBleCurrentAuthority(const DeviceInstanceId& actual):actual_(actual){}
 void invalidate(){valid_=false;}
 void publish(const DeviceAccessAdminSelector& selector,uint32_t version,uint32_t root){published_=actual_;selector_=selector;version_=version;root_=root;uint8_t instanceBits=0,controllerBits=0;for(size_t i=0;i<16;++i){instanceBits|=actual_.bytes[i];controllerBits|=selector.controllerId[i];}valid_=root && version && selector.accessEpoch && instanceBits && controllerBits;}
 bool current(uint32_t root) const {
 return valid_ && root==root_ && constantTimeEqual(ByteView(actual_.bytes,16),ByteView(published_.bytes,16));
 }
 bool matches(const AdminBlePeerBinding& p,uint32_t root) const override {
 return current(root) && p.epoch==selector_.accessEpoch && p.version==version_ && p.permissions==15 &&
 constantTimeEqual(ByteView(p.controllerId,16),ByteView(selector_.controllerId,16));
 }
};
class AdminBlePeerController final : public security::IDirectSecureSessionController {
 security::IDirectSecureSessionController& inner_; AdminBlePeerBinding peer_; bool prepared_, committed_; uint32_t counter_;
 void clear(){ secureZero(MutableByteSpan(reinterpret_cast<uint8_t*>(&peer_),sizeof(peer_))); prepared_=committed_=false; }
public:
 explicit AdminBlePeerController(security::IDirectSecureSessionController& inner):inner_(inner),peer_(),prepared_(false),committed_(false),counter_(0){}
 Result prepare(uint32_t s, ByteView secret,const security::DirectSecureContext& c) override {
  clear(); Result r=inner_.prepare(s,secret,c);
  if(r && s && c.controllerId.size==16 && c.controllerId.data && c.domain==ControllerCredentialDomain::PlatformAccess && c.permissions==15 && counter_!=UINT32_MAX){
   memcpy(peer_.controllerId,c.controllerId.data,16); peer_.session=s; peer_.epoch=c.ownershipGeneration; peer_.version=c.credentialVersion; peer_.permissions=c.permissions; peer_.generation=++counter_; prepared_=true;
  } return r;
 }
 void commit(uint32_t s) override { inner_.commit(s); if(prepared_ && peer_.session==s){ ByteView b=inner_.committedSessionBinding(s); if(b.data && b.size==16){memcpy(peer_.binding,b.data,16); committed_=true;} } }
 void cancel(uint32_t s) override { inner_.cancel(s); if(peer_.session==s)clear(); }
 ByteView committedSessionBinding(uint32_t s) const override {return inner_.committedSessionBinding(s);}
 bool observe(AdminBlePeerBinding& out) const { ByteView b=inner_.committedSessionBinding(peer_.session); if(!committed_ || !b.data || b.size!=16 || !constantTimeEqual(b,ByteView(peer_.binding,16)))return false; out=peer_; return true; }
};
}
#endif
