// Minimal, opt-in, signed LAN application update for Arduino ESP cores 3.x.
// Keep the existing Wi-Fi owner in a real sketch. No connection or listener
// unless you provide an offline-generated policy and explicitly arm it.
#if defined(ARDUINO_ARCH_ESP8266)
#include <ESP8266WiFi.h>
#else
#include <WiFi.h>
#endif
#include <BlinkerOTA.h>

#if __has_include("LocalOtaPolicy.h")
#include "LocalOtaPolicy.h" // const blinker::ota::Policy otaPolicy
#else
const blinker::ota::Policy otaPolicy = {};
#endif

WiFiServer otaServer(3233);
WiFiClient otaClient;
blinker::ota::Receiver receiver;
bool listening = false;
uint32_t openedAt = 0;

// Call from the main loop after a local button or authenticated maintenance
// action. This is also the entry point for boards without a serial console.
bool armOtaWindow() {
    if (!blinker::ota::configured(otaPolicy) || WiFi.status() != WL_CONNECTED ||
        listening || receiver.busy() || receiver.state() == blinker::ota::State::Staged)
        return false;
    otaServer.begin();
    openedAt = millis();
    listening = true;
    return true;
}

void setup() {
    Serial.begin(115200);
    if (blinker::ota::configured(otaPolicy)) {
        // Standalone example only. Use your application's existing connection
        // when combining with Blinker.begin() / Blinker.run().
        WiFi.mode(WIFI_STA);
        WiFi.begin();
    }
}

void pollOta() {
    if (!blinker::ota::configured(otaPolicy) || receiver.state() == blinker::ota::State::Staged) return;
    if (WiFi.status() != WL_CONNECTED) {
        if (receiver.busy()) {
            receiver.cancel();
            otaClient.stop();
        }
        if (listening) otaServer.stop();
        listening = false;
        return;
    }
    if (!listening) {
        // Local consent opens one 60 second window for one connection.
#if defined(BLINKER_OTA_ONCE_AT_CONNECT)
        static bool armed = false;
        if (armed) return;
        armed = armOtaWindow();
#else
        if (Serial.available() && Serial.read() == 'u') armOtaWindow();
#endif
        return;
    }
    const uint32_t now = millis();
    if (!receiver.busy()) {
        if (uint32_t(now - openedAt) >= 60000U) {
            otaServer.stop();
            listening = false;
            return;
        }
        otaClient = otaServer.accept();
        if (!otaClient) return;
        if (!receiver.start(otaPolicy, now)) {
            otaClient.stop();
            return;
        }
    }
    const auto state = receiver.poll(otaClient, now);
    if (receiver.busy()) return;
    const bool staged = state == blinker::ota::State::Staged;
    otaClient.print(staged ? "STAGED\n" : "REJECTED\n");
    otaClient.stop();
    otaServer.stop();
    listening = false;
    Serial.print("OTA state ");
    Serial.println(unsigned(state));
    // A separate, deliberate restart is required after STAGED.
}

void loop() {
    // Blinker.run();  // in an existing Blinker sketch
    pollOta();
    yield();
}
