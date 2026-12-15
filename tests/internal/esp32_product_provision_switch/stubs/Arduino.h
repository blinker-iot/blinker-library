#pragma once
#include <cstdint>
namespace native_fixture { inline uint32_t now=0; }
inline uint32_t millis(){return native_fixture::now;}
inline uint32_t micros(){return native_fixture::now*1000U;}
inline void delay(uint32_t ms){native_fixture::now+=ms;}
