#pragma once
#include <cstdint>
namespace native_fixture { inline uint32_t now=0; inline bool advanceTime=false; }
inline uint32_t millis(){if(native_fixture::advanceTime)++native_fixture::now;return native_fixture::now;}
inline uint32_t micros(){return millis()*1000U;}
inline void delay(uint32_t ms){native_fixture::now+=ms;}
