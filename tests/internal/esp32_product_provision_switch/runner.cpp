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
static void scenario(const std::string&name){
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
  wifi_sta_config_t cfg;memcpy(cfg.ssid,"fixture",7);hw::emit(NETWORK_PROV_WIFI_CRED_RECV,&cfg);
  hw::onReplace=nullptr;CHECK(held);CHECK(hw::failedReplaces==1);f.poll(5);
  CHECK(hw::starts==1);CHECK(hw::stops==1);CHECK(hw::deinits==1);CHECK(!hw::manager);
  CHECK(!f.native.hasPendingStop());CHECK(f.product.status().state==ProductLifecycleState::Fault);
  CHECK(f.native.status().lastError==first);
 }else if(name=="fix_pending_commit_failure"||name=="fix_business_wouldblock"||name=="fix_first_business_error"){
  const bool pending=name=="fix_pending_commit_failure";
  if(pending)f.select(ProvisioningTransport::SoftAp);
  hw::failReplaceKey="wifi0";
  hw::failReplaceError=name=="fix_business_wouldblock"?ErrorCode::WouldBlock:ErrorCode::InternalError;
  const auto first=hw::failReplaceError;wifi_sta_config_t cfg;memcpy(cfg.ssid,"fixture",7);
  hw::emit(NETWORK_PROV_WIFI_CRED_RECV,&cfg);CHECK(hw::failedReplaces==1);
  if(name=="fix_first_business_error"){
   hw::failReplaceError=ErrorCode::WouldBlock;hw::emit(NETWORK_PROV_WIFI_CRED_RECV,&cfg);CHECK(hw::failedReplaces==2);
  }
  if(!pending)CHECK(!f.product.switchProvisioning(ProvisioningTransport::SoftAp));
  f.poll(5);CHECK(hw::starts==1);CHECK(f.product.status().state==ProductLifecycleState::Fault);
  CHECK(f.native.status().lastError==first);CHECK(!hw::manager);
 }else if(name=="fix_credential_commit_failure"){
  hw::failReplaceKey="wifi0";wifi_sta_config_t cfg;memcpy(cfg.ssid,"fixture",7);
  hw::emit(NETWORK_PROV_WIFI_CRED_RECV,&cfg);CHECK(hw::failedReplaces==1);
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
