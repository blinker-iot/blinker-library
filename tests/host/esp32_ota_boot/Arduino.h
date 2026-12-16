#pragma once
#include <stddef.h>
#include <stdint.h>
enum { CONFIG_IDF_FIRMWARE_CHIP_ID = 0 };
struct EspFixture { uint32_t getFlashChipSize() const; };
extern EspFixture ESP;
