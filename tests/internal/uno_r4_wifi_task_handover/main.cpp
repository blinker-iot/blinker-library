#include <UnoWifiTaskHandover.h>
#include <TaskAuthorityFixture.h>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <map>
#include <string>
#include <vector>

#define CHECK(x) do { if (!(x)) { std::cerr << __LINE__ << ": " #x << '\n'; std::exit(1); } } while (0)
namespace {
using namespace blinker;
using uno_handover::Graph;
namespace prefs = fake_preferences;

struct Host : IRandom, IClock, ITaskEnvironment, ITaskTarget {
    uint8_t next = 1;
    unsigned callbacks = 0;
    uint32_t now = 0;
    bool synchronized = true;
    uint64_t utc = 1790035200000ULL;
    uint64_t deadline = utc + 180000;
    ControllerCredential admin;
    Host() {
        for (size_t i = 0; i != 16; ++i) admin.controllerId[i] = uint8_t(i + 96);
        for (size_t i = 0; i != 32; ++i) admin.secret[i] = uint8_t(i + 1);
        admin.domain = ControllerCredentialDomain::PlatformAccess;
        admin.permissions = kControllerPermissionAll;
        admin.ownershipGeneration = 7;
        admin.credentialVersion = 1;
    }
    Result fill(MutableByteSpan out) override {
        for (size_t i = 0; i < out.size; ++i) out.data[i] = next++;
        return Result::success();
    }
    uint32_t monotonicMillis() const override { return now; }
    bool unixTime(uint64_t&) const override { return false; }
    void advance(uint32_t elapsed) { now += elapsed; utc += elapsed; }
    void reboot() { now = 0; synchronized = false; prefs::reboot(); }
    void observe(TaskObservation& o) override {
        o = TaskObservation();
        o.nowMillis = now;
        o.authority.binding = testAuthority();
        o.authority.state = TaskAuthorityState::Current;
        if (synchronized) {
            o.time.utcMillis = utc;
            o.time.state = WallClockState::Synchronized;
            o.time.sampleRevision = 1;
            o.time.source = WallTimeSource::Server;
        }
    }
    Result validate(const TaskSnapshotRecord&) override { return Result::success(); }
    Result apply(const TaskSnapshotRecord& record) override {
        CHECK(record.taskId == 1 && record.keyLength == 5 && !memcmp(record.key, "power", 5));
        CHECK(utc == deadline && synchronized);
        ++callbacks;
        return Result::success();
    }
};

WifiNetworkConfig network(const char* ssid) {
    WifiNetworkConfig n;
    n.ssid = ByteView(reinterpret_cast<const uint8_t*>(ssid), strlen(ssid));
    n.authentication = WifiAuthentication::Wpa2Personal;
    n.credential = ByteView(reinterpret_cast<const uint8_t*>("fixture8"), 8);
    return n;
}

// Snapshot raw test-only Preferences entries, never log record contents.
using Entries = std::map<std::string, std::vector<uint8_t>>;
Entries snapshot(bool wifi) {
    Entries result;
    for (const auto& item : prefs::state().entries) {
        if (!item.present || (item.key[0] == 'w') != wifi) continue;
        CHECK(!strcmp(item.namespaceName, "bl_v2"));
        result[item.key] = std::vector<uint8_t>(item.value, item.value + item.size);
    }
    return result;
}

void seed(Graph& g, Host& host, bool replace) {
    CHECK(g.bank.begin());
    DeviceInstanceId id;
    CHECK(DeviceInstanceIdStore(g.bank.deviceInstanceBlob()).loadOrCreate(host, id));
    CHECK(!memcmp(id.bytes, testAuthority().deviceInstanceId, 16));
    CHECK(g.access.bootstrapAccess(7, host.admin));
    CHECK(g.openExisting() && sameDeviceInstanceId(id, g.id));
    if (replace) CHECK(g.wifi.commit(network("OLD")) && g.wifi.confirmActive());
    CHECK(g.tasks.begin().code() == ErrorCode::NotFound);
    host.advance(60000);
    CHECK(g.tasks.initializeVerified(testAuthority()));
    for (unsigned i = 0; i < 4; ++i) {
        TaskMutation c;
        c.kind = TaskMutationKind::Create;
        c.expectedRevision = i;
        c.requestId[0] = uint8_t(i + 1);
        c.definition.enabled = true;
        c.definition.keyLength = 5;
        memcpy(c.definition.key, "power", 5);
        c.definition.valueLength = 1;
        c.definition.value[0] = 0xf5;
        c.definition.timing.kind = TaskTimingKind::UtcOnce;
        c.definition.timing.utcMillis = host.deadline + uint64_t(i) * 86400000ULL;
        TaskMutationReceipt receipt;
        CHECK(g.tasks.mutateVerified(testAuthority(), c, receipt));
    }
    CHECK(g.tasks.count() == 4 && prefs::find("ts0") && prefs::find("ts1"));
}

// Use the actual administrative proof application below its secure transport.
// No claim is made about performing an NN handshake or driving ArduinoBLE.
Result queue(Graph& g, Host& host, bool replace, const WifiNetworkConfig& profile = network("TEST")) {
    g.window = true;
    g.expected = replace ? UnoWifiPurpose::ReplaceNetwork : UnoWifiPurpose::EmptyNetwork;
    uint8_t locator[8] = {1}, transcript[32] = {2}, client[16] = {3};
    CHECK(g.app.beginSession(ByteView(locator, 8)));
    uint8_t out[90] = {}, workspace[8] = {}, hello[90] = {};
    uint8_t req[106] = {1};
    auto send = [&](uint8_t op, size_t length, size_t expectedSize) {
        req[1] = req[5] = op;
        ByteView reply;
        const Result result = g.app.handle(ByteView(req, length), MutableByteSpan(workspace, sizeof workspace),
                                           MutableByteSpan(out, sizeof out), reply);
        if (result) CHECK(reply.size == expectedSize && out[1] == (op | 0x80) && out[5] == op);
        return result;
    };
    CHECK(send(1, 6, 90));
    memcpy(hello, out, 90);
    CHECK(!memcmp(hello + 6, g.id.bytes, 16));
    CHECK(g.app.secureSessionReady(ByteView(transcript, 32)));
    req[6] = static_cast<uint8_t>(g.expected);
    memcpy(req + 7, client, 16);
    CHECK(send(2, 23, 38));
    UnoWifiProofContext c;
    c.instance = ByteView(g.id.bytes, 16);
    c.session = ByteView(hello + 22, 16);
    c.locator = ByteView(locator, 8);
    c.transcript = ByteView(transcript, 32);
    c.controllerId = host.admin.id();
    c.clientNonce = ByteView(client, 16);
    c.deviceNonce = ByteView(hello + 74, 16);
    c.purpose = g.expected;
    c.epoch = host.admin.ownershipGeneration;
    c.credentialVersion = host.admin.credentialVersion;
    c.permissions = host.admin.permissions;
    uint8_t expectedProof[32];
    CHECK(computeUnoWifiAdminProof(host.admin.authenticationSecret(), c, UnoWifiProofRole::Device,
                                  MutableByteSpan(expectedProof, 32)));
    CHECK(!memcmp(out + 6, expectedProof, 32));
    CHECK(unoWifiProfileDigest(profile, MutableByteSpan(req + 6, 32)));
    c.profileDigest = ByteView(req + 6, 32);
    CHECK(computeUnoWifiAdminProof(host.admin.authenticationSecret(), c, UnoWifiProofRole::App,
                                  MutableByteSpan(req + 38, 32)));
    CHECK(send(3, 70, 6));
    const size_t size = 10 + profile.ssid.size + profile.credential.size;
    CHECK(size <= sizeof req);
    req[6] = static_cast<uint8_t>(profile.authentication);
    req[7] = profile.hidden ? 1 : 0;
    req[8] = uint8_t(profile.ssid.size);
    req[9] = uint8_t(profile.credential.size);
    memcpy(req + 10, profile.ssid.data, profile.ssid.size);
    if (profile.credential.size)
        memcpy(req + 10 + profile.ssid.size, profile.credential.data, profile.credential.size);
    const Result staged = send(4, size, 6);
    if (!staged) return staged;
    CHECK(send(5, 6, 7));
    CHECK(out[6] == static_cast<uint8_t>(InitialCloudWifiOnlyState::Pending) && !g.app.committed());
    return Result::success();
}

// Inject one SDK failure after the profile write but before the selector write.
unsigned firstPut;
prefs::PutMode selectorFault;
void beforeSelector() {
    if (prefs::state().putCalls == firstPut) prefs::failNext(selectorFault);
    else prefs::state().rpcHook = beforeSelector;
}

void checkBoot(Host& host, const char* selected, const Entries& identityAndTasks, bool replace) {
    host.reboot();
    const auto before = prefs::state().putCalls;
    {
        Graph g(host, host, host, host);
        const Result cold = g.coldStart(network("DO-NOT-OVERWRITE"));
        CHECK(prefs::state().putCalls == before);
        CHECK(snapshot(false) == identityAndTasks);
        if (!selected) {
            // Orphan or malformed first profile. Never select it or write
            // the fallback over uncertain media. Tasks are preserved in place.
            CHECK(!cold);
            return;
        }
        CHECK(cold && g.tasks.count() == 4);
        WifiCredentialProfile profile;
        CHECK(g.wifi.load(profile));
        CHECK(profile.ssidLength == strlen(selected) && !memcmp(profile.ssid, selected, profile.ssidLength));
        const bool old = !strcmp(selected, "OLD");
        CHECK(profile.generation == (replace && !old ? 2U : 1U));
        CHECK(profile.confirmed() == old);
        CHECK(profile.credentialLength == 8 && !memcmp(profile.credential, "fixture8", 8));
        clearWifiCredentialProfile(profile);
        TaskPollReport report;
        host.advance(60000);
        CHECK(g.tasks.poll(report) && !report.callbackInvoked);
        host.synchronized = true;
        CHECK(g.tasks.poll(report) && !report.callbackInvoked);
        const auto profiles = snapshot(true);
        host.advance(60000);
        CHECK(g.tasks.poll(report) && report.callbackInvoked && host.callbacks == 1);
        CHECK(profiles == snapshot(true));
    }
    host.reboot();
    host.synchronized = true;
    Graph g(host, host, host, host);
    CHECK(g.coldStart(network("ANOTHER")) && g.tasks.count() == 4);
    TaskPollReport report;
    host.advance(60000);
    CHECK(g.tasks.poll(report) && !report.callbackInvoked && host.callbacks == 1);
}

void run(bool replace, unsigned faultAt, prefs::PutMode mode, bool rotate = false) {
    prefs::reset();
    Host host;
    Entries identityAndTasks;
    const char* chosen = "TEST";
    {
        Graph g(host, host, host, host);
        seed(g, host, replace);
        const unsigned before = prefs::state().putCalls;
        CHECK(queue(g, host, replace));
        CHECK(before == prefs::state().putCalls);
        if (rotate) {
            auto rotated = host.admin;
            ++rotated.credentialVersion;
            rotated.secret[0] ^= 1;
            CHECK(g.access.rotateVerified(host.admin.credentialVersion, rotated));
            chosen = "OLD";
        }
        identityAndTasks = snapshot(false);
        if (faultAt == 1) prefs::failNext(mode);
        if (faultAt == 2) {
            firstPut = before + 1;
            selectorFault = mode;
            prefs::state().rpcHook = beforeSelector;
        }
        g.app.poll();
        CHECK(identityAndTasks == snapshot(false));
        CHECK(prefs::state().putCalls == before + (rotate ? 1 : faultAt ? faultAt : 2));
        const auto after = prefs::state().putCalls;
        if (faultAt || rotate) {
            CHECK(!g.app.committed() && g.app.requiresRecovery());
            if (faultAt) {
                // Valid RPC with corrupt readback is a different failure
                // from lost transport. The application still fences retry.
                if (mode != prefs::CorruptNextPut) CHECK(renesasUnoModemOwner().quarantined());
                if (faultAt == 1 || mode == prefs::RejectNextPut || mode == prefs::CorruptNextPut)
                    chosen = replace ? "OLD" : nullptr;
            }
        } else {
            CHECK(g.app.committed() && !g.app.requiresRecovery());
            uint8_t request[6] = {1, 6, 0, 0, 0, 6}, output[90], work[8];
            ByteView response;
            CHECK(g.app.handle(ByteView(request, 6), MutableByteSpan(work, 8),
                               MutableByteSpan(output, sizeof output), response));
            CHECK(response.size == 8 && output[1] == 0x86 && output[7] == 0);
            CHECK(output[6] == static_cast<uint8_t>(InitialCloudWifiOnlyState::Committed));
            // Duplicate sequence cannot enqueue a second credential update.
            CHECK(!g.app.handle(ByteView(request, 6), MutableByteSpan(work, 8),
                                MutableByteSpan(output, sizeof output), response));
        }
        g.app.poll();
        CHECK(prefs::state().putCalls == after);
    }
    checkBoot(host, chosen, identityAndTasks, replace);
}

// The generic credential codec admits more profiles than WiFiS3 can start.
// Keep the signed bytes valid and exercise the real owner, journal and reboot.
bool stationProfile(const WifiNetworkConfig& candidate, bool replace, bool supported) {
    prefs::reset();
    Host host;
    Entries identityAndTasks;
    bool ok;
    {
        Graph g(host, host, host, host);
        seed(g, host, replace);
        identityAndTasks = snapshot(false);
        const auto wifiBefore = snapshot(true);
        const auto before = prefs::state().putCalls;
        const Result stage = queue(g, host, replace, candidate);
        CHECK(prefs::state().putCalls == before);
        g.app.poll();
        const auto writes = prefs::state().putCalls - before;
        CHECK(snapshot(false) == identityAndTasks);
        ok = supported ? stage && g.app.committed() && writes == 2
                       : stage.code() == ErrorCode::UnsupportedFeature && !g.app.committed() &&
                         !g.app.requiresRecovery() && !writes && snapshot(true) == wifiBefore;
        std::cout << "auth=" << unsigned(candidate.authentication) << " length=" << candidate.credential.size
                  << " replace=" << replace << " staged=" << stage.ok() << " writes=" << writes << '\n';
    }
    if (!supported && replace && ok) checkBoot(host, "OLD", identityAndTasks, true);
    return ok;
}

bool fallbackProfile(const WifiNetworkConfig& candidate, bool existing) {
    prefs::reset();
    Host host;
    Graph g(host, host, host, host);
    seed(g, host, existing);
    const auto journal = snapshot(true), other = snapshot(false);
    const auto before = prefs::state().putCalls;
    const Result result = prepareUnoWifiStoredProfile(g.wifi, candidate);
    const auto writes = prefs::state().putCalls - before;
    std::cout << "raw PSK fallback existing=" << existing << " writes=" << writes << '\n';
    return (existing ? result.ok() : result.code() == ErrorCode::UnsupportedFeature) &&
           !writes && journal == snapshot(true) && other == snapshot(false);
}
}

