// Experimental first network + Tasks4. Read README.md before selecting a profile.
#if !defined(BLINKER_ESP8266_SETUP_LAB) || BLINKER_ESP8266_SETUP_LAB != 1 || \
    !defined(BLINKER_INTERNAL_ESP8266_TASKS) || BLINKER_INTERNAL_ESP8266_TASKS != 1
#error "Requires ESP8266 lab and the explicitly reserved Tasks4 profile"
#endif
#include <BlinkerWiFi.h>
#include <BlinkerV2/arduino/platform/esp8266/Esp8266Setup.h>
#include <EEPROM.h>
#include <memory>
#include <new>
#if defined(BLINKER_ESP8266_SETUP_ATOMIC)
#if !defined(BLINKER_ESP8266_ATOMIC_STORAGE_LAYOUT_HEADER) || BLINKER_ESP8266_SETUP_ATOMIC != 1
#error "Force-include the atomic lab layout in the sketch and library"
#endif
#include <BlinkerWiFiOTA.h>
#include <OtaButton.h>
#elif defined(BLINKER_ESP8266_ATOMIC_STORAGE_LAYOUT_HEADER)
#error "Do not mix an independent bank with the default EEPROM setup"
#endif

struct BoardSetup {
    uint8_t stationMac[6]; // checked against the admitted lab board
    char deviceKey[44];     // V2 DeviceKey, NEVER entered into the phone
    char apPassword[64];    // separate random WPA2 secret for the phone's OS
    uint8_t setupKey[32];   // random independent key, Base64URL on the board label
};

#if defined(BLINKER_ESP8266_COMPILE_ONLY)
// No production authority, no board credentials, no opening an AP or writing.
static volatile bool fixtureEnabled = false;
static BoardSetup board = {};
static bool configured() { return fixtureEnabled; }
#else
// Supplied outside this tree. Defines board and configured(), including
// factory confirmation of the layout, task media and TLS/signature keys.
#include <Esp8266PrivateBoard.h>
#endif

#if defined(BLINKER_ESP8266_SETUP_ATOMIC)
#if defined(BLINKER_ESP8266_COMPILE_ONLY)
static blinker::ota::Policy otaPolicy = {}; // disabled, no verification key
static bool legacyMigrationVerified(const blinker::DeviceInstanceId&) { return false; }
static bool exclusiveAtomicLayoutApproved() {
    // Keep the complete signed OTA path linked without supplying a valid policy.
    static const volatile uint8_t invalid[sizeof(otaPolicy)] = {};
    for (size_t i = 0; i < sizeof(otaPolicy); ++i) reinterpret_cast<uint8_t*>(&otaPolicy)[i] = invalid[i];
    return fixtureEnabled;
}
#else
// The board header must additionally attest exclusive ownership of this
// exact layout, approved legacy disposition and both media admissions.
#include <LocalOtaPolicy.h>
#endif
static constexpr uint8_t otaButtonPin = 5;
static OtaButton otaButton;
static blinker::ota::WiFiWindow ota;
#endif

BLINKER_PROPERTY(power, bool, blinker::readWrite());
BLINKER_PROPERTY(duty, uint32_t,
    blinker::rangedProperty(blinker::PropertyMode::ReadWrite, 0.0, 100.0, 5.0));
BLINKER_PROPERTY(uptimeSeconds, uint32_t, blinker::realtime(1000U));

