// Offline compile probe only. Uses an ephemeral lab policy. Never install.
#if !defined(BLINKER_C3_TRIAL_COMPILE_ONLY) || BLINKER_C3_TRIAL_COMPILE_ONLY != 1
#error "Use the isolated C3 business trial build"
#endif
#include <Arduino.h>
#include <BlinkerWiFiBLE.h>
#include <BlinkerWiFiOTA.h>
#if !defined(BLINKER_C3_ORDINARY_BOOT)
#include "PowerTrialHealth.h"
#elif defined(BLINKER_C3_TRIAL_CHECK_TASKS)
#error "The baseline must not test trial health"
#endif
#include "LocalOtaPolicy.h"
#if !defined(CONFIG_IDF_TARGET_ESP32C3) || !BLINKER_ESP32_PROVISIONING_DUAL || \
    !BLINKER_INTERNAL_PROVISION_MODE_MAINTENANCE || !BLINKER_INTERNAL_ESP32_DUAL_PROVISIONED_TASKS || \
    BLINKER_TASK_CAPACITY != 4 || !BLINKER_ENABLE_ADMIN_BLE_TASK_TYPED_GRANTS || \
    !BLINKER_ENABLE_ADMIN_BLE_TASK_DEVICE_PROOF
#error "Expected C3 dual provisioning, authenticated maintenance and four Tasks"
#endif

BLINKER_PROPERTY(power, bool, blinker::readWrite());
namespace {
using namespace blinker::ota;
#if !defined(BLINKER_C3_ORDINARY_BOOT)
BootTrial trial;
PowerTrialHealth health;
#endif
WiFiWindow ota;
bool started = false, attempted = false, expectedPower = false;

void applyPower(bool value) {
    expectedPower = value;
    digitalWrite(13, value ? HIGH : LOW);
    power.report(value);
}

bool stationOnline() {
    if (WiFi.getMode() != WIFI_STA || WiFi.status() != WL_CONNECTED) return false;
    const uint32_t ip = uint32_t(WiFi.localIP());
    return ip && ip != 0xffffffffU;
}

#if !defined(BLINKER_C3_ORDINARY_BOOT)
#if defined(BLINKER_C3_TRIAL_CHECK_TASKS)
// Keep a distinct product check in the LTO image for the offline call audit.
__attribute__((noinline)) bool timerServiceReady() {
    return blinker::integration::official_detail::esp32WifiBleProduct().extension().taskServiceReady();
}
#endif

TrialHealth businessHealth() {
    const auto status = Blinker.status();
    const bool fatal = !started || !status.started ||
        status.state == blinker::ProductLifecycleState::Fault ||
        digitalRead(13) != (expectedPower ? HIGH : LOW);
    uint64_t utc = 0;
    const bool ready = status.state == blinker::ProductLifecycleState::Active &&
        status.networkReady && status.cloudReady && status.lastError == blinker::ErrorCode::Ok &&
        stationOnline() &&
#if defined(BLINKER_C3_TRIAL_CHECK_TASKS)
        timerServiceReady() &&
#endif
        Blinker.time(utc);
    return health.observe(millis(), fatal, ready, utc);
}
#endif
}

void setup() {
#if !defined(BLINKER_C3_ORDINARY_BOOT)
    trial.begin(millis(), 120000U);
#endif
    pinMode(13, OUTPUT);
    applyPower(false);
    power.onWrite(applyPower);
    started = Blinker.enableTasks(power) && Blinker.begin(power);
    if (started) power.report(false);
}

void loop() {
    if (started) Blinker.run();
#if !defined(BLINKER_C3_ORDINARY_BOOT)
    if (trial.state() == TrialState::Waiting) {
        const TrialHealth verdict = businessHealth();
        trial.poll(millis(), verdict);
    }
    // A selected fallback requires a separately authorized normal restart.
    // Unknown, refused and pending trials never open a maintenance window.
    if (!started || (trial.state() != TrialState::NotPending &&
                     trial.state() != TrialState::HealthConfirmed)) return;
#else
    if (!started) return;
#endif
    const uint32_t now = millis();
    if (!attempted && stationOnline()) {
        attempted = true;
        ota.arm(otaPolicy, now);
    }
    ota.poll(now);
}
