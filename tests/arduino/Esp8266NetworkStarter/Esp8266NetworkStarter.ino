// Board-bound Wi-Fi commissioning and local signed updates only.
// The private header lives outside this repository. No account, DeviceKey,
// task authority, GPIO assignments or default/empty signing policy.
#if !defined(ARDUINO_ARCH_ESP8266) || !defined(BLINKER_ESP8266_BOOTSTRAP_WINDOW) || \
    BLINKER_ESP8266_BOOTSTRAP_WINDOW != 1 || defined(BLINKER_ESP8266_COMPILE_ONLY)
#error "Select the dedicated ESP8266 first-network build"
#endif
#include <BlinkerWiFiOTA.h>
#include <BlinkerV2/arduino/platform/esp8266/Esp8266Setup.h>
#include <SetupAtomicLayout.h>
#include <BoardCommissioning.h>
#include <cstring>

namespace {
using namespace blinker;
using esp8266_setup::SetupWindow;
Esp8266WifiStation station;
ota::WiFiWindow receiver;

bool admittedBoard() {
    uint8_t mac[6] = {};
    const uint32_t size = ESP.getSketchSize();
    return setupAtomicLayoutMatches() && size > 4096 && size <= 0x100000 &&
           wifi_get_macaddr(STATION_IF, mac) && !memcmp(mac, boardMac, sizeof mac) &&
           ota::configured(otaPolicy);
}

// An interrupted, unknown or previously admitted record is never a blank pair.
// Explicit commissioning is only possible after both complete sectors pass.
bool emptyPair() {
    alignas(4) uint32_t words[32];
    for (uint32_t at = 0x3f6000; at < 0x3f8000; at += sizeof words) {
        if (!ESP.flashRead(at, words, sizeof words)) return false;
        for (const auto word : words) if (word != UINT32_MAX) return false;
    }
    return true;
}

// Preallocated by the local commissioning tool from OS randomness. This is
// the storage instance only. All session randomness still comes from the chip.
class LocalInstance final : public IRandom {
    bool consumed_ = false;
public:
    Result fill(MutableByteSpan out) override {
        if (consumed_ || !out.data || out.size != sizeof storageInstance)
            return Result::failure(ErrorCode::InvalidArgument);
        consumed_ = true;
        memcpy(out.data, storageInstance, sizeof storageInstance);
        return Result::success();
    }
};

bool loadOwned(WifiCredentialProfile& profile) {
    auto& media = esp8266SelectedAtomicStorage();
    DeviceInstanceId id;
    if (!DeviceInstanceIdStore(media.deviceInstanceBlob()).load(id) ||
        memcmp(id.bytes, storageInstance, sizeof id.bytes)) return false;
    WifiCredentialStoreConfig config;
    config.allowPlainFlash = true;
    WifiCredentialStore store(media.wifiSelectorBlob(), media.wifiSlot0Blob(), media.wifiSlot1Blob(), config);
    const bool result = store.begin() && store.hasActiveProfile() && store.load(profile) &&
                        profile.authentication == WifiAuthentication::Wpa2Personal;
    store.end();
    return result;
}

bool firstOrExisting(WifiCredentialProfile& profile) {
    if (!admittedBoard()) return false;
    auto& media = esp8266SelectedAtomicStorage();
    const Result opened = media.begin();
    if (opened) return loadOwned(profile);
    if (opened.code() != ErrorCode::NotConfigured || !emptyPair()) return false;
    static SetupWindow window;
    if (!window.firstNetwork(boardMac, setupKey, apPassword, profile) ||
        !SetupWindow::verifyStation(profile)) return false;
    LocalInstance instance;
    if (!admittedBoard() || !emptyPair() || !media.admitErasedBankExplicitly() ||
        !media.requireFreshAdmission() ||
        !media.installVerifiedFirstNetwork(instance, profile.networkConfig())) return false;
    clearWifiCredentialProfile(profile);
    return loadOwned(profile);
}
}

void setup() {
    WiFi.persistent(false);
    if (!WiFi.mode(WIFI_OFF)) return;
    blinker::WifiCredentialProfile profile;
    if (firstOrExisting(profile) && station.start(profile.networkConfig())) {
        const uint32_t start = millis();
        while (WiFi.status() != WL_CONNECTED && uint32_t(millis() - start) < 25000U) delay(50);
        if (SetupWindow::stationMatches(profile) && admittedBoard()) {
            // One 60-second invitation per boot. Never re-arm on a DHCP
            // change, a connection failure or a lost update receipt.
            receiver.arm(otaPolicy, millis());
        } else station.stop();
    }
    blinker::clearWifiCredentialProfile(profile);
}

void loop() {
    if (receiver.active()) receiver.poll(millis());
    // A staged image needs a separately coordinated restart. No automatic
    // restart, second intake or retry of ambiguous flash outcomes.
    delay(1);
}
