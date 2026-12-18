#define ARDUINO_ARCH_ESP8266 1
#include "EEPROM.h"
TestEEPROM EEPROM;
#include <BlinkerV2/arduino/ports/esp8266/Esp8266Storage.inc>
#include <BlinkerV2/arduino/ports/esp8266/Esp8266AtomicBlobBank.h>
#include <BlinkerV2/arduino/platform/esp8266/Esp8266TaskModule.h>
#include "../../host/support/TaskAuthorityFixture.h"
#include <algorithm>
#include <cstdlib>
#include <iostream>
#include <vector>

using namespace blinker;
using TaskBank = Esp8266TaskSnapshotBlobStore;
using TaskModule4 = integration::official_detail::Esp8266TaskModule<4>;
#define CHECK(x) do { if (!(x)) { std::cerr << "line " << __LINE__ << ": " #x << '\n'; std::exit(1); } } while (0)

namespace {
// Synthetic offsets, never a product layout. Both journals share one NOR image.
constexpr uint32_t sector = 4096;
constexpr uint32_t capacity = 12 * sector;
const Esp8266TaskReferenceLayout timers(3 * sector, 4 * sector, capacity, true);
const Esp8266AtomicBankLayout identity = {
    5 * sector, 6 * sector, capacity, true,
    {{0, sector}, {sector, 2 * sector}, {3 * sector, 5 * sector},
     {2 * sector, 3 * sector}, {7 * sector, 8 * sector}, {8 * sector, capacity}}
};

struct Flash : IEsp8266TaskFlash {
    std::vector<uint8_t> bytes = std::vector<uint8_t>(capacity, 0xff);
    uint32_t failRead = capacity;
    unsigned erases = 0, writes = 0, cutOperation = 0;
    size_t cutBytes = 0;
    Result read(uint32_t address, MutableByteSpan out) override {
        CHECK(address % 4 == 0 && out.size % 4 == 0 && uintptr_t(out.data) % 4 == 0);
        CHECK(address + out.size <= capacity);
        if (address <= failRead && failRead < address + out.size)
            return Result::failure(ErrorCode::InternalError);
        std::memcpy(out.data, bytes.data() + address, out.size);
        return Result::success();
    }
    Result eraseSector(uint32_t address) override {
        CHECK(address % sector == 0 && address + sector <= capacity);
        ++erases;
        const bool cut = erases + writes == cutOperation;
        CHECK(!cut || cutBytes <= sector);
        std::memset(bytes.data() + address, 0xff, cut ? cutBytes : sector);
        return cut ? Result::failure(ErrorCode::InternalError) : Result::success();
    }
    Result write(uint32_t address, ByteView data) override {
        CHECK(address % sector == 0 && address + data.size <= capacity && data.size <= sector);
        ++writes;
        const bool cut = erases + writes == cutOperation;
        CHECK(!cut || cutBytes <= data.size);
        for (size_t i = 0; i < (cut ? cutBytes : data.size); ++i)
            bytes[address + i] &= data.data[i];
        return cut ? Result::failure(ErrorCode::InternalError) : Result::success();
    }
};

template<class Bank, class Layout>
void erasedAdmission(const Layout& layout) {
    for (uint32_t slot : {layout.slot0, layout.slot1}) {
        for (uint32_t offset : {uint32_t(Bank::recordSize), sector - 1}) {
            for (bool unreadable : {false, true}) {
                Flash flash;
                if (unreadable) flash.failRead = slot + offset;
                else flash.bytes[slot + offset] = 0x7f;
                const auto original = flash.bytes;
                Bank bank(flash, layout);
                const auto result = bank.initializeErasedReferenceMedia();
                if (result || flash.erases || flash.writes)
                    std::cerr << "unexpected admission: slot=" << slot << " offset=" << offset
                              << " erases=" << flash.erases << " writes=" << flash.writes << '\n';
                CHECK(result.code() == (unreadable ? ErrorCode::InternalError : ErrorCode::InvalidEncoding));
                CHECK(flash.erases == 0 && flash.writes == 0 && original == flash.bytes);
            }
        }
    }
}

struct Random : IRandom {
    Result fill(MutableByteSpan out) override {
        CHECK(out.size == sizeof(testAuthority().deviceInstanceId));
        std::memcpy(out.data, testAuthority().deviceInstanceId, out.size);
        return Result::success();
    }
};

struct Tasks : ITaskEnvironment, ITaskTarget {
    uint32_t now = 0;
    unsigned callbacks = 0;
    TaskBank media;
    TaskModule4 module;
    static TaskWritePolicy policy() {
        TaskWritePolicy p;
        p.windowMillis = 60000;
        p.writesPerWindow = 10;
        p.minimumStartMillis = 30000;
        p.maximumCommitMillis = 100;
        return p;
    }
    explicit Tasks(Flash& flash) : media(flash, timers), module(*this, *this, policy(), media) {}
    void observe(TaskObservation& o) override {
        o = TaskObservation();
        o.nowMillis = now;
        o.authority.binding = testAuthority();
        o.authority.state = TaskAuthorityState::Current;
        o.time.utcMillis = 1790035200000ULL + now;
        o.time.sampleRevision = 1;
        o.time.source = WallTimeSource::Server;
        o.time.state = WallClockState::Synchronized;
    }
    Result validate(const TaskSnapshotRecord&) override { return Result::success(); }
    Result apply(const TaskSnapshotRecord&) override { ++callbacks; return Result::success(); }
    Result start() {
        now = 60000;
        TaskMutation request;
        request.kind = TaskMutationKind::Start;
        request.taskId = 1;
        request.expectedRevision = 4;
        request.requestId[0] = 5;
        TaskMutationReceipt receipt;
        return module.engine().mutateVerified(testAuthority(), request, receipt);
    }
};

WifiCredentialStoreConfig plain() {
    WifiCredentialStoreConfig config;
    config.allowPlainFlash = true;
    return config;
}

WifiNetworkConfig network(bool changed) {
    const char* ssid = changed ? "fixture-second" : "fixture-first";
    const char* password = changed ? "synthetic-second" : "synthetic-first";
    WifiNetworkConfig value;
    value.authentication = WifiAuthentication::Wpa2Personal;
    value.ssid = ByteView(reinterpret_cast<const uint8_t*>(ssid), std::strlen(ssid));
    value.credential = ByteView(reinterpret_cast<const uint8_t*>(password), std::strlen(password));
    return value;
}

struct Network {
    Esp8266AtomicBank bank;
    Esp8266AtomicBlobBank blobs;
    Esp8266ManualWifiCredentialStore wifi;
    explicit Network(Flash& flash)
        : bank(flash, identity), blobs(bank),
          wifi(blobs.wifiSelectorBlob(), blobs.wifiSlot0Blob(), blobs.wifiSlot1Blob(), plain()) {}
    void open() {
        CHECK(blobs.begin() && wifi.begin());
        DeviceInstanceId device;
        CHECK(DeviceInstanceIdStore(blobs.deviceInstanceBlob()).load(device));
        CHECK(!std::memcmp(device.bytes, testAuthority().deviceInstanceId, sizeof device.bytes));
    }
    void verify(bool changed) {
        open();
        WifiCredentialProfile profile;
        CHECK(wifi.load(profile));
        const auto expected = network(changed);
        CHECK(profile.generation == (changed ? 2U : 1U));
        CHECK(profile.authentication == expected.authentication);
        CHECK(profile.ssidLength == expected.ssid.size && !std::memcmp(profile.ssid, expected.ssid.data, profile.ssidLength));
        CHECK(profile.credentialLength == expected.credential.size &&
              !std::memcmp(profile.credential, expected.credential.data, profile.credentialLength));
        clearWifiCredentialProfile(profile);
    }
};

template<class Bank, class Layout>
void freshOnly(const Layout& layout) {
    Flash flash;
    Bank bank(flash, layout);
    CHECK(!bank.requireFreshAdmission());
    CHECK(bank.initializeErasedReferenceMedia());
    CHECK(bank.requireFreshAdmission());
    const auto admitted = flash.bytes;
    for (uint32_t slot : {layout.slot0, layout.slot1}) {
        for (uint32_t offset : {20U, uint32_t(Bank::recordSize), sector - 1}) {
            flash.bytes[slot + offset] = 0xfe;
            CHECK(!bank.requireFreshAdmission());
            flash.bytes = admitted;
            flash.failRead = slot + offset;
            CHECK(!bank.requireFreshAdmission());
            flash.failRead = capacity;
        }
    }
    CHECK(flash.erases == 1 && flash.writes == 1 && flash.bytes == admitted);
    CHECK(bank.clear());
    CHECK(!bank.requireFreshAdmission()); // a clear is not factory admission
}

void createTasks(Tasks& tasks);
void normalCompletion(Flash flash);

void firstNetwork() {
    Random random;
    Flash source;
    Tasks jobs(source);
    Network empty(source);
    CHECK(!empty.blobs.installVerifiedFirstNetwork(random, network(false)));
    CHECK(source.erases == 0 && source.writes == 0);
    CHECK(jobs.media.initializeErasedReferenceMedia() && empty.bank.initializeErasedReferenceMedia());
    CHECK(jobs.media.requireFreshAdmission() && empty.bank.requireFreshAdmission());
    CHECK(empty.blobs.begin().code() == ErrorCode::NotFound);
    const auto blank = source.bytes;
    {
        Network invalid(source);
        WifiNetworkConfig bad = network(false);
        bad.credential = ByteView();
        CHECK(!invalid.blobs.installVerifiedFirstNetwork(random, bad));
        CHECK(!invalid.blobs.begin() && source.bytes == blank);
    }
    CHECK(empty.blobs.installVerifiedFirstNetwork(random, network(false)));
    empty.verify(false);
    CHECK(source.writes == 3 && source.erases == 3); // two admissions, one complete snapshot
    const auto installed = source.bytes;
    CHECK(!empty.blobs.installVerifiedFirstNetwork(random, network(true)));
    Network reopened(source);
    CHECK(!reopened.blobs.installVerifiedFirstNetwork(random, network(true)));
    reopened.verify(false);
    CHECK(jobs.media.requireFreshAdmission());
    CHECK(reopened.wifi.commit(network(false)) && source.writes == 3 && source.erases == 3);
    createTasks(jobs);
    normalCompletion(source); // four timers, network change, reboot, no duplicate callback

    unsigned cases = 0;
    for (unsigned operation : {1U, 2U}) {
        const size_t limit = operation == 1 ? size_t(sector) : size_t(Esp8266AtomicBank::recordSize);
        for (size_t n = 0; n <= limit; ++n) {
            Flash flash;
            flash.bytes = blank;
            flash.cutOperation = operation;
            flash.cutBytes = n;
            Network attempt(flash);
            CHECK(!attempt.blobs.installVerifiedFirstNetwork(random, network(false)));
            CHECK(!attempt.blobs.begin()); // must not use RAM candidate after uncertain write
            CHECK(flash.erases + flash.writes == operation);
            CHECK(!std::memcmp(flash.bytes.data(), blank.data(), identity.slot1));
            const auto end = identity.slot1 + sector;
            CHECK(!std::memcmp(flash.bytes.data() + end, blank.data() + end, capacity - end));
            Network boot(flash);
            if (flash.bytes == installed) {
                boot.verify(false);
            } else {
                CHECK(boot.blobs.begin().code() == ErrorCode::NotFound);
                CHECK(boot.bank.requireFreshAdmission().ok() == (flash.bytes == blank));
                if (flash.bytes != blank)
                    CHECK(!boot.blobs.installVerifiedFirstNetwork(random, network(true)));
            }
            CHECK(flash.erases + flash.writes == operation);
            ++cases;
        }
    }
    CHECK(EEPROM.commits == 0);
    std::cout << "ESP8266 first network + identity: " << cases << " interruptions PASS\n";
}

void prepare(Flash& flash) {
    Esp8266EepromBlobBank old;
    CHECK(old.begin());
    DeviceInstanceId id;
    Random random;
    CHECK(DeviceInstanceIdStore(old.deviceInstanceBlob()).loadOrCreate(random, id));
    WifiCredentialStore wifi(old.wifiSelectorBlob(), old.wifiSlot0Blob(), old.wifiSlot1Blob(), plain());
    CHECK(wifi.begin() && wifi.commit(network(false)));
    wifi.end();
    old.end();
    Network image(flash);
    CHECK(image.bank.initializeErasedReferenceMedia());
    CHECK(image.blobs.migrateLegacySnapshot(ByteView(EEPROM.bytes, sizeof EEPROM.bytes)));
    Tasks tasks(flash);
    CHECK(tasks.media.initializeErasedReferenceMedia());
    createTasks(tasks);
}

void createTasks(Tasks& tasks) {
    CHECK(tasks.module.begin().code() == ErrorCode::NotFound);
    tasks.now = 60000;
    CHECK(tasks.module.engine().initializeVerified(testAuthority()));
    for (unsigned i = 0; i < 4; ++i) {
        TaskMutation create;
        create.kind = TaskMutationKind::Create;
        create.requestId[0] = uint8_t(i + 1);
        create.expectedRevision = i;
        create.definition.enabled = true;
        std::memcpy(create.definition.key, "power", 5);
        create.definition.keyLength = 5;
        create.definition.value[0] = 0xf5;
        create.definition.valueLength = 1;
        create.definition.timing.durationMillis = 1000;
        TaskMutationReceipt receipt;
        CHECK(tasks.module.engine().mutateVerified(testAuthority(), create, receipt));
    }
    CHECK(tasks.module.engine().count() == 4);
}

void expectProfile(const WifiCredentialProfile& profile, const WifiNetworkConfig& expected,
                   uint32_t generation, bool confirmed) {
    CHECK(profile.generation == generation && profile.confirmed() == confirmed);
    CHECK(profile.authentication == expected.authentication && profile.hidden() == expected.hidden);
    CHECK(constantTimeEqual(ByteView(profile.ssid, profile.ssidLength), expected.ssid));
    CHECK(constantTimeEqual(ByteView(profile.credential, profile.credentialLength), expected.credential));
}

void pendingReplacement(Flash flash) {
    // A confirmed, B pending, C corrects B's password without changing SSID.
    const auto a = network(false), b = network(true);
    auto c = b;
    c.credential = a.credential;
    WifiCredentialProfile profile;
    {
        // A was never confirmed. Its lower generation alone is insufficient.
        Flash unconfirmed = flash;
        Network writer(unconfirmed);
        writer.open();
        CHECK(writer.wifi.commit(b) && writer.wifi.commit(c));
        CHECK(writer.wifi.load(profile));
        expectProfile(profile, c, 3, false);
        CHECK(!writer.wifi.rollbackToPrevious());
    }
    {
        Network writer(flash);
        writer.open();
        CHECK(writer.wifi.confirmActive());
        CHECK(writer.wifi.commit(b));
    }
    flash.erases = flash.writes = 0;
    {
        Flash back = flash;
        Network writer(back);
        writer.open();
        CHECK(writer.wifi.commit(a));
        CHECK(back.erases == 1 && back.writes == 1);
        Network reboot(back);
        reboot.open();
        CHECK(reboot.wifi.load(profile));
        expectProfile(profile, a, 1, true);
    }
    {
        Network writer(flash);
        writer.verify(true);
        WifiCredentialStore& startup = writer.wifi;
        CHECK(startup.commit(b));
        auto invalid = c;
        invalid.credential = ByteView();
        CHECK(!startup.commit(invalid));
        CHECK(!flash.erases && !flash.writes);
    }
    unsigned cuts = 0;
    // Interrupt each erase/program pair: select A, stage C, select C.
    for (unsigned op = 1; op <= 6; ++op) {
        const size_t limit = op % 2 ? sector : size_t(Esp8266AtomicBank::recordSize);
        for (size_t n = 0; n <= limit; ++n) {
            Flash interrupted = flash;
            interrupted.cutOperation = op;
            interrupted.cutBytes = n;
            Network writer(interrupted);
            writer.open();
            WifiCredentialStore& startup = writer.wifi;
            CHECK(!startup.commit(c));
            CHECK(interrupted.erases + interrupted.writes == op);
            Network reboot(interrupted);
            reboot.open();
            CHECK(reboot.wifi.load(profile));
            if (profile.confirmed()) {
                CHECK(op >= 2 && !(op == 6 && n == limit));
                expectProfile(profile, a, 1, true);
            } else {
                CHECK(op == 1 || (op == 2 && n < limit) || op == 6);
                expectProfile(profile, op == 6 ? c : b, 2, false);
                CHECK(reboot.wifi.loadPrevious(profile));
                expectProfile(profile, a, 1, true);
            }
            CHECK(std::equal(flash.bytes.begin() + timers.slot0, flash.bytes.begin() + identity.slot0,
                             interrupted.bytes.begin() + timers.slot0));
            Tasks tasks(interrupted);
            CHECK(tasks.module.begin() && tasks.module.engine().count() == 4);
            CHECK(interrupted.erases + interrupted.writes == op);
            ++cuts;
        }
    }
    for (bool confirmB : {false, true}) {
        Flash complete = flash;
        Network writer(complete);
        writer.open();
        if (confirmB) CHECK(writer.wifi.confirmActive());
        CHECK(writer.wifi.commit(c));
        Network reboot(complete);
        reboot.open();
        CHECK(reboot.wifi.load(profile));
        expectProfile(profile, c, confirmB ? 3 : 2, false);
        CHECK(reboot.wifi.rollbackToPrevious());
        Network restored(complete);
        restored.verify(confirmB);
    }
    {
        // A committed clear keeps both predecessors inaccessible, even if
        // power failed before the first physical profile could be erased.
        Flash cleared = flash;
        Network writer(cleared);
        writer.open();
        cleared.cutOperation = 3;
        CHECK(!writer.wifi.clear());
        Network reboot(cleared);
        reboot.open();
        CHECK(!reboot.wifi.hasActiveProfile());
        CHECK(reboot.wifi.commit(c) && reboot.wifi.load(profile));
        expectProfile(profile, c, 1, false);
        CHECK(!reboot.wifi.rollbackToPrevious());
    }
    {
        // Older firmware may already have overwritten A with an unselected
        // future profile. Do not promote it or lock out manual provisioning.
        Flash legacy = flash;
        Network writer(legacy);
        writer.open();
        legacy.cutOperation = 3;
        CHECK(!writer.wifi.WifiCredentialStore::commit(c));
        Network reboot(legacy);
        reboot.verify(true);
        CHECK(reboot.wifi.loadPrevious(profile).code() == ErrorCode::SequenceConflict);
        CHECK(reboot.wifi.commit(c) && reboot.wifi.load(profile));
        expectProfile(profile, c, 3, false);
        CHECK(!reboot.wifi.rollbackToPrevious());
    }
    clearWifiCredentialProfile(profile);
    std::cout << "ESP8266 pending Wi-Fi replacement + Tasks4: " << cuts << " interruptions PASS\n";
}

void normalCompletion(Flash flash) {
    {
        Tasks tasks(flash);
        CHECK(tasks.module.begin() && tasks.start());
        Network writer(flash);
        writer.open();
        CHECK(writer.wifi.commit(network(true)));
        tasks.now += 1000;
        TaskPollReport report;
        CHECK(tasks.module.engine().poll(report));
        CHECK(report.callbackInvoked && tasks.callbacks == 1 && report.progress == TaskProgress::Completed);
    }
    Network restored(flash);
    restored.verify(true);
    Tasks reboot(flash);
    CHECK(reboot.module.begin());
    TaskSnapshotRecord task;
    CHECK(reboot.module.engine().recordAt(0, task) && task.progress == TaskProgress::Completed);
    reboot.now = 60000;
    TaskPollReport report;
    CHECK(reboot.module.engine().poll(report));
    CHECK(!report.callbackInvoked && reboot.callbacks == 0);
}

// A write can fail after all bytes have reached Flash. Check all other
// sectors byte-for-byte and reboot both real storage consumers.
void interrupt(const Flash& original, bool wifiChange, unsigned operation, size_t bytes) {
    Flash flash;
    flash.bytes = original.bytes;
    flash.cutOperation = operation;
    flash.cutBytes = bytes;
    if (wifiChange) {
        Network writer(flash);
        writer.open();
        CHECK(!writer.wifi.commit(network(true)));
    } else {
        Tasks writer(flash);
        CHECK(writer.module.begin());
        CHECK(!writer.start());
    }
    CHECK(flash.writes + flash.erases == operation);
    const auto from = wifiChange ? identity.slot0 : timers.slot0;
    const auto until = from + 2 * sector;
    CHECK(!std::memcmp(flash.bytes.data(), original.bytes.data(), from));
    CHECK(!std::memcmp(flash.bytes.data() + until, original.bytes.data() + until, capacity - until));
    flash.cutOperation = 0;
    Network restored(flash);
    restored.verify(wifiChange && operation == 4 && bytes == Esp8266AtomicBank::recordSize);
    Tasks reboot(flash);
    CHECK(reboot.module.begin());
    CHECK(reboot.module.engine().count() == 4);
    const auto revision = reboot.module.engine().tableRevision();
    CHECK(revision == 4 || (!wifiChange && operation == 2 && revision == 5));
    if (!wifiChange && operation == 2 && bytes == TaskBank::recordSize) CHECK(revision == 5);
    TaskSnapshotRecord task;
    CHECK(reboot.module.engine().recordAt(0, task));
    CHECK(task.progress == (revision == 5 ? TaskProgress::Interrupted : TaskProgress::None));
    reboot.now = 60000;
    TaskPollReport report;
    CHECK(reboot.module.engine().poll(report));
    CHECK(!report.callbackInvoked && reboot.callbacks == 0);
}
}

