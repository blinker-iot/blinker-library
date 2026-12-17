#pragma once
#include <stdint.h>
namespace arduino { enum IPType { IPv4, IPv6 }; }
class IPAddress {
    uint8_t bytes_[4];
public:
    IPAddress(uint8_t a = 0, uint8_t b = 0, uint8_t c = 0, uint8_t d = 0): bytes_{a, b, c, d} {}
    arduino::IPType type() const { return arduino::IPv4; }
    uint8_t operator[](size_t i) const { return bytes_[i]; }
};
