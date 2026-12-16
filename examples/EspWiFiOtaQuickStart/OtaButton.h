#pragma once
#include <stdint.h>

// Require a released sample before each new hold. A pressed button at boot,
// during a transfer or across a disconnect cannot authorize a later window.
class OtaButton {
public:
    bool request(bool pressed, bool enabled, uint32_t now) {
        if (!enabled || !pressed) {
            ready_ = enabled && !pressed;
            holding_ = false;
            return false;
        }
        if (!ready_) return false;
        if (!holding_) {
            since_ = now;
            holding_ = true;
            return false;
        }
        if (uint32_t(now - since_) < 2000U) return false;
        ready_ = false;
        holding_ = false;
        return true;
    }

private:
    uint32_t since_ = 0;
    bool ready_ = false;
    bool holding_ = false;
};
