#include <UnoWifiTaskHandover.h>
#include <TaskAuthorityFixture.h>
#include <BlinkerV2/core/Crc32.h>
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
    // The internal button-first entry must neither seed WiFi under these
    // records nor forget the existing network when awaiting a change.
    const auto original = snapshot(true);
    const unsigned writes = prefs::state().putCalls;
    CHECK(prepareUnoWifiButtonFirst(g.wifi));
    CHECK(g.wifi.hasActiveProfile() == replace);
    CHECK(snapshot(true) == original && prefs::state().putCalls == writes);
}

// Use the actual administrative proof application below its secure transport.
// No claim is made about performing an NN handshake or driving ArduinoBLE.
Result queue(Graph& g, Host& host, bool replace, const WifiNetworkConfig& profile = network("TEST"),
             uint32_t priorElapsed = 0) {
    g.window = true;
    g.openedAt = host.now - priorElapsed;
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

void checkBoot(Host& host, const char* selected, const Entries& identityAndTasks, bool replace,
               uint32_t generation = 0, const char* password = "fixture8", const char* rollback = nullptr) {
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
        CHECK(profile.generation == (generation ? generation : (replace && !old ? 2U : 1U)));
        CHECK(profile.confirmed() == old);
        CHECK(profile.credentialLength == 8 && !memcmp(profile.credential, password, 8));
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
    if (rollback) {
        const auto kept = snapshot(false);
        CHECK(g.wifi.rollbackToPrevious());
        WifiCredentialProfile previous;
        CHECK(g.wifi.load(previous) && previous.confirmed());
        CHECK(previous.ssidLength == strlen(rollback) && !memcmp(previous.ssid, rollback, previous.ssidLength));
        clearWifiCredentialProfile(previous);
        CHECK(snapshot(false) == kept);
    }
}

Graph* withdrawing;
void withdrawAfterSelector() {
    if (prefs::state().putCalls == firstPut) withdrawing->window = false;
    else prefs::state().rpcHook = withdrawAfterSelector;
}

// Decode the original on-media identity and networks across a firmware
// upgrade. The legacy envelope IDs changed, not the nested records.
void legacyEnvelope(const char* key, uint8_t id) {
    auto* entry = prefs::find(key);
    if (!entry) return;
    CHECK(entry->size > 20);
    entry->value[5] = id;
    const size_t offset = entry->size - 4;
    const uint32_t crc = computeCrc32(ByteView(entry->value, offset));
    for (unsigned i = 0; i < 4; ++i) entry->value[offset + i] = uint8_t(crc >> (24 - i * 8));
}

void markLegacyNetwork() {
    for (const char* key : {"ws0", "ws1"}) legacyEnvelope(key, 1);
    for (const char* key : {"w00", "w01"}) legacyEnvelope(key, 2);
    for (const char* key : {"w10", "w11"}) legacyEnvelope(key, 3);
}

// A rejected boot must leave even damaged media intact. For valid existing
// identities the same read-only guarantee applies without changing the ID.
bool checkIdentityBoot(Host& host, const char* name, ErrorCode expected, bool wifi = true) {
    const auto other = snapshot(false), networks = snapshot(true);
    const auto before = prefs::state().putCalls, callbacks = host.callbacks;
    const auto randomBefore = host.next;
    Graph g(host, host, host, host);
    const Result r = g.openProduct(host, wifi);
    const auto writes = prefs::state().putCalls - before;
    const bool ok = r.code() == expected && !writes && host.next == randomBefore &&
        callbacks == host.callbacks && snapshot(false) == other && snapshot(true) == networks &&
        (!r || !memcmp(g.id.bytes, testAuthority().deviceInstanceId, 16));
    std::cout << "identity=" << name << " code=" << int(r.code()) << " writes=" << writes
              << " random=" << (host.next != randomBefore) << " ok=" << ok << '\n';
    return ok;
}

bool identityBoots() {
    bool ok = true;
    prefs::reset();
    Host ble;
    {
        Graph g(ble, ble, ble, ble);
        CHECK(g.openProduct(ble, false) && prefs::state().putCalls == 1);
    }
    ble.reboot();
    ok &= checkIdentityBoot(ble, "ble-first", ErrorCode::Ok);

    // Empty product startup, a normal network change and both supported
    // clears leave the original instance intact, including on BLE startup.
    prefs::reset();
    Host fresh;
    {
        Graph g(fresh, fresh, fresh, fresh);
        CHECK(g.openProduct(fresh) && prefs::state().putCalls == 1);
        CHECK(prepareUnoWifiStoredProfile(g.wifi, network("FIRST")) && g.wifi.confirmActive());
        CHECK(g.wifi.commit(network("SECOND")) && g.wifi.confirmActive());
        CHECK(g.access.bootstrapAccess(7, fresh.admin));
        CHECK(g.wifi.clear() && g.access.eraseAccess());
    }
    fresh.reboot();
    ok &= checkIdentityBoot(fresh, "cleared-wifi", ErrorCode::Ok);
    fresh.reboot();
    ok &= checkIdentityBoot(fresh, "cleared-ble", ErrorCode::Ok, false);

    for (const char* mode : {"legacy", "missing", "missing-ble", "tombstone", "corrupt", "read-failure"}) {
        prefs::reset();
        Host host;
        {
            Graph g(host, host, host, host);
            seed(g, host, true); // actual access + confirmed WiFi + four persisted tasks
            if (!strcmp(mode, "tombstone")) CHECK(g.bank.deviceInstanceBlob().clear());
        }
        host.reboot();
        auto* first = prefs::find("di1");
        CHECK(first);
        ErrorCode expected = ErrorCode::StateConflict;
        if (!strcmp(mode, "legacy")) {
            legacyEnvelope("di1", 6);
            markLegacyNetwork();
            prefs::allocate("di0")->size = 1; // invalid sibling must not hide valid legacy ID
            expected = ErrorCode::Ok;
        } else if (!strcmp(mode, "corrupt")) {
            first->value[0] ^= 1;
            expected = ErrorCode::InvalidEncoding;
        } else if (!strcmp(mode, "read-failure")) {
            prefs::failRead("di1");
            expected = ErrorCode::WouldBlock;
        } else if (strcmp(mode, "tombstone")) {
            first->present = false;
        }
        ok &= checkIdentityBoot(host, mode, expected, strcmp(mode, "missing-ble") != 0);
    }

    // A retired factory installation could write confirmed WiFi before
    // there was a device identity. Never silently adopt or clear it.
    prefs::reset();
    Host factory;
    {
        RenesasUnoPreferencesBlobBank raw;
        WifiCredentialStoreConfig config;
        config.allowPlainFlash = true;
        WifiCredentialStore wifi(raw.wifiSelectorBlob(), raw.wifiSlot0Blob(), raw.wifiSlot1Blob(), config);
        CHECK(raw.begin() && wifi.begin());
        WifiCredentialProfile profile;
        profile.generation = 1;
        profile.authentication = WifiAuthentication::Wpa2Personal;
        profile.ssidLength = 7;
        profile.credentialLength = 8;
        memcpy(profile.ssid, "FACTORY", profile.ssidLength);
        memcpy(profile.credential, "fixture8", profile.credentialLength);
        profile.setConfirmed(true);
        CHECK(wifi.installConfirmed(profile));
        clearWifiCredentialProfile(profile);
        DeviceInstanceId unused;
        CHECK(DeviceInstanceIdStore(raw.deviceInstanceBlob()).load(unused).code() == ErrorCode::NotFound);
        markLegacyNetwork();
    }
    factory.reboot();
    ok &= checkIdentityBoot(factory, "legacy-wifi-only", ErrorCode::StateConflict);

    // A single physical key, including orphaned task/access records, is
    // enough evidence that this is not a pristine namespace.
    for (const char* key : {"ws0", "ws1", "w00", "w01", "w10", "w11", "ac0", "ac1", "ts0", "ts1", "cl1"}) {
        prefs::reset();
        Host host;
        prefs::allocate(key)->size = 1;
        ok &= checkIdentityBoot(host, key, ErrorCode::StateConflict, false);
    }
    for (bool malformed : {false, true}) {
        prefs::reset();
        Host host;
        prefs::failMetadata(prefs::MetadataType, "ts1", malformed);
        ok &= checkIdentityBoot(host, malformed ? "metadata" : "timeout",
            malformed ? ErrorCode::InvalidEncoding : ErrorCode::WouldBlock);
    }
    prefs::reset();
    Host slow;
    prefs::state().rpcMillis = MODEM_TIMEOUT / 12 + 1;
    ok &= checkIdentityBoot(slow, "deadline", ErrorCode::WouldBlock);

    // An empty read is not a write reservation. Even if another record
    // appears during generation or the second metadata pass fails, no ID
    // can be written with the stale admission.
    for (bool timeout : {false, true}) {
        prefs::reset();
        struct ChangeDuringGeneration : Host {
            bool timeout = false;
            Result fill(MutableByteSpan out) override {
                if (timeout) prefs::failMetadata(prefs::MetadataType, "ts1");
                else prefs::allocate("ac1")->size = 1;
                return Host::fill(out);
            }
        } host;
        host.timeout = timeout;
        Graph g(host, host, host, host);
        const Result r = g.openProduct(host);
        const bool safe = r.code() == (timeout ? ErrorCode::WouldBlock : ErrorCode::StateConflict) &&
            !prefs::state().putCalls && !prefs::find("di0") && !prefs::find("di1") &&
            (timeout ? renesasUnoModemOwner().quarantined() : prefs::find("ac1") != nullptr);
        std::cout << "recheck=" << (timeout ? "timeout" : "appeared") << " ok=" << safe << '\n';
        ok &= safe;
    }

    // A first write can fail even after the new record reached storage.
    // Restart, keep the exact surviving ID, and never overwrite bad bytes.
    for (auto fault : {prefs::ApplyButReportFailure, prefs::ApplyButFailReadback,
                       prefs::ApplyButFailMetadata, prefs::CorruptNextPut, prefs::RejectNextPut}) {
        prefs::reset();
        Host host;
        {
            Graph g(host, host, host, host);
            prefs::failNext(fault);
            CHECK(!g.openProduct(host) && prefs::state().putCalls == 1);
        }
        host.reboot();
        if (fault == prefs::RejectNextPut) {
            CHECK(snapshot(false).empty() && snapshot(true).empty());
            Graph g(host, host, host, host);
            CHECK(g.openProduct(host) && prefs::state().putCalls == 2);
        } else {
            ok &= checkIdentityBoot(host, "power-loss",
                fault == prefs::CorruptNextPut ? ErrorCode::InvalidEncoding : ErrorCode::Ok);
        }
    }
    return ok;
}

// Recreate both owners between authenticated attempts. B is durable, but
// association may not have completed by the time a user selects C.
enum class Next { Different, Same, Password, Confirmed, Empty, Original, Withdraw, CorruptPrior, Rotate };
bool consecutive(Next which, unsigned faultAt = 0, prefs::PutMode mode = prefs::PutNormally) {
    prefs::reset();
    Host host;
    const bool empty = which == Next::Empty, confirmed = which == Next::Confirmed;
    Entries identityAndTasks;
    {
        Graph g(host, host, host, host);
        seed(g, host, !empty);
        identityAndTasks = snapshot(false);
        CHECK(queue(g, host, !empty, network("SECOND")));
        g.app.poll();
        CHECK(g.app.committed());
        if (confirmed) CHECK(g.wifi.confirmActive());
    }
    host.reboot();
    const bool same = which == Next::Same, password = which == Next::Password;
    const bool original = which == Next::Original, withdrawn = which == Next::Withdraw;
    const bool corrupt = which == Next::CorruptPrior, rotate = which == Next::Rotate;
    const char* target = original ? "OLD" : same || password ? "SECOND" : "THIRD";
    bool ok;
    {
        Graph g(host, host, host, host);
        CHECK(g.coldStart(network("FALLBACK")) && g.tasks.count() == 4);
        WifiCredentialProfile active;
        CHECK(g.wifi.load(active) && active.confirmed() == confirmed);
        CHECK(active.ssidLength == 6 && !memcmp(active.ssid, "SECOND", 6));
        clearWifiCredentialProfile(active);
        if (corrupt) {
            // The UNO bank has two physical records per logical credential slot.
            for (const char* key : {"w00", "w01"}) {
                CHECK(prefs::find(key));
                prefs::find(key)->value[0] ^= 1;
            }
        }
        const auto prior = snapshot(true);
        const unsigned queued = prefs::state().putCalls;
        auto candidate = network(target);
        if (password) candidate.credential = ByteView(reinterpret_cast<const uint8_t*>("changed8"), 8);
        CHECK(queue(g, host, true, candidate));
        CHECK(prefs::state().putCalls == queued);
        if (rotate) {
            auto newer = host.admin;
            ++newer.credentialVersion;
            newer.secret[0] ^= 1;
            CHECK(g.access.rotateVerified(host.admin.credentialVersion, newer));
            identityAndTasks = snapshot(false);
        }
        const unsigned before = prefs::state().putCalls;
        if (faultAt == 1) prefs::failNext(mode);
        if (faultAt > 1) {
            firstPut = before + faultAt - 1;
            selectorFault = mode;
            prefs::state().rpcHook = beforeSelector;
        }
        if (withdrawn) {
            firstPut = before + 1;
            withdrawing = &g;
            prefs::state().rpcHook = withdrawAfterSelector;
        }
        g.app.poll();
        prefs::state().rpcHook = nullptr;
        withdrawing = nullptr;
        const unsigned writes = prefs::state().putCalls - before;
        const unsigned expected = faultAt ? faultAt : (same || corrupt || rotate) ? 0U :
            (original || withdrawn) ? 1U : (confirmed || empty) ? 2U : 3U;
        const bool failed = faultAt || withdrawn || corrupt || rotate;
        ok = writes == expected && g.app.requiresRecovery() == failed && g.app.committed() != failed;
        if (same || corrupt || rotate) ok &= snapshot(true) == prior;
        g.app.poll();
        CHECK(prefs::state().putCalls == before + writes && snapshot(false) == identityAndTasks);
        std::cout << "next=" << int(which) << " fault=" << faultAt << "/" << int(mode)
                  << " writes=" << writes << " committed=" << g.app.committed();
    }
    const bool applied = mode != prefs::RejectNextPut && mode != prefs::CorruptNextPut;
    const bool second = corrupt || rotate || (faultAt == 1 && !applied);
    const bool old = withdrawn || original || (faultAt && !second && !(faultAt == 3 && applied));
    const char* selected = old ? "OLD" : second ? "SECOND" : target;
    const char* rollback = old || empty || corrupt ? nullptr : confirmed ? "SECOND" : "OLD";
    host.reboot();
    {
        Graph verify(host, host, host, host);
        CHECK(verify.openExisting());
        WifiCredentialProfile p;
        const bool selectedOk = verify.wifi.load(p) && p.confirmed() == old &&
            p.ssidLength == strlen(selected) && !memcmp(p.ssid, selected, p.ssidLength);
        clearWifiCredentialProfile(p);
        const bool retained = !rollback || (verify.wifi.loadPrevious(p) && p.confirmed() &&
            p.ssidLength == strlen(rollback) && !memcmp(p.ssid, rollback, p.ssidLength));
        clearWifiCredentialProfile(p);
        ok &= selectedOk && retained;
        std::cout << " selected=" << selectedOk << " rollback=" << retained << " ok=" << ok << '\n';
    }
    if (!ok) return false;
    checkBoot(host, selected, identityAndTasks, true, old ? 1 : confirmed ? 3 : 2,
              password ? "changed8" : "fixture8", rollback);
    return true;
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

// The application starts after physical setup (and possibly enrollment).
// Advance the product clock in the first administrator read, after the
// physical purpose check, before dispatching a synchronous journal change.
Host* timedHost;
unsigned crossAtRpc;
void crossDuringRootRead() {
    if (prefs::state().rpcCalls == crossAtRpc) timedHost->advance(1);
    else prefs::state().rpcHook = crossDuringRootRead;
}

bool physicalDeadline(bool replace, uint32_t elapsed) {
    prefs::reset();
    Host host;
    host.now = UINT32_MAX - 75000U; // physical opening precedes millis rollover
    constexpr uint32_t prior = 1000;
    host.deadline += elapsed - prior;
    const bool inTime = elapsed < 60000;
    Entries other;
    {
        Graph g(host, host, host, host);
        seed(g, host, replace);
        other = snapshot(false);
        const auto networks = snapshot(true);
        const auto before = prefs::state().putCalls;
        CHECK(queue(g, host, replace, network("TEST"), prior));
        // Determine the number of RPCs in this purpose check without
        // depending on internal Preferences key names or read counts.
        const auto from = prefs::state().rpcCalls;
        WifiCredentialProfile active;
        CHECK(replace ? g.wifi.load(active) : g.wifi.verifyInitialNetworkEmpty());
        clearWifiCredentialProfile(active);
        const auto purposeReads = prefs::state().rpcCalls - from;
        host.advance(elapsed - prior - 1);
        timedHost = &host;
        crossAtRpc = prefs::state().rpcCalls + purposeReads + 1;
        prefs::state().rpcHook = crossDuringRootRead;
        g.app.poll();
        prefs::state().rpcHook = nullptr;
        timedHost = nullptr;
        CHECK(host.now - g.openedAt == elapsed && other == snapshot(false));
        const unsigned writes = prefs::state().putCalls - before;
        g.app.poll();
        CHECK(prefs::state().putCalls == before + writes && other == snapshot(false));
        const bool ok = g.app.committed() == inTime && writes == (inTime ? 2U : 0U) &&
                        (inTime || snapshot(true) == networks);
        std::cout << "physical=" << elapsed << " replace=" << replace << " writes=" << writes
                  << " committed=" << g.app.committed() << " ok=" << ok << '\n';
        if (!ok) return false;
    }
    if (replace || inTime) checkBoot(host, inTime ? "TEST" : "OLD", other, replace);
    else {
        host.reboot();
        Graph restored(host, host, host, host);
        const auto before = prefs::state().putCalls;
        CHECK(restored.openProduct(host) && restored.wifi.verifyInitialNetworkEmpty());
        CHECK(restored.tasks.begin() && restored.tasks.count() == 4);
        CHECK(before == prefs::state().putCalls && other == snapshot(false));
    }
    return true;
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
    bool deadlineOk = true;
    for (bool replace : {false, true}) {
        deadlineOk &= physicalDeadline(replace, 59999);
        deadlineOk &= physicalDeadline(replace, 60000);
    }
    CHECK(deadlineOk);
    CHECK(identityBoots());
    bool replacementsOk = true;
    for (Next next : {Next::Different, Next::Same, Next::Password, Next::Confirmed, Next::Empty,
                      Next::Original, Next::Withdraw, Next::CorruptPrior, Next::Rotate})
        replacementsOk &= consecutive(next);
    for (auto mode : {prefs::ApplyButReportFailure, prefs::ApplyButFailReadback,
                      prefs::ApplyButFailMetadata, prefs::CorruptNextPut, prefs::RejectNextPut})
        for (unsigned fault = 1; fault <= 3; ++fault)
            replacementsOk &= consecutive(Next::Different, fault, mode);
    CHECK(replacementsOk);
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
    std::cout << "UNO R4 shared Preferences identity recovery, consecutive handovers, "
                 "station profiles and initial/replacement/admin recovery PASS\n";
}
