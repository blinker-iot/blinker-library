#pragma once
#include <BlinkerEsp32OtaBoot.h>

// Reference policy for the C3 and S3 fixtures. Cloud and timer readiness are
// mandatory for this trial; an offline-first product needs different checks.
class PowerTrialHealth {
public:
    blinker::ota::TrialHealth observe(uint32_t now, bool fatal, bool ready, uint64_t utc) {
        using blinker::ota::TrialHealth;
        if (fatal) return TrialHealth::Failed;
        if (!ready || !utc) {
            tracking_ = false;
            return TrialHealth::Waiting;
        }
        // A single observation after a stalled loop cannot certify continuity.
        if (!tracking_ || uint32_t(now - last_) > 2000U || utc < lastUtc_) {
            tracking_ = true;
            started_ = now;
            firstUtc_ = utc;
        }
        last_ = now;
        lastUtc_ = utc;
        return uint32_t(now - started_) >= 5000U && utc - firstUtc_ >= 5U ?
            TrialHealth::Healthy : TrialHealth::Waiting;
    }

private:
    bool tracking_ = false;
    uint32_t started_ = 0, last_ = 0;
    uint64_t firstUtc_ = 0, lastUtc_ = 0;
};
