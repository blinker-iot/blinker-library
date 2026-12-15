// Size experiment only. Software properties; no board or GPIO assumptions.
#if !defined(BLINKER_OTA_OFFLINE_REFERENCE) || BLINKER_OTA_OFFLINE_REFERENCE != 1
#error "Use the offline size profile with a throwaway key"
#endif
#define BLINKER_V2_WIFI_PROV_POP nullptr
#include <BlinkerWiFiBLE.h>
#include <BlinkerWiFiOTA.h>
#include "LocalOtaPolicy.h"
blinker::ota::WiFiWindow ota;
#include <esp_arduino_version.h>
#if !defined(CONFIG_IDF_TARGET_ESP32) || ESP_ARDUINO_VERSION != ESP_ARDUINO_VERSION_VAL(3, 3, 11)
#error "Fixed classic ESP32 / Arduino 3.3.11 reference"
#endif
namespace { bool begun = false; bool currentPower = false; }
BLINKER_PROPERTY(power, bool, blinker::readWrite());
BLINKER_PROPERTY(uptimeSeconds, uint32_t, blinker::realtime(1000U));
void onPower(bool value) { currentPower = value; power.report(value); }
uint32_t sampleUptime() { return millis() / 1000U; }
void setup() {
    power.onWrite(onPower);
    uptimeSeconds.onSample(sampleUptime);
    begun = Blinker.enableTasks(power) && Blinker.begin(power, uptimeSeconds);
    if (begun) power.report(currentPower);
}
void loop() {
    if (!begun) return;
    Blinker.run();
    static bool attempted = false;
    if (!attempted && WiFi.status() == WL_CONNECTED) {
        attempted = true;
        ota.arm(otaPolicy, millis());
    }
    ota.poll(millis());
}
