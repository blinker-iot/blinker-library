// See README.md. Configure a PRIVATE COPY of this example. No serial command,
// cloud property, Wi-Fi reconnect or boot event can open the update window.
#if !defined(ARDUINO_ARCH_ESP32) && !defined(ARDUINO_ARCH_ESP8266)
#error "Use a Wi-Fi capable Arduino ESP32 board or the experimental ESP8266 source build"
#endif

#include <BlinkerWiFi.h>
#include "UserConfig.h"
#include <string.h>

#if __has_include("LocalOtaPolicy.h")
#include <BlinkerWiFiOTA.h>
#include "LocalOtaPolicy.h"
#include "OtaButton.h"
static_assert(WIFI_OTA_BUTTON_PIN >= 0, "Select a dedicated, unused input pin for the local button");
blinker::ota::WiFiWindow ota;
OtaButton otaButton;
#endif

BLINKER_PROPERTY(power, bool, blinker::readWrite());
bool productStarted = false;

void onPower(bool value) {
    power.report(value);
}

void setup() {
    if (!strcmp(WIFI_OTA_DEVICE_KEY, "REPLACE_WITH_DEVICE_KEY") ||
        !strcmp(WIFI_OTA_SSID, "YOUR_WIFI_SSID") ||
        !strcmp(WIFI_OTA_PASSWORD, "YOUR_WIFI_PASSWORD")) return;

#if __has_include("LocalOtaPolicy.h")
    pinMode(WIFI_OTA_BUTTON_PIN, INPUT_PULLUP);
#endif
    power.onWrite(onPower);
    productStarted = Blinker.begin(WIFI_OTA_DEVICE_KEY, WIFI_OTA_SSID, WIFI_OTA_PASSWORD, power);
}

void loop() {
    if (!productStarted) return;
    Blinker.run();
#if __has_include("LocalOtaPolicy.h")
    const uint32_t now = millis();
    const bool pressed = digitalRead(WIFI_OTA_BUTTON_PIN) == LOW;
    const bool enabled = !ota.active() && (!pressed || WiFi.status() == WL_CONNECTED);
    if (otaButton.request(pressed, enabled, now)) ota.arm(otaPolicy, now);
    ota.poll(now);
    // No automatic reboot or retry. Verify the result and the product's
    // restart conditions separately, including when a reply was lost.
#endif
}
