// Borrow the exact already-archived Product/Method2/native HAL fixture read-only.
// Its renamed legacy entry is never selected; no Product/Session model copied.
#define main borrowed_legacy_entry_not_selected
#include "../esp32_normal_ble_tasks/runner.cpp"
#undef main
#include <iomanip>
#include <sstream>
static std::string hex(ByteView bytes){std::ostringstream out;for(size_t i=0;i<bytes.size;++i)out<<std::hex<<std::setw(2)<<std::setfill('0')<<unsigned(bytes.data[i]);return out.str();}
static void literalUnsigned(std::vector<uint8_t>& out,uint32_t v){if(v<24)out.push_back(uint8_t(v));else if(v<=255){out.push_back(24);out.push_back(uint8_t(v));}else if(v<=65535){out.push_back(25);out.push_back(uint8_t(v>>8));out.push_back(uint8_t(v));}else{out.push_back(26);for(int i=3;i>=0;--i)out.push_back(uint8_t(v>>(i*8)));}}
static void literalBytes(std::vector<uint8_t>& out,ByteView v){if(v.size<24)out.push_back(uint8_t(0x40+v.size));else{out.push_back(0x58);out.push_back(uint8_t(v.size));}out.insert(out.end(),v.data,v.data+v.size);}
static std::vector<uint8_t> literal(const TypedTaskManagementGrant& g,bool transcript){std::vector<uint8_t> out{0x8b};if(transcript){const std::string domain="blinker.task-grant.v2";out.push_back(uint8_t(0x60+domain.size()));out.insert(out.end(),domain.begin(),domain.end());}literalUnsigned(out,2);literalBytes(out,g.binding.deviceInstanceId);literalBytes(out,g.binding.taskScope);literalBytes(out,g.binding.nonce);literalBytes(out,g.binding.requestId);literalBytes(out,g.binding.operationDigest);literalUnsigned(out,uint8_t(g.operationTag));literalUnsigned(out,g.replayFloor);literalUnsigned(out,g.serverKeyId);literalUnsigned(out,uint8_t(g.signatureAlgorithm));if(!transcript)literalBytes(out,g.signature);return out;}
struct DigestBoundary : IServerSignatureVerifier {uint8_t expected[32]={};unsigned calls=0;Result verifyDigest(uint32_t,ServerSignatureAlgorithm,ByteView digest,ByteView)override{++calls;return constantTimeEqual(digest,ByteView(expected,32))?Result::success():Result::failure(ErrorCode::AuthenticationRequired);}};
static void codec(){
 uint8_t ids[4][16],op[32],signature[64];for(size_t i=0;i<4;++i)memset(ids[i],int(i+1),16);memset(op,5,32);memset(signature,6,64);
 TypedTaskManagementGrant g;g.binding={ByteView(ids[0],16),ByteView(ids[1],16),ByteView(ids[2],16),ByteView(ids[3],16),ByteView(op,32)};g.serverKeyId=UINT32_MAX;g.signatureAlgorithm=ServerSignatureAlgorithm::EcdsaP256Sha256Raw;g.signature=ByteView(signature,64);
 CHECK(kTypedTaskManagementGrantMaxSize==182);
 for(uint8_t tag=1;tag<=14;++tag){g.operationTag=static_cast<TaskGrantOperationTag>(tag);g.replayFloor=tag>=3&&tag<=7?UINT32_MAX:0;uint8_t wire[182],digest[32],expected[32];ByteView encoded;CHECK(encodeTypedTaskManagementGrant(g,MutableByteSpan(wire,sizeof(wire)),encoded));CHECK(encoded.size==(tag>=3&&tag<=7?182:178));auto oracle=literal(g,false);CHECK(constantTimeEqual(encoded,ByteView(oracle.data(),oracle.size())));TypedTaskManagementGrant decoded;CHECK(decodeTypedTaskManagementGrant(encoded,decoded));CHECK(decoded.operationTag==g.operationTag&&decoded.replayFloor==g.replayFloor);CHECK(typedTaskManagementGrantDigest(g,MutableByteSpan(digest,32)));auto transcript=literal(g,true);Sha256 hash;CHECK(hash.update(ByteView(transcript.data(),transcript.size())));CHECK(hash.finish(MutableByteSpan(expected,32)));CHECK(constantTimeEqual(ByteView(digest,32),ByteView(expected,32)));
  DigestBoundary verifier;memcpy(verifier.expected,digest,32);CHECK(verifyTypedTaskManagementGrant(encoded,g.binding,g.operationTag,UINT32_MAX,verifier,decoded));CHECK(verifier.calls==1);CHECK(!verifyTypedTaskManagementGrant(encoded,g.binding,tag==1?TaskGrantOperationTag::Rebind:TaskGrantOperationTag::Init,UINT32_MAX,verifier,decoded));CHECK(verifier.calls==1);
  TaskManagementGrant legacy;CHECK(!decodeTaskManagementGrant(encoded,legacy));uint8_t old[176],oldDigest[32];ByteView oldWire;CHECK(encodeTaskManagementGrant(g,MutableByteSpan(old,sizeof(old)),oldWire));CHECK(!decodeTypedTaskManagementGrant(oldWire,decoded));CHECK(taskManagementGrantDigest(g,MutableByteSpan(oldDigest,32)));CHECK(!constantTimeEqual(ByteView(oldDigest,32),ByteView(digest,32)));
  std::vector<uint8_t> bad(encoded.data,encoded.data+encoded.size);bad[1]=1;CHECK(!decodeTypedTaskManagementGrant(ByteView(bad.data(),bad.size()),decoded));bad.assign(encoded.data,encoded.data+encoded.size);bad.push_back(0);CHECK(!decodeTypedTaskManagementGrant(ByteView(bad.data(),bad.size()),decoded));bad.assign(encoded.data+1,encoded.data+encoded.size);bad.insert(bad.begin(),11);bad.insert(bad.begin(),0x98);CHECK(!decodeTypedTaskManagementGrant(ByteView(bad.data(),bad.size()),decoded));
  std::cout<<"{\"vector\":\"typed-grant-v2\",\"tag\":"<<unsigned(tag)<<",\"floor\":"<<g.replayFloor<<",\"keyId\":4294967295,\"wireHex\":\""<<hex(encoded)<<"\",\"digestHex\":\""<<hex(ByteView(digest,32))<<"\"}\n";
 }
 g.operationTag=TaskGrantOperationTag::Metadata;g.replayFloor=1;uint8_t wire[182];ByteView out;CHECK(!encodeTypedTaskManagementGrant(g,MutableByteSpan(wire,182),out));g.replayFloor=0;g.operationTag=TaskGrantOperationTag::Invalid;CHECK(!encodeTypedTaskManagementGrant(g,MutableByteSpan(wire,182),out));
}
struct TypedFixture:Fixture{
 void negotiate(){auto f=hello(bbp2::FeatureAuthentication);CHECK(!(f&((1UL<<25)|(1UL<<27)|(1UL<<28))));authenticate();f=hello(bbp2::FeatureAuthentication|(1UL<<25)|(1UL<<27)|(1UL<<28),true);CHECK((f&((1UL<<25)|(1UL<<27)|(1UL<<28)))==((1UL<<25)|(1UL<<27)|(1UL<<28)));CHECK(!(f&(1UL<<26)));}
 std::vector<uint8_t> typedGrant(const TaskManagementChallenge& c,TaskGrantOperationTag tag,uint32_t floor=0){TypedTaskManagementGrant g;g.binding={ByteView(c.authority.deviceInstanceId,16),ByteView(c.authority.taskScope,16),ByteView(c.nonce,16),ByteView(c.requestId,16),ByteView(c.operationDigest,32)};g.operationTag=tag;g.replayFloor=floor;g.serverKeyId=1;g.signatureAlgorithm=ServerSignatureAlgorithm::EcdsaP256Sha256Raw;uint8_t sig[64]={};sig[31]=sig[63]=1;g.signature=ByteView(sig,64);CHECK(typedTaskManagementGrantDigest(g,MutableByteSpan(hw::expectedGrantDigest,32)));uint8_t bytes[182];ByteView out;CHECK(encodeTypedTaskManagementGrant(g,MutableByteSpan(bytes,182),out));return {out.data,out.data+out.size};}
 TaskManagementResult typedCommit(const TaskManagementChallenge& c,TaskGrantOperationTag tag,uint32_t floor=0){auto g=typedGrant(c,tag,floor);taskRequest(TaskWireOperation::Commit,ByteView(g.data(),g.size()));return result(c);}
 void typedInitialize(){hw::now+=60000;auto c=initializePrepare();auto r=typedCommit(c,TaskGrantOperationTag::Init);CHECK(r.kind==TaskManagementResultKind::Authority&&r.count==0&&r.tableRevision==0);hw::now+=6000;}
 TaskManagementChallenge secondCreate(uint32_t revision){TaskMutation m;m.requestId[0]=9;m.expectedRevision=revision;m.definition.enabled=false;m.definition.timing.durationMillis=1800000;m.definition.keyLength=5;memcpy(m.definition.key,"power",5);m.definition.valueLength=1;m.definition.value[0]=0xf4;uint8_t bytes[kTaskMutationPrepareMaxSize];ByteView body;CHECK(encodeTaskMutationPrepare(m,MutableByteSpan(bytes,sizeof(bytes)),body));return prepare(TaskWireOperation::Mutation,body);}
};
static void cloudV1(){
 Fixture f; // Actual Product supplies the sole real Session/Engine/Store/Adapter.
 auto& adapter=f.native.extension().adminBleTaskAdapter();TaskCommandSource source;source.transport=201;source.session=77;source.generation=1;source.role=TaskResultKey::DeviceKey;
 Esp32NvsAtomicBlobStore ib{{"instance"}},ab{{"bl_v2_access"}};DeviceInstanceIdStore store(ib);DeviceInstanceId id;CHECK(store.load(id));DeviceAccessStore access(ab);TaskRootSources roots;roots.deviceKey=&access;roots.controllers=&access;auto cred=credential();roots.adminControllerId=cred.id();roots.accessEpoch=1;
 uint8_t root[32],scope[16],request[16]={1};memset(scope,0x51,16);CHECK(taskAuthorityRootDigest(id,roots,MutableByteSpan(root,32)));TaskAuthorityChange change;change.deviceInstanceId=ByteView(id.bytes,16);change.taskScope=ByteView(scope,16);change.requestId=ByteView(request,16);change.currentRoot=ByteView(root,32);uint8_t bytes[kTaskAuthorityChangeMaxSize],output[197];ByteView body,response;CHECK(encodeTaskAuthorityChange(change,MutableByteSpan(bytes,sizeof(bytes)),body));hw::now+=60000;CHECK(adapter.receive(source,TaskCommand::Authority,body,MutableByteSpan(output,sizeof(output)),response));TaskManagementChallenge c;CHECK(decodeTaskManagementChallenge(response,c));auto grant=f.grant(c);CHECK(adapter.receive(source,TaskCommand::Commit,ByteView(grant.data(),grant.size()),MutableByteSpan(output,sizeof(output)),response));uint8_t key[32];for(size_t i=0;i<32;++i)key[i]=uint8_t(i+1);TaskManagementResult result;CHECK(verifyTaskManagementResult(response,c,TaskResultKey::DeviceKey,ByteView(key,32),result));CHECK(result.kind==TaskManagementResultKind::Authority);
 hw::now+=6000;TaskReadPrepare read;read.requestId[0]=7;uint8_t readBytes[kTaskReadPrepareMaxSize];CHECK(encodeTaskReadPrepare(read,MutableByteSpan(readBytes,sizeof(readBytes)),body));CHECK(adapter.receive(source,TaskCommand::Read,body,MutableByteSpan(output,sizeof(output)),response));CHECK(decodeTaskManagementChallenge(response,c));grant=f.grant(c);CHECK(adapter.receive(source,TaskCommand::Commit,ByteView(grant.data(),grant.size()),MutableByteSpan(output,sizeof(output)),response));CHECK(verifyTaskManagementResult(response,c,TaskResultKey::DeviceKey,ByteView(key,32),result));CHECK(result.kind==TaskManagementResultKind::Metadata);std::cout<<"actual same Adapter/Session Cloud role DeviceKey v1 authority + read confirmed\n";
}
#if BLINKER_ENABLE_ADMIN_BLE_TASK_TYPED_GRANTS
#include "app_wire.inc"
#endif
int main(int argc,char**argv){std::set_terminate([](){std::_Exit(95);});try{CHECK(argc==2);const std::string name=argv[1];
#if BLINKER_ENABLE_ADMIN_BLE_TASK_TYPED_GRANTS
 if(name=="app-wire"){seed();appWire();return 0;}
 if(name=="proof-50ms"||name=="proof-60ms"){seed();slowProofHandoff(name=="proof-50ms"?50:60);return 0;}
#endif
 CHECK(name=="codec"||name=="negotiation"||name=="task-cycle"||name=="wrong-tag"||name=="v1-downgrade"||name=="floor-low"||name=="floor-equal"||name=="pending-reply"||name=="pending-expired"||name=="root-replaced"||name=="poll-expired"||name=="native-disconnect"||name=="cloud-v1");
 if(name=="codec"){codec();return 0;}seed();if(name=="cloud-v1"){cloudV1();return 0;}
#if !BLINKER_ENABLE_ADMIN_BLE_TASK_TYPED_GRANTS
 CHECK(false); // Never silently accept unsupported selected names.
#else
 TypedFixture f;if(name=="negotiation"){f.hello(bbp2::FeatureAuthentication);f.authenticate();auto features=f.hello(bbp2::FeatureAuthentication|(1UL<<25)|(1UL<<27),true);CHECK(!(features&((1UL<<25)|(1UL<<27)|(1UL<<28))));const auto saved=hw::blobs;const auto calls=hw::signatureCalls;f.plainTask();CHECK(hw::blobs==saved&&hw::signatureCalls==calls);return 0;}
 f.negotiate();f.typedInitialize();
 if(name=="floor-low"||name=="floor-equal"){auto first=f.createPrepare();CHECK(f.typedCommit(first,TaskGrantOperationTag::Create).tableRevision==1);hw::now+=6000;auto c=f.secondCreate(1);auto g=f.typedGrant(c,TaskGrantOperationTag::Create,name=="floor-low"?2:1);const auto saved=hw::blobs;const auto calls=hw::signatureCalls;f.taskRequest(TaskWireOperation::Commit,ByteView(g.data(),g.size()));if(name=="floor-low"){CHECK(!f.hasTaskReply());CHECK(hw::blobs==saved&&hw::signatureCalls==calls);}else{CHECK(f.result(c).tableRevision==2);CHECK(hw::signatureCalls==calls+1);}return 0;}
 auto c=f.createPrepare();auto g=name=="v1-downgrade"?f.grant(c):f.typedGrant(c,name=="wrong-tag"?TaskGrantOperationTag::Record:TaskGrantOperationTag::Create);const auto old=hw::blobs;const auto calls=hw::signatureCalls;
 if(name=="wrong-tag"||name=="v1-downgrade"){f.taskRequest(TaskWireOperation::Commit,ByteView(g.data(),g.size()));CHECK(!f.hasTaskReply());CHECK(hw::blobs==old&&hw::signatureCalls==calls);return 0;}
 if(name=="task-cycle"){
  f.taskRequest(TaskWireOperation::Commit,ByteView(g.data(),g.size()));auto r=f.result(c);CHECK(r.kind==TaskManagementResultKind::Mutation&&r.count==1&&r.tableRevision==1&&!r.mutation.replayed);
  const auto saved=hw::blobs;const auto writes=hw::writes;const auto clears=hw::clears;const auto signatures=hw::signatureCalls;
  for(uint8_t step=0;step<2;++step){
   hw::now+=6000;TaskReadPrepare read;read.requestId[0]=uint8_t(10+step);
   if(step){read.expectedRevision=1;read.index=0;}
   uint8_t bytes[kTaskReadPrepareMaxSize];ByteView body;CHECK(encodeTaskReadPrepare(read,MutableByteSpan(bytes,sizeof(bytes)),body));
   const auto challenge=f.prepare(TaskWireOperation::Read,body);
   CHECK(constantTimeEqual(ByteView(challenge.requestId,16),ByteView(read.requestId,16)));
   // Same authenticated BLE session and real pending operation. typedCommit ->
   // inherited result checks AdminHMAC AND the separate DeviceKey proof MAC.
   const auto result=f.typedCommit(challenge,step?TaskGrantOperationTag::Record:TaskGrantOperationTag::Metadata);
   CHECK(result.kind==(step?TaskManagementResultKind::Record:TaskManagementResultKind::Metadata));
   CHECK(result.tableRevision==1&&result.count==1);
   if(step)CHECK(result.hasRecord&&result.index==0&&result.record.taskId==r.mutation.taskId);else CHECK(!result.hasRecord);
   CHECK(hw::blobs==saved&&hw::writes==writes&&hw::clears==clears&&hw::signatureCalls==signatures+step+1);
  }
  return 0;
 }
 hw::blockSend=true;f.taskRequest(TaskWireOperation::Commit,ByteView(g.data(),g.size()));const auto saved=hw::blobs;const auto writes=hw::writes;CHECK(hw::signatureCalls==calls+1);f.poll(20);CHECK(hw::blobs==saved&&hw::writes==writes&&hw::signatureCalls==calls+1);
 if(name=="pending-expired")hw::now+=1000;
 if(name=="root-replaced"){DeviceKey key;auto& holder=ObservedPlatform::instance->deviceKeys();CHECK(holder.load(key));key.bytes[0]^=0x55;CHECK(holder.replace(key));}
 if(name=="native-disconnect"){hw::advanceTime=true;hw::holdDisconnect=true;CHECK(Esp32NimBleLink::instance->disconnectSession(91).code()==ErrorCode::WouldBlock);f.product.end();f.poll(3);CHECK(hw::direct&&f.native.hasPendingStop());hw::holdDisconnect=false;f.poll(8);CHECK(!f.native.hasPendingStop()&&!hw::direct);CHECK(hw::blobs==saved);return 0;}
 bool fired=false;if(name=="poll-expired")hw::onLinkPoll=[&](){if(!fired){fired=true;hw::now+=1000;}};hw::blockSend=false;f.poll(30);hw::onLinkPoll=nullptr;if(name=="pending-reply"){CHECK(f.result(c).count==1);}else{CHECK(!f.hasTaskReply());if(name=="poll-expired")CHECK(fired);}CHECK(hw::blobs.at("bl_v2_tasks")==saved.at("bl_v2_tasks"));CHECK(hw::signatureCalls==calls+1);return 0;
#endif
 }catch(const std::exception& e){std::cerr<<e.what()<<"\n";return 1;}}
