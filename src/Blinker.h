#ifndef BLINKER_H
#define BLINKER_H

// The default Arduino entry selects the WiFi product. BLE and ESP32
// WiFi+BLE sketches select BlinkerBLE.h and BlinkerWiFiBLE.h explicitly.
#include "BlinkerWiFi.h"

#if defined(BLINKER_WIFI) && defined(BLINKER_LEGACY_FIELDS)
#include "BlinkerLegacy.h"
#endif

#endif
