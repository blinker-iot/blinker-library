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

// Software only. Both task execution and remote writes report the same bool.
BLINKER_PROPERTY(power, bool, blinker::readWrite());
BLINKER_PROPERTY(uptimeSeconds, uint32_t, blinker::realtime(1000U));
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

// Retain deferred validation of a pending boot without installing an OTA receiver.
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
    if (trial.state() == blinker::ota::TrialState::Waiting) checkTrial();
}
