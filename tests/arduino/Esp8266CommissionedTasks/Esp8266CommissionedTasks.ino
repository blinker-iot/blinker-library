// Board-specific continuation of Esp8266NetworkStarter. No setup secrets,
// account creation, physical outputs, migration, format or pairing endpoint.
#if !defined(ARDUINO_ARCH_ESP8266) || !defined(BLINKER_ESP8266_COMMISSIONED_TASKS) || \
    BLINKER_ESP8266_COMMISSIONED_TASKS != 1 || !defined(BLINKER_ESP8266_ATOMIC_STORAGE_LAYOUT_HEADER) || \
    !BLINKER_ENABLE_TASKS || !BLINKER_INTERNAL_ESP8266_TASKS || BLINKER_TASK_CAPACITY != 4 || \
    !BLINKER_OFFICIAL_CLOUD_SESSION_TLS || !BLINKER_OFFICIAL_MQTT_TLS || defined(BLINKER_ESP8266_BOOTSTRAP_WINDOW)
#error "Select the dedicated 4M2M commissioned Tasks4 profile"
#endif
#include <BlinkerWiFi.h>
#include <BlinkerWiFiOTA.h>
#include <BlinkerV2/arduino/platform/esp8266/Esp8266Setup.h>
#include <Continuation.h>

struct ContinuationConfig {
    uint8_t mac[6];
    uint8_t instance[16];
    blinker::ota::Policy update;
    uint8_t scope[16];
    char deviceKey[44];
};

#if defined(BLINKER_ESP8266_COMPILE_ONLY)
// No target, valid policy, trust or authority. Volatile prevents the linker
// from optimizing out the actual guard, journal and receiver in the check.
static bool loadContinuation(ContinuationConfig& config) {
    static const volatile uint8_t invalid[sizeof config] = {};
    for (size_t i = 0; i < sizeof config; ++i) reinterpret_cast<uint8_t*>(&config)[i] = invalid[i];
    return invalid[0] != 0;
}
#else
#include <BoardContinuation.h>
#endif

BLINKER_PROPERTY(power, bool, blinker::readWrite());
BLINKER_PROPERTY(duty, uint32_t,
    blinker::rangedProperty(blinker::PropertyMode::ReadWrite, 0.0, 100.0, 5.0));
BLINKER_PROPERTY(uptimeSeconds, uint32_t, blinker::realtime(1000U));

namespace {
using namespace blinker;
ota::WiFiWindow updates;
ota::Policy updatePolicy;
Esp8266WifiStation maintenance;
WifiCredentialProfile network;
bool product = false;
bool invitation = false;

void onPower(bool value) { power.report(value); }
void onDuty(uint32_t value) { duty.report(value); }
uint32_t uptime() { return millis() / 1000U; }

bool networkReady(const ContinuationConfig& config) {
    uint8_t mac[6] = {};
    const uint8_t empty[6] = {};
    const uint32_t size = ESP.getSketchSize();
    if (!setupAtomicLayoutMatches() || size <= 4096 || size > 0x100000 ||
        !wifi_get_macaddr(STATION_IF, mac) || mac[0] & 1 || !memcmp(mac, empty, 6) ||
        memcmp(mac, config.mac, 6) || !ota::configured(config.update) ||
        config.update.sequenceFloor <= 1 || memcmp(config.update.marker, "B8266A01", 8)) return false;
    Esp8266EepromBlobBank bank;
    auto& selected = esp8266SelectedAtomicStorage();
    return bank.usesIndependentAtomicBank() &&
        &bank.deviceInstanceBlob() == &selected.deviceInstanceBlob() &&
        &bank.wifiSelectorBlob() == &selected.wifiSelectorBlob() &&
        &bank.wifiSlot0Blob() == &selected.wifiSlot0Blob() &&
        &bank.wifiSlot1Blob() == &selected.wifiSlot1Blob() &&
        continuation::existingNetwork(bank, config.instance, network);
}

bool taskReady(const ContinuationConfig& config) {
    if (!official::allowPlainStorage || !official::cloudSessionCaPem[0] ||
        !official::mqttCaPem[0] || config.deviceKey[43] || strlen(config.deviceKey) != 43) return false;
    for (size_t i = 0; i < official::serverSigningKeysCount; ++i) {
        const auto& key = official::serverSigningKeys[i];
        if (!key.keyId || !isCanonicalP256PublicKey(key.publicKey) ||
            !memcmp(key.publicKey.data, config.update.signerSpki + 26, 65)) return false;
        for (size_t j = 0; j < i; ++j) if (key.keyId == official::serverSigningKeys[j].keyId) return false;
    }
    TaskAuthorityBinding expected;
    Esp8266TaskFlash flash;
    const Esp8266TaskReferenceLayout layout(BLINKER_ESP8266_TASK_SLOT0, BLINKER_ESP8266_TASK_SLOT1,
                                           BLINKER_ESP8266_REFERENCE_FLASH_BYTES, true);
    return continuation::expectedOwner(config.instance, config.scope,
                                        StringView(config.deviceKey, 43), expected) &&
           continuation::ownedTasks(flash, layout, expected);
}

void startContinuation(const ContinuationConfig& config) {
    if (!networkReady(config)) return;
    updatePolicy = config.update;
    if (!taskReady(config)) {
        // No cloud or timer activity on an unadmitted, unknown, interrupted
        // or foreign journal. Only the original STA and signed OTA may run.
        invitation = maintenance.start(network.networkConfig()).ok();
        return;
    }
    power.onWrite(onPower);
    duty.onWrite(onDuty);
    uptimeSeconds.onSample(uptime);
    product = Blinker.enableTasks(power, duty) && Blinker.begin(config.deviceKey,
        StringView(reinterpret_cast<const char*>(network.ssid), network.ssidLength),
        StringView(reinterpret_cast<const char*>(network.credential), network.credentialLength),
        power, duty, uptimeSeconds);
    if (product) {
        Blinker.report(power, false, duty, 0U);
        invitation = true;
    }
}
}

void setup() {
    WiFi.persistent(false);
    if (!WiFi.mode(WIFI_OFF)) return;
    ContinuationConfig config = {};
    if (loadContinuation(config)) startContinuation(config);
    esp8266_setup::wipe(config);
    if (!invitation) clearWifiCredentialProfile(network);
}

void loop() {
    // Do not run a second flash writer during the signed transaction or
    // resume the business loop after a staged/unknown commit.
    if (updates.active()) updates.poll(millis());
    const ota::State state = updates.state();
    if (product && state != ota::State::Image && state != ota::State::Staged &&
        state != ota::State::CommitFailed) Blinker.run();
    if (invitation && (WiFi.status() == WL_CONNECTED || millis() >= 60000U)) {
        invitation = false;
        if (esp8266_setup::SetupWindow::stationMatches(network)) updates.arm(updatePolicy, millis());
        clearWifiCredentialProfile(network);
    }
    delay(1);
}
