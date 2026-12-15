#include <BlinkerV2/arduino/ports/esp8266/Esp8266TaskStorage.h>
#include <BlinkerV2/arduino/platform/esp8266/Esp8266TaskModule.h>
#include "../../host/support/TaskAuthorityFixture.h"
#include <vector>
#include <cstring>
#include <iostream>
#include <stdexcept>
using namespace blinker;
#define CHECK(x) do{if(!(x))throw std::runtime_error(#x);}while(false)
struct Flash:IEsp8266TaskFlash{
 std::vector<uint8_t> bytes;int cut=-1,eraseCut=-1;bool readFailure=false;unsigned writes=0;Flash():bytes(16384,255){}
 Result read(uint32_t at,MutableByteSpan out)override{if(readFailure)return Result::failure(ErrorCode::InternalError);CHECK(at%4==0&&out.size%4==0&&reinterpret_cast<uintptr_t>(out.data)%4==0);CHECK(at+out.size<=bytes.size());std::memcpy(out.data,bytes.data()+at,out.size);return Result::success();}
 Result eraseSector(uint32_t at)override{CHECK(at==4096||at==8192);const size_t n=eraseCut<0?4096:size_t(eraseCut);std::memset(bytes.data()+at,255,n);return n==4096?Result::success():Result::failure(ErrorCode::InternalError);}
 Result write(uint32_t at,ByteView in)override{CHECK(at%4==0&&in.size%4==0&&reinterpret_cast<uintptr_t>(in.data)%4==0);++writes;const size_t n=cut<0?in.size:std::min(in.size,size_t(cut));std::memcpy(bytes.data()+at,in.data,n);return n==in.size?Result::success():Result::failure(ErrorCode::InternalError);}
};
struct Environment:ITaskEnvironment{uint32_t now=0;void observe(TaskObservation& o)override{o=TaskObservation();o.nowMillis=now;o.authority.binding=testAuthority();o.authority.state=TaskAuthorityState::Current;o.time.utcMillis=1790035200000ULL+now;o.time.sampleRevision=1;o.time.source=WallTimeSource::Server;o.time.state=WallClockState::Synchronized;}};
struct Target:ITaskTarget{unsigned calls=0;Result validate(const TaskSnapshotRecord&)override{return Result::success();}Result apply(const TaskSnapshotRecord&)override{++calls;return Result::success();}};
static void moduleRoundtrip(){
 Flash flash;Esp8266TaskReferenceLayout layout(4096,8192,16384,true);Environment environment;Target target;
 TaskWritePolicy policy;policy.windowMillis=60000;policy.writesPerWindow=10;policy.minimumStartMillis=30000;policy.maximumCommitMillis=100;
 {Esp8266TaskSnapshotBlobStore blob(flash,layout);integration::official_detail::Esp8266TaskModule<4> module(environment,target,policy,blob);CHECK(module.begin().code()==ErrorCode::NotConfigured);CHECK(module.begin().code()==ErrorCode::AlreadyExists);CHECK(flash.writes==0);}
 {Esp8266TaskSnapshotBlobStore blob(flash,layout);CHECK(blob.initializeErasedReferenceMedia());integration::official_detail::Esp8266TaskModule<4> module(environment,target,policy,blob);
 CHECK(module.begin().code()==ErrorCode::NotFound);environment.now=60000;CHECK(module.engine().initializeVerified(testAuthority()));TaskMutationReceipt receipt;
 for(unsigned i=0;i<4;++i){TaskMutation request;request.kind=TaskMutationKind::Create;request.expectedRevision=i;request.requestId[0]=uint8_t(i+1);request.definition.timing.durationMillis=60000;request.definition.key[0]='p';request.definition.keyLength=1;request.definition.value[0]=0xf4;request.definition.valueLength=1;CHECK(module.engine().mutateVerified(testAuthority(),request,receipt));}
 CHECK(module.engine().count()==4);const auto writes=flash.writes;TaskMutation foreign;foreign.requestId[0]=9;CHECK(!module.engine().mutateVerified(otherAuthority(),foreign,receipt));CHECK(flash.writes==writes);}
 {Esp8266TaskSnapshotBlobStore blob(flash,layout);integration::official_detail::Esp8266TaskModule<4> module(environment,target,policy,blob);CHECK(module.begin());CHECK(module.engine().count()==4);TaskSnapshotRecord record;CHECK(module.engine().recordAt(3,record));CHECK(record.taskId==4&&!record.enabled);CHECK(module.begin().code()==ErrorCode::AlreadyExists);CHECK(!module.initialCloudKeyCommitActive());CHECK(!module.taskStorageFailed());CHECK(target.calls==0);}
}
int main(){try{Flash flash;Esp8266TaskReferenceLayout layout(4096,8192,16384,true);uint8_t before[32],after[32],out[644];std::memset(before,7,32);std::memset(after,9,32);size_t n=0;
 Esp8266TaskSnapshotBlobStore first(flash,layout);CHECK(first.load(MutableByteSpan(out,sizeof out),n).code()==ErrorCode::NotConfigured);CHECK(!first.replace(ByteView(before,32)));CHECK(!first.clear());CHECK(flash.writes==0);CHECK(first.initializeErasedReferenceMedia());
 const auto admittedEmpty=flash.bytes;
 for(int cut=0;cut<664;++cut){Flash media;media.cut=cut;Esp8266TaskSnapshotBlobStore admission(media,layout);CHECK(!admission.initializeErasedReferenceMedia());Esp8266TaskSnapshotBlobStore reopened(media,layout);const Result loaded=reopened.load(MutableByteSpan(out,sizeof out),n);CHECK(loaded.code()==ErrorCode::NotConfigured||loaded.code()==ErrorCode::InvalidEncoding||loaded.code()==ErrorCode::NotFound);CHECK(!reopened.replace(ByteView(before,32))||loaded.code()==ErrorCode::NotFound);}
 for(int clear=0;clear<2;++clear)for(int cut=0;cut<664;++cut){flash.bytes=admittedEmpty;flash.cut=cut;Esp8266TaskSnapshotBlobStore attempt(flash,layout);CHECK(!(clear?attempt.clear():attempt.replace(ByteView(before,32))));Esp8266TaskSnapshotBlobStore reopened(flash,layout);const Result loaded=reopened.load(MutableByteSpan(out,sizeof out),n);CHECK(loaded.code()==ErrorCode::NotFound||(loaded&&n==32&&out[0]==7));}
 flash.bytes=admittedEmpty;flash.cut=-1;CHECK(first.replace(ByteView(before,32)));CHECK(first.load(MutableByteSpan(out,sizeof out),n));CHECK(n==32&&out[0]==7);
 const auto baseline=flash.bytes;
 for(int clear=0;clear<2;++clear)for(int cut=0;cut<4096;++cut){flash.bytes=baseline;flash.eraseCut=cut;Esp8266TaskSnapshotBlobStore attempt(flash,layout);CHECK(!(clear?attempt.clear():attempt.replace(ByteView(after,32))));CHECK(!attempt.load(MutableByteSpan(out,sizeof out),n));Esp8266TaskSnapshotBlobStore reopened(flash,layout);CHECK(reopened.load(MutableByteSpan(out,sizeof out),n));CHECK(n==32&&out[0]==7);}
 flash.eraseCut=-1;
 for(int cut=0;cut<664;++cut){flash.bytes=baseline;flash.cut=cut;Esp8266TaskSnapshotBlobStore attempt(flash,layout);CHECK(!attempt.replace(ByteView(after,32)));CHECK(!attempt.load(MutableByteSpan(out,sizeof out),n));
  Esp8266TaskSnapshotBlobStore reopened(flash,layout);CHECK(reopened.load(MutableByteSpan(out,sizeof out),n));CHECK(n==32&&(out[0]==7||out[0]==9));}
 flash.cut=-1;flash.bytes=baseline;Esp8266TaskSnapshotBlobStore next(flash,layout);CHECK(next.replace(ByteView(after,32)));CHECK(next.clear());Esp8266TaskSnapshotBlobStore reboot(flash,layout);CHECK(reboot.load(MutableByteSpan(out,sizeof out),n).code()==ErrorCode::NotFound);
 CHECK(std::memcmp(flash.bytes.data(),baseline.data(),4096)==0);CHECK(std::memcmp(flash.bytes.data()+12288,baseline.data()+12288,4096)==0);
 Esp8266TaskSnapshotBlobStore absent(flash,Esp8266TaskReferenceLayout(4096,8192,16384,false));const auto w=flash.writes;CHECK(!absent.replace(ByteView(before,32)));CHECK(w==flash.writes);
 moduleRoundtrip();std::cout<<"actual ESP8266 reference storage: 664 cut positions, reopen, tombstone, reservation, outside regions and real TaskModule4 authority/restart PASS\n";return 0;
 }catch(const std::exception&e){std::cerr<<e.what()<<"\n";return 1;}}
