#pragma once

#include <atomic>
#include <BlinkerEsp32OtaBoot.h>

// One guard per boot. The monitor and the sketch may run on different
// cores. Only the winner may inspect or change the pending boot decision.
// Never touch BootTrial itself from the monitor (it belongs to loop()).
template<class Platform>
class S3TrialWatchdog {
    using Review = blinker::ota::BootReview;
    enum class Owner : uint32_t { Idle, Manual, Armed, Loop, Monitor, Closed };
    std::atomic<Owner> owner_{Owner::Idle};
    uint32_t start_ = 0;
    uint32_t timeout_ = 0;
    uint32_t run_ = 0;

    static bool pending(const Review& review) {
        return review.phase == blinker::ota::BootPhase::PendingVerification &&
            review.runningAddress && review.runningAddress == review.bootAddress &&
            review.stateQuery == ESP_OK && review.imageState == ESP_OTA_IMG_PENDING_VERIFY &&
            review.rollbackPossible;
    }

public:
    // Only called by setup(). Stable, ambiguous or unprotected boots retain
    // their original cooperative policy, with no automatic restart.
    bool begin(const Review& review, uint32_t now, uint32_t timeout) {
        if (owner_.load() != Owner::Idle) return false;
        if (!pending(review) || !Platform::verifiedPair(review)) {
            owner_.store(Owner::Manual);
            return true;
        }
        start_ = now;
        timeout_ = timeout;
        run_ = review.runningAddress;
        owner_.store(Owner::Armed);
        // Failure to create the task is a trial failure, never a reason to
        // certify an unmonitored boot. loop() handles the ordinary rollback.
        return Platform::startTask();
    }

    // Claim the decision *before* polling health. A timeout racing a flash
    // mutation or an uncertain decision must never cause a second attempt.
    bool claim(uint32_t now, blinker::ota::TrialHealth health) {
        Owner expected = Owner::Armed;
        if (owner_.load() == Owner::Manual) return true;
        if (health == blinker::ota::TrialHealth::Waiting &&
            uint32_t(now - start_) < timeout_) return false;
        return owner_.compare_exchange_strong(expected, Owner::Loop);
    }

    void finish(blinker::ota::TrialState state) {
        Owner expected = Owner::Loop;
        if (!owner_.compare_exchange_strong(expected, Owner::Closed) ||
            state != blinker::ota::TrialState::RollbackSelected) return;
        const Review review = blinker::ota::inspectBoot();
        if (review.phase == blinker::ota::BootPhase::DifferentBootSlot &&
            review.runningAddress == run_ && review.bootAddress != run_ &&
            review.stateQuery == ESP_OK && review.imageState == ESP_OTA_IMG_INVALID &&
            Platform::verifiedPair(review)) Platform::restart();
    }

    // Separate FreeRTOS task. On a stalled setup()/loop(), reboot *only*
    // while the same trial is still pending and IDF still verifies a fallback.
    // The rollback-enabled bootloader handles PENDING_VERIFY on reset. No
    // otadata write is attempted by this task.
    void watch() {
        while (owner_.load() == Owner::Armed) {
            if (uint32_t(Platform::now() - start_) < timeout_) {
                Platform::wait();
                continue;
            }
            Owner expected = Owner::Armed;
            if (!owner_.compare_exchange_strong(expected, Owner::Monitor)) return;
            const Review review = blinker::ota::inspectBoot();
            if (pending(review) && review.runningAddress == run_ && Platform::verifiedPair(review))
                Platform::restart();
            return;
        }
    }
};
