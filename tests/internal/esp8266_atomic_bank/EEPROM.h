#pragma once
#include <cstdint>
#include <cstring>
struct TestEEPROM { uint8_t bytes[1024]; unsigned commits=0;TestEEPROM(){memset(bytes,255,sizeof bytes);} void begin(size_t){} void end(){} uint8_t read(size_t n){return bytes[n];} void write(size_t n,uint8_t b){bytes[n]=b;} bool commit(){++commits;return true;} };extern TestEEPROM EEPROM;
