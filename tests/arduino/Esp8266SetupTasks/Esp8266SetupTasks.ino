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
    uint8_t data[Esp8266TaskSnapshotBlobStore::maximumSnapshotSize];
    size_t n = 0;
    const Result result = media->load(MutableByteSpan(data, sizeof(data)), n);
    esp8266_setup::wipe(data);
    // NotFound specifically denotes an admitted, empty task journal. Virgin
    // sectors return NotConfigured and must never auto-initialize here.
    return result.code() == ErrorCode::NotFound || (!initial && result);
}

bool emptyEepromSector() {
    const uintptr_t at = reinterpret_cast<uintptr_t>(&blinker::_EEPROM_start) - 0x40200000U;
    if (at != 0x3fb000U) return false;
    uint32_t block[32];
    for (uint32_t i = 0; i < 4096; i += sizeof(block)) {
        if (!ESP.flashRead(at + i, block, sizeof(block))) return false;
        for (const auto word : block) if (word != UINT32_MAX) return false;
    }
    return true;
}

bool readPrevious(blinker::WifiCredentialProfile& profile, bool& initial) {
    using namespace blinker;
    Esp8266EepromBlobBank bank;
    WifiCredentialStoreConfig config;
    config.allowPlainFlash = official::allowPlainStorage;
    WifiCredentialStore store(bank.wifiSelectorBlob(), bank.wifiSlot0Blob(), bank.wifiSlot1Blob(), config);
    if (!bank.begin()) return false;
    bool ok = store.begin().ok();
    if (ok && store.hasActiveProfile()) {
        ok = store.load(profile) && profile.authentication == WifiAuthentication::Wpa2Personal;
    } else if (ok) {
        // Check the raw sector too. "NotFound" can also mean CRC failure.
        initial = store.verifyInitialNetworkEmpty() && emptyEepromSector();
        ok = initial;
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
    return window.run(setupButton, board.setupKey, board.apPassword, profile, waiting) &&
           window.verifyStation(profile);
}
}

void setup() {
    pinMode(LED_BUILTIN, OUTPUT);
    digitalWrite(LED_BUILTIN, HIGH);
    blinker::WifiCredentialProfile network;
    if (prepare(network)) {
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
    digitalWrite(LED_BUILTIN, (begun && WiFi.status() == WL_CONNECTED) ? LOW : (millis() / 130U) % 2U);
    yield();
}
