#pragma once
#if !defined(BLINKER_ESP8266_SETUP_ATOMIC) || BLINKER_ESP8266_SETUP_ATOMIC != 1 || \
    !defined(BLINKER_ESP8266_SETUP_ATOMIC_SECTORS_RESERVED) || BLINKER_ESP8266_SETUP_ATOMIC_SECTORS_RESERVED != 1
#error "This lab profile requires explicit reservation of two additional exclusive sectors"
#endif
#include <BlinkerV2/arduino/ports/esp8266/Esp8266AtomicStorage.h>

namespace blinker {
static_assert(BLINKER_ESP8266_REFERENCE_FLASH_BYTES == 0x400000U &&
              BLINKER_ESP8266_TASK_SLOT0 == 0x3f8000U && BLINKER_ESP8266_TASK_SLOT1 == 0x3f9000U,
              "The atomic lab layout is exclusive to this 4M2M Tasks4 profile");
extern "C" { extern uint32_t _blinker_bank_slot0, _blinker_bank_slot1, _SPIFFS_end; }

inline bool setupAtomicLayoutMatches() {
    return ESP.getFlashChipRealSize() == 0x400000U && ESP.getFlashChipSize() == 0x400000U &&
        uintptr_t(&_FS_start) == 0x40400000U && uintptr_t(&_FS_end) == 0x405f6000U &&
        uintptr_t(&_SPIFFS_end) == 0x405f6000U &&
        uintptr_t(&_blinker_bank_slot0) == 0x405f6000U && uintptr_t(&_blinker_bank_slot1) == 0x405f7000U &&
        uintptr_t(&_blinker_task_slot0) == 0x405f8000U && uintptr_t(&_blinker_task_slot1) == 0x405f9000U &&
        uintptr_t(&_EEPROM_start) == 0x405fb000U;
}

inline Esp8266AtomicStorage& esp8266SelectedAtomicStorage() {
    // Both sketch and OTA staging are fenced out up to the start of the FS.
    static const Esp8266AtomicBankLayout layout = {
        0x3f6000, 0x3f7000, 0x400000, setupAtomicLayoutMatches(),
        {{0, 0x200000}, {0, 0x200000}, {0x3f8000, 0x3fa000},
         {0x200000, 0x3f6000}, {0x3fb000, 0x3fc000}, {0x3fc000, 0x400000}}
    };
    static Esp8266AtomicStorage storage(layout);
    return storage;
}
}
