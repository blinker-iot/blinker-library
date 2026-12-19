#include <cstdlib>
// Only this fixture's adapter sees the allocator failure. No linker or
// global allocator changes are needed to exercise a native Collect failure.
namespace blinker {
static bool refuseResponseAllocation=false;
static void* malloc(std::size_t n){
 return refuseResponseAllocation ? nullptr : std::malloc(n);
}
}
#define main existing_main
#include "runner.cpp"
#undef main
#include <BlinkerV2/core/HmacSha256.h>
#include <thread>
using Bytes=std::vector<uint8_t>;
static uint32_t activeSession=7;
static void put32(uint8_t*p,uint32_t n){p[0]=uint8_t(n>>24);p[1]=uint8_t(n>>16);p[2]=uint8_t(n>>8);p[3]=uint8_t(n);}
static Bytes request(uint8_t action,uint8_t target,uint8_t id){Bytes q(60);q[0]=1;q[1]=1;q[2]=action;q[3]=target;put32(q.data()+4,1);put32(q.data()+8,1);memset(q.data()+12,0x21,16);memset(q.data()+28,id,16);memset(q.data()+44,id+17,16);return q;}
#include "network_maintenance_hooks.h"
static Bytes exchange(Bytes in,uint32_t session=activeSession){auto ep=hw::endpoints.at("blinker-maint-v1");uint8_t*p=nullptr;ssize_t n=0;auto& native=ProvisioningNativeSessions::instance();int code=-1;
 CHECK(native.request([&]{hooks.decrypt((void*)0x1234,session,nullptr,0,nullptr,nullptr);code=ep.first(session,in.data(),in.size(),&p,&n,ep.second);}));
 CHECK(code==ESP_OK);Bytes out(p,p+n);free(p);return out;}
static Bytes collect(const Bytes&q){Bytes b(18);b[0]=1;b[1]=3;memcpy(b.data()+2,q.data()+44,16);return exchange(b);}
static Bytes proofFor(Fixture&f,const Bytes&q){CHECK(exchange(q)==Bytes({1,0x80}));f.poll();auto ch=collect(q);CHECK(ch.size()==82&&ch[1]==0x81);
 Bytes proof(50);proof[0]=1;proof[1]=2;memcpy(proof.data()+2,ch.data()+2,16);
 HmacSha256 h;uint8_t secret[32];memset(secret,0x43,32);CHECK(h.begin(ByteView(secret,32)));
 const char*domain=q[2]==1?"blinker.provision-mode.mutate.v1":"blinker.provision-mode.query.v1";CHECK(h.update(ByteView((const uint8_t*)domain,strlen(domain))));
 DeviceInstanceId instance;Esp32NvsAtomicBlobStore b{{"instance"}};DeviceInstanceIdStore store(b);CHECK(store.load(instance));
 CHECK(h.update(ByteView(instance.bytes,16)));CHECK(h.update(ByteView(q.data(),60)));CHECK(h.update(ByteView(ch.data()+2,16)));CHECK(h.update(ByteView(ch.data()+18,32)));CHECK(h.finish(MutableByteSpan(proof.data()+18,32)));return proof;
}
static Bytes authenticate(Fixture&f,const Bytes&q){auto proof=proofFor(f,q);CHECK(exchange(proof)==Bytes({1,0x80}));f.poll();return collect(q);}
static void denied(const Bytes&b){bool rejected=false;try{(void)exchange(b);}catch(const std::exception&){rejected=true;}CHECK(rejected);}
static void freshSession(){CHECK(hooks.close_transport_session((void*)0x1234,activeSession)==0);CHECK(hooks.new_transport_session((void*)0x1234,activeSession)==0);}

