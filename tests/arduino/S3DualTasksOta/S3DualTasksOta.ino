// Internal build only. No GPIO assignment, production policy or automatic reset.
#if !defined(BLINKER_S3_OTA_LINK_TEST) || BLINKER_S3_OTA_LINK_TEST != 1
#error "Use the offline dual provisioning / Tasks4 / OTA build"
#endif
#define BLINKER_V2_WIFI_PROV_POP "LABTEST000000001"
#include <BlinkerWiFiBLE.h>
#include <BlinkerWiFiOTA.h>
#include <BlinkerEsp32OtaBoot.h>
#include <esp_arduino_version.h>
#include "LocalOtaPolicy.h"
#include "PowerTrialHealth.h"
#if !defined(CONFIG_IDF_TARGET_ESP32S3) || ESP_ARDUINO_VERSION != ESP_ARDUINO_VERSION_VAL(3, 3, 11)
#error "Expected ESP32-S3 and Arduino 3.3.11"
#endif
#if !BLINKER_ESP32_PROVISIONING_DUAL || !BLINKER_INTERNAL_PROVISION_MODE_MAINTENANCE || \
    !BLINKER_INTERNAL_ESP32_DUAL_PROVISIONED_TASKS || BLINKER_TASK_CAPACITY != 4 || \
    !BLINKER_ENABLE_ADMIN_BLE_TASK_TYPED_GRANTS || !BLINKER_ENABLE_ADMIN_BLE_TASK_DEVICE_PROOF
#error "Use the complete profile in all compilation units"
#endif

BLINKER_PROPERTY(power, bool, blinker::readWrite());
BLINKER_PROPERTY(uptimeSeconds, uint32_t, blinker::realtime(1000U));
blinker::ota::WiFiWindow ota;
bool begun = false;
blinker::ota::BootTrial trial;
PowerTrialHealth health;
void onPower(bool value) { power.report(value); }
uint32_t sampleUptime() { return millis() / 1000U; }

bool stationOnline() {
    if (WiFi.getMode() != WIFI_STA || WiFi.status() != WL_CONNECTED) return false;
    const uint32_t address = uint32_t(WiFi.localIP());
    return address != 0 && address != 0xffffffffU;
}

// Keep this decision separate so the link audit can check the call from loop.
// A working MQTT session alone says nothing about the persisted timer table.
static __attribute__((noinline)) void checkTrial() {
    const auto status = Blinker.status();
    const bool fatal = !begun || !status.started ||
                       status.state == blinker::ProductLifecycleState::Fault;
    uint64_t utc = 0;
    const bool ready = !fatal && status.state == blinker::ProductLifecycleState::Active &&
        status.networkReady && status.cloudReady && status.lastError == blinker::ErrorCode::Ok &&
        stationOnline() && blinker::integration::official_detail::esp32WifiBleProduct()
            .extension().taskServiceReady() && Blinker.time(utc);
    const uint32_t now = millis();
    trial.poll(now, health.observe(now, fatal, ready, utc));
}

void setup() {
    trial.begin(millis(), 120000U);
    power.onWrite(onPower);
    uptimeSeconds.onSample(sampleUptime);
    begun = Blinker.enableTasks(power) && Blinker.begin(power, uptimeSeconds);
}

void loop() {
    if (begun) Blinker.run();
    using blinker::ota::TrialState;
    if (trial.state() == TrialState::Waiting) checkTrial();
    // Unknown decisions, selected rollback, or unreadable boot state stay closed.
    // A selected fallback does not implicitly authorize a restart.
    const bool current = trial.state() == TrialState::NotPending &&
        (trial.review().phase == blinker::ota::BootPhase::NoRecord ||
         trial.review().imageState == ESP_OTA_IMG_VALID);
    if (!begun || (!current && trial.state() != TrialState::HealthConfirmed)) return;
    // Link stimulus only. A real product needs an explicit maintenance request.
    static bool attempted = false;
    if (!attempted && stationOnline()) {
        attempted = true;
        ota.arm(otaPolicy, millis());
    }
    ota.poll(millis()); // EspStation cancels the window on AP mode or lost address.
}
