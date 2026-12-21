// Product-level startup on the real UNO WiFi entry. SDK boundaries only.
#define BLINKER_UNO_TEST_CARRIER_FIXTURE_ONLY
#include "../../host/test_uno_secure_carrier_main.cpp"
#include <BlinkerWiFi.h>
#include <Ed25519.h>

CWifi WiFi;
static void resetDisconnectedRadio() {
    WiFi.reset();
    WiFi.statusResult = WL_DISCONNECTED;
}

#if !defined(BLINKER_UNO_TEST_BUTTON_SKETCH)
BLINKER_PROPERTY(power, bool, blinker::readWrite());
#endif
Result blinker::PlatformHardwareRandom::fill(MutableByteSpan out) {
    static Random deterministic;
    return deterministic.fill(out);
}

namespace {
namespace prefs = fake_preferences;
using integration::official_detail::RenesasUnoDeviceKeyWifiProduct;
constexpr char key[] = "AQIDBAUGBwgJCgsMDQ4PEBESExQVFhcYGRobHB0eHyA";
const FieldSpec fields[] = {
    FieldSpec(StringView("ready"), EndpointKind::Property, ValueType::Boolean,
              static_cast<uint8_t>(AccessRead | AccessNotify))
};

struct Boot {
    ClientStorage<1, 256, 128, 16> storage;
    Client client;
    RenesasUnoDeviceKeyWifiProduct product;
    IProductLifecycle& lifecycle;

