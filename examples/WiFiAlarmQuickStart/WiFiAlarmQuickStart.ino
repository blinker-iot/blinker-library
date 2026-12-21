// WiFi alarm with a simulated sensor. No pins or automatic messages at boot.
#include <Blinker.h>

BLINKER_ALARM(temperatureAlert);

bool alarmStarted = false;
bool alarmLatched = false;
bool wasReady = false;

void showAlarmStatus(bool ready) {
    if (!ready) {
        Serial.println("Waiting for cloud sync. Send ? to check.");
    } else if (alarmLatched) {
        Serial.println("Cloud synced. Send L (27 C) to rearm, then H (31 C).");
    } else {
        Serial.println("Alarm ready. Send H (31 C) to alert.");
    }
}

void onTemperature(float celsius) {
    if (celsius <= 28.0f) alarmLatched = false;
    if (alarmLatched || !(celsius >= 30.0f)) return;  // Ignore NaN sensor readings.

    // Latch before sending. A lost connection must not cause a retry storm.
    alarmLatched = true;
    if (!Blinker.push("Temperature reached 30 C")) {
        Serial.print("Alarm not sent: ");
        Serial.println(Blinker.lastErrorText());
        Serial.println("No automatic retry. Send L, wait for Alarm ready, then H.");
    } else {
        Serial.println("Event dispatched. Check the owner's inbox. Send L to rearm.");
    }
}

void setup() {
    Serial.begin(115200);
    alarmStarted = false;
    if (!Blinker.begin("REPLACE_WITH_DEVICE_KEY", "YOUR_WIFI_SSID",
                       "YOUR_WIFI_PASSWORD", temperatureAlert)) {
        Serial.println(Blinker.lastErrorText());
        return;
    }
    alarmStarted = true;
    showAlarmStatus(false);
}

void loop() {
    if (!alarmStarted) return;
    Blinker.run();
    const bool ready = Blinker.pushReady();
    if (ready != wasReady) {
        wasReady = ready;
        showAlarmStatus(ready);
    }
    // Replace the serial simulation with onTemperature(sensorReading).
    if (Serial.available()) {
        const int command = Serial.read();
        if (command == 'H') onTemperature(31.0f);
        if (command == 'L') onTemperature(27.0f);
        if (command == 'L' || command == '?') showAlarmStatus(ready);
    }
}