namespace {
constexpr uint8_t setupButton = 4; // separate active-low switch, not the boot strap
bool begun = false;
void waiting() { digitalWrite(LED_BUILTIN, (millis() / 500U) % 2U); }
void onPower(bool value) { power.report(value); }
void onDuty(uint32_t value) { duty.report(value); }
uint32_t sampleUptime() { return millis() / 1000U; }

bool usableBoard() {
#if defined(BLINKER_ESP8266_SETUP_ATOMIC)
    if (!exclusiveAtomicLayoutApproved() || !blinker::setupAtomicLayoutMatches() ||
        !blinker::official::allowPlainStorage || !blinker::ota::configured(otaPolicy)) return false;
    const uint32_t sketch = ESP.getSketchSize();
    if (sketch <= 4096U || sketch > 0x100000U) return false;
#endif
    if (!configured() || ESP.getFlashChipRealSize() != BLINKER_ESP8266_REFERENCE_FLASH_BYTES ||
        !blinker::official::cloudSessionCaPem[0] || !blinker::official::mqttCaPem[0] ||
        board.deviceKey[43] || board.apPassword[63]) return false;
    uint8_t mac[6] = {};
    WiFi.macAddress(mac);
    const uint8_t empty[6] = {};
    if ((mac[0] & 1U) || !memcmp(mac, empty, 6) || memcmp(mac, board.stationMac, 6)) return false;
    blinker::DeviceKey root;
    char setupCode[44] = {};
    blinker::esp8266_setup::encode(board.setupKey, 32, setupCode);
    const bool valid = blinker::decodeDeviceKey(board.deviceKey, root) &&
        !blinker::constantTimeEqual(blinker::ByteView(board.setupKey, 32), blinker::ByteView(root.bytes, 32)) &&
        strcmp(board.apPassword, setupCode) && strcmp(board.apPassword, board.deviceKey);
    blinker::clearDeviceKey(root);
    blinker::esp8266_setup::wipe(setupCode);
    return valid;
}

bool taskMediaReady(bool initial) {
    using namespace blinker;
    Esp8266TaskFlash flash;
    const Esp8266TaskReferenceLayout layout(BLINKER_ESP8266_TASK_SLOT0, BLINKER_ESP8266_TASK_SLOT1,
                                           BLINKER_ESP8266_REFERENCE_FLASH_BYTES, true);
    std::unique_ptr<Esp8266TaskSnapshotBlobStore> media(
        new (std::nothrow) Esp8266TaskSnapshotBlobStore(flash, layout));
    if (!media) return false;
#if defined(BLINKER_ESP8266_SETUP_ATOMIC)
    if (initial) return media->requireFreshAdmission().ok();
#endif
    uint8_t data[Esp8266TaskSnapshotBlobStore::maximumSnapshotSize];
    size_t n = 0;
    const Result result = media->load(MutableByteSpan(data, sizeof(data)), n);
    esp8266_setup::wipe(data);
    // NotFound specifically denotes an admitted, empty task journal. Virgin
    // sectors return NotConfigured and must never auto-initialize here.
    return result.code() == ErrorCode::NotFound || (!initial && result);
}

bool inspectEepromSector(bool& empty) {
    empty = false;
    const uintptr_t at = reinterpret_cast<uintptr_t>(&blinker::_EEPROM_start) - 0x40200000U;
    if (at != 0x3fb000U) return false;
    uint32_t block[32] = {};
    bool blank = true;
    for (uint32_t i = 0; i < 4096; i += sizeof(block)) {
        if (!ESP.flashRead(at + i, block, sizeof(block))) {
            blinker::esp8266_setup::wipe(block);
            return false;
        }
        for (const auto word : block) if (word != UINT32_MAX) blank = false;
    }
    blinker::esp8266_setup::wipe(block);
    empty = blank;
    return true;
}

bool emptyEepromSector() {
    bool empty = false;
    return inspectEepromSector(empty) && empty;
}

bool readPrevious(blinker::WifiCredentialProfile& profile, bool& initial) {
    using namespace blinker;
    Esp8266EepromBlobBank bank;
    WifiCredentialStoreConfig config;
    config.allowPlainFlash = official::allowPlainStorage;
    WifiCredentialStore store(bank.wifiSelectorBlob(), bank.wifiSlot0Blob(), bank.wifiSlot1Blob(), config);
#if defined(BLINKER_ESP8266_SETUP_ATOMIC)
    auto& atomic = esp8266SelectedAtomicStorage();
    if (!bank.usesIndependentAtomicBank() || &bank.deviceInstanceBlob() != &atomic.deviceInstanceBlob()) return false;
    const Result opened = bank.begin();
    if (!opened) {
        initial = opened.code() == ErrorCode::NotFound && atomic.requireFreshAdmission() && emptyEepromSector();
        return initial;
    }
    DeviceInstanceId id;
    if (!DeviceInstanceIdStore(bank.deviceInstanceBlob()).load(id)) return false;
    bool empty = false;
    if (!inspectEepromSector(empty) || (!empty && !legacyMigrationVerified(id))) return false;
#else
    if (bank.usesIndependentAtomicBank() || !bank.begin()) return false;
#endif
    bool ok = store.begin().ok();
    if (ok && store.hasActiveProfile()) {
        ok = store.load(profile) && profile.authentication == WifiAuthentication::Wpa2Personal;
    } else if (ok) {
#if defined(BLINKER_ESP8266_SETUP_ATOMIC)
        ok = false; // An existing image must have a complete active network.
#else
        // Check the raw sector too. "NotFound" can also mean CRC failure.
        initial = store.verifyInitialNetworkEmpty() && emptyEepromSector();
        ok = initial;
#endif
    }
    store.end();
    bank.end();
    return ok;
}

bool prepare(blinker::WifiCredentialProfile& profile) {
    bool initial = false;
    if (!usableBoard() || !readPrevious(profile, initial) || !taskMediaReady(initial)) return false;
    if (!initial) return true;
    static blinker::esp8266_setup::SetupWindow window;
    if (!window.run(setupButton, board.setupKey, board.apPassword, profile, waiting) ||
        !window.verifyStation(profile)) return false;
#if defined(BLINKER_ESP8266_SETUP_ATOMIC)
    blinker::PlatformHardwareRandom random;
    return usableBoard() && taskMediaReady(true) && emptyEepromSector() &&
        blinker::esp8266SelectedAtomicStorage().installVerifiedFirstNetwork(random, profile.networkConfig());
#else
    return true;
#endif
}
}

