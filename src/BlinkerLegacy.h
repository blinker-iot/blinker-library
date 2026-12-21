#ifndef BLINKER_LEGACY_H
#define BLINKER_LEGACY_H

// This entry is for one legacy sketch. No dynamic schema and no V1 frames.
#ifndef BLINKER_LEGACY_FIELDS
#error "Generate a legacy field list first (tools/legacy_manifest.py)"
#endif
#ifndef BLINKER_LEGACY_REVISION
#define BLINKER_LEGACY_REVISION 1U
#endif
#ifndef BLINKER_WIFI_H
#include "BlinkerWiFi.h"
#endif
#include "BlinkerV2/arduino/internal/LegacyWiFiAdapter.h"

#endif
