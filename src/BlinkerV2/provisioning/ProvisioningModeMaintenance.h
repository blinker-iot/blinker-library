#ifndef BLINKER_PROVISIONING_MODE_MAINTENANCE_H
#define BLINKER_PROVISIONING_MODE_MAINTENANCE_H
#include "../identity/DeviceAccessStore.h"
#include "../identity/DeviceInstanceId.h"
#include "../interface/IClock.h"
#include "../interface/IRandom.h"
#include "../api/ProvisioningTransport.h"
#include "../core/HmacSha256.h"
#include "../security/ProvisioningNativeSessions.h"
#include <atomic>
#include <cstring>

namespace blinker {
// Optional NetworkMaintenance kind0x3E/feature bit29; default disabled.
// Native callbacks ONLY exchange bounded mailbox bytes. All root/crypto and
// lifecycle work is performed by the real product main poll, never a radio callback.
class ProvisioningModeMaintenance {
public:
 enum : size_t { requestSize=60, maximumRequest=60, maximumResponse=117, capacity=4 };
 enum class State:uint8_t { Accepted=1, Pending=2, Ready=3, Unknown=4, Rejected=5 };
 using Switch=Result(*)(void*,ProvisioningTransport);
 ProvisioningModeMaintenance(DeviceAccessStore& a,const DeviceInstanceId& i,IClock& c,IRandom& r,void* owner,Switch s)
  :access_(a),instance_(i),clock_(c),random_(r),owner_(owner),switch_(s){}
 ~ProvisioningModeMaintenance(){std::memset(boot_,0,sizeof boot_);}
 // Main-owner only. New bearer epoch retires nonce/mailbox, NOT product ledger.
 bool open(ProvisioningTransport bearer, bool continuingSwitch=false) {
  Lock lock(gate_);if(!lock)return false;
  if(!booted_){if(!random_.fill(MutableByteSpan(boot_,16))||!nonzero(boot_,16))return false;booted_=true;}
  if(generation_==0xffffffffU)return false;
  // Only the original handoff may carry a Pending operation into its target.
  // An independent restart must never make a cancelled request look Ready.
  for(auto& e:entries_){
   if(!e.used)continue;
   if(e.state==State::Accepted)rejectUndelivered(e);
   if(e.state!=State::Pending)continue;
   if(continuingSwitch&&e.target==uint8_t(bearer))continue;
   if(e.target==uint8_t(bearer_))e.state=State::Unknown; // Target opened, readiness unconfirmed.
   else rejectUndelivered(e);
  }
  ++generation_;bearer_=bearer;open_=true;admit_.store(true,std::memory_order_release);nativeReady_=false;clearMailbox();challenge_=false;return true;
 }
 bool beginConfigCallback(){return !gate_.test_and_set(std::memory_order_acquire);}
 void endConfigCallback(){gate_.clear(std::memory_order_release);}
 void retire(){admit_.store(false,std::memory_order_release);Lock lock(gate_);if(lock)retireLocked();}
 Result trustedSwitch(ProvisioningTransport target){Lock lock(gate_);if(!lock)return Result::failure(ErrorCode::WouldBlock);
  Result r=switch_(owner_,target);if(r && uint8_t(target)!=uint8_t(bearer_))retireLocked();return r;}
 void nativeSessionClosed(uint32_t session,uint32_t nativeGeneration){Lock lock(gate_);if(!lock)return;
  if(challenge_&&challengeSession_==session&&challengeNative_==nativeGeneration)challenge_=false;
  if(mail_&&session_==session&&native_==nativeGeneration)clearMailbox();}

 // WiFiProv can reconnect and send Begin before the next product poll.
 // Only the registry can prove the former owner retired. A different
 // requester (or the same numeric session ID) is not that proof.
 void retireBeforeNativeBegin(uint32_t session){
  Lock lock(gate_);
  if(!lock||!open_||!admit_.load(std::memory_order_acquire)||uint8_t(bearer_)==2||(!mail_&&!challenge_))return;
  if(ProvisioningNativeSessions::instance().currentWitness(session))retireDisconnectedLocked();
 }