    static DeviceRuntimeConfig config() {
        DeviceRuntimeConfig cfg;
        cfg.maxFrameSize = cfg.maxReassemblySize = 256;
        return cfg;
    }
    Boot(): client(storage.buffers(fields), config()), lifecycle(product.lifecycle()) {}
    Result start(StringView ssid, StringView password) {
        Result r = product.configure(ssid, password, key);
        if (r) r = lifecycle.attach(client);
        if (r) r = lifecycle.start();
        return r;
    }
    void tick(uint32_t elapsed = 0) {
        prefs::state().nowMillis += elapsed;
        lifecycle.poll(5000);
    }
    int finishJoin() {
        WiFi.statusResult = WL_CONNECTED;
        const unsigned reads = WiFi.ssidCalls;
#if defined(BLINKER_INTERNAL_R4_UNO_SECURE_CARRIER)
        const unsigned statuses = WiFi.statusCalls;
        const unsigned writes = prefs::state().putCalls;
        tick();
        CHECK(WiFi.statusCalls == statuses + 1 && WiFi.ssidCalls == reads);
        CHECK(!lifecycle.status().networkReady && prefs::state().putCalls == writes);
        tick();
        CHECK(WiFi.statusCalls == statuses + 1 && WiFi.ssidCalls == reads + 1);
        CHECK(!lifecycle.status().networkReady && prefs::state().putCalls == writes);
#endif
        tick();
        CHECK(lifecycle.status().networkReady);
#if defined(BLINKER_INTERNAL_R4_UNO_SECURE_CARRIER)
        CHECK(WiFi.statusCalls == statuses + 2 && WiFi.ssidCalls == reads + 1);
#else
        CHECK(WiFi.ssidCalls == reads);
#endif
        return 0;
    }
#if defined(BLINKER_INTERNAL_R4_UNO_SECURE_CARRIER)
    bool press(Bridge& bridge) {
        modem.bridge = &bridge;
        buttonLevel = LOW;
        tick();
        tick(3500);  // A switch held at power-up cannot open a session.
        if (bridge.calls) return false;
        buttonLevel = HIGH;
        tick();
        buttonLevel = LOW;
        tick();
        tick(2999);
        if (bridge.calls) return false;
        tick(1);
        buttonLevel = HIGH;
        return bridge.state == State::Advertising;
    }
    bool send(Bridge& bridge, const std::vector<uint8_t>& msg, Kind kind = Kind::Transport) {
        bridge.feed(msg, kind);
        for (unsigned i = 0; i != 32 && bridge.sent != bridge.msg; ++i) tick();
        return bridge.state == State::TransportIdle && bridge.sent == bridge.msg;
    }
#endif
    ~Boot() {
        lifecycle.stop();
#if defined(BLINKER_INTERNAL_R4_UNO_SECURE_CARRIER)
        modem.bridge = nullptr;
#endif
    }
};

#if defined(BLINKER_INTERNAL_R4_UNO_SECURE_CARRIER) && !defined(BLINKER_UNO_TEST_BUTTON_FIXTURE_ONLY)
int cancelledRejoin() {
    WiFi.reset();
    RenesasUnoWifiStation station;
    Fixture phone;
    WiFi.statusResult = WL_CONNECTED;
    CHECK(station.start(phone.network()));
    WiFi.statusResult = WL_DISCONNECTED;
    station.poll();
    CHECK(WiFi.beginCalls == 0);
    station.stop(); // New generation supersedes a pending join.
    station.poll();
    CHECK(WiFi.beginCalls == 0);

    WiFi.statusResult = WL_CONNECTED;
    uint8_t name[] = {'A', 'P'};
    WifiNetworkConfig open;
    open.ssid = ByteView(name, sizeof name);
    CHECK(station.start(open));
    name[0] = 'X'; // The borrowed start() input is no longer available.
    WiFi.statusResult = WL_DISCONNECTED;
    station.poll();
    station.poll();
    CHECK(WiFi.beginCalls == 1 && WiFi.openBegin && !strcmp(WiFi.lastSsid, "AP"));
    station.stop();

    // Model the station's final status read completing at the deadline.
    // No late candidate may be submitted, even across millis() rollover.
    const uint32_t saved = prefs::state().nowMillis;
    prefs::state().nowMillis = UINT32_MAX - 1000U;
    WiFi.statusResult = WL_CONNECTED;
    CHECK(station.start(phone.network()));
    WiFi.statusResult = WL_DISCONNECTED;
    prefs::state().nowMillis += 29999U;
    station.poll();
    ++prefs::state().nowMillis;
    const auto before = WiFi.statusCalls;
    station.poll();
    CHECK(WiFi.statusCalls == before + 1 && WiFi.beginCalls == 1);
    station.stop();
    prefs::state().nowMillis = saved;
    return 0;
}

int firstJoin() {
    // No existing profile. An empty name alone is not evidence of a fresh radio.
    for (const char* name : {"", "OTHER"}) {
        prefs::reset();
        WiFi.reset();
        WiFi.associatedSsid = name;
        WiFi.statusResult = WL_IDLE_STATUS;
        Boot b;
        CHECK(b.start("TEST", "password"));
        const unsigned before = prefs::state().putCalls;
        if (!name[0]) {
            CHECK(WiFi.disconnectCalls == 1 && WiFi.beginCalls == 0);
            b.tick(100);
            CHECK(!WiFi.beginCalls && !b.lifecycle.status().networkReady);
            WiFi.statusResult = WL_DISCONNECTED;
            b.tick();
            CHECK(!WiFi.beginCalls);
            b.tick();
        } else {
            CHECK(!WiFi.disconnectCalls);
        }
        CHECK(WiFi.beginCalls == 1 && !strcmp(WiFi.lastSsid, "TEST"));
        CHECK(!b.lifecycle.status().networkReady && prefs::state().putCalls == before);
        WiFi.associatedSsid = nullptr;
        CHECK(b.finishJoin() == 0 && prefs::state().putCalls == before + 1);
    }
    return 0;
}

// The RA4 can restart with a staged password while WiFiS3 still reports
// the older, same-name link. Simulate the two power domains separately.
enum class Rejoin { Accepted, Rejected, Stuck, InitialIdle, InitialQueriesFailed, Unresolved, DeferredStart,
                    Reattached, RecheckUnavailable, ReattachedTimeout };

int sameNameReboot(Rejoin test, uint32_t beginAtMs = 0U) {
    prefs::reset();
    resetDisconnectedRadio();
    {
        Boot b;
        CHECK(b.start("TEST", "password") && b.finishJoin() == 0);
    }
    prefs::reboot();
    {
        RenesasUnoPreferencesBlobBank bank(RenesasUnoStorageConfig::product());
        CHECK(bank.begin());
        WifiCredentialStoreConfig config;
        config.allowPlainFlash = true;
        WifiCredentialStore store(bank.wifiSelectorBlob(), bank.wifiSlot0Blob(),
                                  bank.wifiSlot1Blob(), config);
        Fixture phone;
        CHECK(store.begin() && store.commit(phone.network()));
        WifiCredentialProfile profile;
        CHECK(store.load(profile) && !profile.confirmed());
        clearWifiCredentialProfile(profile);
    }
    prefs::reboot();
    WiFi.reset();
    const bool missingName = test == Rejoin::InitialQueriesFailed || test == Rejoin::Unresolved;
    const bool stuck = test == Rejoin::Stuck || test == Rejoin::Unresolved || test == Rejoin::ReattachedTimeout;
    const bool deferred = test == Rejoin::DeferredStart;
    const bool expired = deferred && beginAtMs >= 30000U;
    if (deferred) prefs::state().nowMillis = UINT32_MAX - 15000U;
    WiFi.associatedSsid = missingName ? "" : "TEST";
    // WiFiS3 can return idle for a failed initial status query even though the
    // radio still reports the previous association under the old password.
    const bool idle = test == Rejoin::InitialIdle || missingName;
    WiFi.statusResult = idle ? WL_IDLE_STATUS : WL_CONNECTED;
    if (stuck && test != Rejoin::ReattachedTimeout) WiFi.disconnectResult = 0;
    const unsigned writes = prefs::state().putCalls;
    {
        Boot b;
        CHECK(b.start("OTHER", "password"));
        // Recover the two queries while the radio still uses the old key.
        if (test != Rejoin::Unresolved) {
            WiFi.associatedSsid = "TEST";
            WiFi.statusResult = WL_CONNECTED;
        }
        for (unsigned i = 0; i != 5; ++i) b.tick(50);
        if (b.lifecycle.status().networkReady || prefs::state().putCalls != writes) {
            fprintf(stderr, "Old same-name association changed staged credentials: ready=%d writes=%u\n",
                    int(b.lifecycle.status().networkReady), prefs::state().putCalls - writes);
        }
        CHECK(!b.lifecycle.status().networkReady && prefs::state().putCalls == writes);
        CHECK(WiFi.disconnectCalls == 1 && WiFi.beginCalls == 0);
        WiFi.statusResult = WL_IDLE_STATUS; // WiFiS3 also returns zero for an RPC error.
        b.tick();
        CHECK(WiFi.beginCalls == 0 && prefs::state().putCalls == writes);
        if (stuck) {
            if (test == Rejoin::Stuck) WiFi.statusResult = WL_CONNECTED;
            if (test == Rejoin::ReattachedTimeout) {
                WiFi.statusResult = WL_DISCONNECTED;
                b.tick();
                WiFi.statusResult = WL_CONNECTED;
                b.tick();
                CHECK(!WiFi.beginCalls && prefs::state().putCalls == writes);
            }
            b.tick(29749);
            CHECK(WiFi.beginCalls == 0 && prefs::state().putCalls == writes);
            b.tick(1); // Still attached at the deadline. Roll back without trying the candidate.
            CHECK(!b.lifecycle.status().networkReady && WiFi.beginCalls == 0);
            CHECK(prefs::state().putCalls == writes + 1);
        }
        WiFi.statusResult = WL_DISCONNECTED;
        WiFi.associatedSsid = nullptr;
        // A disconnect observation only queues begin(). The next poll may
        // fall outside the original join window, even across millis() wrap.
        b.tick(deferred ? 29748U : 0U);
        CHECK(!WiFi.beginCalls && !b.lifecycle.status().networkReady);
        if (test == Rejoin::Reattached || test == Rejoin::RecheckUnavailable) {
            // The radio can reconnect on its own between the disconnect
            // observation and the queued begin. A failed status read is
            // equally inconclusive. Neither can validate the new password.
            WiFi.associatedSsid = "TEST";
            WiFi.statusResult = test == Rejoin::Reattached ? WL_CONNECTED : WL_IDLE_STATUS;
            b.tick();
            WiFi.statusResult = WL_CONNECTED;
            for (unsigned i = 0; i < 4; ++i) b.tick(50);
            CHECK(!b.lifecycle.status().networkReady && prefs::state().putCalls == writes);
            CHECK(!WiFi.beginCalls);
            WiFi.statusResult = WL_DISCONNECTED;
            b.tick();
            CHECK(!WiFi.beginCalls);
        }
        b.tick(deferred ? beginAtMs - 29998U : 0U);
        if (deferred && WiFi.beginCalls != 1U) {
            fprintf(stderr, "Deferred join at %lu ms issued %u begins\n",
                    static_cast<unsigned long>(beginAtMs), WiFi.beginCalls);
        }
        CHECK(WiFi.beginCalls == 1 && !strcmp(WiFi.lastSsid, "TEST"));
        CHECK(!strcmp(WiFi.lastPassword, stuck || expired ? "password" : "fixture8"));
        CHECK(!b.lifecycle.status().networkReady);
        CHECK(prefs::state().putCalls == writes + (stuck || expired ? 1U : 0U));
        if (test == Rejoin::Rejected) {
            WiFi.statusResult = WL_CONNECT_FAILED;
            b.tick();
            CHECK(WiFi.beginCalls == 2 && !strcmp(WiFi.lastPassword, "password"));
        }
        CHECK(b.finishJoin() == 0 && prefs::state().putCalls == writes + 1);
    }
    prefs::reboot();
    resetDisconnectedRadio();
    Boot rebooted;
    CHECK(rebooted.start("OTHER", "password"));
    CHECK(!strcmp(WiFi.lastSsid, "TEST"));
    CHECK(!strcmp(WiFi.lastPassword, stuck || expired || test == Rejoin::Rejected
                                     ? "password" : "fixture8"));
    CHECK(rebooted.finishJoin() == 0 && prefs::state().putCalls == writes + 1);
    return 0;
}

enum class Replacement { Failed, ColdTimeout, ColdRecheck, Confirmed, NoConfirmedPrior, DamagedPrior, WriteFailed };

int replaceNetwork(Replacement test, uint32_t lastCheckMs = 0U) {
    prefs::reset();
    resetDisconnectedRadio();
    {
        Boot b;
        CHECK(b.start("OLD", "password"));
        if (test != Replacement::NoConfirmedPrior) {
            CHECK(b.finishJoin() == 0);
        }
    }
    prefs::reboot();
    Fixture phone;
    {
        RenesasUnoPreferencesBlobBank bank(RenesasUnoStorageConfig::product());
        CHECK(bank.begin());
        DeviceAccessStore access(bank.deviceAccessBlob());
        CHECK(access.bootstrapAccess(7, phone.admin));
        bank.end();
    }
    prefs::reboot();
    resetDisconnectedRadio();
    {
        Bridge bridge;
        Boot b;
        CHECK(b.start("OTHER", "password") && !strcmp(WiFi.lastSsid, "OLD"));
        CHECK(b.press(bridge) && bridge.mode == Mode::AdminWifi);
        const unsigned before = prefs::state().putCalls;
        CHECK(b.send(bridge, Fixture::message(1,1), Kind::InitiatorHandshake));
        CHECK(bridge.output.size() == sizeof(phone.hello));
        memcpy(phone.hello, bridge.output.data(), sizeof(phone.hello));
        auto challenge = Fixture::message(2,2,23);
        challenge[6] = static_cast<uint8_t>(UnoWifiPurpose::ReplaceNetwork);
        fill(challenge.data()+7,16,112);
        CHECK(b.send(bridge, challenge));
        CHECK(b.send(bridge, phone.auth(false, UnoWifiPurpose::ReplaceNetwork)));
        CHECK(b.send(bridge, phone.stage()) && prefs::state().putCalls == before);
        CHECK(b.send(bridge, Fixture::message(5,5)));
        CHECK(b.send(bridge, Fixture::message(6,6)) && bridge.output.size() == 8 && bridge.output[6] == 4);
        CHECK(b.product.extension().wifiCommitObserved() && prefs::state().putCalls == before + 2);
        CHECK(WiFi.beginCalls == 1);
        b.tick(60000);
        CHECK(bridge.state == State::Closed && !b.product.extension().requiresRecovery());
        CHECK(WiFi.beginCalls == 2 && !strcmp(WiFi.lastSsid, "TEST"));
        CHECK(!b.lifecycle.status().networkReady);
        if (test == Replacement::Confirmed) {
            // The modem can still report its old association, or no SSID,
            // after the zero-wait begin. Neither confirms a new profile.
            const unsigned writes = prefs::state().putCalls;
            WiFi.statusResult = WL_CONNECTED;
            for (const char* ssid : {"OLD", "", "TEST-2", "TES", "test"}) {
                WiFi.associatedSsid = ssid;
                b.tick(1000);
                b.tick();
                CHECK(!b.lifecycle.status().networkReady);
                CHECK(prefs::state().putCalls == writes);
                CHECK(WiFi.beginCalls == 2);
            }
            WiFi.associatedSsid = "TEST";
            // A match is insufficient if the association then disappears.
            b.tick();
            b.tick();
            WiFi.statusResult = WL_IDLE_STATUS;
            b.tick();
            CHECK(!b.lifecycle.status().networkReady && prefs::state().putCalls == writes);
            CHECK(b.finishJoin() == 0);
            CHECK(b.lifecycle.status().networkReady && prefs::state().putCalls == writes + 1);
            const unsigned reads = WiFi.ssidCalls;
            b.tick();
            CHECK(b.lifecycle.status().networkReady && WiFi.ssidCalls == reads);
        }
        if (test != Replacement::ColdTimeout && test != Replacement::ColdRecheck &&
            test != Replacement::DamagedPrior) {
            const unsigned writes = prefs::state().putCalls;
            if (test == Replacement::WriteFailed) prefs::failNext(prefs::RejectNextPut);
            WiFi.statusResult = WL_CONNECT_FAILED;
            b.tick();
            CHECK(!b.lifecycle.status().networkReady);
            b.tick(5000);
            if (test == Replacement::WriteFailed) {
                CHECK(WiFi.beginCalls == 2 && !b.lifecycle.status().networkReady);
                CHECK(prefs::state().putCalls == writes + 1);
            } else {
                const bool restore = test == Replacement::Failed;
                CHECK(!strcmp(WiFi.lastSsid, restore ? "OLD" : "TEST"));
                CHECK(WiFi.beginCalls == 3);
                b.tick();
                b.tick(5000);
                CHECK(WiFi.beginCalls == 4 && !strcmp(WiFi.lastSsid, restore ? "OLD" : "TEST"));
                CHECK(prefs::state().putCalls == writes + (restore ? 1U : 0U));
            }
        }
    }
    prefs::reboot();
    resetDisconnectedRadio();
    if (test == Replacement::DamagedPrior) {
        RenesasUnoPreferencesBlobBank bank(RenesasUnoStorageConfig::product());
        CHECK(bank.begin());
        const uint8_t invalid[] = {1, 2, 3};
        CHECK(bank.wifiSlot0Blob().replace(ByteView(invalid, sizeof invalid)));
        bank.end();
        prefs::reboot();
    }
    const unsigned writes = prefs::state().putCalls;
    // These deadline tests expect an immediate rollback join. Model an
    // immediate disconnect here; sameNameReboot covers the delayed case.
    WiFi.disconnectClearsConnected = true;
    if (test == Replacement::ColdRecheck) prefs::state().nowMillis = UINT32_MAX - 15000U;
    Boot b;
    CHECK(b.start("OTHER", "password"));
    CHECK(!strcmp(WiFi.lastSsid, test == Replacement::Failed ? "OLD" : "TEST"));
    if (test == Replacement::ColdRecheck) {
        // Start and match the requested SSID inside the join window. Only
        // the final connected result can reach the deadline, across wrap.
        const unsigned beforeMatch = WiFi.ssidCalls;
        WiFi.statusResult = WL_CONNECTED;
        b.tick(29997U);
        b.tick(1U);
        CHECK(WiFi.ssidCalls == beforeMatch + 1 && !b.lifecycle.status().networkReady);
        CHECK(prefs::state().putCalls == writes);
        b.tick(lastCheckMs - 29998U);
        const bool onTime = lastCheckMs < 30000U;
        if (b.lifecycle.status().networkReady != onTime) {
            fprintf(stderr, "Final association at %lu ms: networkReady=%d\n",
                    static_cast<unsigned long>(lastCheckMs), int(!onTime));
        }
        CHECK(b.lifecycle.status().networkReady == onTime);
        CHECK(WiFi.beginCalls == (onTime ? 1U : 2U));
        CHECK(!strcmp(WiFi.lastSsid, onTime ? "TEST" : "OLD"));
        CHECK(prefs::state().putCalls == writes + 1);
        if (!onTime) CHECK(b.finishJoin() == 0);
        return 0;
    }
    if (test == Replacement::ColdTimeout || test == Replacement::DamagedPrior) {
        if (test == Replacement::ColdTimeout) {
            WiFi.statusResult = WL_CONNECTED;
            WiFi.associatedSsid = "OLD";
            b.tick();
            b.tick();
        }
        b.tick(29999);
        CHECK(WiFi.beginCalls == 1 && !b.lifecycle.status().networkReady);
        CHECK(prefs::state().putCalls == writes);
        b.tick(1);
        WiFi.statusResult = WL_IDLE_STATUS;
        b.tick(5000);
        const bool restore = test == Replacement::ColdTimeout;
        if (!restore) {
            // Damaged fallback leaves TEST selected. With an ambiguous status
            // the retained name must not qualify as a fresh association.
            CHECK(!b.lifecycle.status().networkReady && WiFi.beginCalls == 1);
            CHECK(prefs::state().putCalls == writes);
            WiFi.statusResult = WL_DISCONNECTED;
            b.tick();
            b.tick();
        }
        CHECK(WiFi.beginCalls == 2 && !strcmp(WiFi.lastSsid, restore ? "OLD" : "TEST"));
        CHECK(prefs::state().putCalls == writes + (restore ? 1U : 0U));
    }
    CHECK(!b.lifecycle.status().networkReady);
    CHECK(b.finishJoin() == 0);
    return 0;
}
#endif
}