void setup() {
    pinMode(LED_BUILTIN, OUTPUT);
    digitalWrite(LED_BUILTIN, HIGH);
    blinker::WifiCredentialProfile network;
    if (prepare(network)) {
#if defined(BLINKER_ESP8266_SETUP_ATOMIC)
        pinMode(otaButtonPin, INPUT_PULLUP);
#endif
        power.onWrite(onPower);
        duty.onWrite(onDuty);
        uptimeSeconds.onSample(sampleUptime);
        begun = Blinker.enableTasks(power, duty) && Blinker.begin(board.deviceKey,
            blinker::StringView(reinterpret_cast<const char*>(network.ssid), network.ssidLength),
            blinker::StringView(reinterpret_cast<const char*>(network.credential), network.credentialLength),
            power, duty, uptimeSeconds);
        if (begun) Blinker.report(power, false, duty, 0U);
    }
    blinker::clearWifiCredentialProfile(network);
    blinker::esp8266_setup::wipe(board);
}

void loop() {
    if (begun) Blinker.run();
#if defined(BLINKER_ESP8266_SETUP_ATOMIC)
    if (begun) {
        const uint32_t now = millis();
        const bool pressed = digitalRead(otaButtonPin) == LOW;
        const bool station = WiFi.getMode() == WIFI_STA && WiFi.status() == WL_CONNECTED;
        if (otaButton.request(pressed, !ota.active() && station, now)) ota.arm(otaPolicy, now);
        if (station) ota.poll(now);
        else ota.cancel();
    }
#endif
    digitalWrite(LED_BUILTIN, (begun && WiFi.status() == WL_CONNECTED) ? LOW : (millis() / 130U) % 2U);
    yield();
}