 // Scheduling hint only. A synchronous cloud connect can consume the 5 s
 // mailbox/acceptance TTL before the cooperative owner gets its next poll.
 // Never renew a deadline or dispatch an intent from the connection gate.
 bool directExchangePending(uint32_t session,uint32_t generation) {
  Lock lock(gate_);
  if(!lock || !admit_.load(std::memory_order_acquire) || !open_ || uint8_t(bearer_)!=2 ||
     !ProvisioningNativeSessions::instance().matches(session,generation))return false;
  if(mail_ && session_==session && native_==generation && !expired(mailAt_,5000))return true;
  if(challenge_ && challengeSession_==session && challengeNative_==generation &&
     !expired(challengeAt_,5000))return true;
  for(const auto& e:entries_)
   if(e.used && e.dispatch && e.state==State::Accepted && e.session==session &&
      e.nativeGeneration==generation && !expired(e.started,5000))return true;
  return false;
 }

 // Main owner calls only after the old ownership release fence and actual
 // new native START + endpoint registration observation have passed.
 void ready(){Lock lock(gate_);if(!lock||!open_)return;nativeReady_=true;
  for(auto& e:entries_)if(e.used&&e.state==State::Pending&&e.target==uint8_t(bearer_))e.state=State::Ready;
 }
 // Wire v1: Begin[60], Proof[50], Collect[18]. 1 nonce/mailbox slot, 5s TTL.
 // Begin: 1,1, action(Mutate=1|Query=2),target,epochBE,credentialVersionBE,
 // controllerId16,operationId16,clientNonce16. Collect uses clientNonce.
 Result receive(uint32_t session,uint32_t nativeGeneration,ByteView in,MutableByteSpan out,size_t& n,
                size_t* directIndex=nullptr){
  if(directIndex)*directIndex=capacity;
  n=0;Lock lock(gate_);if(!lock)return Result::failure(ErrorCode::WouldBlock);
  if(!admit_.load(std::memory_order_acquire)||!open_||!nativeGeneration)return Result::failure(ErrorCode::NotConnected);
  if(!in.data||in.size<2||in.data[0]!=1)return Result::failure(ErrorCode::InvalidEncoding);
  if(in.data[1]==3){
   if(in.size!=18||!mail_||session!=session_||nativeGeneration!=native_||!equal(in.data+2,ticket_,16))return Result::failure(ErrorCode::NotFound);
   if(expired(mailAt_,5000)){clearMailbox();return Result::failure(ErrorCode::NotFound);}
   if(!responseReady_)return Result::failure(ErrorCode::WouldBlock);
   if(out.size<responseSize_)return Result::failure(ErrorCode::BufferTooSmall);
   std::memcpy(out.data,response_,responseSize_);n=responseSize_;
   if(dispatchIndex_<capacity){
    // Direct still needs to enqueue this specific acceptance. A full TX
    // queue might drain an unrelated frame without ever sending our reply.
    if(uint8_t(bearer_)==2){
     if(!directIndex)return Result::failure(ErrorCode::InvalidArgument);
     *directIndex=dispatchIndex_;
    }else entries_[dispatchIndex_].dispatch=true;
   }
   clearMailbox();return Result::success();
  }
  if(mail_){if(!expired(mailAt_,5000))return Result::failure(ErrorCode::WouldBlock);clearMailbox();}
  if(in.data[1]==1){
   if(in.size!=requestSize||in.data[2]<1||in.data[2]>2||in.data[3]>1||!nonzero(in.data+28,16)||!nonzero(in.data+44,16))return Result::failure(ErrorCode::InvalidEncoding);
   // A live nonce cannot be overwritten by concurrent sessions.
   if(challenge_&&!expired(challengeAt_,5000))return Result::failure(ErrorCode::WouldBlock);
   std::memcpy(ticket_,in.data+44,16);
  }else if(in.data[1]==2){
   if(in.size!=50||!challenge_||session!=challengeSession_||nativeGeneration!=challengeNative_||expired(challengeAt_,5000)||!equal(in.data+2,serverNonce_,16))return Result::failure(ErrorCode::AuthenticationRequired);
   std::memcpy(ticket_,request_+44,16);
  }else return Result::failure(ErrorCode::UnsupportedFeature);
  std::memcpy(input_,in.data,in.size);inputSize_=in.size;session_=session;native_=nativeGeneration;mailAt_=clock_.monotonicMillis();mail_=true;responseReady_=false;return Result::failure(ErrorCode::WouldBlock);
 }
 // Called once per real Product poll. No native callback executes this method.
 void poll(Switch ownerDispatch=nullptr, bool directTxPending=false){
  Lock lock(gate_);if(!lock)return;
  if(!admit_.load(std::memory_order_acquire)){open_=false;challenge_=false;clearMailbox();}
  auto& sessions=ProvisioningNativeSessions::instance();
  retireDisconnectedLocked();
  if(mail_&&responseReady_&&expired(mailAt_,5000))clearMailbox();
  for(size_t k=0;k<capacity;++k){auto& e=entries_[k];
   // Collect is the sole dispatch trigger. If the uncollected reply was
   // retired, settle this ID without ever replaying its mutation.
   if(e.used&&e.state==State::Accepted&&!e.dispatch&&dispatchIndex_!=k)rejectUndelivered(e);
   if(e.used&&(e.state==State::Accepted||e.state==State::Pending)&&expired(e.started,600000)){e.state=State::Unknown;e.dispatch=false;}
   if(e.used&&e.dispatch&&e.state==State::Accepted){ControllerCredential c;
    // Direct Collect only queues its fragmented acceptance. Do not tear down
    // the old radio mid-record. Revalidate the original binding after drain.
    if(uint8_t(bearer_)==2){
     if(expired(e.started,5000)){e.dispatch=false;e.state=State::Unknown;continue;}
     if(directTxPending)continue;
    }
    uint8_t liveRoot[16]={};bool valid=admit_.load(std::memory_order_acquire)&&ProvisioningNativeSessions::instance().matches(e.session,e.nativeGeneration)&&credential(e.request,c)&&rootLocator(liveRoot)&&equal(liveRoot,e.root,16);clearControllerCredential(c);e.dispatch=false;
    if(!valid){e.state=State::Rejected;e.error=ErrorCode::AuthenticationRequired;continue;}
    // Shared config/root fence is retained until the existing lifecycle has
    // accepted intent. This callback MUST NOT stop radio or run a native poll.
    Result result=Result::failure(ErrorCode::AuthenticationRequired);
    const bool claimed=ProvisioningNativeSessions::instance().claim(e.session,e.nativeGeneration,[&]{
        e.state=State::Pending;result=(ownerDispatch?ownerDispatch:switch_)(owner_,ProvisioningTransport(e.target));
    });
    if(!claimed||!result){e.state=State::Rejected;e.error=result.code();}
    else if(e.target!=uint8_t(bearer_))retireLocked();
    break;
   }
  }
  // A contended session registry proves neither retirement nor admission.
  // Keep the original ticket and deadline, and process only a live owner.
  if(open_ && mail_&&!responseReady_){if(expired(mailAt_,5000))clearMailbox();else if(sessions.matches(session_,native_))process();}
 }

private:
 friend class NetworkMaintenanceTransport;
 // Ledger slots are never reused. Only a successful Direct enqueue for
 // the original session can arm its entry. Otherwise poll settles the
 // cleared mailbox as undelivered, without replaying the mutation.
 void directQueued(size_t index,uint32_t session,uint32_t nativeGeneration){
  Lock lock(gate_);
  if(!lock||!open_||uint8_t(bearer_)!=2||index>=capacity)return;
  auto& e=entries_[index];
  if(e.used&&e.state==State::Accepted&&e.session==session&&e.nativeGeneration==nativeGeneration)
   e.dispatch=true;
 }
 struct Lock{std::atomic_flag& f;bool held;explicit Lock(std::atomic_flag& x):f(x),held(!x.test_and_set(std::memory_order_acquire)){}~Lock(){if(held)f.clear(std::memory_order_release);}explicit operator bool()const{return held;}};
 struct Entry{bool used=false,dispatch=false;uint8_t target=0;State state=State::Unknown;ErrorCode error=ErrorCode::Ok;uint32_t started=0,session=0,nativeGeneration=0;uint8_t request[60]={},originDigest[32]={},root[16]={};};
 static void rejectUndelivered(Entry& e){
  e.dispatch=false;e.state=State::Rejected;e.error=ErrorCode::NotConnected;
 }
 static bool equal(const uint8_t*a,const uint8_t*b,size_t n){uint8_t d=0;for(size_t i=0;i<n;++i)d|=a[i]^b[i];return d==0;}
 static bool nonzero(const uint8_t*p,size_t n){uint8_t d=0;for(size_t i=0;i<n;++i)d|=p[i];return d!=0;}
 static uint32_t read32(const uint8_t*p){return(uint32_t(p[0])<<24)|(uint32_t(p[1])<<16)|(uint32_t(p[2])<<8)|p[3];}
 static void put32(uint8_t*p,uint32_t v){p[0]=uint8_t(v>>24);p[1]=uint8_t(v>>16);p[2]=uint8_t(v>>8);p[3]=uint8_t(v);}
 bool expired(uint32_t start,uint32_t ttl)const{return uint32_t(clock_.monotonicMillis()-start)>=ttl;}
 void retireLocked(){admit_.store(false,std::memory_order_release);open_=false;nativeReady_=false;challenge_=false;clearMailbox();}
 void retireDisconnectedLocked(){
  auto& sessions=ProvisioningNativeSessions::instance();
  if(challenge_&&sessions.retired(challengeSession_,challengeNative_))challenge_=false;
  if(mail_&&sessions.retired(session_,native_))clearMailbox();
 }
 void clearMailbox(){mail_=false;responseReady_=false;responseSize_=inputSize_=0;dispatchIndex_=capacity;std::memset(input_,0,sizeof input_);std::memset(response_,0,sizeof response_);}
 bool rootLocator(uint8_t*out){DeviceKey key;DeviceKeyLocator locator;Result r=access_.load(key);if(r)r=deriveDeviceKeyLocator(key,locator);clearDeviceKey(key);if(r)std::memcpy(out,locator.bytes,16);return bool(r);}
 bool credential(const uint8_t*q,ControllerCredential& c){DeviceAccessAdminSelector s;
  if(!access_.loadAdminSelector(s)||s.accessEpoch!=read32(q+4)||!equal(s.controllerId,q+12,16))return false;
  if(!access_.loadActive(ByteView(q+12,16),ControllerCredentialDomain::PlatformAccess,s.accessEpoch,c))return false;
  return c.domain==ControllerCredentialDomain::PlatformAccess&&c.permissions==kControllerPermissionAll&&
   (c.permissions&kControllerPermissionProvisionNetwork)&&c.credentialVersion==read32(q+8)&&c.ownershipGeneration==s.accessEpoch;
 }
 // Canonical session digest: ASCII domain(no NUL), instance16, bootNonce16,
 // generation u32BE, native session u32BE, bearer u8. Never a rounded JSON ID.
 void digest(uint32_t session,uint8_t*out){uint8_t b[45]={};std::memcpy(b,instance_.bytes,16);std::memcpy(b+16,boot_,16);put32(b+32,generation_);put32(b+36,session);b[40]=uint8_t(bearer_);put32(b+41,native_);
  Sha256 h;const char d[]="blinker.provision-mode.session.v1";h.update(ByteView(reinterpret_cast<const uint8_t*>(d),sizeof(d)-1));h.update(ByteView(b,45));h.update(ByteView(challengeRoot_,16));h.finish(MutableByteSpan(out,32));}
 void mac(const ControllerCredential& c,const char*domain,const uint8_t*q,const uint8_t*nonce,const uint8_t*sessionDigest,uint8_t*out){
  HmacSha256 h;h.begin(c.authenticationSecret());h.update(ByteView(reinterpret_cast<const uint8_t*>(domain),std::strlen(domain)));h.update(ByteView(instance_.bytes,16));h.update(ByteView(q,60));h.update(ByteView(nonce,16));h.update(ByteView(sessionDigest,32));h.finish(MutableByteSpan(out,32));}
 void process(){
  response_[0]=1;response_[1]=0xff;response_[2]=uint8_t(ErrorCode::AuthenticationRequired);responseSize_=3;responseReady_=true;
  ControllerCredential c;
  if(input_[1]==1){
   if(!credential(input_,c)){clearControllerCredential(c);return;}
   std::memcpy(request_,input_,60);challengeSession_=session_;challengeNative_=native_;challengeAt_=clock_.monotonicMillis();if(!rootLocator(challengeRoot_)){clearControllerCredential(c);return;}digest(session_,digest_);
   if(!random_.fill(MutableByteSpan(serverNonce_,16))||!nonzero(serverNonce_,16)){clearControllerCredential(c);return;}
   challenge_=true;response_[1]=0x81;std::memcpy(response_+2,serverNonce_,16);std::memcpy(response_+18,digest_,32);
   mac(c,"blinker.provision-mode.challenge.v1",request_,serverNonce_,digest_,response_+50);responseSize_=82;
  }else{
   // Consume before verification, including a bad proof. Each query/mutation
   // requires a fresh challenge; status is restricted to the original principal.
   if(!challenge_||session_!=challengeSession_||native_!=challengeNative_||expired(challengeAt_,5000)){clearControllerCredential(c);return;}challenge_=false;
   uint8_t expected[32]={};uint8_t liveRoot[16]={};if(!credential(request_,c)||!rootLocator(liveRoot)||!equal(liveRoot,challengeRoot_,16)){clearControllerCredential(c);return;}
   mac(c,request_[2]==1?"blinker.provision-mode.mutate.v1":"blinker.provision-mode.query.v1",request_,serverNonce_,digest_,expected);
   if(!equal(expected,input_+18,32)){std::memset(expected,0,32);clearControllerCredential(c);return;}std::memset(expected,0,32);
   size_t index=capacity;
   for(size_t k=0;k<capacity;++k)if(entries_[k].used&&equal(entries_[k].request+28,request_+28,16)){index=k;break;}
   if(index<capacity){auto&e=entries_[index];
    // Exclude fresh nonce/action from identity; all target/principal/root fields exact.
    if(!equal(e.request+3,request_+3,41)||!equal(e.root,liveRoot,16)){response_[2]=uint8_t(ErrorCode::SequenceConflict);clearControllerCredential(c);return;}
   }else if(request_[2]==2){response_[2]=uint8_t(ErrorCode::NotFound);clearControllerCredential(c);return;}
   else{
    for(const auto&e:entries_)if(e.used&&(e.state==State::Accepted||e.state==State::Pending)){response_[2]=uint8_t(ErrorCode::WouldBlock);clearControllerCredential(c);return;}
    for(size_t k=0;k<capacity;++k)if(!entries_[k].used){index=k;break;}
    if(index==capacity){response_[2]=uint8_t(ErrorCode::CapacityExceeded);clearControllerCredential(c);return;}
    auto&e=entries_[index];e.used=true;e.target=request_[3];e.state=State::Accepted;e.started=clock_.monotonicMillis();e.session=session_;e.nativeGeneration=native_;std::memcpy(e.root,liveRoot,16);std::memcpy(e.request,request_,60);std::memcpy(e.originDigest,digest_,32);
   }
   auto&e=entries_[index];response_[1]=0x82;response_[2]=uint8_t(e.state==State::Ready&&(!nativeReady_||e.target!=uint8_t(bearer_))?State::Unknown:e.state);response_[3]=e.target;response_[4]=uint8_t(e.error);
   std::memcpy(response_+5,request_+28,16);std::memcpy(response_+21,e.originDigest,32);std::memcpy(response_+53,digest_,32);
   // Response MAC authenticates all returned state bytes plus the fresh transcript.
   uint8_t binding[32];mac(c,"blinker.provision-mode.response.v1",request_,serverNonce_,digest_,binding);
   hmacSha256(ByteView(binding,32),ByteView(response_,85),MutableByteSpan(response_+85,32));std::memset(binding,0,32);responseSize_=117;
   if(request_[2]==1&&e.state==State::Accepted)dispatchIndex_=index;
  }
  clearControllerCredential(c);
 }
 DeviceAccessStore& access_;const DeviceInstanceId& instance_;IClock& clock_;IRandom& random_;void*owner_;Switch switch_;
 std::atomic_flag gate_=ATOMIC_FLAG_INIT;std::atomic<bool> admit_{false};
 Entry entries_[capacity];bool booted_=false,open_=false,nativeReady_=false,challenge_=false,mail_=false,responseReady_=false;
 ProvisioningTransport bearer_=ProvisioningTransport::Ble;uint32_t generation_=0,session_=0,native_=0,challengeSession_=0,challengeNative_=0,challengeAt_=0,mailAt_=0;
 uint8_t challengeRoot_[16]={},boot_[16]={},ticket_[16]={},serverNonce_[16]={},digest_[32]={},request_[60]={},input_[60]={},response_[117]={};size_t inputSize_=0,responseSize_=0,dispatchIndex_=capacity;
};
}
#endif