int main() {
    bool profilesOk = true;
    for (bool replace : {false, true}) {
        auto candidate = network("TEST");
        for (auto mode : {WifiAuthentication::Wpa3Personal, WifiAuthentication::Wpa2Wpa3Personal}) {
            candidate.authentication = mode;
            profilesOk &= stationProfile(candidate, replace, false);
        }
        uint8_t hex[64];
        memset(hex, 'a', sizeof hex);
        candidate.authentication = WifiAuthentication::Wpa2Personal;
        candidate.credential = ByteView(hex, sizeof hex);
        profilesOk &= stationProfile(candidate, replace, false);
        profilesOk &= fallbackProfile(candidate, replace);
        candidate.credential = ByteView(hex, 63);
        profilesOk &= stationProfile(candidate, replace, true);
        candidate.authentication = WifiAuthentication::Open;
        candidate.credential = ByteView();
        profilesOk &= stationProfile(candidate, replace, true);
    }
    CHECK(profilesOk);
    run(false, 0, prefs::PutNormally);
    run(true, 0, prefs::PutNormally);
    run(true, 0, prefs::PutNormally, true);
    for (bool replace : {false, true}) {
        for (auto mode : {prefs::ApplyButReportFailure, prefs::ApplyButFailReadback,
                          prefs::ApplyButFailMetadata, prefs::CorruptNextPut}) {
            run(replace, 1, mode);
            run(replace, 2, mode);
        }
        run(replace, 2, prefs::RejectNextPut);
    }
    run(true, 1, prefs::RejectNextPut);
    std::cout << "UNO R4 shared Preferences: 22 initial/replacement/admin rotation and recovery cases PASS\n";
}
