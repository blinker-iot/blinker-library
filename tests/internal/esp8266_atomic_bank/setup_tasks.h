// Included only by the offline MSVC setup_window fixture. Keep the NOR bytes
// received from the real two-message setup exchange across independent boots.
#pragma once
#include <BlinkerV2/runtime/WifiConnectionLifecycle.h>
#include <BlinkerV2/arduino/platform/esp8266/Esp8266TaskModule.h>
#include "../../arduino/Esp8266CommissionedTasks/Continuation.h"

namespace setup_tasks {
using namespace blinker;
constexpr uint64_t due = 1790035380000ULL;

struct Clock : IClock {
    uint32_t monotonicMillis() const override { return hw::now; }
    bool unixTime(uint64_t&) const override { return false; }
};

struct Tasks : ITaskEnvironment, ITaskTarget {
    Esp8266TaskSnapshotBlobStore media;
    integration::official_detail::Esp8266TaskModule<4> module;
    TaskAuthorityBinding owner;
    bool authorized = false, synchronized = false;
    unsigned callbacks = 0;
    static TaskWritePolicy policy() {
        TaskWritePolicy p;
        p.windowMillis = 60000;
        p.writesPerWindow = 10;
        p.minimumStartMillis = 30000;
        p.maximumCommitMillis = 100;
        return p;
    }
    explicit Tasks(const Esp8266TaskReferenceLayout& slots)
        : media(medium, slots), module(*this, *this, policy(), media) {
        DeviceInstanceId id;
        const uint8_t scope[16] = {0x35};
        assert(DeviceInstanceIdStore(selected->deviceInstanceBlob()).load(id));
        assert(continuation::expectedOwner(id.bytes, scope, StringView(board.deviceKey, 43), owner));
    }
    void observe(TaskObservation& o) override {
        o = TaskObservation();
        o.nowMillis = hw::now;
        if (authorized) {
            o.authority.binding = owner;
            o.authority.state = TaskAuthorityState::Current;
        }
        if (synchronized) {
            o.time.utcMillis = due - 120000 + hw::now;
            o.time.sampleRevision = 1;
            o.time.source = WallTimeSource::Server;
            o.time.state = WallClockState::Synchronized;
        }
    }
    Result validate(const TaskSnapshotRecord&) override { return Result::success(); }
    Result apply(const TaskSnapshotRecord& task) override {
        assert(task.taskId == 1 && hw::now == 120000 && authorized && synchronized);
        ++callbacks;
        return Result::success();
    }
    void seed() {
        authorized = synchronized = true;
        hw::now = 0;
        assert(module.begin().code() == ErrorCode::NotFound);
        hw::now = 60000;
        assert(module.engine().initializeVerified(owner));
        for (unsigned i = 0; i < 4; ++i) {
            TaskMutation create;
            create.kind = TaskMutationKind::Create;
            create.expectedRevision = i;
            create.requestId[0] = uint8_t(i + 1);
            create.definition.enabled = true;
            memcpy(create.definition.key, "power", 5);
            create.definition.keyLength = 5;
            create.definition.value[0] = 0xf5;
            create.definition.valueLength = 1;
            create.definition.timing.kind = TaskTimingKind::UtcOnce;
            create.definition.timing.utcMillis = due + uint64_t(i) * 86400000;
            TaskMutationReceipt receipt;
            assert(module.engine().mutateVerified(owner, create, receipt));
        }
        assert(module.engine().count() == 4 && !callbacks);
    }
    void recover(bool completed) {
        hw::now = 0;
        const unsigned writes = hw::writes;
        assert(module.begin().code() == ErrorCode::WouldBlock);
        TaskPollReport report;
        assert(!module.engine().poll(report) && !callbacks);
        authorized = true;
        hw::now = 60000;
        assert(module.engine().poll(report) && !callbacks);
        synchronized = true;
        assert(module.engine().poll(report));
        hw::now = 119999;
        assert(module.engine().poll(report) && !callbacks && hw::writes == writes);
        hw::now = 120000;
        assert(module.engine().poll(report));
        assert(callbacks == (completed ? 0U : 1U) && report.callbackInvoked == !completed);
        assert(hw::writes == writes + (completed ? 0 : 2));
        assert(module.engine().count() == 4 && module.engine().tableRevision() == 4);
        for (unsigned i = 0; i < 4; ++i) {
            TaskSnapshotRecord task;
            assert(module.engine().recordAt(i, task) && task.taskId == i + 1);
            assert(task.progress == (i ? TaskProgress::None : TaskProgress::Completed));
            assert(task.timing.utcMillis == due + uint64_t(i) * 86400000);
        }
    }
};

void boot(const WifiCredentialProfile& expected, bool confirmed) {
    coldBoot();
    WiFi.state = WIFI_OFF;
    hw::dropDuringRead = false;
    hw::now = 0;
    const unsigned writes = hw::writes;
    WifiCredentialProfile restored;
    assert(prepare(restored) && hw::starts == 1 && hw::posts == 2);
    assert(restored.generation == 1 && restored.confirmed() == confirmed);
    assert(restored.ssidLength == expected.ssidLength &&
           !memcmp(restored.ssid, expected.ssid, restored.ssidLength));
    assert(restored.credentialLength == expected.credentialLength &&
           !memcmp(restored.credential, expected.credential, restored.credentialLength));
    assert(hw::writes == writes && !EEPROM.commits);
}

bool join(const WifiCredentialProfile& expected, const char* scenario, bool confirmed,
          const char* stationLoss = nullptr) {
    hw::mode = scenario;
    boot(expected, confirmed);
    WifiCredentialStoreConfig config;
    config.allowPlainFlash = true;
    WifiCredentialStore store(selected->wifiSelectorBlob(), selected->wifiSlot0Blob(),
                              selected->wifiSlot1Blob(), config);
    const unsigned writes = hw::writes;
    assert(store.begin() && store.commit(expected.networkConfig()) && hw::writes == writes);
    Clock clock;
    WifiCredentialProfile workspace;
    Esp8266WifiStation station;
    WifiConnectionLifecycle lifecycle(store, station, clock, workspace);
    assert(lifecycle.setCandidateFailurePolicy(WifiCandidateFailurePolicy::Retry));
    assert(lifecycle.start());
    lifecycle.poll();
    const bool ok = hw::mode == "normal";
    const bool interrupted = hw::mode == "torn" || hw::mode == "lost-ack";
    const unsigned expectedWrites = !confirmed && (ok || interrupted) ? 1 : 0;
    if (lifecycle.online() != ok || hw::writes != writes + expectedWrites) {
        std::cerr << "ESP8266 " << scenario << " confirmed-at-boot=" << confirmed
                  << " online=" << lifecycle.online() << " writes=" << hw::writes - writes << '\n';
        return false;
    }
    if (!ok && !interrupted) {
        hw::now = 30000;
        lifecycle.poll();
        assert(lifecycle.state() == WifiConnectionState::RetryBackoff && hw::writes == writes);
    } else if (ok) {
        assert(lifecycle.confirmedProfile());
        const auto reads = hw::configReads;
        lifecycle.poll();
        assert(lifecycle.online() && hw::configReads == reads && hw::writes == writes + expectedWrites);
    } else {
        assert(lifecycle.state() == WifiConnectionState::ConfirmingCandidate);
    }
    if (stationLoss) {
        // The first status still looks connected when the link, address or
        // mode changes. Exercise the interrupted confirmation retry too.
        const unsigned trials = hw::trials, reads = hw::configReads;
        hw::mode = stationLoss;
        if (hw::mode == "ap-active") WiFi.state = WIFI_AP_STA;
        hw::now = 1000;
        assert(WiFi.status() == WL_CONNECTED);
        lifecycle.poll();
        if (lifecycle.state() != WifiConnectionState::RetryBackoff) {
            std::cerr << "ESP8266 " << scenario << " after " << stationLoss
                      << " stayed in state " << unsigned(lifecycle.state()) << '\n';
            return false;
        }
        assert(lifecycle.lastError() == ErrorCode::NotConnected && !lifecycle.online());
        assert(lifecycle.confirmedProfile() == ok && station.state() == WifiStationState::Stopped);
        assert(hw::writes == writes + expectedWrites && hw::configReads == reads);
        if (ok) {
            hw::mode = "normal";
            hw::dropDuringRead = false;
            hw::now += 4999;
            lifecycle.poll();
            assert(!lifecycle.online() && hw::trials == trials);
            ++hw::now;
            lifecycle.poll();
            assert(!lifecycle.online() && hw::trials == trials + 1);
            lifecycle.poll();
            assert(lifecycle.online() && hw::configReads == reads + 1 && hw::writes == writes + expectedWrites);
        }
    }
    return true;
}

void manualProfiles() {
    // This port also serves manual sketches. Bound full-width fields, accept
    // open networks, and never keep an alias to the caller's input.
    Esp8266WifiStation station;
    hw::mode = "manual";
    hw::dropDuringRead = false;
    const unsigned writes = hw::writes;
    for (size_t n : {0U, 8U, 64U}) {
        uint8_t ssid[32], secret[64];
        memset(ssid, 'A', sizeof ssid);
        memset(secret, 'f', sizeof secret);
        WifiNetworkConfig profile;
        profile.ssid = ByteView(ssid, n ? sizeof ssid : 1);
        if (n) {
            profile.credential = ByteView(secret, n);
            profile.authentication = WifiAuthentication::Wpa2Personal;
        }
        assert(station.start(profile));
        memset(ssid, 0, sizeof ssid);
        memset(secret, 0, sizeof secret);
        const auto saved = current;
        if (n) current.password[n - 1] ^= 1;
        else current.ssid[1] = 'x';
        station.poll();
        assert(station.state() == WifiStationState::Connecting);
        current = saved;
        station.poll();
        assert(station.state() == WifiStationState::Connected && hw::writes == writes);
        station.stop();
    }
}

int run(const Esp8266TaskReferenceLayout& slots, const WifiCredentialProfile& expected) {
    hw::product = true;
    const auto network = hw::flash;
    Tasks(slots).seed();
    assert(!memcmp(network.data(), hw::flash.data(), slots.slot0));
    const auto seeded = hw::flash;
    bool good = true;
    for (const char* scenario : {"old-ssid", "old-credential", "config-unreadable", "ap-active",
                                 "no-ip", "bad-ip", "sta-mode-error", "drop-at-read"}) {
        hw::flash = seeded;
        good &= join(expected, scenario, false) && hw::flash == seeded;
    }
    for (const char* scenario : {"normal", "torn", "lost-ack"}) {
        hw::flash = seeded;
        for (const char* loss : {"no-ip", "bad-ip", "drop-at-ip", "ap-active"}) {
            good &= join(expected, scenario, false, loss);
            assert(!memcmp(seeded.data() + slots.slot0, hw::flash.data() + slots.slot0,
                           seeded.size() - slots.slot0));
            hw::flash = seeded;
        }
        assert(join(expected, scenario, false));
        assert(!memcmp(seeded.data() + slots.slot0, hw::flash.data() + slots.slot0,
                       seeded.size() - slots.slot0));
        assert(join(expected, "normal", strcmp(scenario, "torn") != 0));
        const auto ready = hw::flash;
        good &= join(expected, "old-ssid", true) && hw::flash == ready;
        for (bool completed : {false, true}) {
            boot(expected, true);
            Tasks(slots).recover(completed);
            assert(!memcmp(ready.data(), hw::flash.data(), slots.slot0));
            assert(!memcmp(ready.data() + 0x3fa000, hw::flash.data() + 0x3fa000, 0x6000));
        }
    }
    assert(hw::starts == 1 && hw::posts == 2 && !EEPROM.commits);
    if (good) {
        manualProfiles();
        std::cerr << "ESP8266 setup, station checks, manual profiles, Tasks4 and cold recovery passed\n";
    }
    return good ? 0 : 2;
}
} // namespace setup_tasks
