#include "hal.h"
#include <BlinkerV2/arduino/platform/esp32/Esp32WiFiBLEProduct.h>
#include <BlinkerV2/security/ControllerHmacSha256Initiator.h>
#include <BlinkerV2/identity/DeviceInstanceIdStore.h>
#include <BlinkerV2/runtime/TimeSyncService.h>
#include "TaskAuthorityFixture.h"
#include <iostream>
#include <stdexcept>
#define CHECK(x) do{if(!(x))throw std::runtime_error("CHECK line="+std::to_string(__LINE__)+" " #x);}while(false)
using namespace blinker;
using namespace blinker::integration::official_detail;
namespace hw=native_fixture;
static uint32_t fixturePermissions=kControllerPermissionAll;
// Observation only: inherited production platform methods/storage/observer are
// unchanged. This captures the one product-owned actual root holder for trusted
// lifecycle mutation tests; no second TaskAdapter/Engine/Store is constructed.
struct ObservedPlatform : Esp32WifiBlePlatform {inline static ObservedPlatform* instance=nullptr;ObservedPlatform(){instance=this;}~ObservedPlatform(){instance=nullptr;}};
using ActualProduct=Esp32WifiBleProduct<ObservedPlatform,Esp32ProvisionedTaskExtension<DeviceKeyWifiStack<ObservedPlatform>,BLINKER_TASK_CAPACITY>>;
static ControllerCredential credential(){ControllerCredential c;c.ownershipGeneration=1;c.credentialVersion=1;c.permissions=fixturePermissions;c.domain=ControllerCredentialDomain::PlatformAccess;memset(c.controllerId,fixturePermissions==kControllerPermissionAll?0x21:0x22,sizeof(c.controllerId));memset(c.secret,fixturePermissions==kControllerPermissionAll?0x43:0x44,sizeof(c.secret));return c;}
static void seed(){
 Esp32NvsAtomicBlobStore b{{"bl_v2_access"}};DeviceAccessStore access(b);DeviceKey k;for(size_t i=0;i<sizeof(k.bytes);++i)k.bytes[i]=uint8_t(i+1);auto c=credential();auto admin=c;admin.permissions=kControllerPermissionAll;memset(admin.controllerId,0x21,sizeof(admin.controllerId));memset(admin.secret,0x43,sizeof(admin.secret));CHECK(access.bootstrap(k,1,admin));if(c.permissions!=kControllerPermissionAll)CHECK(access.installVerified(c));
 Esp32NvsAtomicBlobStore sel{{"selector"}},a{{"wifi0"}},z{{"wifi1"}};WifiCredentialStore wifi(sel,a,z);CHECK(wifi.begin());const uint8_t ssid[]={'t','e','s','t'};WifiNetworkConfig n;n.ssid=ByteView(ssid,4);n.authentication=WifiAuthentication::Open;CHECK(wifi.commit(n));CHECK(wifi.confirmActive());
}
static void seedPreservedTask(){TaskSnapshotHeader h;h.authority=testAuthority();h.tableRevision=7;h.nextTaskId=2;h.requestId[0]=1;h.requestDigest[0]=2;TaskSnapshotRecord r;r.taskId=1;r.definitionRevision=1;r.enabled=false;r.timing.durationMillis=10000;r.keyLength=5;memcpy(r.key,"power",5);r.valueLength=1;r.value[0]=0xf4;std::vector<uint8_t> bytes(TaskSnapshotCodec::encodedSize(1));size_t n=0;CHECK(TaskSnapshotCodec::encode(h,&r,1,MutableByteSpan(bytes.data(),bytes.size()),n));CHECK(n==bytes.size());hw::blobs["bl_v2_tasks"]=bytes;}
struct Fixture{
 PropertySpec<bool> spec{"power",readWrite()};Property<bool> power{spec};DeviceSchema<Property<bool>> schema{power};Device device{schema};TimeSyncService time;ActualProduct native;Product product{device,native.lifecycle()};
 PlatformHardwareRandom random;DeterministicTestCrypto crypto;security::ControllerHmacSha256Initiator initiator{random};
 uint8_t record=1;bool expectProof=false;std::vector<uint8_t> replyBytes;std::vector<std::vector<uint8_t>> decodedFrames;
 Fixture():Fixture(false){}
 explicit Fixture(bool provisioning){
  CHECK(power.onWrite(+[](bool){}));CHECK(native.extension().configure(power));CHECK(product.begin(&time));
  if(!provisioning)connectDirect();
 }
 void connectDirect(){poll(4);CHECK(hw::direct);CHECK(Esp32NimBleLink::instance);Esp32NimBleLink::instance->connect(91);poll(2);hw::packets.clear();}
 ~Fixture(){hw::onLoad=nullptr;hw::onReplace=nullptr;hw::onDirectStop=nullptr;hw::onVerify=nullptr;hw::onLinkPoll=nullptr;hw::onSendPacket=nullptr;hw::blockSend=false;hw::holdDisconnect=false;hw::holdDirectStop=false;hw::failDirectStop=false;hw::autoDeinit=true;std::cerr<<"fixture cleanup end\n";product.end();std::cerr<<"fixture cleanup poll\n";poll(8);std::cerr<<"fixture cleanup done pending="<<native.hasPendingStop()<<" manager="<<hw::manager<<"\n";}
 void poll(int n=1){for(int i=0;i<n;++i)product.run();}
 void inject(bbp2::MessageKind kind,ByteView body,bool secure=false){
  uint8_t bytes[512]={},encrypted[600]={};bbp2::FrameHeader h;h.kind=static_cast<uint8_t>(kind);h.sequence=record;h.bodyLength=static_cast<uint16_t>(body.size);CHECK(bbp2::encodeHeader(h,MutableByteSpan(bytes,sizeof(bytes))));if(body.size)memcpy(bytes+bbp2::kBaseHeaderSize,body.data,body.size);ByteView input(bytes,bbp2::kBaseHeaderSize+body.size);
  if(secure)CHECK(initiator.secureSession().seal(crypto,input,MutableByteSpan(encrypted,sizeof(encrypted)),input));
  hw::packets.clear();Esp32NimBleLink::instance->inject(input,record++);poll(20);
 }
 bbp2::FrameView reply(bool secure=false,uint8_t wanted=0){
  std::vector<uint8_t> wire;replyBytes.clear();decodedFrames.clear();
  for(const auto&p:hw::packets){ble::FragmentView frag;CHECK(ble::parseFragment(ByteView(p.data(),p.size()),frag));if(frag.header.flags&ble::FragmentFlagStart)wire.clear();wire.insert(wire.end(),frag.payload.data,frag.payload.data+frag.payload.size);
   if(frag.header.flags&ble::FragmentFlagEnd){uint8_t clear[512];ByteView out(wire.data(),wire.size());if(secure)CHECK(initiator.secureSession().open(crypto,out,MutableByteSpan(clear,sizeof(clear)),out));bbp2::FrameView parsed;CHECK(bbp2::parseFrame(out,parsed));decodedFrames.emplace_back(out.data,out.data+out.size);if(!wanted||parsed.header.kind==wanted)replyBytes.assign(out.data,out.data+out.size);}}
  if(replyBytes.empty())std::cerr<<"empty reply packets="<<hw::packets.size()<<" signatureCalls="<<hw::signatureCalls<<" writes="<<hw::writes<<" taskError="<<static_cast<unsigned>(native.extension().taskError())<<"\n";
  CHECK(!replyBytes.empty());bbp2::FrameView v;CHECK(bbp2::parseFrame(ByteView(replyBytes.data(),replyBytes.size()),v));return v;
 }
 void sendHello(uint32_t features,bool secure){uint8_t bytes[128];bbp2::HelloBody h;h.role=bbp2::PeerRole::App;h.versions[0]=bbp2::kVersion;h.versionCount=1;h.features=features;h.maxFrameSize=h.maxReassemblySize=212;h.authorizationMethodCount=1;h.authorizationMethods[0]=security::kControllerHmacSha256Method;ByteView body;CHECK(bbp2::encodeHelloBody(h,MutableByteSpan(bytes,sizeof(bytes)),body));inject(bbp2::MessageKind::Hello,body,secure);}
 uint32_t hello(uint32_t features,bool secure=false){sendHello(features,secure);auto v=reply(secure);CHECK(v.header.kind==static_cast<uint8_t>(bbp2::MessageKind::Hello));bbp2::HelloBody h;CHECK(bbp2::decodeHelloBody(v.body,h));expectProof=bool(h.features&(1UL<<27));return h.features;}
 bbp2::AuthResultBody auth(ByteView payload){uint8_t bytes[160];bbp2::AuthRequestBody r;r.method=security::kControllerHmacSha256Method;r.payload=payload;ByteView body;CHECK(bbp2::encodeAuthRequestBody(r,MutableByteSpan(bytes,sizeof(bytes)),body));inject(bbp2::MessageKind::Authenticate,body);auto v=reply();bbp2::AuthResultBody out;CHECK(bbp2::decodeAuthResultBody(v.body,out));return out;}
 void authenticate(){uint8_t init[security::kControllerAuthInitPayloadSize],proof[security::kControllerAuthProofPayloadSize];ByteView payload;CHECK(initiator.begin(credential(),MutableByteSpan(init,sizeof(init)),payload));CHECK(initiator.handleChallenge(auth(payload),MutableByteSpan(proof,sizeof(proof)),payload));CHECK(initiator.handleAuthorization(auth(payload)));CHECK(initiator.authorized());}
 void taskRequest(TaskWireOperation operation,ByteView inner){uint8_t bodyBytes[202];ByteView body;CHECK(encodeTaskCarrier(operation,inner,MutableByteSpan(bodyBytes,sizeof(bodyBytes)),body));inject(bbp2::MessageKind::TaskManagement,body,true);}
 void plainTask(){TaskReadPrepare read;read.requestId[0]=7;uint8_t bytes[kTaskReadPrepareMaxSize],bodyBytes[202];ByteView inner,body;CHECK(encodeTaskReadPrepare(read,MutableByteSpan(bytes,sizeof(bytes)),inner));CHECK(encodeTaskCarrier(TaskWireOperation::Read,inner,MutableByteSpan(bodyBytes,sizeof(bodyBytes)),body));inject(bbp2::MessageKind::TaskManagement,body,false);}
 TaskManagementChallenge prepare(TaskWireOperation operation,ByteView inner){hw::now+=300;taskRequest(operation,inner);auto v=reply(true,static_cast<uint8_t>(bbp2::MessageKind::TaskManagement));TaskWireOperation got;ByteView b;CHECK(decodeTaskCarrier(v.body,got,b));CHECK(got==TaskWireOperation::Challenge);TaskManagementChallenge c;CHECK(decodeTaskManagementChallenge(b,c));return c;}
 std::vector<uint8_t> grant(const TaskManagementChallenge& c){TaskManagementGrant g;g.binding.deviceInstanceId=ByteView(c.authority.deviceInstanceId,16);g.binding.taskScope=ByteView(c.authority.taskScope,16);g.binding.nonce=ByteView(c.nonce,16);g.binding.requestId=ByteView(c.requestId,16);g.binding.operationDigest=ByteView(c.operationDigest,32);g.serverKeyId=1;g.signatureAlgorithm=ServerSignatureAlgorithm::EcdsaP256Sha256Raw;uint8_t sig[64]={};sig[31]=sig[63]=1;g.signature=ByteView(sig,64);CHECK(taskManagementGrantDigest(g,MutableByteSpan(hw::expectedGrantDigest,32)));uint8_t bytes[kTaskManagementGrantMaxSize];ByteView b;CHECK(encodeTaskManagementGrant(g,MutableByteSpan(bytes,sizeof(bytes)),b));return {b.data,b.data+b.size};}
 TaskManagementResult commit(const TaskManagementChallenge& c){auto g=grant(c);taskRequest(TaskWireOperation::Commit,ByteView(g.data(),g.size()));return result(c);}
 TaskManagementResult result(const TaskManagementChallenge& c){auto v=reply(true,static_cast<uint8_t>(bbp2::MessageKind::TaskManagement));TaskWireOperation got;ByteView b;CHECK(decodeTaskCarrier(v.body,got,b));if(got!=TaskWireOperation::Result)std::cerr<<"unexpected taskop="<<static_cast<unsigned>(got)<<" bodySize="<<b.size<<" signatureCalls="<<hw::signatureCalls<<" writes="<<hw::writes<<"\n";CHECK(got==TaskWireOperation::Result);TaskManagementResult result;auto cred=credential();CHECK(verifyTaskManagementResult(b,c,TaskResultKey::Admin,cred.authenticationSecret(),result));
#if defined(BLINKER_ENABLE_ADMIN_BLE_TASK_DEVICE_PROOF) && BLINKER_ENABLE_ADMIN_BLE_TASK_DEVICE_PROOF
  if(expectProof)checkProof(c,b,v.header.sequence);else CHECK(decodedFrames.size()==1);
#endif
  return result;}
 void checkProof(const TaskManagementChallenge& c,ByteView exactResult,uint16_t sequence){
  CHECK(decodedFrames.size()==2);bbp2::FrameView proof;CHECK(bbp2::parseFrame(ByteView(decodedFrames[1].data(),decodedFrames[1].size()),proof));CHECK(proof.header.kind==0x3d&&proof.header.sequence==sequence&&proof.header.flags==bbp2::FlagIsResponse);
  cbor::Reader reader(proof.body);size_t count;uint64_t version;ByteView request,nonce,hash,locator,binding,mac;CHECK(reader.readArraySize(count)&&count==7);CHECK(reader.readUnsigned(version)&&version==1);CHECK(reader.readBytes(request));CHECK(reader.readBytes(nonce));CHECK(reader.readBytes(hash));CHECK(reader.readBytes(locator));CHECK(reader.readBytes(binding));CHECK(reader.readBytes(mac)&&reader.finished());CHECK(constantTimeEqual(request,ByteView(c.requestId,16)));CHECK(constantTimeEqual(nonce,ByteView(c.nonce,16)));CHECK(constantTimeEqual(binding,initiator.secureSession().sessionBinding()));
  uint8_t expectedHash[32],key[32],expectedLocator[32],expectedMac[32];for(size_t i=0;i<32;++i)key[i]=uint8_t(i+1);Sha256 rh;CHECK(rh.update(exactResult));CHECK(rh.finish(MutableByteSpan(expectedHash,32)));CHECK(constantTimeEqual(hash,ByteView(expectedHash,32)));const char domain[]="blinker/device-key/locator/v1";Sha256 lh;CHECK(lh.update(ByteView(reinterpret_cast<const uint8_t*>(domain),sizeof(domain))));CHECK(lh.update(ByteView(key,32)));CHECK(lh.finish(MutableByteSpan(expectedLocator,32)));CHECK(constantTimeEqual(locator,ByteView(expectedLocator,16)));
  uint8_t challengeBytes[138],transcript[253];ByteView challenge;CHECK(encodeTaskManagementChallenge(c,MutableByteSpan(challengeBytes,138),challenge));cbor::Writer writer(MutableByteSpan(transcript,253));CHECK(writer.beginArray(6));CHECK(writer.writeText(StringView("blinker.task.admin-result-device-proof.v1")));CHECK(writer.writeUnsigned(1));CHECK(writer.writeBytes(challenge));CHECK(writer.writeBytes(hash));CHECK(writer.writeBytes(locator));CHECK(writer.writeBytes(binding));CHECK(hmacSha256(ByteView(key,32),writer.view(),MutableByteSpan(expectedMac,32)));CHECK(constantTimeEqual(mac,ByteView(expectedMac,32)));
 }
 bool hasTaskReply(){if(hw::packets.empty())return false;reply(true);bool task=false;for(const auto&bytes:decodedFrames){bbp2::FrameView f;CHECK(bbp2::parseFrame(ByteView(bytes.data(),bytes.size()),f));std::cerr<<"post-retirement frameKind="<<unsigned(f.header.kind)<<" sequence="<<f.header.sequence<<"\n";task|=f.header.kind==static_cast<uint8_t>(bbp2::MessageKind::TaskManagement)||f.header.kind==0x3d;}return task;}
 TaskManagementChallenge initializePrepare(){Esp32NvsAtomicBlobStore ib{{"instance"}},ab{{"bl_v2_access"}};DeviceInstanceIdStore is(ib);DeviceInstanceId id;CHECK(is.load(id));DeviceAccessStore a(ab);TaskRootSources roots;roots.deviceKey=&a;roots.controllers=&a;auto cred=credential();roots.adminControllerId=cred.id();roots.accessEpoch=1;uint8_t root[32],scope[16],request[16]={1};memset(scope,0x51,16);CHECK(taskAuthorityRootDigest(id,roots,MutableByteSpan(root,32)));TaskAuthorityChange ch;ch.deviceInstanceId=ByteView(id.bytes,16);ch.taskScope=ByteView(scope,16);ch.requestId=ByteView(request,16);ch.currentRoot=ByteView(root,32);uint8_t bytes[kTaskAuthorityChangeMaxSize];ByteView b;CHECK(encodeTaskAuthorityChange(ch,MutableByteSpan(bytes,sizeof(bytes)),b));return prepare(TaskWireOperation::Authority,b);}
 void initialize(){const auto c=initializePrepare();auto result=commit(c);CHECK(result.kind==TaskManagementResultKind::Authority&&result.count==0);}
 TaskManagementChallenge createPrepare(){TaskMutation m;m.requestId[0]=2;m.definition.enabled=false;m.definition.timing.durationMillis=1800000;m.definition.keyLength=5;memcpy(m.definition.key,"power",5);m.definition.valueLength=1;m.definition.value[0]=0xf4;uint8_t bytes[kTaskMutationPrepareMaxSize];ByteView b;CHECK(encodeTaskMutationPrepare(m,MutableByteSpan(bytes,sizeof(bytes)),b));return prepare(TaskWireOperation::Mutation,b);}
};
int main(int argc,char**argv){std::set_terminate([](){std::cerr<<"HOST_TERMINATE_NO_GUI\n";std::_Exit(95);});try{CHECK(argc==2);const std::string scenario=argv[1];if(scenario=="role-limited")fixturePermissions=kControllerPermissionObserve|kControllerPermissionControl;seed();if(scenario=="epoch-end")seedPreservedTask();Fixture f;
 if(scenario=="epoch-end"){const auto old=hw::blobs;hw::advanceTime=true;hw::holdDirectStop=true;CHECK(f.product.switchProvisioning(ProvisioningTransport::SoftAp));f.poll(4);CHECK(hw::direct&&hw::managerInitAttempts==0);hw::holdDirectStop=false;f.poll(8);CHECK(hw::manager&&hw::starts==1&&!hw::direct);CHECK(hw::blobs==old);f.product.end();f.poll(8);CHECK(!f.native.hasPendingStop()&&!hw::manager);CHECK(hw::stops==1&&hw::deinits==1&&hw::blobs==old);std::cout<<"default-off real Product new epoch normal end closed\n";return 0;}
 auto features=f.hello(bbp2::FeatureAuthentication);CHECK(!(features&(1UL<<25)));CHECK(!(features&(1UL<<27)));CHECK(!(features&(1UL<<26)));
 if(scenario=="plain-preauth"){const auto old=hw::blobs;const auto writes=hw::writes;f.plainTask();CHECK(hw::blobs==old&&hw::writes==writes&&hw::signatureCalls==0);std::cout<<"preauth plaintext zero task writes\n";return 0;}
 f.authenticate();features=f.hello(bbp2::FeatureAuthentication|(1UL<<25)|(scenario=="legacy-peer"?0:(1UL<<27)),true);CHECK(!(features&(1UL<<26)));
 if(scenario=="role-limited"){CHECK(!(features&((1UL<<25)|(1UL<<27))));const auto old=hw::blobs;TaskReadPrepare read;read.requestId[0]=7;uint8_t bytes[kTaskReadPrepareMaxSize];ByteView body;CHECK(encodeTaskReadPrepare(read,MutableByteSpan(bytes,sizeof(bytes)),body));f.taskRequest(TaskWireOperation::Read,body);CHECK(hw::blobs==old&&hw::signatureCalls==0);std::cout<<"actual Method2 limited role rejected task path\n";return 0;}
#if defined(BLINKER_ENABLE_ADMIN_BLE_TASK_MANAGEMENT) && BLINKER_ENABLE_ADMIN_BLE_TASK_MANAGEMENT
 CHECK(features&(1UL<<25));
#if defined(BLINKER_ENABLE_ADMIN_BLE_TASK_DEVICE_PROOF) && BLINKER_ENABLE_ADMIN_BLE_TASK_DEVICE_PROOF
 if(scenario=="legacy-peer")CHECK(!(features&(1UL<<27)));else CHECK(features&(1UL<<27));
#else
 CHECK(!(features&(1UL<<27)));
#endif
 if(scenario!="hello"){
  hw::now+=60000;f.initialize();hw::now+=6000;
  if(scenario=="plain-after-secure"){
   const auto old=hw::blobs;const auto calls=hw::signatureCalls;f.plainTask();CHECK(!Esp32NimBleLink::instance->session.connected);CHECK(hw::blobs==old&&hw::signatureCalls==calls);
  }else if(scenario=="task-cycle"||scenario=="legacy-peer"){
   auto c=f.createPrepare();auto result=f.commit(c);CHECK(result.kind==TaskManagementResultKind::Mutation);CHECK(result.count==1&&result.tableRevision==1&&!result.mutation.replayed);CHECK(hw::blobs.count("bl_v2_tasks"));
  }else if(scenario=="bad-grant"){
   auto c=f.createPrepare();const auto old=hw::blobs;auto g=f.grant(c);hw::rejectSignature=true;f.taskRequest(TaskWireOperation::Commit,ByteView(g.data(),g.size()));
#if defined(BLINKER_ENABLE_ADMIN_BLE_TASK_DEVICE_PROOF) && BLINKER_ENABLE_ADMIN_BLE_TASK_DEVICE_PROOF
   CHECK(hw::packets.empty());
#else
   auto v=f.reply(true,static_cast<uint8_t>(bbp2::MessageKind::TaskManagement));TaskWireOperation op;ByteView b;CHECK(decodeTaskCarrier(v.body,op,b));CHECK(op==TaskWireOperation::Failure);
#endif
   CHECK(hw::blobs==old);CHECK(hw::signatureCalls==2);
  }else if(scenario=="pending-reply"||scenario=="pending-expired"||scenario=="root-replaced"||scenario=="pending-rehello"||scenario=="poll-expired"||scenario=="poll-stop"){
   auto c=f.createPrepare();auto g=f.grant(c);hw::blockSend=true;f.taskRequest(TaskWireOperation::Commit,ByteView(g.data(),g.size()));const auto saved=hw::blobs;const auto writes=hw::writes;const auto calls=hw::signatureCalls;CHECK(calls==2);f.poll(20);CHECK(hw::writes==writes&&hw::signatureCalls==calls&&hw::blobs==saved);
   if(scenario=="pending-rehello"){f.sendHello(bbp2::FeatureAuthentication|(1UL<<25)|(f.expectProof?(1UL<<27):0),true);hw::blockSend=false;f.poll(20);CHECK(!f.hasTaskReply());CHECK(hw::blobs==saved&&hw::signatureCalls==calls);}
   else if(scenario=="poll-expired"||scenario=="poll-stop"){bool fired=false;hw::onLinkPoll=[&](){if(fired)return;fired=true;if(scenario=="poll-expired")hw::now+=1000;else f.product.end();};hw::blockSend=false;f.poll(20);hw::onLinkPoll=nullptr;CHECK(fired);CHECK(!f.hasTaskReply());CHECK(hw::blobs==saved&&hw::signatureCalls==calls);}
   else if(scenario=="pending-expired"){hw::now+=1000;f.poll(4);hw::blockSend=false;f.poll(20);CHECK(!f.hasTaskReply());CHECK(hw::writes==writes&&hw::signatureCalls==calls&&hw::blobs==saved);}
   else if(scenario=="root-replaced"){auto& root=ObservedPlatform::instance->deviceKeys();DeviceKey key;CHECK(root.load(key));key.bytes[0]^=0x55;CHECK(root.replace(key));const int rootWrites=hw::writes;CHECK(rootWrites>writes);hw::blockSend=false;f.poll(20);CHECK(!f.hasTaskReply());CHECK(hw::signatureCalls==calls&&hw::writes==rootWrites);CHECK(hw::blobs.at("bl_v2_tasks")==saved.at("bl_v2_tasks"));}
   else{hw::blockSend=false;f.poll(30);auto result=f.result(c);CHECK(result.count==1);CHECK(hw::writes==writes&&hw::signatureCalls==calls);}
  }else if(scenario=="stale-generation"){
   auto c=f.createPrepare();auto g=f.grant(c);const auto old=hw::blobs;auto*l=Esp32NimBleLink::instance;CHECK(l->disconnectSession(91));f.poll();l->connect(91);f.poll();f.taskRequest(TaskWireOperation::Commit,ByteView(g.data(),g.size()));CHECK(hw::blobs==old);CHECK(hw::signatureCalls==1);
  }else if(scenario=="callback-reentry"){
   auto c=f.createPrepare();auto g=f.grant(c);bool entered=false;hw::onVerify=[&](){entered=true;CHECK(f.product.switchProvisioning(ProvisioningTransport::SoftAp).code()==ErrorCode::WouldBlock);const auto old=hw::blobs;DeviceKey key;auto& root=ObservedPlatform::instance->deviceKeys();CHECK(root.load(key));key.bytes[0]^=0x44;CHECK(root.replace(key).code()==ErrorCode::WouldBlock);CHECK(hw::blobs==old);f.product.run();};f.taskRequest(TaskWireOperation::Commit,ByteView(g.data(),g.size()));CHECK(entered);auto result=f.result(c);CHECK(result.count==1&&hw::signatureCalls==2);CHECK(hw::managerInitAttempts==0);
  }else if(scenario=="direct-held"||scenario=="direct-failed"){
   auto c=f.createPrepare();CHECK(f.commit(c).count==1);const auto old=hw::blobs;hw::advanceTime=true;hw::holdDirectStop=scenario=="direct-held";hw::failDirectStop=scenario=="direct-failed";std::cerr<<"retire request\n";CHECK(f.product.switchProvisioning(ProvisioningTransport::SoftAp));std::cerr<<"retire first polls\n";f.poll(4);std::cerr<<"retire held checked\n";CHECK(hw::managerInitAttempts==0&&hw::direct);CHECK(hw::blobs==old);hw::holdDirectStop=false;hw::failDirectStop=false;std::cerr<<"retire released polls\n";f.poll(8);std::cerr<<"retire release checked\n";CHECK(hw::blobs==old);if(scenario=="direct-held")CHECK(hw::starts==1&&!hw::direct);else CHECK(hw::starts==0&&f.product.status().state==ProductLifecycleState::Fault);
  }else CHECK(false);
 }
#else
 CHECK(scenario=="hello");
 CHECK(!(features&(1UL<<25)));CHECK(!(features&(1UL<<27)));
#endif
 std::cout<<"WIP fullProduct actual frames "<<scenario<<" passed; native/primitive/signature boundary only\n";return 0;}catch(const std::exception&e){std::cerr<<e.what()<<"\n";return 1;}}
