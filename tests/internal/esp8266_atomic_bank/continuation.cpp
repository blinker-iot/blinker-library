#include "../../arduino/Esp8266CommissionedTasks/AdmitBlankTasks.h"
#include <BlinkerV2/arduino/ports/esp8266/Esp8266AtomicBlobBank.h>
#include <BlinkerV2/arduino/platform/esp8266/Esp8266TaskModule.h>
#include "../../host/support/TaskAuthorityFixture.h"
#include <cstdlib>
#include <iostream>
#include <vector>

#define CHECK(x) do { if (!(x)) { std::cerr << "line " << __LINE__ << ": " #x << '\n'; std::exit(1); } } while (0)
namespace {
using namespace blinker;
using namespace continuation;
constexpr uint32_t base = 0x3f5000, capacity = 0x400000;
const Esp8266TaskReferenceLayout layout(0x3f8000, 0x3f9000, capacity, true);
const Esp8266AtomicBankLayout v1 = {
    0x3f6000, 0x3f7000, capacity, true,
    {{0, 0x200000}, {0, 0x200000}, {0x3f8000, 0x3fa000},
     {0x200000, 0x3f6000}, {0x3fb000, 0x3fc000}, {0x3fc000, capacity}}
};

// Sparse NOR covering the final FS block, bank, Tasks, gap, EEPROM and SDK.
struct Flash : IEsp8266TaskFlash {
    std::vector<uint8_t> data = std::vector<uint8_t>(capacity - base, 0xff);
    unsigned operations = 0, cut = 0;
    size_t prefix = 0;
    uint32_t fail = capacity;
    Flash() {
        data[4095] = 0;
        for (uint32_t at = 0x3fa000; at < capacity; at += 4096) data[at - base] = 0x52;
    }
    size_t index(uint32_t at) {
        CHECK(at >= v1.slot0 && at <= layout.slot1 && !(at % 4096));
        return at - base;
    }
    Result read(uint32_t at, MutableByteSpan out) override {
        CHECK(out.size <= 4096 && out.size % 4 == 0 && uintptr_t(out.data) % 4 == 0);
        if (at <= fail && fail < at + out.size) return Result::failure(ErrorCode::InternalError);
        memcpy(out.data, data.data() + index(at), out.size);
        return Result::success();
    }
    Result eraseSector(uint32_t at) override {
        const bool stop = ++operations == cut;
        memset(data.data() + index(at), 255, stop ? prefix : 4096);
        return stop ? Result::failure(ErrorCode::InternalError) : Result::success();
    }
    Result write(uint32_t at, ByteView bytes) override {
        const bool stop = ++operations == cut;
        const size_t count = stop ? prefix : bytes.size;
        CHECK(count <= bytes.size && bytes.size <= 4096);
        auto* to = data.data() + index(at);
        for (size_t i = 0; i < count; ++i) to[i] &= bytes.data[i];
        return stop ? Result::failure(ErrorCode::InternalError) : Result::success();
    }
    void outsideUnchanged(const Flash& old) const {
        const size_t end = layout.slot1 + 4096 - base;
        CHECK(!memcmp(data.data(), old.data.data(), layout.slot0 - base));
        CHECK(!memcmp(data.data() + end, old.data.data() + end, data.size() - end));
    }
};
struct FixtureInstance : IRandom {
    Result fill(MutableByteSpan out) override {
        CHECK(out.size == 16);
        memcpy(out.data, testAuthority().deviceInstanceId, 16);
        return Result::success();
    }
};
struct Bank {
    Esp8266AtomicBank raw;
    Esp8266AtomicBlobBank views;
    Bank(Flash& f) : raw(f, v1), views(raw) {}
};

void makeV1(Flash& f) {
    FixtureInstance random;
    Bank bank(f);
    WifiNetworkConfig config;
    config.ssid = ByteView(reinterpret_cast<const uint8_t*>("fixture-first"), 13);
    config.credential = ByteView(reinterpret_cast<const uint8_t*>("synthetic-first"), 15);
    config.authentication = WifiAuthentication::Wpa2Personal;
    CHECK(bank.raw.initializeErasedReferenceMedia() && bank.views.installVerifiedFirstNetwork(random, config));
    f.operations = 0;
}

void recoverNetwork(Flash& f) {
    const auto before = f.operations;
    Bank bank(f);
    WifiCredentialProfile profile;
    CHECK(existingNetwork(bank.views, testAuthority().deviceInstanceId, profile));
    CHECK(profile.generation == 1 && profile.ssidLength == 13 && !memcmp(profile.ssid, "fixture-first", 13));
    WifiCredentialStoreConfig config;
    config.allowPlainFlash = true;
    WifiCredentialStore wifi(bank.views.wifiSelectorBlob(), bank.views.wifiSlot0Blob(), bank.views.wifiSlot1Blob(), config);
    CHECK(wifi.begin() && wifi.commit(profile.networkConfig())); // same path as the manual WiFi Product
    wifi.end();
    auto foreign = testAuthority();
    foreign.deviceInstanceId[15] ^= 1;
    CHECK(!existingNetwork(bank.views, foreign.deviceInstanceId, profile));
    CHECK(!profile.ssidLength && !profile.credentialLength && f.operations == before);
}
bool admission(Flash& f, bool approved = true, Esp8266TaskReferenceLayout slots = layout) {
    Bank bank(f);
    FirstTaskAdmission operation;
    const bool ok = operation.admitOnce(approved, bank.views, testAuthority().deviceInstanceId, f, slots);
    CHECK(!operation.admitOnce(approved, bank.views, testAuthority().deviceInstanceId, f, slots));
    return ok;
}

void interrupted(const Flash& original) {
    unsigned cases = 0;
    for (unsigned op : {1U, 2U}) {
        const size_t limit = op == 1 ? 4096 : Media::recordSize;
        for (size_t n = 0; n <= limit; ++n) {
            Flash f = original;
            f.cut = op;
            f.prefix = n;
            CHECK(!admission(f));
            CHECK(f.operations == op);
            f.outsideUnchanged(original);
            recoverNetwork(f);
            // Only a complete CRC-protected admission enables the business
            // path after a cold reboot. No recovery code writes the new slot.
            CHECK(ownedTasks(f, layout, testAuthority()) == (op == 2 && n >= 20));
            CHECK(f.operations == op);
            ++cases;
        }
    }
    std::cout << "ESP8266 V1 -> Tasks: " << cases << " admission interruptions PASS\n";
}

void preserveUnknown(Flash f) {
    const Flash original = f;
    CHECK(!admission(f, false));
    auto wrong = layout;
    wrong.slot0 = v1.slot1;
    CHECK(!admission(f, true, wrong) && !ownedTasks(f, wrong, testAuthority()));
    wrong = layout;
    wrong.slot1 = 0x3fb000;
    CHECK(!admission(f, true, wrong));
    CHECK(!f.operations && f.data == original.data);
    for (uint32_t address : {layout.slot0, layout.slot1}) {
        for (uint32_t offset : {0U, uint32_t(Media::recordSize), 4095U}) {
            f.data[address - base + offset] = 0;
            const auto bytes = f.data;
            CHECK(!admission(f) && !ownedTasks(f, layout, testAuthority()));
            CHECK(!f.operations && bytes == f.data);
            f = original;
            f.fail = address + offset;
            CHECK(!admission(f) && !ownedTasks(f, layout, testAuthority()));
            CHECK(!f.operations && f.data == original.data);
            f = original;
        }
    }
    f.data[v1.slot1 - base + 20] ^= 1;
    CHECK(!admission(f) && !f.operations);
}

struct Recovery : ITaskEnvironment, ITaskTarget {
    Media media;
    integration::official_detail::Esp8266TaskModule<4> tasks;
    uint32_t now = 0;
    unsigned callbacks = 0;
    TaskAuthorityObservation authority;
    static TaskWritePolicy policy() {
        TaskWritePolicy p;
        p.windowMillis = 60000;
        p.writesPerWindow = 10;
        p.minimumStartMillis = 30000;
        p.maximumCommitMillis = 100;
        return p;
    }
    Recovery(Flash& f) : media(f, layout), tasks(*this, *this, policy(), media) {}
    void observe(TaskObservation& out) override {
        out = TaskObservation();
        out.authority = authority;
        out.nowMillis = now;
    }
    Result validate(const TaskSnapshotRecord&) override { return Result::success(); }
    Result apply(const TaskSnapshotRecord&) override { ++callbacks; return Result::success(); }
};

void armedRecovery(Flash f, TaskSnapshotHeader header, TaskSnapshotRecord job) {
    // A validly written countdown interrupted before firing must never run
    // during the transition, including when verified authority comes later.
    Media media(f, layout);
    uint8_t buffer[Media::maximumSnapshotSize];
    TaskSnapshotStore store(media, MutableByteSpan(buffer, sizeof buffer));
    size_t count = 0;
    CHECK(store.load(header, &job, 1, count) && count == 1);
    job.progress = TaskProgress::CountdownArmed;
    job.startSequence = 1;
    ++header.tableRevision;
    CHECK(store.replace(header, &job, 1));
    const auto before = f;
    CHECK(ownedTasks(f, layout, testAuthority()));
    Recovery boot(f);
    CHECK(boot.tasks.begin().code() == ErrorCode::WouldBlock);
    TaskPollReport report;
    boot.now = 60000;
    CHECK(!boot.tasks.engine().poll(report) && !boot.callbacks && before.data == f.data);
    boot.authority.binding = testAuthority();
    boot.authority.state = TaskAuthorityState::Current;
    CHECK(boot.tasks.engine().poll(report));
    CHECK(!report.callbackInvoked && !boot.callbacks);
    CHECK(boot.tasks.engine().recordAt(0, job) && job.progress == TaskProgress::Interrupted);
    CHECK(ownedTasks(f, layout, testAuthority()));
    f.outsideUnchanged(before);
    recoverNetwork(f);
}

void interruptedFirstTask(const Flash& bound, const Flash& written,
                          const TaskSnapshotHeader& header, const TaskSnapshotRecord& job) {
    Flash erased = bound;
    memset(erased.data.data() + layout.slot0 - base, 255, 4096);
    unsigned resumed = 0, preserved = 0;
    for (unsigned op : {1U, 2U}) {
        const size_t limit = op == 1 ? 4096 : Media::recordSize;
        for (size_t n = 0; n <= limit; ++n) {
            Flash f = bound;
            f.cut = f.operations + op;
            f.prefix = n;
            Media media(f, layout);
            uint8_t buffer[Media::maximumSnapshotSize];
            TaskSnapshotStore store(media, MutableByteSpan(buffer, sizeof buffer));
            TaskSnapshotHeader initial;
            size_t count = 99;
            CHECK(store.load(initial, nullptr, 0, count) && count == 0);
            CHECK(!store.replace(header, &job, 1) && store.failed());
            CHECK(f.operations == f.cut);
            f.outsideUnchanged(bound);
            recoverNetwork(f);
            const auto before = f.data;
            const bool safe = f.data == bound.data || f.data == erased.data || f.data == written.data;
            CHECK(ownedTasks(f, layout, header.authority) == safe);
            CHECK(!ownedTasks(f, layout, otherAuthority()));
            if (safe) {
                Media fresh(f, layout);
                TaskSnapshotStore cold(fresh, MutableByteSpan(buffer, sizeof buffer));
                TaskSnapshotRecord restored[4];
                CHECK(cold.load(initial, restored, 4, count));
                CHECK(initial.authority == header.authority && count == (f.data == written.data ? 1 : 0));
                ++resumed;
            } else {
                ++preserved;
            }
            CHECK(before == f.data && f.operations == f.cut);
        }
    }
    CHECK(resumed && preserved);
    std::cout << "ESP8266 first timer cuts: " << resumed << " resumable, "
              << preserved << " ambiguous preserved PASS\n";
}

void bindAndReboot(Flash f) {
    const Flash original = f;
    const auto owner = testAuthority();
    TaskAuthorityBinding unauthorized = owner;
    CHECK(!expectedOwner(owner.deviceInstanceId, owner.taskScope, StringView(), unauthorized));
    CHECK(!unauthorized.valid() && !ownedTasks(f, layout, unauthorized));
    CHECK(admission(f) && !admission(f));
    CHECK(f.operations == 2 && ownedTasks(f, layout, owner));
    Media media(f, layout);
    uint8_t buffer[Media::maximumSnapshotSize];
    TaskSnapshotStore store(media, MutableByteSpan(buffer, sizeof buffer));
    TaskSnapshotHeader header;
    TaskSnapshotRecord jobs[4];
    size_t count;
    CHECK(store.load(header, jobs, 4, count).code() == ErrorCode::NotFound);
    header.authority = owner;
    CHECK(store.replace(header, jobs, 0));
    CHECK(ownedTasks(f, layout, owner) && !ownedTasks(f, layout, otherAuthority()));
    auto wrong = owner;
    wrong.rootDigest[31] ^= 1;
    CHECK(!ownedTasks(f, layout, wrong));
    wrong = owner;
    wrong.deviceInstanceId[15] ^= 1;
    CHECK(!ownedTasks(f, layout, wrong));
    Flash foreign = f;
    foreign.data[layout.slot0 - base + 4095] = 0;
    // Regression: a normal prefix-only load succeeds but the business
    // handover must fail before a commit can erase the unknown tail.
    Media prefix(foreign, layout);
    CHECK(prefix.load(MutableByteSpan(buffer, sizeof buffer), count));
    CHECK(!ownedTasks(foreign, layout, owner));
    CHECK(!admission(foreign) && foreign.operations == f.operations);
    header.tableRevision = 1;
    header.nextTaskId = 2;
    header.requestId[0] = header.requestDigest[0] = 1;
    jobs[0].taskId = jobs[0].definitionRevision = 1;
    jobs[0].timing.durationMillis = 1000;
    jobs[0].enabled = true;
    memcpy(jobs[0].key, "power", 5);
    jobs[0].keyLength = 5;
    jobs[0].value[0] = 0xf5;
    jobs[0].valueLength = 1;
    const auto bound = f;
    CHECK(store.replace(header, jobs, 1));
    interruptedFirstTask(bound, f, header, jobs[0]);
    CHECK(ownedTasks(f, layout, owner));
    recoverNetwork(f);
    Media restored(f, layout);
    TaskSnapshotStore reboot(restored, MutableByteSpan(buffer, sizeof buffer));
    CHECK(reboot.load(header, jobs, 4, count) && count == 1 && header.authority == owner);
    CHECK(jobs[0].timing.durationMillis == 1000 && jobs[0].taskId == 1);
    armedRecovery(f, header, jobs[0]);
    header.retired = true;
    CHECK(reboot.replace(header, jobs, 0) && !ownedTasks(f, layout, owner));
    f.outsideUnchanged(original);
}
}

int main() {
    Flash f;
    CHECK(v1.valid());
    makeV1(f);
    recoverNetwork(f);
    CHECK(!ownedTasks(f, layout, testAuthority()) && !f.operations);
    preserveUnknown(f);
    interrupted(f);
    bindAndReboot(f);
    std::cout << "ESP8266 V1 preservation, ownership, journal and layout PASS\n";
}
