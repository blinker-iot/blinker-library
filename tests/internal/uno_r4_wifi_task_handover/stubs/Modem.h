#pragma once
#include <BlinkerV2/provisioning/UnoSecureCarrierParticipant.h>
#define BLINKER_UNO_SECURE_CARRIER_API_VERSION 1
struct TestCarrierPort {
    blinker::IUnoSecureCarrierTransport* bridge = nullptr;
    bool secureCarrierFaulted() const { return false; }
    bool secureCarrierBusy() const { return false; }
    bool secureCarrierTransaction(uint8_t op, const uint8_t* p, size_t size,
            uint8_t* cell, size_t capacity, uint32_t& n, uint32_t timeout) {
        blinker::ByteView response;
        if (!bridge || !bridge->exchange(static_cast<blinker::uno_carrier::Op>(op),
                blinker::ByteView(p, size), blinker::MutableByteSpan(cell, capacity),
                response, timeout) || response.data != cell || response.size > capacity)
            return false;
        n = static_cast<uint32_t>(response.size);
        return true;
    }
};
// Preferences RPCs use their own SDK stub in BlinkerUnoR4.cpp.
#undef modem
inline TestCarrierPort modem;