int main(int argc, char** argv) {
    if (argc == 2 && !std::strcmp(argv[1], "pending")) {
        Flash original;
        prepare(original);
        const auto legacyCommits = EEPROM.commits;
        pendingReplacement(original);
        CHECK(EEPROM.commits == legacyCommits);
        return 0;
    }
    freshOnly<Esp8266AtomicBank>(identity);
    freshOnly<TaskBank>(timers);
    firstNetwork();
    erasedAdmission<Esp8266AtomicBank>(identity);
    erasedAdmission<TaskBank>(timers);
    Flash original;
    prepare(original);
    const unsigned legacyCommits = EEPROM.commits;
    normalCompletion(original);
    unsigned cases = 0;
    // Wi-Fi writes the inactive profile and selector in separate commits.
    // A timer Start writes a single independent Tasks4 journal record.
    for (bool wifi : {false, true}) {
        const size_t size = wifi ? size_t(Esp8266AtomicBank::recordSize) : size_t(TaskBank::recordSize);
        for (unsigned op = 1; op <= (wifi ? 4U : 2U); ++op) {
            for (size_t bytes = 0; bytes <= (op % 2 ? sector : size); ++bytes) {
                interrupt(original, wifi, op, bytes);
                ++cases;
            }
        }
    }
    CHECK(EEPROM.commits == legacyCommits);
    std::cout << "ESP8266 erased pair + Wi-Fi / Tasks4 shared flash: " << cases << " interruptions PASS\n";
}
