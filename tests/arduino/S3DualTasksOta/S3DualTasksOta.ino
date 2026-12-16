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
bool mayArm = false;
void onPower(bool value) { power.report(value); }
uint32_t sampleUptime() { return millis() / 1000U; }

void setup() {
    // A pending image must run its business checks before any new OTA.
    // This isolated fixture has no authority to confirm or revert an image.
    const auto boot = blinker::ota::inspectBoot();
    mayArm = boot.phase == blinker::ota::BootPhase::NoRecord ||
             (boot.phase == blinker::ota::BootPhase::NotPending &&
              boot.imageState == ESP_OTA_IMG_VALID);
    power.onWrite(onPower);
    uptimeSeconds.onSample(sampleUptime);
    begun = Blinker.enableTasks(power) && Blinker.begin(power, uptimeSeconds);
}

void loop() {
    if (!begun) return;
    Blinker.run();
    // Test stimulus only. A real product needs an explicit maintenance request.
    static bool attempted = false;
    if (mayArm && !attempted && WiFi.getMode() == WIFI_STA && WiFi.status() == WL_CONNECTED) {
        attempted = true;
        ota.arm(otaPolicy, millis());
    }
    if (ota.active() && WiFi.getMode() != WIFI_STA) ota.cancel();
    ota.poll(millis());
}
