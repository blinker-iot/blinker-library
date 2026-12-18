#pragma once

// Keep the original S3 cloud panel's keys, types, permissions and order.
// This is the software-only lab device. There are no GPIO side effects.
namespace pilot_panel {
BLINKER_PROPERTY(power, bool, blinker::readWrite());
BLINKER_PROPERTY(level, int32_t, blinker::rangedProperty(
    blinker::PropertyMode::ReadWrite, 0, 100, 1, blinker::StringView("%")));
BLINKER_PROPERTY(count, uint32_t, blinker::readOnly());
constexpr auto temperatureRange = blinker::rangedProperty(
    blinker::PropertyMode::ReadOnly, -40, 125, 0.1, blinker::StringView("C"));
BLINKER_PROPERTY(temperature, float, blinker::PropertyOptions(
    temperatureRange.mode, temperatureRange.constraints, 5000U));
BLINKER_PROPERTY(preciseValue, double, blinker::readOnly());
BLINKER_PROPERTY(statusText, blinker::StringView, blinker::textProperty(
    blinker::PropertyMode::ReadWrite, 48));
BLINKER_ACTION(refresh);
BLINKER_PROPERTY(uptimeSeconds, uint32_t, blinker::realtime(1000U));

bool currentPower = false;
int32_t currentLevel = 100;
uint32_t currentCount = 0;
double currentPreciseValue = 3.141592653589793;
char statusBytes[48] = "ready";
size_t statusLength = 5;
bool wasReady = false;
uint32_t lastReport = 0;

inline blinker::StringView statusValue() {
    return blinker::StringView(statusBytes, statusLength);
}

inline float sampleTemperature() {
    // A local telemetry lease can sample inside Blinker.run(), before poll()
    // and without a cloud session. Keep this demo independent of report count.
    return 22.0F + float((millis() / 5000U + 25U) % 30U) / 10.0F;
}

inline bool snapshot() {
    return Blinker.report(power, currentPower, level, currentLevel, count, currentCount,
                          temperature, sampleTemperature(), preciseValue, currentPreciseValue,
                          statusText, statusValue());
}

inline void onPower(bool value) {
    // A timer and a user command go through the same callback. The next
    // periodic snapshot must never undo a timer's write.
    currentPower = value;
    power.report(value);
}
inline void onLevel(int32_t value) {
    currentLevel = value;
    level.report(value);
}
inline void onStatus(blinker::StringView value) {
    if (value.size > sizeof(statusBytes)) return;
    if (value.size) memcpy(statusBytes, value.data, value.size);
    statusLength = value.size;
    statusText.report(statusValue());
}
inline void onRefresh() {
    ++currentCount;
    snapshot();
}
inline uint32_t sampleUptime() { return millis() / 1000U; }

inline bool begin() {
    const bool started = power.onWrite(onPower) && level.onWrite(onLevel) && statusText.onWrite(onStatus)
        && refresh.onInvoke(onRefresh) && temperature.onSample(sampleTemperature)
        && uptimeSeconds.onSample(sampleUptime) && Blinker.enableTasks(power)
        && Blinker.begin(power, level, count, temperature, preciseValue, statusText, refresh, uptimeSeconds);
    if (started) {
        // Make the first local read useful even if the cloud never connects.
        wasReady = false;
        lastReport = millis();
        snapshot();
    }
    return started;
}

inline void poll(uint32_t now, bool cloudReady) {
    if (cloudReady && (!wasReady || uint32_t(now - lastReport) >= 5000U)) {
        lastReport = now;
        ++currentCount;
        currentPreciseValue = 3.141592653589793 + double(currentCount) / 1000000.0;
        snapshot();
    } else if (!cloudReady && uint32_t(now - lastReport) >= 5000U) {
        lastReport = now;
        temperature.report(sampleTemperature());
    }
    wasReady = cloudReady;
}
} // namespace pilot_panel