#ifndef MAINTENANCE_FIXTURE_NO_MAIN
int main(int argc,char**argv){try{
 const std::string name=argc==2?argv[1]:"roundtrip";
 if(name=="zero-session"||name=="zero-reused-session")activeSession=0;
 seedTask();CHECK(hooks.new_transport_session((void*)0x1234,activeSession)==0);Fixture f;
 // First setup: no installed Admin must not authenticate.
 auto unauth=request(1,1,1);CHECK(exchange(unauth)==Bytes({1,0x80}));f.poll();CHECK(collect(unauth)[1]==0xff);
 seedRoots();const auto baseline=hw::blobs;const int writes=hw::writes,clears=hw::clears;
 auto q=request(1,1,2);
 if(name=="collect-no-memory"){
  auto proof=proofFor(f,q);CHECK(exchange(proof)==Bytes({1,0x80}));f.poll();
  Bytes ticket(18);ticket[0]=1;ticket[1]=3;memcpy(ticket.data()+2,q.data()+44,16);
  auto ep=hw::endpoints.at("blinker-maint-v1");uint8_t*reply=nullptr;ssize_t n=0;int code=ESP_OK;
  blinker::refuseResponseAllocation=true;
  auto& native=ProvisioningNativeSessions::instance();
  CHECK(native.request([&]{hooks.decrypt((void*)0x1234,activeSession,nullptr,0,nullptr,nullptr);
   code=ep.first(activeSession,ticket.data(),ticket.size(),&reply,&n,ep.second);}));
  blinker::refuseResponseAllocation=false;
  CHECK(code==ESP_ERR_NO_MEM&&!reply&&n==0);
  f.poll(4);CHECK(hw::starts==1);f.scheme(0);
  hw::now+=5000;f.poll(2);
  auto rejected=authenticate(f,request(2,1,2));
  CHECK(rejected.size()==117&&rejected[2]==5&&rejected[4]==uint8_t(ErrorCode::NotConnected));
  CHECK(hw::starts==1);
 }else if(name=="deadline-native"){
  hw::now=600000U;denied(q);f.poll(4);
  CHECK(!hw::manager&&!f.native.hasPendingStop()&&f.product.status().state==ProductLifecycleState::Fault);
 }else if(name=="reused-session"||name=="zero-reused-session"||name=="handshake-retired"||name=="nonce-expired"||name=="cleanup-retired"){
  auto p=proofFor(f,q);
  if(name=="reused-session"||name=="zero-reused-session")freshSession();
  else if(name=="cleanup-retired"){hooks.cleanup((void*)0x1234);hooks.new_transport_session((void*)0x1234,activeSession);}
  else if(name=="handshake-retired")hooks.security_req_handler((void*)0x1234,nullptr,7,nullptr,0,nullptr,nullptr,nullptr);
  else hw::now+=5001;
  denied(p);f.poll(3);CHECK(hw::starts==1);
 }else if(name=="queued-retired"){
  auto p=proofFor(f,q);CHECK(exchange(p)==Bytes({1,0x80}));freshSession();f.poll(3);Bytes get(18);get[0]=1;get[1]=3;memcpy(get.data()+2,q.data()+44,16);denied(get);CHECK(hw::starts==1);
 }else if(name=="bad-proof-once"){
  auto p=proofFor(f,q),bad=p;bad.back()^=1;CHECK(exchange(bad)==Bytes({1,0x80}));f.poll();CHECK(collect(q)[1]==0xff);denied(p);CHECK(hw::starts==1);
 }else if(name=="control-only"){
  Esp32NvsAtomicBlobStore b{{"bl_v2_access"}};DeviceAccessStore access(b);ControllerCredential c;c.domain=ControllerCredentialDomain::PlatformAccess;c.ownershipGeneration=1;c.credentialVersion=1;c.permissions=kControllerPermissionObserve|kControllerPermissionControl;memset(c.controllerId,0x22,16);memset(c.secret,0x44,32);CHECK(access.installVerified(c));memset(q.data()+12,0x22,16);CHECK(exchange(q)==Bytes({1,0x80}));f.poll();CHECK(collect(q)[1]==0xff);CHECK(hw::starts==1);return 0;
 }else if(name=="query-unknown"){
  q[2]=2;auto r=authenticate(f,q);CHECK(r[1]==0xff&&r[2]==uint8_t(ErrorCode::NotFound));CHECK(hw::starts==1);
 }else if(name=="close-during-root-read"){
  CHECK(authenticate(f,q)[2]==1);bool closed=false;
  hw::onLoad=[&](const std::string&){if(!closed){closed=true;freshSession();}};
  f.native.poll(1000);hw::onLoad=nullptr;CHECK(closed);CHECK(hw::starts==1);f.poll(3);CHECK(hw::starts==1);
  q[2]=2;auto r=authenticate(f,q);CHECK(r[2]==5&&r[4]==uint8_t(ErrorCode::AuthenticationRequired));
 }else if(name=="result-settlement"){
  CHECK(authenticate(f,q)[2]==1);CHECK(f.native.extension().enterMaintenance());
  bool tried=false;hw::onLoad=[&](const std::string&){if(tried)return;tried=true;auto ep=hw::endpoints.at("blinker-config");int result=0;
   std::thread competing([&]{uint8_t in[]={2,1};uint8_t*out=nullptr;ssize_t n=0;result=ep.first(7,in,2,&out,&n,ep.second);free(out);});competing.join();CHECK(result==ESP_ERR_INVALID_STATE);
  };
  f.native.poll(1000);hw::onLoad=nullptr;f.native.extension().leaveMaintenance();CHECK(tried);CHECK(hw::starts==1);
  q[2]=2;auto rejected=authenticate(f,q);CHECK(rejected.size()==117&&rejected[2]==5&&rejected[4]==uint8_t(ErrorCode::WouldBlock));
  f.poll(3);CHECK(hw::starts==1); // No mutation replay after known refusal.
 }else if(name=="held-retirement"){
  CHECK(authenticate(f,q)[2]==1);hw::autoDeinit=false;f.poll(3);CHECK(hw::starts==1);hw::emit(NETWORK_PROV_DEINIT);hw::autoDeinit=true;f.poll(6);f.scheme(1);freshSession();q[2]=2;CHECK(authenticate(f,q)[2]==3);
 }else if(name=="end-after-start"){
  CHECK(authenticate(f,q)[2]==1);f.poll();f.scheme(1);
  // The target opened, but no subsequent owner poll observed readiness.
  // It is too late to reject the switch as undelivered.
  f.product.end();f.poll(4);CHECK(f.product.begin());f.poll(2);
  CHECK(hw::direct&&!hw::manager);
  f.select(ProvisioningTransport::SoftAp);f.poll(4);f.scheme(1);freshSession();
  const auto old=authenticate(f,request(2,1,2));
  CHECK(old.size()==117&&old[2]==4&&old[4]==0);
  CHECK(authenticate(f,q)[2]==4);f.poll(3);CHECK(hw::starts==3);
 }else if(name.find("reopen-")==0){
  const bool ap=name.find("reopen-ap-")==0;
  if(ap){
   CHECK(authenticate(f,q)[2]==1);f.poll(6);f.scheme(1);freshSession();
  }
  const uint8_t target=ap?0:1;
  const int starts=hw::starts;
  const auto abandoned=request(1,target,3),next=request(1,target,4);
  if(name=="reopen-ap-busy"){
   CHECK(exchange(abandoned)==Bytes({1,0x80}));
   // Poll may overlap a callback before it processes the Begin. Registry
   // contention cannot prove the authenticated owner has disconnected.
   auto& sessions=ProvisioningNativeSessions::instance();
   hooks.decrypt((void*)0x1234,activeSession,nullptr,0,nullptr,nullptr);
   CHECK(sessions.withCurrent(activeSession,[&](uint32_t){f.poll();}));
   f.poll();CHECK(collect(abandoned)[1]==0x81);
  }else if(name=="reopen-ap-request"||name=="reopen-ap-reply"){
   CHECK(exchange(abandoned)==Bytes({1,0x80}));
   if(name=="reopen-ap-reply")f.poll(); // challenge reply still waiting for Collect
  }else{
   const auto proof=proofFor(f,abandoned);
   if(name=="reopen-ap-live"){
    // A different live session cannot displace the original challenge.
    CHECK(hooks.new_transport_session((void*)0x1234,8)==0);
    (void)::exchange(next,8);f.poll();
    CHECK(exchange(proof)==Bytes({1,0x80}));f.poll();CHECK(collect(abandoned)[2]==1);
    f.poll(6);f.scheme(target);CHECK(hw::starts==starts+1);
    CHECK(hw::blobs==baseline&&hw::writes==writes&&hw::clears==clears&&hw::overlaps==0);
    return 0;
   }
   if(name=="reopen-ap-proof"||name=="reopen-ap-result"){
    CHECK(exchange(proof)==Bytes({1,0x80}));
    if(name=="reopen-ap-result")f.poll(); // accepted but never collected
   }
  }
  // The connection may reuse its numeric ID. Neither opening the new
  // session nor reading blinker-config guarantees an intervening poll.
  freshSession();getInfo();
  CHECK(authenticate(f,next)[2]==1);
  CHECK(hw::starts==starts);f.poll(6);f.scheme(target);CHECK(hw::starts==starts+1);
  freshSession();getInfo();
  auto ready=authenticate(f,request(2,target,4));CHECK(ready.size()==117&&ready[2]==3);
  auto old=authenticate(f,request(2,target,3));
  if(name=="reopen-ap-result")CHECK(old.size()==117&&old[2]==5&&old[4]==uint8_t(ErrorCode::NotConnected));
  else CHECK(old[1]==0xff&&old[2]==uint8_t(ErrorCode::NotFound));
  CHECK(hw::starts==starts+1);
 }else if(name=="held-collect"||name=="retired-challenge"){
  auto p=proofFor(f,q);
  if(name=="retired-challenge"){
   freshSession();f.poll(2);denied(p);
   CHECK(authenticate(f,request(1,1,3))[2]==1);
  }else{
   CHECK(exchange(p)==Bytes({1,0x80}));f.poll();
   // A busy native session observer cannot establish that the caller left.
   auto& sessions=ProvisioningNativeSessions::instance();
   hooks.decrypt((void*)0x1234,activeSession,nullptr,0,nullptr,nullptr);
   CHECK(sessions.withCurrent(activeSession,[&](uint32_t){f.poll();}));
   hw::now+=4999;f.poll();CHECK(collect(q)[2]==1);
  }
  f.poll(6);f.scheme(1);CHECK(hw::starts==2);
 }else if(name=="interrupted-switch"||name=="interrupted-same-target"||
          name=="abandoned-result"||name=="retired-result"){
  const bool interrupted=name=="interrupted-switch"||name=="interrupted-same-target";
  const bool same=name=="interrupted-same-target";
  if(interrupted){
   CHECK(authenticate(f,q)[2]==1);
   hw::autoDeinit=false;f.poll(3);f.pending();
   CHECK(hw::starts==1&&hw::stops==1&&hw::deinits==0);
   // end cancels the intent while the old owner is still draining.
   f.product.end();hw::emit(NETWORK_PROV_DEINIT);hw::autoDeinit=true;f.poll(4);
   CHECK(!hw::manager&&!f.native.hasPendingStop()&&hw::starts==1);
   CHECK(f.product.begin());f.poll(2);CHECK(hw::direct&&!hw::manager);
   // This new, independent window must not complete the cancelled operation.
   f.select(same?ProvisioningTransport::SoftAp:ProvisioningTransport::Ble);
   f.poll(4);f.scheme(same?1:0);freshSession();
  }else{
   auto p=proofFor(f,q);CHECK(exchange(p)==Bytes({1,0x80}));f.poll();
   // The only Collect that could release the switch never arrived.
   if(name=="retired-result")freshSession();
   else hw::now+=5000;
   f.poll(2);f.scheme(0);CHECK(hw::starts==1);
  }
  const int starts=hw::starts;
  auto old=authenticate(f,request(2,1,2));
  CHECK(old.size()==117);
  std::cout<<"interrupted result state="<<unsigned(old[2])<<" starts="<<hw::starts<<"\n";
  CHECK(old[2]==5&&old[4]==uint8_t(ErrorCode::NotConnected));
  CHECK(authenticate(f,q)[2]==5);f.poll(3);CHECK(hw::starts==starts);
  auto next=request(1,same?0:1,3);CHECK(authenticate(f,next)[2]==1);
  f.poll(6);f.scheme(same?0:1);CHECK(hw::starts==starts+1);
  freshSession();next[2]=2;CHECK(authenticate(f,next)[2]==3);
 }else if(name=="ledger-capacity"){
  for(uint8_t id=2;id<6;++id){auto next=request(1,uint8_t(id%2?0:1),id);CHECK(authenticate(f,next)[2]==1);f.poll(6);freshSession();next[2]=2;CHECK(authenticate(f,next)[2]==3);}
  auto exhausted=authenticate(f,request(1,1,6));CHECK(exhausted[1]==0xff&&exhausted[2]==uint8_t(ErrorCode::CapacityExceeded));CHECK(hw::starts==5);
 }else{
  auto accepted=authenticate(f,q);CHECK(accepted.size()==117&&accepted[2]==1);CHECK(hw::starts==1);f.poll(6);f.scheme(1);freshSession();
  auto query=request(2,1,2);auto ready=authenticate(f,query);CHECK(ready.size()==117&&ready[2]==3);CHECK(hw::starts==2);
  if(name=="conflicting-id"){q[3]=0;auto conflict=authenticate(f,q);CHECK(conflict[1]==0xff&&conflict[2]==uint8_t(ErrorCode::SequenceConflict));}
  else{
   auto duplicate=authenticate(f,q);CHECK(duplicate[2]==3);f.poll(3);CHECK(hw::starts==2);
   auto reverse=request(1,0,3);CHECK(authenticate(f,reverse)[2]==1);f.poll(6);f.scheme(0);CHECK(hw::starts==3);freshSession();
   auto reverseQuery=request(2,0,3);CHECK(authenticate(f,reverseQuery)[2]==3);
  }
 }
 CHECK(hw::blobs==baseline&&hw::writes==writes&&hw::clears==clears&&hw::overlaps==0);
 std::cout<<name<<" actual Product/adapter/network-maintenance PASS\n";return 0;
 }catch(const std::exception&e){std::cerr<<e.what()<<"\n";return 42;}}

#endif
