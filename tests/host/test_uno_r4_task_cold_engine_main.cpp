#include <cstdlib>
#include <cstring>
#include <iostream>
#include "UnoR4TaskStorage.h"
#include "BlinkerV2/runtime/TaskEngine.h"
#include "support/TaskAuthorityFixture.h"
using namespace blinker;
#define CHECK(x) do { if (!(x)) { std::cerr << "line " << __LINE__ << ": " #x << '\n'; std::exit(1); } } while(0)
struct Env : ITaskEnvironment {
 uint32_t now=0; bool trusted=true; uint64_t utc=1790035200000ULL;
 void advance(uint32_t n){now+=n;utc+=n;}
 void observe(TaskObservation& o) override {o=TaskObservation();o.nowMillis=now;o.authority.binding=testAuthority();o.authority.state=TaskAuthorityState::Current;if(trusted){o.time.utcMillis=utc;o.time.sampleRevision=1;o.time.source=WallTimeSource::Server;o.time.state=WallClockState::Synchronized;}}
};
struct Target : ITaskTarget {unsigned calls=0;Result validate(const TaskSnapshotRecord&)override{return Result::success();}Result apply(const TaskSnapshotRecord&)override{++calls;return Result::success();}};
TaskWritePolicy policy(){TaskWritePolicy p;p.windowMillis=100;p.writesPerWindow=100;p.minimumStartMillis=10;p.maximumCommitMillis=2000;return p;}
struct Boot {
 RenesasUnoPreferencesBlobBank bank;RenesasUnoTaskSnapshotBlobStore<4> blob;uint8_t scratch[644]={};TaskSnapshotRecord records[4];TaskRuntimeSlot slots[4];TaskSnapshotStore store;TaskEngine engine;
 Boot(Env& e,Target& t):bank(),blob(bank),store(blob,MutableByteSpan(scratch,sizeof scratch)),engine(store,e,t,records,slots,4,policy()){CHECK(bank.begin());}
 ~Boot(){bank.end();}
 TaskSnapshotRecord at(){TaskSnapshotRecord r;CHECK(engine.recordAt(0,r));return r;}
 void mutate(TaskMutation r){TaskMutationReceipt receipt;CHECK(engine.mutateVerified(testAuthority(),r,receipt));}
};
TaskMutation create(){TaskMutation r;r.kind=TaskMutationKind::Create;r.requestId[0]=1;r.definition.enabled=true;r.definition.keyLength=5;std::memcpy(r.definition.key,"power",5);r.definition.valueLength=1;r.definition.value[0]=0xf5;r.definition.timing.durationMillis=1000;return r;}
TaskMutation start(){TaskMutation r;r.kind=TaskMutationKind::Start;r.requestId[0]=2;r.expectedRevision=1;r.taskId=1;return r;}
void interruptedCountdown(){
 fake_preferences::reset();Env e;Target t;
 {Boot b(e,t);CHECK(b.engine.begin().code()==ErrorCode::NotFound);CHECK(b.engine.initializeVerified(testAuthority()).code()==ErrorCode::WouldBlock);e.advance(100);CHECK(b.engine.initializeVerified(testAuthority()));b.mutate(create());b.mutate(start());e.advance(400);CHECK(b.at().progress==TaskProgress::CountdownArmed);CHECK(t.calls==0);}
 fake_preferences::reboot();e.now=0;e.trusted=false;
 {Boot b(e,t);CHECK(b.engine.begin());CHECK(b.at().progress==TaskProgress::Interrupted);TaskPollReport r;e.advance(10000);CHECK(b.engine.poll(r));CHECK(!r.callbackInvoked);CHECK(t.calls==0);CHECK(b.at().progress==TaskProgress::Interrupted);e.trusted=true;e.advance(10000);CHECK(b.engine.poll(r));CHECK(!r.callbackInvoked);CHECK(t.calls==0);CHECK(b.at().progress==TaskProgress::Interrupted);}

}

void claimedNeverReplays(){
 fake_preferences::reset();Env e;Target t;
 {Boot b(e,t);CHECK(b.engine.begin().code()==ErrorCode::NotFound);CHECK(b.engine.initializeVerified(testAuthority()).code()==ErrorCode::WouldBlock);e.advance(100);CHECK(b.engine.initializeVerified(testAuthority()));b.mutate(create());b.mutate(start());TaskSnapshotHeader h;TaskSnapshotRecord records[4];size_t count=0;CHECK(b.store.load(h,records,4,count));CHECK(count==1);records[0].progress=TaskProgress::Claimed;CHECK(b.store.replace(h,records,count));}
 // Unknown outcome must stay non-replayable across repeated loss/reacquisition of time.
 for(bool trusted : {false,true}){
  fake_preferences::reboot();e.now=0;e.trusted=trusted;
  {Boot b(e,t);CHECK(b.engine.begin());CHECK(b.at().progress==TaskProgress::Claimed);e.advance(10000);TaskPollReport report;CHECK(b.engine.poll(report));CHECK(!report.callbackInvoked);CHECK(t.calls==0);CHECK(b.at().progress==TaskProgress::Claimed);}
 }

}
void uncertainCreateColdRecovery(){
 for(bool applied : {false,true}){
  fake_preferences::reset();Env e;Target t;
  {Boot b(e,t);CHECK(b.engine.begin().code()==ErrorCode::NotFound);CHECK(b.engine.initializeVerified(testAuthority()).code()==ErrorCode::WouldBlock);e.advance(100);CHECK(b.engine.initializeVerified(testAuthority()));fake_preferences::failNext(applied?fake_preferences::ApplyButReportFailure:fake_preferences::RejectNextPut);TaskMutationReceipt receipt;CHECK(!b.engine.mutateVerified(testAuthority(),create(),receipt));CHECK(renesasUnoModemOwner().quarantined());CHECK(t.calls==0);}
  fake_preferences::reboot();e.now=0;
  {Boot b(e,t);CHECK(b.engine.begin());CHECK(b.engine.count()==(applied?1U:0U));e.advance(10000);TaskPollReport report;CHECK(b.engine.poll(report));CHECK(!report.callbackInvoked);CHECK(t.calls==0);}
 }
}
void completedCountdownNeverRearms(){
 fake_preferences::reset();Env e;Target t;
 {Boot b(e,t);CHECK(b.engine.begin().code()==ErrorCode::NotFound);CHECK(b.engine.initializeVerified(testAuthority()).code()==ErrorCode::WouldBlock);e.advance(100);CHECK(b.engine.initializeVerified(testAuthority()));b.mutate(create());b.mutate(start());e.advance(1000);TaskPollReport report;CHECK(b.engine.poll(report));CHECK(report.callbackInvoked);CHECK(t.calls==1);CHECK(b.at().progress==TaskProgress::Completed);}
 for(bool trusted : {false,true,false}){
  fake_preferences::reboot();e.now=0;e.trusted=trusted;
  {Boot b(e,t);CHECK(b.engine.begin());CHECK(b.at().progress==TaskProgress::Completed);e.advance(10000);TaskPollReport report;CHECK(b.engine.poll(report));CHECK(!report.callbackInvoked);CHECK(t.calls==1);CHECK(b.at().progress==TaskProgress::Completed);}
 }
}
int main(){interruptedCountdown();claimedNeverReplays();uncertainCreateColdRecovery();completedCountdownNeverRearms();std::cout<<"UNO real journal/codec/engine cold recovery: interrupted countdown, claimed no replay, before/after-commit failure\n";}
