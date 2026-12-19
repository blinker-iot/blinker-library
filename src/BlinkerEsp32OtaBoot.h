#ifndef BLINKER_ESP32_OTA_BOOT_H
#define BLINKER_ESP32_OTA_BOOT_H

// Opt in from ONE sketch-local .cpp file, outside any static library.
// Core 3.3.11 calls verifyRollbackLater() before setup(). Its default
// verification would accept the image before business health is known.
#if !defined(ARDUINO_ARCH_ESP32)
#error "BlinkerEsp32OtaBoot requires Arduino-ESP32"
#endif
#include <esp_arduino_version.h>
#include <sdkconfig.h>
#include <esp_ota_ops.h>
#include <stdint.h>

#if ESP_ARDUINO_VERSION_MAJOR != 3 || ESP_ARDUINO_VERSION_MINOR != 3 || ESP_ARDUINO_VERSION_PATCH != 11
#error "The deferred verification hook has only been checked with Arduino-ESP32 3.3.11"
#endif
#if !defined(CONFIG_APP_ROLLBACK_ENABLE) || CONFIG_APP_ROLLBACK_ENABLE != 1 || \
    !defined(CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE) || CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE != 1
#error "Application and bootloader rollback support must both be enabled"
#endif

namespace blinker { namespace ota {

enum class BootPhase : uint8_t {
    HookNotObserved, LayoutUnavailable, DifferentBootSlot, NoRecord, ReadFailed,
    NotPending, PendingVerification
};

struct BootReview {
    BootPhase phase = BootPhase::HookNotObserved;
    uint32_t runningAddress = 0;
    uint32_t bootAddress = 0;
    uint32_t runningSize = 0;
    uint8_t runningSubtype = 0;
    esp_ota_img_states_t imageState = ESP_OTA_IMG_UNDEFINED;
    esp_err_t stateQuery = ESP_ERR_INVALID_STATE;
    bool rollbackPossible = false;
};

enum class BootDecision : uint8_t {
    Refused, AlreadyAttempted, HealthConfirmed, RollbackSelected, OutcomeUnknown
};

// Inspect once after startup. IDF can check a complete fallback image.
// Call from one product owner, never concurrently with an update or
// partition mutation. Pass the inspection from this boot to one decision.
BootReview inspectBoot();
BootDecision confirmHealthyBoot(const BootReview& review);
BootDecision selectRollback(const BootReview& review);

// Optional cooperative trial. Start once at the beginning of setup(), then
// report an explicit business verdict on every pass through loop(). There
// is no background timer, implicit approval, reboot, or second decision.
enum class TrialHealth : uint8_t { Waiting, Healthy, Failed };
enum class TrialState : uint8_t {
    Idle, NotPending, Waiting, HealthConfirmed, RollbackSelected, Refused, OutcomeUnknown
};

class BootTrial {
public:
    BootTrial() = default;
    BootTrial(const BootTrial&) = delete;
    BootTrial& operator=(const BootTrial&) = delete;

    TrialState state() const { return state_; }
    const BootReview& review() const { return review_; }

    TrialState begin(uint32_t now, uint32_t timeoutMillis) {
        if (state_ != TrialState::Idle) return state_;
        if (!timeoutMillis || timeoutMillis > 0x7fffffffU) return state_ = TrialState::Refused;
        started_ = now;
        timeout_ = timeoutMillis;
        review_ = inspectBoot();
        if (review_.phase == BootPhase::PendingVerification) return state_ = TrialState::Waiting;
        // NotPending never grants permission to write. EspUpdate still checks
        // the live slot, image state and both records before admitting an OTA.
        if (review_.phase == BootPhase::NoRecord ||
            (review_.phase == BootPhase::NotPending &&
             (review_.imageState == ESP_OTA_IMG_VALID || review_.imageState == ESP_OTA_IMG_UNDEFINED)))
            return state_ = TrialState::NotPending;
        return state_ = TrialState::Refused;
    }

    TrialState poll(uint32_t now, TrialHealth health) {
        if (state_ != TrialState::Waiting) return state_;
        const bool expired = uint32_t(now - started_) >= timeout_;
        if (!expired && health == TrialHealth::Waiting) return state_;
        if (!expired && health != TrialHealth::Failed && health != TrialHealth::Healthy)
            return state_ = TrialState::Refused;
        // The deadline wins even if this poll also reports health. Rollback
        // requires a verified fallback both at inspection and at selection.
        const BootDecision result = !expired && health == TrialHealth::Healthy ?
            confirmHealthyBoot(review_) : selectRollback(review_);
        switch (result) {
        case BootDecision::HealthConfirmed: return state_ = TrialState::HealthConfirmed;
        case BootDecision::RollbackSelected: return state_ = TrialState::RollbackSelected;
        case BootDecision::OutcomeUnknown: return state_ = TrialState::OutcomeUnknown;
        default: return state_ = TrialState::Refused;
        }
    }

private:
    TrialState state_ = TrialState::Idle;
    BootReview review_{};
    uint32_t started_ = 0, timeout_ = 0;
};

} } // namespace blinker::ota

