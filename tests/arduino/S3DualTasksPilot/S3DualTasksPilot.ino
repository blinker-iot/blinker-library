#if !defined(BLINKER_INTERNAL_S3_DUAL_TASKS_PILOT) || BLINKER_INTERNAL_S3_DUAL_TASKS_PILOT != 1
#error "Use tools/build_s3_dual_tasks.py with a private provisioning file"
#endif
#include "PilotProvisioning.h"
#include <BlinkerWiFiBLE.h>
#include <BlinkerEsp32OtaBoot.h>
#include <WiFi.h>
#include "PowerTrialHealth.h"

#if !defined(CONFIG_IDF_TARGET_ESP32S3) || defined(BLINKER_S3_OTA_LINK_TEST) || \
    defined(BLINKER_INTERNAL_ESP32_WIFIPROV_REKEY) || !BLINKER_ESP32_PROVISIONING_DUAL || \
    !BLINKER_INTERNAL_PROVISION_MODE_MAINTENANCE || !BLINKER_INTERNAL_ESP32_DUAL_PROVISIONED_TASKS || \
    !BLINKER_ENABLE_TASK_LIST || BLINKER_TASK_CAPACITY != 4 || !BLINKER_ENABLE_ADMIN_BLE_TASKS || \
    !BLINKER_ENABLE_ADMIN_BLE_TASK_MANAGEMENT || !BLINKER_ENABLE_ADMIN_BLE_TASK_TYPED_GRANTS || \
    !BLINKER_ENABLE_ADMIN_BLE_TASK_DEVICE_PROOF
#error "Expected the S3 dual provisioning, Cloud and Admin BLE Tasks4 List profile"
#endif

#include "PilotPanel.h"
#if BLINKER_INTERNAL_S3_PILOT_TRIAL_WATCHDOG && !BLINKER_INTERNAL_S3_PILOT_SIGNED_OTA
#error "The trial watchdog is only available on the signed S3 pilot"
#endif
#if BLINKER_INTERNAL_S3_PILOT_SIGNED_OTA
#if !ARDUINO_USB_MODE || !ARDUINO_USB_CDC_ON_BOOT
#error "Signed S3 maintenance needs the native USB CDC console"
#endif
#include "PilotOta.h"
#endif
bool begun = false;
blinker::ota::BootTrial trial;
PowerTrialHealth health;

bool stationOnline() {
    if (WiFi.getMode() != WIFI_STA || WiFi.status() != WL_CONNECTED) return false;
    const uint32_t address = uint32_t(WiFi.localIP());
    return address != 0 && address != 0xffffffffU;
}

// Both builds defer confirmation until the application and task service are healthy.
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
    const auto verdict = health.observe(now, fatal, ready, utc);
#if BLINKER_INTERNAL_S3_PILOT_TRIAL_WATCHDOG
    if (!s3_maintenance::watchdog.claim(now, verdict)) return;
#endif
    trial.poll(now, verdict);
#if BLINKER_INTERNAL_S3_PILOT_TRIAL_WATCHDOG
    s3_maintenance::watchdog.finish(trial.state());
#endif
}

void setup() {
#if BLINKER_INTERNAL_S3_PILOT_SIGNED_OTA && !BLINKER_INTERNAL_S3_PILOT_TRIAL_WATCHDOG
    Serial.begin(115200);
#endif
    const uint32_t started = millis();
    constexpr uint32_t timeout = 120000U;
    trial.begin(started, timeout);
#if BLINKER_INTERNAL_S3_PILOT_TRIAL_WATCHDOG
    if (!s3_maintenance::watchdog.begin(trial.review(), started, timeout)) return;
    Serial.begin(115200);
#endif
    begun = pilot_panel::begin();
}

void loop() {
    if (begun) {
        Blinker.run();
        pilot_panel::poll(millis(), Blinker.status().cloudReady);
    }
    if (trial.state() == blinker::ota::TrialState::Waiting) checkTrial();
#if BLINKER_INTERNAL_S3_PILOT_SIGNED_OTA
    using blinker::ota::TrialState;
    const bool current = trial.state() == TrialState::NotPending ||
        trial.state() == TrialState::HealthConfirmed;
    s3_maintenance::poll(begun && current && stationOnline() &&
        Blinker.status().state == blinker::ProductLifecycleState::Active);
#endif
}
