#ifndef BLINKER_OTA_H
#define BLINKER_OTA_H

// Opt-in, independent of the selected Blinker product and transport.
#include "BlinkerV2/arduino/ota/SignedReceiver.h"
#include "BlinkerV2/arduino/ota/EspUpdate.h"

namespace blinker { namespace ota {
using Receiver = detail::SignedReceiver<detail::EspUpdate>;
} }

#endif
