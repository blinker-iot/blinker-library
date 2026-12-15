// Optional signed firmware updates on top of the normal Blinker WiFi Product.
// Replace the placeholders locally. Keep the signing private key off-device.
#include <BlinkerWiFi.h>
#include <BlinkerWiFiOTA.h>

#if __has_include("LocalOtaPolicy.h")
#include "LocalOtaPolicy.h"
#else
const blinker::ota::Policy otaPolicy = {};
#endif

BLINKER_PROPERTY(power, bool, blinker::readWrite());
blinker::ota::WiFiWindow ota;
bool productStarted = false;

void onPower(bool value) {
    power.report(value);
}

// Call from the main loop on a local button press or an already-authorized
// maintenance request. Repeated calls cannot extend an active window.
bool requestMaintenance() {
    return productStarted && ota.arm(otaPolicy, millis());
}

void setup() {
    power.onWrite(onPower);
    productStarted = Blinker.begin("REPLACE_WITH_DEVICE_KEY", "YOUR_WIFI_SSID",
                                   "YOUR_WIFI_PASSWORD", power);
}

void loop() {
    Blinker.run();
#if defined(BLINKER_OTA_ONCE_AT_CONNECT) && BLINKER_OTA_ONCE_AT_CONNECT == 1
    // Optional isolated-lab trigger, once per boot, without a serial port.
    static bool attempted = false;
    static uint32_t lastCheck = 0;
    const uint32_t now = millis();
    if (!attempted && productStarted && blinker::ota::configured(otaPolicy) &&
        uint32_t(now - lastCheck) >= 1000U) {
        lastCheck = now;
        if (WiFi.status() == WL_CONNECTED) {
            attempted = true;
            requestMaintenance();
        }
    }
#endif
    ota.poll(millis());
    // Handle ota.state() == blinker::ota::State::Staged in product policy.
    // No automatic restart. Wi-Fi remains owned by Blinker.
}
