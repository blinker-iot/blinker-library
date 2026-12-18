// Internal UNO R4 WiFi profile only. See README for the protected Core and bridge.
#if !defined(ARDUINO_UNOR4_WIFI) || \
    !defined(BLINKER_ENABLE_TASKS) || BLINKER_ENABLE_TASKS != 1 || \
    !defined(BLINKER_INTERNAL_R4_UNO_BUTTON_FIRST) || BLINKER_INTERNAL_R4_UNO_BUTTON_FIRST != 1
#error "UNO R4 button setup and Tasks4 require the protected UNO R4 WiFi build profile"
#endif

#include "UserCredentials.h"
#include <BlinkerWiFi.h>

// A virtual switch for the panel and the task scheduler. No output pin is used.
BLINKER_PROPERTY(power, bool, blinker::readWrite());

bool begun = false;

void reportPower(bool value) {
    power.report(value);
}

void setup() {
    if (!R4_DEVICE_KEY[0] || !power.onWrite(reportPower)) return;
    // Empty network fields select saved WiFi, or wait for the physical button
    // when the storage bank has no network. Never ship a fallback network.
    begun = Blinker.enableTasks(power) && Blinker.begin(R4_DEVICE_KEY, "", "", power);
    if (begun) power.report(false);
}

void loop() {
    if (begun) Blinker.run();
}