#ifndef BLINKER_UNO_TEST_BUTTON_FIXTURE_ONLY
int main() {
    resetDisconnectedRadio();
    fake_ed25519::state().accepted = false;
    prefs::reset();
    { Boot b; CHECK(!b.product.configure("", "", "bad")); }
    { Boot b; CHECK(!b.product.configure("", "password", key)); }
#if !defined(BLINKER_INTERNAL_R4_UNO_BUTTON_FIRST)
    { Boot b; CHECK(!b.start("", "")); }
#else
    { Boot b; CHECK(!b.start(StringView(), "")); }
    {
        Bridge bridge;
        Boot b;
        CHECK(b.start("", ""));
        CHECK(WiFi.beginCalls == 0 && prefs::state().putCalls == 1);
        CHECK(b.lifecycle.status().state == ProductLifecycleState::Provisioning);
        CHECK(b.lifecycle.capabilities().supports(ProductCapabilityBleSetup));
        CHECK(b.press(bridge));
        CHECK(bridge.mode == Mode::FirstEnrollment && prefs::state().putCalls == 1);
        b.lifecycle.stop();
        CHECK(!b.product.extension().requiresRecovery() && bridge.state == State::Closed);
        puts("No default profile. Held button ignored. Physical press opened enrollment only.");
    }
    // Install only a test admin, without pretending we ran signed enrollment.
    Fixture phone;
    prefs::reboot();
    {
        RenesasUnoPreferencesBlobBank bank(RenesasUnoStorageConfig::product());
        CHECK(bank.begin());
        DeviceAccessStore access(bank.deviceAccessBlob());
        CHECK(access.bootstrapAccess(7, phone.admin));
        bank.end();
    }
    prefs::reboot();
    {
        const unsigned before = prefs::state().putCalls;
        Bridge bridge;
        Boot b;
        CHECK(b.start("", "") && WiFi.beginCalls == 0);
        CHECK(b.press(bridge) && bridge.mode == Mode::AdminWifi);
        CHECK(b.send(bridge, Fixture::message(1,1), Kind::InitiatorHandshake));
        CHECK(bridge.output.size() == sizeof(phone.hello));
        memcpy(phone.hello, bridge.output.data(), sizeof(phone.hello));
        auto challenge = Fixture::message(2,2,23);
        challenge[6] = static_cast<uint8_t>(UnoWifiPurpose::EmptyNetwork);
        fill(challenge.data()+7,16,112);
        CHECK(b.send(bridge, challenge));
        UnoWifiProofContext proof;
        proof.purpose = UnoWifiPurpose::EmptyNetwork;
        proof.instance = ByteView(phone.hello + 6, 16);
        proof.session = ByteView(phone.hello + 22, 16);
        proof.locator = ByteView(phone.hello + 38, 8);
        proof.transcript = ByteView(bridge.transcript, 32);
        proof.controllerId = phone.admin.id();
        proof.epoch = phone.admin.ownershipGeneration;
        proof.credentialVersion = phone.admin.credentialVersion;
        proof.permissions = phone.admin.permissions;
        proof.deviceNonce = ByteView(phone.hello + 74, 16);
        proof.clientNonce = ByteView(challenge.data() + 7, 16);
        uint8_t expected[32];
        CHECK(computeUnoWifiAdminProof(phone.admin.authenticationSecret(), proof,
                                       UnoWifiProofRole::Device, MutableByteSpan(expected, sizeof expected)));
        CHECK(bridge.output.size() == 38 && !memcmp(bridge.output.data() + 6, expected, sizeof expected));
        CHECK(b.send(bridge, phone.auth(false, UnoWifiPurpose::EmptyNetwork)));
        CHECK(b.send(bridge, phone.stage()) && prefs::state().putCalls == before);
        CHECK(b.send(bridge, Fixture::message(5,5)));
        CHECK(b.send(bridge, Fixture::message(6,6)) && bridge.output.size() == 8 && bridge.output[6] == 4);
        CHECK(b.product.extension().wifiCommitObserved());
        CHECK(prefs::state().putCalls == before + 2 && WiFi.beginCalls == 0);
        b.tick(60000);
        CHECK(bridge.state == State::Closed && !b.product.extension().requiresRecovery());
        CHECK(WiFi.beginCalls == 1 && !strcmp(WiFi.lastSsid, "TEST"));
        WiFi.statusResult = WL_CONNECT_FAILED;
        b.tick();
        b.tick(5000);
        CHECK(WiFi.beginCalls == 2 && !strcmp(WiFi.lastSsid, "TEST"));
        CHECK(!b.lifecycle.status().networkReady && prefs::state().putCalls == before + 2);
        CHECK(b.finishJoin() == 0);
        puts("Admin EmptyNetwork committed after authorization. First station start after carrier close.");
    }
    prefs::reboot();
    resetDisconnectedRadio();
    {
        const unsigned before = prefs::state().putCalls;
        Boot b;
        CHECK(b.start("", "") && WiFi.beginCalls == 1 && !strcmp(WiFi.lastSsid, "TEST"));
        CHECK(prefs::state().putCalls == before);
    }
    prefs::reboot();
    {
        const unsigned before = prefs::state().putCalls;
        Bridge bridge;
        Boot b;
        CHECK(b.start("OTHER", "password") && !strcmp(WiFi.lastSsid, "TEST"));
        CHECK(b.press(bridge) && bridge.mode == Mode::AdminWifi);
        CHECK(b.send(bridge, Fixture::message(1,1), Kind::InitiatorHandshake));
        auto challenge = Fixture::message(2,2,23);
        challenge[6] = static_cast<uint8_t>(UnoWifiPurpose::ReplaceNetwork);
        fill(challenge.data()+7,16,112);
        CHECK(b.send(bridge, challenge));
        CHECK(prefs::state().putCalls == before);
        puts("Cold start reused selected profile. Button accepts ReplaceNetwork.");
    }
    resetDisconnectedRadio();
    // No implicit recovery from a dropped selector, a damaged record, or a
    // failed metadata read. Do not submit replacement credentials.
    for (int fault = 0; fault < 3; ++fault) {
        prefs::reset();
        { Boot b; CHECK(b.start("", "")); }
        prefs::reboot();
        if (fault == 0) {
            RenesasUnoPreferencesBlobBank bank(RenesasUnoStorageConfig::product());
            CHECK(bank.begin());
            uint8_t orphan[] = { 1, 2, 3 };
            CHECK(bank.wifiSlot0Blob().replace(ByteView(orphan, sizeof orphan)));
            bank.end();
        } else if (fault == 1) {
            prefs::allocate("w10")->size = 1;
        } else {
            prefs::failMetadata(prefs::MetadataType, "w11");
        }
        const unsigned before = prefs::state().putCalls;
        Boot b;
        CHECK(!b.start("", ""));
        CHECK(WiFi.beginCalls == 0 && before == prefs::state().putCalls);
    }
    prefs::reset();
    prefs::allocate("ts1")->size = 1;
    { Boot b; CHECK(!b.start("", "") && prefs::state().putCalls == 0); }
#endif
    prefs::reset();
    { Boot b; CHECK(b.start("OLD", "password"));
      CHECK(WiFi.beginCalls == 1 && !strcmp(WiFi.lastSsid, "OLD"));
      CHECK(b.finishJoin() == 0); }
#if defined(BLINKER_INTERNAL_R4_UNO_SECURE_CARRIER)
    CHECK(cancelledRejoin() == 0);
    for (Rejoin test : {Rejoin::Accepted, Rejoin::Rejected, Rejoin::Stuck,
                        Rejoin::InitialIdle, Rejoin::InitialQueriesFailed, Rejoin::Unresolved,
                        Rejoin::Reattached, Rejoin::RecheckUnavailable, Rejoin::ReattachedTimeout}) {
        CHECK(sameNameReboot(test) == 0);
    }
    CHECK(firstJoin() == 0);
    for (Replacement test : {Replacement::Failed, Replacement::ColdTimeout, Replacement::Confirmed,
                             Replacement::NoConfirmedPrior, Replacement::DamagedPrior, Replacement::WriteFailed}) {
        CHECK(replaceNetwork(test) == 0);
    }
    for (uint32_t ms : {29999U, 30000U, 30001U}) {
        CHECK(sameNameReboot(Rejoin::DeferredStart, ms) == 0);
        CHECK(replaceNetwork(Replacement::ColdRecheck, ms) == 0);
    }
    puts("Authorized replacement recovers only the previous confirmed network.");
#else
    prefs::reboot();
    WiFi.reset();
    {
        Boot b;
        CHECK(b.start("NEW", "password"));
        const unsigned writes = prefs::state().putCalls;
        WiFi.statusResult = WL_CONNECT_FAILED;
        b.tick();
        b.tick(5000);
        CHECK(WiFi.beginCalls == 2 && !strcmp(WiFi.lastSsid, "NEW"));
        CHECK(!b.lifecycle.status().networkReady && prefs::state().putCalls == writes);
    }
#endif
#if defined(BLINKER_INTERNAL_R4_UNO_BUTTON_FIRST)
    prefs::reset();
    WiFi.reset();
    CHECK(Blinker.begin(key, "", "", power));
    Blinker.run();
    CHECK(WiFi.beginCalls == 0 && prefs::state().putCalls == 1);
    Blinker.end();
    puts("Blinker.begin empty literals waiting for physical setup.");
#endif
    puts("UNO startup checks passed");
    return 0;
}
#endif
