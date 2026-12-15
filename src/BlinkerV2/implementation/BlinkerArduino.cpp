#include <BlinkerV2/arduino/ArduinoDiagnostics.inc>
#include <BlinkerV2/arduino/ports/arduino/HardwareRandom.inc>
#if defined(ARDUINO_ARCH_ESP8266)
#include <BlinkerV2/arduino/ota/Esp8266Signature.inc>
#include <BlinkerV2/arduino/ports/esp8266/Esp8266Storage.inc>
#endif
