#ifndef BLINKER_TRANSPORT_BLERECORDSENDLEASE_H
#define BLINKER_TRANSPORT_BLERECORDSENDLEASE_H

#include <stdint.h>
#include "../runtime/AdminBleTaskConfig.h"

namespace blinker {

// Sent means only that the final packet was accepted by the native send call.
// It is not remote delivery, durable confirmation, or a latency receipt.
enum class BleRecordSendTerminal : uint8_t { Sent, Cancelled, Failed };

// Trusted RAM-only observer. No send/poll/stop, storage, or callback reentry.
// Owner lifetime must cover every successfully enqueued descriptor. A failed
// enqueue transfers no ownership and invokes no settled callback.
class IBleRecordSendLease {
public:
    virtual ~IBleRecordSendLease() {}
    virtual bool permits(uint32_t ticket, uint32_t sessionId,
                         uint8_t kind, uint16_t sequence) const noexcept = 0;
    virtual void settled(uint32_t ticket, BleRecordSendTerminal terminal) noexcept = 0;
};

struct BleRecordSendLease {
    IBleRecordSendLease* owner;
    uint32_t ticket;
    uint8_t kind;
    uint16_t sequence;
    BleRecordSendLease() : owner(nullptr), ticket(0U), kind(0U), sequence(0U) {}
    bool valid() const { return owner != nullptr && ticket != 0U && sequence != 0U; }
};

#if UINTPTR_MAX <= UINT32_MAX
static_assert(sizeof(BleRecordSendLease) <= 16U,
    "Guarded BLE TX descriptor exceeds its independent 32-bit bound");
#endif

} // namespace blinker
#endif
