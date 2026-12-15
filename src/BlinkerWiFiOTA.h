#ifndef BLINKER_WIFI_OTA_H
#define BLINKER_WIFI_OTA_H

#if defined(BLINKER_OTA_ONCE_AT_CONNECT) && BLINKER_OTA_ONCE_AT_CONNECT != 0 && BLINKER_OTA_ONCE_AT_CONNECT != 1
#error "BLINKER_OTA_ONCE_AT_CONNECT must be 0 or 1"
#endif

// For a Wi-Fi station already owned by the sketch or Blinker WiFi Product.
// Keep transport-independent and external-network users on BlinkerOTA.h.
#include "BlinkerOTA.h"
#include "BlinkerV2/arduino/ota/EspStation.h"
#include "BlinkerV2/arduino/ota/MaintenanceWindow.h"

namespace blinker { namespace ota {
using WiFiWindow = detail::MaintenanceWindow<detail::EspStation, Receiver>;
} }

#endif
