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
 Boot(Env& e,Target& t,const TaskWritePolicy& writes=policy()):bank(),blob(bank),store(blob,MutableByteSpan(scratch,sizeof scratch)),engine(store,e,t,records,slots,4,writes){CHECK(bank.begin());}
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
// Use the supported four-slot WiFi policy. A cold boot does not refill the
// write bucket and the device must never infer wall-clock time from uptime.
TaskWritePolicy r4Policy() {
    TaskWritePolicy p;
    p.windowMillis = 60000U;
    p.writesPerWindow = 10U;
    p.minimumStartMillis = 30000U;
    p.maximumCommitMillis = 1000U;
    return p;
}

void initializeR4(Boot& b, Env& e) {
    CHECK(b.engine.begin().code() == ErrorCode::NotFound);
    CHECK(b.engine.initializeVerified(testAuthority()).code() == ErrorCode::WouldBlock);
    e.advance(60000U);
    CHECK(b.engine.initializeVerified(testAuthority()));
}

void calendarColdRecovery() {
    for (bool timeRestoredBeforeDue : {false, true}) {
        fake_preferences::reset();
        Env e;
        Target target;
        const uint64_t due = e.utc + 180000U;
        {
            Boot b(e, target, r4Policy());
            initializeR4(b, e);
            TaskMutation request = create();
            request.definition.timing = TaskTiming();
            request.definition.timing.kind = TaskTimingKind::UtcOnce;
            request.definition.timing.utcMillis = due;
            b.mutate(request);
        }
        fake_preferences::reboot();
        e.now = 0;
        e.trusted = false;
        {
            Boot b(e, target, r4Policy());
            CHECK(b.engine.begin());
            CHECK(b.engine.count() == 1U && b.at().timing.utcMillis == due);
            TaskPollReport report;
            e.advance(60000U);
            CHECK(b.engine.poll(report) && !report.callbackInvoked);
            e.trusted = timeRestoredBeforeDue;
            CHECK(b.engine.poll(report) && !report.callbackInvoked);
            e.advance(60000U);
            CHECK(e.utc == due && b.engine.poll(report));
            CHECK(report.callbackInvoked == timeRestoredBeforeDue);
            CHECK(target.calls == (timeRestoredBeforeDue ? 1U : 0U));
            if (timeRestoredBeforeDue) {
                CHECK(b.at().progress == TaskProgress::Completed);
                CHECK(b.at().consumedUtcMillis == due);
            }
        }
        // A synchronized boot after the deadline must neither replay a
        // completed action nor backfill a deadline missed without UTC.
        fake_preferences::reboot();
        e.now = 0;
        e.trusted = true;
        e.advance(10000U);
        {
            Boot b(e, target, r4Policy());
            CHECK(b.engine.begin());
            e.advance(60000U);
            TaskPollReport report;
            CHECK(b.engine.poll(report) && !report.callbackInvoked);
            CHECK(target.calls == (timeRestoredBeforeDue ? 1U : 0U));
        }
    }
}

void fourSlotsSurviveClockCorrection() {
    fake_preferences::reset();
    Env e;
    Target target;
    const uint64_t due = e.utc + 180000U; // 00:03 UTC
    {
        Boot b(e, target, r4Policy());
        initializeR4(b, e);
        for (uint8_t i = 0; i < 4; ++i) {
            TaskMutation request = create();
            request.requestId[0] = i + 1U;
            request.expectedRevision = i;
            auto& timing = request.definition.timing;
            timing = TaskTiming();
            if (i == 0) {
                timing.kind = TaskTimingKind::Weekly;
                timing.minuteOfDay = 3U;
                timing.weekdays = 0x7FU;
            } else {
                timing.kind = TaskTimingKind::UtcOnce;
                timing.utcMillis = due + i * 1000U;
            }
            b.mutate(request);
        }
    }
    for (bool corrected : {false, true}) {
        fake_preferences::reboot();
        e.now = 0;
        if (corrected) e.utc = due - 120000U;
        Boot b(e, target, r4Policy());
        CHECK(b.engine.begin() && b.engine.count() == 4U);
        TaskPollReport report;
        for (unsigned i = 0; i < 4; ++i) {
            e.advance(i == 0 ? 120000U : 1000U);
            CHECK(b.engine.poll(report) && report.callbackInvoked == !corrected);
            TaskSnapshotRecord record;
            CHECK(b.engine.recordAt(i, record));
            CHECK(record.consumedUtcMillis == e.utc);
        }
        CHECK(target.calls == 4U);
        if (corrected) {
            e.advance(86400000U - 3000U);
            CHECK(b.engine.poll(report) && report.callbackInvoked);
            CHECK(target.calls == 5U && b.at().consumedUtcMillis == e.utc);
        }
    }
}

struct CompletionFault : Target {
    fake_preferences::PutMode mode;
    explicit CompletionFault(fake_preferences::PutMode value) : mode(value) {}
    Result apply(const TaskSnapshotRecord& record) override {
        // The claim is already durable. Interrupt the completion write only.
        fake_preferences::failNext(mode);
        return Target::apply(record);
    }
};

void uncertainCompletionNeverReplays() {
    for (bool applied : {false, true}) {
        fake_preferences::reset();
        Env e;
        CompletionFault target(applied ? fake_preferences::ApplyButReportFailure : fake_preferences::RejectNextPut);
        {
            Boot b(e, target, r4Policy());
            initializeR4(b, e);
            TaskMutation request = create();
            request.definition.timing.durationMillis = 30000U;
            b.mutate(request);
            b.mutate(start());
            e.advance(30000U);
            TaskPollReport report;
            CHECK(!b.engine.poll(report) && report.callbackInvoked);
            CHECK(renesasUnoModemOwner().quarantined() && target.calls == 1U);
        }
        for (bool trusted : {false, true}) {
            fake_preferences::reboot();
            e.now = 0;
            e.trusted = trusted;
            Boot b(e, target, r4Policy());
            CHECK(b.engine.begin());
            CHECK(b.at().progress == (applied ? TaskProgress::Completed : TaskProgress::Claimed));
            e.advance(60000U);
            TaskPollReport report;
            CHECK(b.engine.poll(report) && !report.callbackInvoked && target.calls == 1U);
        }
    }
}

int main() {
    interruptedCountdown();
    claimedNeverReplays();
    uncertainCreateColdRecovery();
    completedCountdownNeverRearms();
    calendarColdRecovery();
    fourSlotsSurviveClockCorrection();
    uncertainCompletionNeverReplays();
    std::cout << "UNO journal/codec/engine cold recovery: countdown, UTC, claim and uncertain writes\n";
}
