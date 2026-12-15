#include <BlinkerV2/arduino/ports/esp32/Esp32WiFiProv.h>
void* adapterRegistryOtherTranslationUnit() {
#if defined(BLINKER_ESP32_PROVISIONING_DUAL) && BLINKER_ESP32_PROVISIONING_DUAL == 1
    return &blinker::esp32_prov_dual_detail::dualRegistry();
#else
    return nullptr;
#endif
}
