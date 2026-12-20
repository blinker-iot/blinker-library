#include <cstdlib>
#include <cstring>
#include <iostream>
#include "UnoR4TaskStorage.h"
#include "BlinkerV2/runtime/TaskEngine.h"
#include "support/TaskAuthorityFixture.h"
#include "BlinkerV2/api/Product.h"
#include "BlinkerV2/api/TaskProductLifecycle.h"
#include "BlinkerV2/runtime/TaskTimeEnvironment.h"
#include "BlinkerV2/runtime/TimeSyncService.h"
#include "BlinkerV2/arduino/platform/TaskModule.h"
#include <functional>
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

// Real Product, task engine, UNO journal and time service. The host supplies
// Preferences, connectivity, authority, the monotonic tick and the time reply.
namespace delayed_uno_product {
struct Tick : IClock {
    uint32_t now = 0;
    uint32_t monotonicMillis() const override { return now; }
    bool unixTime(uint64_t& out) const override {
        out = 0;
        return false;
    }
};

struct Random : IRandom {
    Result fill(MutableByteSpan out) override {
        std::memset(out.data, 7, out.size);
        return Result::success();
    }
};

struct Transport : IProductLifecycle {
    IClock& tick;
    IRandom& random;
    TaskTimeEnvironment& environment;
    std::function<void()> deliverNetworkState;

    Transport(IClock& clock, IRandom& rng, TaskTimeEnvironment& env)
        : tick(clock), random(rng), environment(env) {}

    Result attach(Client& client) override { return client.setMonotonicClock(&tick); }

    // Match WiFiProduct: bind the task environment, then let Client configure
    // the same time service during Product::begin().
    Result attachTime(Client& client, ITimeSync& service) override {
        const Result attached = environment.attach(service);
        return attached ? client.setTimeSync(service, tick, random) : attached;
    }

    Result start() override { return Result::success(); }
    void poll(uint32_t) override { deliverNetworkState(); }
    void stop() override {}
    ProductLifecycleStatus status() const override { return ProductLifecycleStatus(); }
    ProductCapabilities capabilities() const override { return ProductCapabilities(); }
};

struct Fixture {
    typedef integration::official_detail::TaskModule<4> Module;
    Tick tick;
    Random random;
    TimeSyncService time;
    bool network = false;
    bool authorized = false;
    unsigned calls = 0U;
    static Fixture* active;
    TaskTimeEnvironment environment;
    PropertySpec<bool> spec;
    Property<bool> power;
    DeviceSchema<Property<bool>> schema;
    Device device;
    TaskPropertyBinding bindings[1];
    TaskPropertyTarget target;
    RenesasUnoPreferencesBlobBank bank;
    RenesasUnoTaskSnapshotBlobStore<4> blob;
    Module module;
    Transport transport;
    TaskProductLifecycle<Module> lifecycle;
    Product product;

    static void scope(void* context, TaskAuthorityObservation& out) {
        const Fixture& f = *static_cast<Fixture*>(context);
        out = TaskAuthorityObservation();
        if (f.network && f.authorized) {
            out.binding = testAuthority();
            out.state = TaskAuthorityState::Current;
        }
    }

    static void writePower(bool value) {
        CHECK(active && value);
        ++active->calls;
        CHECK(active->power.report(value));
    }

    Fixture()
        : environment(&scope, this), spec("power", readWrite()), power(spec),
          schema(power), device(schema), bindings{TaskPropertyBinding(power)},
          target(bindings, 1U), bank(), blob(bank, r4Policy().maximumCommitMillis),
          module(blob, environment, target, r4Policy()), transport(tick, random, environment),
          lifecycle(transport, module, target), product(device, lifecycle) {
        CHECK(!active);
        active = this;
        CHECK(bank.begin());
        CHECK(power.onWrite(&writePower));
        transport.deliverNetworkState = [this]() { lifecycle.setTaskReady(network); };
        lifecycle.setTaskReady(false);
        CHECK(product.begin(&time));
    }

    ~Fixture() {
        product.end();
        bank.end();
        active = nullptr;
    }

    void poll() { product.run(1000U); }

    TaskSnapshotRecord at(size_t index) {
        TaskSnapshotRecord out;
        CHECK(module.engine().recordAt(index, out));
        return out;
    }

