#ifndef BLINKER_ARDUINO_OTA_ESP32_BOOT_GUARD_H
#define BLINKER_ARDUINO_OTA_ESP32_BOOT_GUARD_H

#include <atomic>

namespace blinker { namespace ota { namespace boot_detail {

// One latch per boot, shared by the optional sketch .cpp and every receiver.
// External inline linkage keeps a single local static across translation units
// without requiring the sketch to link the boot policy or override a core hook.
inline std::atomic<bool>& updateHold() {
    static std::atomic<bool> held{false};
    return held;
}

} } } // namespace blinker::ota::boot_detail
#endif
