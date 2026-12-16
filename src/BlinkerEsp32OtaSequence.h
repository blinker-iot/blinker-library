#ifndef BLINKER_ESP32_OTA_SEQUENCE_H
#define BLINKER_ESP32_OTA_SEQUENCE_H

#if !defined(ARDUINO_ARCH_ESP32)
#error "Persistent OTA attempts require an ESP32 Arduino target"
#endif

#include "BlinkerWiFiOTA.h"
#include "BlinkerV2/arduino/ota/Esp32Sequence.h"
#include <esp_partition.h>

// Require the product's NVS preservation wrapper and the actual link flag.
// Do not provide a weak default or invoke an erase to test configuration.
extern "C" decltype(esp_partition_erase_range) __real_esp_partition_erase_range;
extern "C" decltype(esp_partition_erase_range) __wrap_esp_partition_erase_range;

namespace blinker { namespace ota {
namespace detail {
struct PreservedEspUpdate : EspUpdate {
    bool mac(uint8_t* out) const {
        auto* volatile entry = &esp_partition_erase_range;
        auto* volatile wrapped = &__wrap_esp_partition_erase_range;
        auto* volatile original = &__real_esp_partition_erase_range;
        return entry == wrapped && original != wrapped && EspUpdate::mac(out);
    }
};
} // namespace detail

using PersistentReceiver = detail::SignedReceiver<detail::PreservedEspUpdate, detail::NvsAttempts>;

// Optional boot-time inspection. No networking, no NVS write or auto-repair.
inline bool inspectSequence(const Policy& policy, uint32_t& stored) {
    detail::PreservedEspUpdate platform;
    return detail::NvsAttempts::inspect(policy, platform, stored);
}

class PersistentWiFiWindow : private detail::MaintenanceWindow<detail::EspStation, PersistentReceiver> {
    using Base = detail::MaintenanceWindow<detail::EspStation, PersistentReceiver>;
public:
    explicit PersistentWiFiWindow(uint16_t port = 3233) : Base(port) {}
    using Base::active;
    using Base::state;
    using Base::received;
    using Base::releaseSequence;
    using Base::poll;
    using Base::cancel;

    bool arm(const Policy& policy, uint32_t now) {
        if (active() || !configured(policy)) return false;
        detail::PreservedEspUpdate platform;
        Policy checked = policy;
        return platform.capacity() && detail::NvsAttempts::prepare(checked, platform) &&
               Base::arm(checked, now);
    }
};

} } // namespace blinker::ota
#endif
