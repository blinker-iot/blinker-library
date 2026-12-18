#include "hal.h"
#include <BlinkerV2/arduino/platform/esp32/Esp32WiFiBLEProduct.h>
#include "TaskAuthorityFixture.h"
#include <iostream>
#include <stdexcept>
#include <cstdlib>
#define CHECK(x) do{if(!(x))throw std::runtime_error("CHECK line="+std::to_string(__LINE__)+" " #x);}while(false)
using namespace blinker;
using namespace blinker::integration::official_detail;
namespace hw=native_fixture;
static void seedTask(){
 TaskSnapshotHeader h;h.authority=testAuthority();h.tableRevision=7;h.nextTaskId=2;h.requestId[0]=1;h.requestDigest[0]=2;
 TaskSnapshotRecord r;r.taskId=1;r.definitionRevision=1;r.enabled=false;
 r.timing.durationMillis=10000;r.keyLength=5;memcpy(r.key,"power",5);r.valueLength=1;r.value[0]=0xf4;
 std::vector<uint8_t> bytes(TaskSnapshotCodec::encodedSize(1));size_t n=0;
 CHECK(TaskSnapshotCodec::encode(h,&r,1,MutableByteSpan(bytes.data(),bytes.size()),n));CHECK(n==bytes.size());
 hw::blobs["bl_v2_tasks"]=bytes;
}
static void seedRoots(){
 Esp32NvsAtomicBlobStore b{{"bl_v2_access"}};DeviceAccessStore access(b);
 DeviceKey k;for(size_t i=0;i<sizeof(k.bytes);++i)k.bytes[i]=uint8_t(i+1);
 ControllerCredential c;c.ownershipGeneration=1;c.credentialVersion=1;c.permissions=kControllerPermissionAll;
 c.domain=ControllerCredentialDomain::PlatformAccess;
 memset(c.controllerId,0x21,sizeof(c.controllerId));memset(c.secret,0x43,sizeof(c.secret));
 CHECK(access.bootstrap(k,1,c));
 Esp32NvsAtomicBlobStore sel{{"selector"}},a{{"wifi0"}},z{{"wifi1"}};
 WifiCredentialStore store(sel,a,z);CHECK(store.begin());
 const uint8_t ssid[]={'t','e','s','t'};WifiNetworkConfig n;n.ssid=ByteView(ssid,4);n.authentication=WifiAuthentication::Open;
 CHECK(store.commit(n));CHECK(store.confirmActive());
}
struct Fixture{
 PropertySpec<bool> spec{"power",readWrite()};Property<bool> power{spec};
 DeviceSchema<Property<bool>> schema{power};Device device{schema};Esp32OfficialWifiBleProduct native;
 Product product{device,native.lifecycle()};
 Fixture(){CHECK(power.onWrite(+[](bool){}));CHECK(native.extension().configure(power));CHECK(product.begin());}
 ~Fixture(){
  // Fixture-only completion for safe assertion unwind; never a production retry.
  hw::onLoad=nullptr;hw::onReplace=nullptr;hw::onStop=nullptr;hw::onStart=nullptr;hw::onDirectStop=nullptr;hw::autoDeinit=true;
  hw::holdDirectStop=false;hw::failDirectStop=false;hw::failReplaceKey.clear();
  if(hw::manager)hw::emit(NETWORK_PROV_DEINIT);
  product.end();for(int i=0;i<8&&native.hasPendingStop();++i)product.run();
 }
 void poll(int n=1){for(int i=0;i<n;++i)product.run();}
 void select(ProvisioningTransport t){CHECK(product.switchProvisioning(t));}
 void pending(){const auto s=product.status();CHECK(s.started);CHECK(s.state==ProductLifecycleState::Starting);CHECK(s.lastError==ErrorCode::WouldBlock);CHECK(!s.networkReady);}
 void scheme(int n){CHECK(!hw::schemes.empty()&&hw::schemes.back()==n);CHECK(hw::manager);CHECK(!hw::direct);CHECK(!native.hasPendingStop());}
};
static void getInfo(){
 CHECK(hw::endpoint);uint8_t input[]={2,1};uint8_t*out=nullptr;ssize_t n=0;
 CHECK(hw::endpoint(1,input,2,&out,&n,hw::context)==ESP_OK);CHECK(n>=3);free(out);
}
static void receiveNetwork(const char* ssid,const char* password="fixture8") {
 wifi_sta_config_t cfg{};
 CHECK(strlen(ssid)<sizeof cfg.ssid);
 memcpy(cfg.ssid,ssid,strlen(ssid));
 CHECK(strlen(password)<sizeof cfg.password);
 memcpy(cfg.password,password,strlen(password));
 hw::emit(NETWORK_PROV_WIFI_CRED_RECV,&cfg);
 // The native callback payload is only valid for that call.
 memset(cfg.password,0,sizeof cfg.password);
 memset(cfg.ssid,0,sizeof cfg.ssid);
}
static void networkResult(const std::string& name) {
 const bool first=name=="failed-first",ap=name=="failed-ap-ble";
 seedTask();seedRoots();
 if(first){hw::blobs.erase("wifi0");hw::blobs.erase("selector");}
 Fixture f;
 int taskReads=0;
 if(name=="retry-connected")hw::onLoad=[&](const std::string& key){if(key=="bl_v2_tasks")++taskReads;};
 const auto before=hw::blobs;
 const int writes=hw::writes,clears=hw::clears;
 if(!first){f.select(ap?ProvisioningTransport::SoftAp:ProvisioningTransport::Ble);f.poll(4);}
 f.scheme(ap?1:0);getInfo();
 const auto prior=hw::cfg.app_event_handler;
 receiveNetwork("wrong-one");
 if(name=="ended-before-result"||name=="overlapping-candidates"){
  if(name=="ended-before-result")hw::emit(NETWORK_PROV_END);
  else receiveNetwork("unrelated");
  // No attempt ID in SUCCESS: neither an ended window nor two unresolved
  // distinct candidates provide an unambiguous durable write.
  hw::emit(NETWORK_PROV_WIFI_CRED_SUCCESS);
  hw::emit(NETWORK_PROV_DEINIT);
  f.poll(4);
  CHECK(hw::blobs==before&&hw::writes==writes&&hw::clears==clears);
  CHECK(f.product.status().state==ProductLifecycleState::Fault);
  f.product.end();f.poll(4);CHECK(f.product.begin());
  CHECK(hw::direct&&!hw::manager&&hw::overlaps==0);
  return;
 }
 if(name!="switch-before-result")hw::emit(NETWORK_PROV_WIFI_CRED_FAIL);
 if(name=="retry-connected"){
  const int afterFailure=hw::writes;
  receiveNetwork("working");
  receiveNetwork("working"); // The same unresolved candidate is unambiguous.
  const int beforeSuccess=hw::writes;
  hw::emit(NETWORK_PROV_WIFI_CRED_SUCCESS);
  receiveNetwork("working"); // A replay must not fault the completed write.
  hw::emit(NETWORK_PROV_WIFI_CRED_SUCCESS);
  CHECK(afterFailure==writes&&beforeSuccess==writes&&hw::writes==writes+2);
  CHECK(hw::blobs.at("wifi0")==before.at("wifi0"));
  CHECK(hw::blobs.at("bl_v2_tasks")==before.at("bl_v2_tasks"));
  CHECK(hw::blobs.at("bl_v2_access")==before.at("bl_v2_access"));
  Esp32NvsAtomicBlobStore sel{{"selector"}},a{{"wifi0"}},z{{"wifi1"}};
  WifiCredentialStore store(sel,a,z);CHECK(store.begin());WifiCredentialProfile loaded;
  CHECK(store.load(loaded)&&loaded.generation==2&&!loaded.confirmed());
  CHECK(loaded.ssidLength==7&&!memcmp(loaded.ssid,"working",7));
  CHECK(loaded.credentialLength==8&&!memcmp(loaded.credential,"fixture8",8));
  clearWifiCredentialProfile(loaded);CHECK(store.loadPrevious(loaded)&&loaded.confirmed());
  clearWifiCredentialProfile(loaded);
  CHECK(taskReads==0);
  hw::emit(NETWORK_PROV_END);hw::emit(NETWORK_PROV_DEINIT);f.poll();
  CHECK(hw::direct&&!hw::manager&&hw::overlaps==0);
  const int transitionReads=taskReads;
  f.poll();
  hw::onLoad=nullptr;
  std::cout<<"task loads on Active transition="<<transitionReads<<" after next poll="<<taskReads<<"\n";
  CHECK(transitionReads==0&&taskReads==1);
  CHECK(hw::blobs.at("bl_v2_tasks")==before.at("bl_v2_tasks"));
  return;
 }
 f.select(ap?ProvisioningTransport::Ble:ProvisioningTransport::SoftAp);f.poll(4);
 f.scheme(ap?0:1);getInfo();
 prior.event_cb(prior.user_data,NETWORK_PROV_WIFI_CRED_SUCCESS,nullptr);
 hw::emit(NETWORK_PROV_WIFI_CRED_SUCCESS); // No candidate belongs to the new window.
 if(name!="switch-before-result"){
  receiveNetwork("wrong-two");
  hw::emit(NETWORK_PROV_WIFI_CRED_FAIL);
  hw::emit(NETWORK_PROV_WIFI_CRED_SUCCESS); // Failed material is no longer eligible.
 }
 f.product.end();f.poll(4);CHECK(!hw::manager&&!hw::direct);
 CHECK(f.product.begin());
 std::cout<<"profile writes="<<hw::writes-writes<<" old network preserved="<<
   (first?hw::blobs.count("selector")==0:hw::blobs.at("wifi0")==before.at("wifi0"))<<
   " tasks preserved="<<(hw::blobs.at("bl_v2_tasks")==before.at("bl_v2_tasks"))<<"\n";
 CHECK(hw::blobs==before&&hw::writes==writes&&hw::clears==clears&&hw::overlaps==0);
 if(first)f.scheme(1);else CHECK(hw::direct&&!hw::manager);
}
static void replacement(const std::string& name) {
 const bool empty=name=="replace-no-prior",confirmed=name=="replace-confirmed";
 const bool same=name=="replace-same",changed=name=="replace-password";
 seedTask();seedRoots();
 if(empty){hw::blobs.erase("wifi0");hw::blobs.erase("selector");}
 const auto original=hw::blobs;
 auto load=[](const char* ssid,const char* pass,bool isConfirmed,bool rollback=false){
  Esp32NvsAtomicBlobStore sel{{"selector"}},a{{"wifi0"}},z{{"wifi1"}};
  WifiCredentialStore store(sel,a,z);CHECK(store.begin());
  if(rollback)CHECK(store.rollbackToPrevious());
  WifiCredentialProfile p;CHECK(store.load(p)&&p.confirmed()==isConfirmed);
  CHECK(p.ssidLength==strlen(ssid)&&!memcmp(p.ssid,ssid,p.ssidLength));
  CHECK(p.credentialLength==strlen(pass)&&!memcmp(p.credential,pass,p.credentialLength));
  clearWifiCredentialProfile(p);
 };
 auto first=[&](Fixture& f){
  if(!empty){f.select(ProvisioningTransport::Ble);f.poll(4);}
  f.scheme(0);getInfo();receiveNetwork("second");
  hw::emit(NETWORK_PROV_WIFI_CRED_SUCCESS);
  hw::emit(NETWORK_PROV_END);hw::emit(NETWORK_PROV_DEINIT);
  f.poll(); // Starts STA. Only its next poll is allowed to confirm B.
  CHECK(hw::direct&&!hw::manager);load("second","fixture8",false);
  if(confirmed){f.poll();load("second","fixture8",true);}
 };
 auto next=[&](Fixture& f){
  f.select(ProvisioningTransport::SoftAp);f.poll(4);f.scheme(1);getInfo();
  if(name=="replace-bad-prior")hw::blobs.at("wifi0")[0]^=1;
  const auto before=hw::blobs;
  const int writes=hw::writes,clears=hw::clears;
  int selectors=0;
  if(name=="replace-rollback-fails")hw::failReplaceKey="selector";
  if(name=="replace-profile-fails")hw::failReplaceKey="wifi1";
  if(name=="replace-selector-fails")hw::onReplace=[&](const std::string& key){
   if(key=="selector"&&++selectors==2)hw::failReplaceKey="selector";
  };
  const char* ssid=(same||changed)?"second":"third";
  const char* pass=changed?"changed8":"fixture8";
  receiveNetwork(ssid,pass);hw::emit(NETWORK_PROV_WIFI_CRED_SUCCESS);
  hw::onReplace=nullptr;hw::failReplaceKey.clear();
  const bool preserved=empty||confirmed||hw::blobs.at("wifi0")==before.at("wifi0");
  std::cout<<"replacement writes="<<hw::writes-writes<<" last confirmed slot preserved="<<preserved<<"\n";
  CHECK(preserved&&hw::clears==clears&&hw::overlaps==0);
  CHECK(hw::blobs.at("bl_v2_tasks")==original.at("bl_v2_tasks"));
  CHECK(hw::blobs.at("bl_v2_access")==original.at("bl_v2_access"));
  if(name=="replace-bad-prior"||name=="replace-rollback-fails"||
     name=="replace-profile-fails"||name=="replace-selector-fails"){
   f.poll(4);CHECK(f.product.status().state==ProductLifecycleState::Fault);
   if(name=="replace-bad-prior"||name=="replace-rollback-fails"){
    CHECK(hw::blobs==before&&hw::writes==writes);load("second","fixture8",false);
   }else load("test","",true);
   return;
  }
  if(same)CHECK(hw::blobs==before&&hw::writes==writes);
  load(ssid,pass,false);
  f.product.end();f.poll(4);
  // A fresh journal must be able to roll the unconfirmed candidate back.
  if(!empty)load(confirmed?"second":"test",confirmed?"fixture8":"",true,true);
 };
 if(name=="replace-cold"){
  // The official task owner is one-shot per process. Seed its exact durable
  // predecessor with a separate journal, then construct the product once.
  {
   Esp32NvsAtomicBlobStore sel{{"selector"}},a{{"wifi0"}},z{{"wifi1"}};
   WifiCredentialStore store(sel,a,z);CHECK(store.begin());
   WifiNetworkConfig n;n.authentication=WifiAuthentication::Wpa2Personal;
   n.ssid=ByteView(reinterpret_cast<const uint8_t*>("second"),6);
   n.credential=ByteView(reinterpret_cast<const uint8_t*>("fixture8"),8);
   CHECK(store.commit(n));store.end();
  }
  load("second","fixture8",false);
  Fixture fresh;next(fresh);
 }else{Fixture f;first(f);next(f);}
}
static void deadline(const std::string& name) {
 seedTask();seedRoots();
 Fixture f;
 const auto before=hw::blobs;
 const int writes=hw::writes,clears=hw::clears;
 const uint32_t start=name=="deadline-wrap"?UINT32_MAX-100U:700000U;
 hw::now=start;
 f.select(ProvisioningTransport::Ble);f.poll(4);f.scheme(0);
 if(name=="deadline-switched"){
  hw::now=start+590000U;
  f.select(ProvisioningTransport::SoftAp);f.poll(4);f.scheme(1);
 }
 hw::now=start+599999U;
 getInfo();receiveNetwork("replacement");
 if(name=="deadline-queued")f.select(ProvisioningTransport::SoftAp);
 const bool admitted=name=="deadline-before"||name=="deadline-inflight";
 bool held=false;
 if(name=="deadline-inflight"){
  hw::onReplace=[&](const std::string& key){
   if(key!="wifi1"||held)return;
   held=true;hw::now=start+600000U;
   f.poll();CHECK(hw::manager&&f.native.hasPendingStop());
  };
 }
 if(!admitted)hw::now=start+(name=="deadline-after"?600001U:600000U);
 if(name=="deadline-config"){
  uint8_t input[]={2,1};uint8_t* out=nullptr;ssize_t n=0;bool read=false;
  hw::onLoad=[&](const std::string&){read=true;};
  const auto err=hw::endpoint(1,input,2,&out,&n,hw::context);
  hw::onLoad=nullptr;free(out);
  CHECK(err==ESP_ERR_INVALID_STATE&&!read&&n==0);
 }
 // The SDK can report SUCCESS before the cooperative owner next checks time.
 hw::emit(NETWORK_PROV_WIFI_CRED_SUCCESS);hw::onReplace=nullptr;
 std::cout<<"deadline="<<name<<" writes="<<hw::writes-writes<<" admitted="<<admitted<<"\n";
 CHECK(hw::writes==writes+(admitted?2:0)&&hw::clears==clears);
 CHECK(hw::blobs.at("bl_v2_tasks")==before.at("bl_v2_tasks"));
 CHECK(hw::blobs.at("bl_v2_access")==before.at("bl_v2_access"));
 if(!admitted)CHECK(hw::blobs==before);
 if(name=="deadline-inflight")CHECK(held);
 if(name=="deadline-before"||name=="deadline-after"){
  hw::emit(NETWORK_PROV_END);hw::emit(NETWORK_PROV_DEINIT);
 }
 f.poll(4);
 CHECK(!hw::manager&&!f.native.hasPendingStop()&&!hw::overlaps);
 if(name=="deadline-before")CHECK(hw::direct);
 else CHECK(f.product.status().state==ProductLifecycleState::Fault);
}
static void restartAfterFault(bool nextBle) {
 seedTask();seedRoots();
 Fixture f;
 const auto before=hw::blobs;
 const int writes=hw::writes,clears=hw::clears;
 auto first=nextBle?ProvisioningTransport::SoftAp:ProvisioningTransport::Ble;
 auto next=nextBle?ProvisioningTransport::Ble:ProvisioningTransport::SoftAp;
 f.select(first);f.poll(4);f.scheme(nextBle?1:0);
 const auto old=hw::cfg.app_event_handler;
 // The old SDK window faulted without writing any credentials.
 hw::emit(NETWORK_PROV_WIFI_CRED_RECV,nullptr);
 f.poll(4);
 CHECK(f.product.status().state==ProductLifecycleState::Fault);
 CHECK(f.native.status().lastError==ErrorCode::InvalidArgument);
 CHECK(!hw::manager&&!f.native.hasPendingStop());
 f.product.end();f.poll(4);
 CHECK(f.product.begin());f.poll(2);
 CHECK(hw::direct&&!hw::manager);
 f.select(next);f.pending();f.poll(4);
 std::cout<<"fresh switch starts="<<hw::starts<<" manager="<<hw::manager<<"\n";
 CHECK(hw::starts==2);
 f.scheme(nextBle?0:1);
 old.event_cb(old.user_data,NETWORK_PROV_WIFI_CRED_RECV,nullptr);
 f.poll(2);f.scheme(nextBle?0:1);getInfo();
 CHECK(hw::blobs==before&&hw::writes==writes&&hw::clears==clears&&!hw::overlaps);
}
#if defined(BLINKER_TEST_NATIVE_ESP32_STATION)
static void checkAssociation(const std::string& name) {
 seedTask();seedRoots();
 Fixture f;
 f.poll(2);
 const auto original=hw::blobs;
 const bool firstBle=name!="association-ap-ble";
 f.select(firstBle?ProvisioningTransport::Ble:ProvisioningTransport::SoftAp);
 f.poll(4);f.scheme(firstBle?0:1);getInfo();
 const auto old=hw::cfg.app_event_handler;
 receiveNetwork("cancelled");
 f.select(firstBle?ProvisioningTransport::SoftAp:ProvisioningTransport::Ble);
 f.poll(4);f.scheme(firstBle?1:0);getInfo();
 receiveNetwork("working");
 old.event_cb(old.user_data,NETWORK_PROV_WIFI_CRED_SUCCESS,nullptr);
 CHECK(hw::blobs==original);
 hw::emit(NETWORK_PROV_WIFI_CRED_SUCCESS);
 hw::emit(NETWORK_PROV_END);hw::emit(NETWORK_PROV_DEINIT);
 // The manager finished, but the STA restart still reports the old AP.
 WiFi.associatedSsid="test";
 f.poll();
 CHECK(!hw::manager&&hw::direct&&!hw::overlaps);
 CHECK(!strcmp(WiFi.lastSsid,"working"));
 const auto pending=hw::blobs;
 const int writes=hw::writes;
 f.poll(2);
 std::cout<<"old association writes="<<(hw::writes-writes)<<"\n";
 CHECK(hw::blobs==pending&&hw::writes==writes);
 if(name=="association-timeout"){
  hw::now+=30000U;f.poll(2);
  CHECK(!strcmp(WiFi.lastSsid,"test"));
 }else{
  WiFi.associatedSsid="working";
  f.poll(2);
 }
 Esp32NvsAtomicBlobStore sel{{"selector"}},a{{"wifi0"}},z{{"wifi1"}};
 WifiCredentialStore store(sel,a,z);CHECK(store.begin());WifiCredentialProfile loaded;
 CHECK(store.load(loaded)&&loaded.confirmed());
 const char* expected=name=="association-timeout"?"test":"working";
 CHECK(loaded.ssidLength==strlen(expected)&&!memcmp(loaded.ssid,expected,loaded.ssidLength));
 clearWifiCredentialProfile(loaded);
 CHECK(hw::blobs.at("bl_v2_access")==original.at("bl_v2_access"));
 CHECK(hw::blobs.at("bl_v2_tasks")==original.at("bl_v2_tasks"));
 CHECK(hw::blobs.at("wifi0")==original.at("wifi0"));
}
#endif
static void scenario(const std::string&name){
#if defined(BLINKER_TEST_NATIVE_ESP32_STATION)
 WiFi.statusResult=WL_CONNECTED;
 if(name.rfind("association-",0)==0)return checkAssociation(name);
#endif
 if(name=="restart-after-fault-ble"||name=="restart-after-fault-ap")
  return restartAfterFault(name=="restart-after-fault-ble");
 if(name.rfind("deadline-",0)==0)return deadline(name);
 if(name.rfind("replace-",0)==0)return replacement(name);
 if(name=="failed-ble-ap"||name=="failed-ap-ble"||name=="failed-first"||
    name=="switch-before-result"||name=="retry-connected"||name=="ended-before-result"||
    name=="overlapping-candidates")return networkResult(name);
 const bool active=name=="active-to-selected"||name=="active-same-mode"||name=="direct-host-retirement"||name=="active-cleanup-expires"||name=="fix_direct_held"||name=="fix_direct_stop_failure";
 seedTask();if(active)seedRoots();
 Fixture f;const auto before=hw::blobs;const int writes=hw::writes,clears=hw::clears;
 if(!active){CHECK(hw::starts==1);f.scheme(0);}else{CHECK(hw::starts==0);CHECK(hw::direct);}
 if(name=="fix_direct_held"||name=="fix_direct_stop_failure"){
  hw::holdDirectStop=name=="fix_direct_held";hw::failDirectStop=name=="fix_direct_stop_failure";
  f.select(ProvisioningTransport::SoftAp);f.poll(3);
  std::cout<<"directRetained="<<hw::direct<<" managerInitAttempts="<<hw::managerInitAttempts<<" overlaps="<<hw::overlaps<<"\n";
  CHECK(hw::direct);CHECK(hw::managerInitAttempts==0);CHECK(hw::starts==0);CHECK(f.native.hasPendingStop());
  hw::holdDirectStop=false;hw::failDirectStop=false;f.poll(5);
  if(name=="fix_direct_held"){f.scheme(1);CHECK(hw::starts==1);}
  else{CHECK(hw::starts==0);CHECK(f.product.status().state==ProductLifecycleState::Fault);}
 }else if(name=="fix_inflight_end_failure"||name=="fix_inflight_end_wouldblock"){
  hw::failReplaceKey="wifi0";hw::failReplaceError=name=="fix_inflight_end_wouldblock"?ErrorCode::WouldBlock:ErrorCode::InternalError;
  const auto first=hw::failReplaceError;bool held=false;
  hw::onReplace=[&](const std::string&key){if(key!="wifi0"||held)return;held=true;
   f.select(ProvisioningTransport::SoftAp);f.pending();f.poll(4);
   CHECK(hw::starts==1);CHECK(hw::stops==0);CHECK(hw::failedReplaces==0);CHECK(f.native.hasPendingStop());
  };
  receiveNetwork("fixture");hw::emit(NETWORK_PROV_WIFI_CRED_SUCCESS);
  hw::onReplace=nullptr;CHECK(held);CHECK(hw::failedReplaces==1);f.poll(5);
  CHECK(hw::starts==1);CHECK(hw::stops==1);CHECK(hw::deinits==1);CHECK(!hw::manager);
  CHECK(!f.native.hasPendingStop());CHECK(f.product.status().state==ProductLifecycleState::Fault);
  CHECK(f.native.status().lastError==first);
 }else if(name=="fix_pending_commit_failure"||name=="fix_business_wouldblock"||name=="fix_first_business_error"||name=="failed-write-late-success"){
  const bool pending=name=="fix_pending_commit_failure";
  if(pending)f.select(ProvisioningTransport::SoftAp);
  hw::failReplaceKey="wifi0";
  hw::failReplaceError=name=="fix_business_wouldblock"?ErrorCode::WouldBlock:ErrorCode::InternalError;
  const auto first=hw::failReplaceError;
  receiveNetwork("fixture");hw::emit(NETWORK_PROV_WIFI_CRED_SUCCESS);CHECK(hw::failedReplaces==1);
  if(name=="fix_first_business_error"){
   // A second, malformed event must not displace the first storage error.
   hw::emit(NETWORK_PROV_WIFI_CRED_RECV,nullptr);
  }else if(name=="failed-write-late-success"){
   hw::failReplaceKey.clear();receiveNetwork("too-late");hw::emit(NETWORK_PROV_WIFI_CRED_SUCCESS);
  }
  if(!pending)CHECK(!f.product.switchProvisioning(ProvisioningTransport::SoftAp));
  f.poll(5);CHECK(hw::starts==1);CHECK(f.product.status().state==ProductLifecycleState::Fault);
  CHECK(f.native.status().lastError==first);CHECK(!hw::manager);
 }else if(name=="fix_credential_commit_failure"){
  hw::failReplaceKey="wifi0";receiveNetwork("fixture");
  hw::emit(NETWORK_PROV_WIFI_CRED_SUCCESS);CHECK(hw::failedReplaces==1);
  const auto result=f.product.switchProvisioning(ProvisioningTransport::SoftAp);f.poll(4);
  std::cout<<"switchAccepted="<<result.ok()<<" startsAfterFailedCommit="<<hw::starts<<" failedReplaces="<<hw::failedReplaces<<"\n";
  CHECK(!result);CHECK(hw::starts==1);CHECK(f.product.status().state==ProductLifecycleState::Fault);
 }else if(name=="roundtrip"){
  f.select(ProvisioningTransport::SoftAp);f.pending();CHECK(hw::starts==1);f.poll(3);f.scheme(1);
  f.select(ProvisioningTransport::Ble);f.pending();f.poll(3);f.scheme(0);CHECK(hw::starts==3);CHECK(hw::stops==2);
 }else if(name=="end-not-deinit"||name=="repeated-poll"||name=="late-deinit"){
  hw::autoDeinit=false;f.select(ProvisioningTransport::SoftAp);f.poll(10);f.pending();
  CHECK(hw::starts==1);CHECK(hw::stops==1);CHECK(hw::deinits==0);
  hw::emit(NETWORK_PROV_DEINIT);f.poll(3);f.scheme(1);CHECK(hw::starts==2);CHECK(hw::stops==1);
 }else if(name=="failed-deinit"||name=="expired-late-deinit"){
  hw::autoDeinit=false;f.select(ProvisioningTransport::SoftAp);f.poll(3);hw::now=600000;f.poll(3);
  CHECK(f.product.status().state==ProductLifecycleState::Fault);CHECK(hw::starts==1);CHECK(hw::stops==1);
  hw::emit(NETWORK_PROV_DEINIT);f.poll(5);CHECK(hw::starts==1);CHECK(!hw::manager);
 }else if(name=="callback-inflight"){
  bool entered=false;hw::onLoad=[&](const std::string&key){if(entered||key!="bl_v2_access")return;entered=true;
   f.select(ProvisioningTransport::SoftAp);f.pending();f.poll(5);CHECK(hw::starts==1);CHECK(hw::stops==0);
  };getInfo();hw::onLoad=nullptr;CHECK(entered);f.poll(5);f.scheme(1);CHECK(hw::starts==2);CHECK(hw::stops==1);
 }else if(name=="original-window"){
  hw::now=599000;f.select(ProvisioningTransport::SoftAp);f.poll(3);f.scheme(1);
  hw::now=600000;f.poll(3);CHECK(f.product.status().state==ProductLifecycleState::Fault);CHECK(hw::starts==2);
 }else if(name=="same-mode-no-renew"){
  hw::now=599999;f.select(ProvisioningTransport::Ble);CHECK(hw::starts==1);CHECK(hw::stops==0);
  hw::now=600000;f.poll(3);CHECK(f.product.status().state==ProductLifecycleState::Fault);CHECK(hw::starts==1);
 }else if(name=="invalid-reentrant"){
  CHECK(f.product.switchProvisioning(static_cast<ProvisioningTransport>(2)).code()==ErrorCode::InvalidArgument);
  CHECK(hw::starts==1&&hw::stops==0);f.select(ProvisioningTransport::SoftAp);
  CHECK(f.product.switchProvisioning(ProvisioningTransport::Ble).code()==ErrorCode::WouldBlock);
  CHECK(f.native.start().code()==ErrorCode::WouldBlock);f.poll(4);f.scheme(1);
 }else if(name=="end-cancels-intent"){
  hw::autoDeinit=false;f.select(ProvisioningTransport::SoftAp);f.product.end();CHECK(!f.product.status().started);
  f.poll(3);CHECK(hw::starts==1);hw::emit(NETWORK_PROV_DEINIT);f.poll(4);CHECK(hw::starts==1);CHECK(!hw::manager);
 }else if(name=="active-cleanup-expires"){
  hw::now=700000;
  hw::onDirectStop=[&]{CHECK(hw::starts==0);hw::now=1300000;};
  f.select(ProvisioningTransport::SoftAp);f.pending();f.poll(4);hw::onDirectStop=nullptr;
  CHECK(hw::starts==0);CHECK(!hw::direct);CHECK(f.product.status().state==ProductLifecycleState::Fault);
 }else if(name=="active-to-selected"||name=="active-same-mode"||name=="direct-host-retirement"){
  hw::now=700000;const auto selected=name=="active-same-mode"?ProvisioningTransport::Ble:ProvisioningTransport::SoftAp;
  f.select(selected);f.pending();CHECK(hw::direct);CHECK(hw::starts==0);
  if(name=="direct-host-retirement")hw::onDirectStop=[&]{CHECK(hw::starts==0);CHECK(f.product.switchProvisioning(ProvisioningTransport::Ble).code()==ErrorCode::WouldBlock);};
  f.poll(4);hw::onDirectStop=nullptr;f.scheme(selected==ProvisioningTransport::Ble?0:1);CHECK(hw::starts==1);CHECK(!hw::direct);CHECK(hw::directStops==1);
  hw::now=1299999;f.poll();CHECK(hw::manager);hw::now=1300000;f.poll(3);CHECK(f.product.status().state==ProductLifecycleState::Fault);
 }else if(name=="closing-rejects-callback"){
  hw::autoDeinit=false;f.select(ProvisioningTransport::SoftAp);f.poll();
  uint8_t in[]={2,1};uint8_t*out=nullptr;ssize_t size=0;CHECK(hw::endpoint(1,in,2,&out,&size,hw::context)!=ESP_OK);CHECK(!out&&size==0);
  CHECK(hw::starts==1);hw::emit(NETWORK_PROV_DEINIT);f.poll(4);f.scheme(1);
 }else if(name=="stale-window-callback"){
  const auto old=hw::cfg;const auto endpoint=hw::endpoint;void*context=hw::context;
  f.select(ProvisioningTransport::SoftAp);f.poll(4);const int starts=hw::starts;
  old.app_event_handler.event_cb(old.app_event_handler.user_data,NETWORK_PROV_DEINIT,nullptr);
  uint8_t in[]={2,1};uint8_t*out=nullptr;ssize_t size=0;CHECK(endpoint(1,in,2,&out,&size,context)!=ESP_OK);CHECK(!out&&size==0);
  f.poll(3);f.scheme(1);CHECK(hw::starts==starts);
 }else CHECK(false);
 CHECK(hw::blobs==before);CHECK(hw::writes==writes);CHECK(hw::clears==clears);CHECK(hw::overlaps==0);
}
int main(int argc,char**argv){
 try{CHECK(argc==2);scenario(argv[1]);std::cout<<argv[1]<<" actual_product_adapter_taskgraph PASS\n";return 0;}
 catch(const std::exception&e){std::cerr<<e.what()<<"\n";return 42;}
}
