#ifndef BLINKER_TRANSPORT_CONNECTION_START_GATE_H
#define BLINKER_TRANSPORT_CONNECTION_START_GATE_H

#include "../runtime/AdminBleTaskConfig.h"
#include <stdint.h>

#if BLINKER_ENABLE_ADMIN_BLE_TASK_TYPED_GRANTS
namespace blinker {

// A synchronous native connect can monopolize the cooperative product loop.
// Consult this per-attempt gate only at the point of starting a new dial.
// Overlapping exchanges cannot renew an already deferred connection.
class ConnectionStartGate {
public:
    using Pending = bool (*)(const void*);
    static constexpr uint32_t maxDelayMillis = 3000U;

    void bind(Pending pending, const void* owner) {
        pending_ = pending;
        owner_ = owner;
        reset();
    }
    void reset() { waiting_ = false; }

    bool defer(uint32_t now) {
        if (pending_ && pending_(owner_)) {
            if (!waiting_) {
                waiting_ = true;
                since_ = now;
            }
            if (static_cast<uint32_t>(now - since_) < maxDelayMillis) return true;
        }
        reset();
        return false;
    }

private:
    Pending pending_ = nullptr;
    const void* owner_ = nullptr;
    uint32_t since_ = 0U;
    bool waiting_ = false;
};

} // namespace blinker
#endif
#endif
