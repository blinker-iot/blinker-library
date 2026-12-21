// WiFi alarm with a simulated sensor. No pins or automatic messages at boot.
#include <Blinker.h>

BLINKER_ALARM(temperatureAlert);

void onTemperature(float celsius) {
    static bool hot = false;
    if (celsius <= 28.0f) hot = false;
    if (hot || !(celsius >= 30.0f)) return;  // Ignore NaN sensor readings.

    // Latch before sending. A lost connection must not cause a retry storm.
    hot = true;
    if (!Blinker.push("Temperature reached 30 C")) {
        Serial.print("Alarm not sent: ");
        Serial.println(Blinker.lastErrorText());
    } else {
        Serial.println("Event dispatched. Check the owner's inbox.");
    }
}

void setup() {
    Serial.begin(115200);
    if (!Blinker.begin("REPLACE_WITH_DEVICE_KEY", "YOUR_WIFI_SSID",
                       "YOUR_WIFI_PASSWORD", temperatureAlert)) {
        Serial.println(Blinker.lastErrorText());
        return;
    }
    Serial.println("Wait for cloud sync. Send H (31 C) to alert or L (27 C) to rearm.");
}

void loop() {
    Blinker.run();
    // Replace the serial simulation with onTemperature(sensorReading).
    if (Serial.available()) {
        const int command = Serial.read();
        if (command == 'H') onTemperature(31.0f);
        if (command == 'L') onTemperature(27.0f);
    }
}