    void synchronize(uint64_t utc) {
        TimeSyncPeer peer;
        peer.authenticated = true;
        peer.permissions = kAuthorizationPermissionControl;
        peer.features = bbp2::FeatureTimeSync;
        peer.source = WallTimeSource::Server;
        peer.sessionId = 1;
        uint8_t request[32], reply[32];
        size_t n = 0;
        CHECK(time.request(peer, 1, MutableByteSpan(request, sizeof request), n));
        bbp2::TimeResponseView sample;
        CHECK(bbp2::decodeTimeRequest(ByteView(request, n), sample.nonce));
        sample.utcAtReplyMillis = utc;
        sample.uncertaintyMillis = 100;
        CHECK(bbp2::encodeTimeResponse(sample, MutableByteSpan(reply, sizeof reply), n));
        bbp2::FrameView frame;
        frame.header.kind = static_cast<uint8_t>(bbp2::MessageKind::TimeResponse);
        frame.header.sequence = 1;
        frame.header.flags = bbp2::FlagIsResponse;
        frame.body = ByteView(reply, n);
        CHECK(time.receive(peer, frame));
    }
};

Fixture* Fixture::active = nullptr;

void seedJournal(Env& e, uint64_t due) {
    Target target;
    Boot seed(e, target, r4Policy());
    initializeR4(seed, e);

    TaskMutation first = create();
    first.definition.timing.durationMillis = 30000U;
    seed.mutate(first);
    e.advance(60000U);
    seed.mutate(start());

    TaskMutation second = first;
    second.requestId[0] = 3;
    second.expectedRevision = 2;
    e.advance(60000U);
    seed.mutate(second);
    TaskMutation arm = start();
    arm.requestId[0] = 4;
    arm.taskId = 2;
    arm.expectedRevision = 3;
    e.advance(60000U);
    seed.mutate(arm);

    TaskMutation calendar = create();
    calendar.requestId[0] = 5;
    calendar.expectedRevision = 4;
    calendar.definition.timing = TaskTiming();
    calendar.definition.timing.kind = TaskTimingKind::UtcOnce;
    calendar.definition.timing.utcMillis = due;
    e.advance(60000U);
    seed.mutate(calendar);

    // Model a reset after claiming the second countdown, before its outcome
    // was journaled. The first countdown is still armed in durable storage.
    TaskSnapshotHeader header;
    TaskSnapshotRecord records[4];
    size_t count = 0;
    CHECK(seed.store.load(header, records, 4, count));
    CHECK(count == 3U && target.calls == 0U);
    CHECK(records[0].progress == TaskProgress::CountdownArmed);
    CHECK(records[1].progress == TaskProgress::CountdownArmed);
    records[1].progress = TaskProgress::Claimed;
    CHECK(seed.store.replace(header, records, count));
}

void run() {
    fake_preferences::reset();
    Env e;
    const uint64_t due = e.utc + 600000U;
    seedJournal(e, due);
    fake_preferences::reboot();
    Fixture f;

    // A network handoff during transport.poll admits tasks on the next poll.
    f.poll();
    CHECK(f.module.engine().state() == TaskEngineState::Uninitialized && !f.calls);
    f.network = true;
    f.poll();
    CHECK(f.module.engine().state() == TaskEngineState::Uninitialized && !f.calls);
    f.poll();
    CHECK(f.module.engine().state() == TaskEngineState::AwaitingAuthority && !f.calls);

    f.authorized = true;
    f.tick.now += 60000U;
    f.poll();
    CHECK(f.module.engine().state() == TaskEngineState::Ready && !f.calls);
    CHECK(f.at(0).progress == TaskProgress::Interrupted);
    CHECK(f.at(1).progress == TaskProgress::Claimed);
    CHECK(f.at(2).consumedUtcMillis == 0U);
    TaskObservation observation;
    f.environment.observe(observation);
    CHECK(observation.time.state == WallClockState::Unsynchronized);

    f.synchronize(due - 1000U);
    f.poll();
    CHECK(!f.calls);
    f.tick.now += 999U;
    f.poll();
    f.environment.observe(observation);
    CHECK(observation.time.state == WallClockState::Synchronized);
    CHECK(observation.time.utcMillis == due - 1U);
    CHECK(!f.calls && f.at(2).consumedUtcMillis == 0U);
    ++f.tick.now;
    f.poll();
    CHECK(f.calls == 1U);
    CHECK(f.at(2).progress == TaskProgress::Completed);
    CHECK(f.at(2).consumedUtcMillis == due);

    f.tick.now += 1000U;
    f.poll();
    f.poll();
    CHECK(f.calls == 1U);
    CHECK(f.at(0).progress == TaskProgress::Interrupted);
    CHECK(f.at(1).progress == TaskProgress::Claimed);
    std::cout << "UNO lifecycle: delayed network and authority, interrupted countdown, "
                 "retained claim, synchronized calendar without replay\n";
}
} // namespace delayed_uno_product

int main() {
    delayed_uno_product::run();
    interruptedCountdown();
    claimedNeverReplays();
    uncertainCreateColdRecovery();
    completedCountdownNeverRearms();
    calendarColdRecovery();
    fourSlotsSurviveClockCorrection();
    uncertainCompletionNeverReplays();
    std::cout << "UNO journal/codec/engine cold recovery: countdown, UTC, claim and uncertain writes\n";
}