#if defined(BLINKER_ESP32_OTA_BOOT_IMPLEMENTATION)
#if BLINKER_ESP32_OTA_BOOT_IMPLEMENTATION != 1
#error "Define BLINKER_ESP32_OTA_BOOT_IMPLEMENTATION as 1 in one sketch .cpp only"
#endif
#include "BlinkerV2/arduino/ota/Esp32BootGuard.h"

namespace blinker { namespace ota { namespace boot_detail {
static bool deferred = false;
static std::atomic_flag attempted = ATOMIC_FLAG_INIT;

static bool appSlot(const esp_partition_t* slot) {
    return slot && slot->type == ESP_PARTITION_TYPE_APP && slot->address && slot->size &&
        ((slot->subtype >= ESP_PARTITION_SUBTYPE_APP_OTA_MIN &&
          slot->subtype < ESP_PARTITION_SUBTYPE_APP_OTA_MAX) ||
         slot->subtype == ESP_PARTITION_SUBTYPE_APP_FACTORY);
}

static bool sameImage(const BootReview& before, const BootReview& after) {
    return before.runningAddress == after.runningAddress && before.runningSize == after.runningSize &&
        before.runningSubtype == after.runningSubtype;
}
} } }

// C linkage is required: the Arduino core provides a weak C definition.
// Do not access GPIO, network, flash or product objects this early.
extern "C" bool verifyRollbackLater(void) {
    blinker::ota::boot_detail::deferred = true;
    return true;
}

namespace blinker { namespace ota {

BootReview inspectBoot() {
    BootReview result;
    if (!boot_detail::deferred) return result;
    result.phase = BootPhase::LayoutUnavailable;
    const auto* running = esp_ota_get_running_partition();
    const auto* boot = esp_ota_get_boot_partition();
    const auto* metadata = esp_partition_find_first(
        ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_DATA_OTA, nullptr);
    if (!boot_detail::appSlot(running) || !boot_detail::appSlot(boot) ||
        running->subtype == ESP_PARTITION_SUBTYPE_APP_FACTORY ||
        esp_ota_get_app_partition_count() < 2 || !metadata ||
        metadata->erase_size < 4096 || metadata->size / metadata->erase_size < 2) return result;
    result.runningAddress = running->address;
    result.runningSubtype = uint8_t(running->subtype);
    result.runningSize = running->size;
    result.bootAddress = boot->address;
    result.stateQuery = esp_ota_get_state_partition(running, &result.imageState);
    if (result.stateQuery != ESP_OK && result.stateQuery != ESP_ERR_NOT_FOUND) {
        result.phase = BootPhase::ReadFailed;
    } else if (running->address != boot->address || running->size != boot->size ||
               running->subtype != boot->subtype) {
        result.phase = BootPhase::DifferentBootSlot;
    } else if (result.stateQuery == ESP_ERR_NOT_FOUND) {
        result.phase = BootPhase::NoRecord;
    } else if (result.imageState != ESP_OTA_IMG_PENDING_VERIFY) {
        result.phase = BootPhase::NotPending;
    } else {
        result.phase = BootPhase::PendingVerification;
        result.rollbackPossible = esp_ota_check_rollback_is_possible();
    }
    return result;
}

namespace boot_detail {
static BootDecision decide(const BootReview& review, bool healthy) {
    if (review.phase != BootPhase::PendingVerification || !review.runningAddress ||
        review.runningAddress != review.bootAddress || review.stateQuery != ESP_OK ||
        review.imageState != ESP_OTA_IMG_PENDING_VERIFY || (!healthy && !review.rollbackPossible))
        return BootDecision::Refused;
    const BootReview current = inspectBoot();
    if (current.phase != BootPhase::PendingVerification || !sameImage(review, current) ||
        (!healthy && !current.rollbackPossible)) return BootDecision::Refused;
    // No second write after a failed or unverifiable change. Keep the
    // native result and the readback distinct from actual next-boot health.
    if (attempted.test_and_set()) return BootDecision::AlreadyAttempted;
    // Protect the fallback before touching otadata. A later VALID read cannot
    // resolve an unknown decision or cancel a rollback in this boot.
    updateHold().store(true);
    const esp_err_t status = healthy ? esp_ota_mark_app_valid_cancel_rollback() :
                                      esp_ota_mark_app_invalid_rollback();
    if (status != ESP_OK) return BootDecision::OutcomeUnknown;
    const BootReview after = inspectBoot();
    if (!sameImage(current, after) || after.stateQuery != ESP_OK) return BootDecision::OutcomeUnknown;
    if (healthy && after.phase == BootPhase::NotPending && after.imageState == ESP_OTA_IMG_VALID) {
        updateHold().store(false);
        return BootDecision::HealthConfirmed;
    }
    if (!healthy && after.phase == BootPhase::DifferentBootSlot &&
        after.bootAddress != current.runningAddress && after.imageState == ESP_OTA_IMG_INVALID)
        return BootDecision::RollbackSelected;
    return BootDecision::OutcomeUnknown;
}
} // namespace boot_detail

BootDecision confirmHealthyBoot(const BootReview& review) { return boot_detail::decide(review, true); }
BootDecision selectRollback(const BootReview& review) { return boot_detail::decide(review, false); }

} } // namespace blinker::ota
#endif
#endif
