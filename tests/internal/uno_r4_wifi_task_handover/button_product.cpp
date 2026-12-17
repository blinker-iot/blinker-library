// Product-level startup on the real UNO WiFi entry. SDK boundaries only.
#define BLINKER_UNO_TEST_CARRIER_FIXTURE_ONLY
#include "../../host/test_uno_secure_carrier_main.cpp"
#include <BlinkerWiFi.h>
#include <Ed25519.h>

CWifi WiFi;
BLINKER_PROPERTY(power, bool, blinker::readWrite());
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
#if defined(BLINKER_INTERNAL_R4_UNO_BUTTON_FIRST)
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
}

int main() {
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
        WiFi.statusResult = WL_CONNECTED;
        b.tick();
        CHECK(b.lifecycle.status().networkReady);
        puts("Admin EmptyNetwork committed after authorization. First station start after carrier close.");
    }
    prefs::reboot();
    WiFi.reset();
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
    WiFi.reset();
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
      CHECK(WiFi.beginCalls == 1 && !strcmp(WiFi.lastSsid, "OLD")); }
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
