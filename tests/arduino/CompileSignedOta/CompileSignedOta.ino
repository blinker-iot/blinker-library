// Standalone signed LAN OTA on a station with saved Wi-Fi settings.
// For an existing Blinker Product see CompileWiFiProductOta instead.
#include <BlinkerWiFiOTA.h>

#if __has_include("LocalOtaPolicy.h")
#include "LocalOtaPolicy.h"
#else
const blinker::ota::Policy otaPolicy = {};
#endif

blinker::ota::WiFiWindow ota;

bool armOtaWindow() {
    return ota.arm(otaPolicy, millis());
}

void setup() {
    Serial.begin(115200);
    if (blinker::ota::configured(otaPolicy)) {
        WiFi.mode(WIFI_STA);
        WiFi.begin();
    }
}

void loop() {
    const uint32_t now = millis();
    const bool active = ota.active();
    if (active) {
        ota.poll(now);
        if (!ota.active()) Serial.println(ota.state() == blinker::ota::State::Staged
            ? "OTA staged. Check the target before reboot." : "OTA window closed.");
    } else if (blinker::ota::configured(otaPolicy)) {
#if defined(BLINKER_OTA_ONCE_AT_CONNECT) && BLINKER_OTA_ONCE_AT_CONNECT == 1
        static bool attempted = false;
        static uint32_t lastCheck = 0;
        if (!attempted && uint32_t(now - lastCheck) >= 1000U) {
            lastCheck = now;
            if (WiFi.status() == WL_CONNECTED) {
                attempted = true;
                armOtaWindow();
            }
        }
#else
        if (Serial.available() && Serial.read() == 'u') armOtaWindow();
#endif
    }
    yield();
}
