#ifndef BLINKER_API_PROVISIONING_TRANSPORT_H
#define BLINKER_API_PROVISIONING_TRANSPORT_H

#include <stdint.h>

namespace blinker {

enum class ProvisioningTransport : uint8_t {
    Ble = 0U,
    SoftAp = 1U
};

inline bool validProvisioningTransport(ProvisioningTransport value) {
    return value == ProvisioningTransport::Ble ||
           value == ProvisioningTransport::SoftAp;
}

} // namespace blinker

#endif
