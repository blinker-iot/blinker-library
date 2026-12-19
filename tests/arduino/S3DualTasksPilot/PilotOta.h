#pragma once

#include "S3BootEvidence.h"
#include "S3LocalConsole.h"
#include <BlinkerWiFiOTA.h>
#include "LocalOtaPolicy.h"
#if BLINKER_INTERNAL_S3_PILOT_TRIAL_WATCHDOG
#include "S3TrialWatchdog.h"
#include <esp_system.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#endif

namespace s3_maintenance {

#if BLINKER_INTERNAL_S3_PILOT_TRIAL_WATCHDOG
struct TrialPlatform {
    static bool verifiedPair(const blinker::ota::BootReview& review) {
        using namespace s3_boot_evidence;
        const auto* current = esp_ota_get_running_partition();
        const auto* boot = esp_ota_get_boot_partition();
        const int run = slot(current);
        const int selected = slot(boot);
        if (run < 0 || selected < 0 || current->address != review.runningAddress ||
            boot->address != review.bootAddress) return false;
        const auto* fallback = esp_ota_get_next_update_partition(current);
        const int other = slot(fallback);
        // IDF may also count a factory image as a rollback target. Only
        // accept the expected two-slot layout, with no third candidate.
        if (!layoutMatches(run, selected, other) || esp_partition_find_first(
                ESP_PARTITION_TYPE_APP, ESP_PARTITION_SUBTYPE_APP_FACTORY, nullptr)) return false;
        esp_ota_img_states_t state = ESP_OTA_IMG_UNDEFINED;
        return esp_ota_get_state_partition(fallback, &state) == ESP_OK &&
            (state == ESP_OTA_IMG_VALID || (other == 0 && state == ESP_OTA_IMG_UNDEFINED));
    }
    static uint32_t now() { return millis(); }
    static void wait() { vTaskDelay(pdMS_TO_TICKS(250)); }
    static void restart() { esp_restart(); }
    static bool startTask();
};

static S3TrialWatchdog<TrialPlatform> watchdog;

// Do not run rollback checks or shutdown handlers on the shared timer task.
extern "C" void s3PilotTrialDeadline(void*) {
    watchdog.watch();
    vTaskDelete(nullptr);
}

inline bool TrialPlatform::startTask() {
    return xTaskCreate(s3PilotTrialDeadline, "s3Trial", 8192, nullptr, 3, nullptr) == pdPASS;
}
#endif

// Check hardware again at the time of the local request. A boot decision
// made in setup() may already have been superseded by a staged update.
inline bool writableLayout() {
    using namespace s3_boot_evidence;
    const auto* current = esp_ota_get_running_partition();
    const int run = slot(current);
    const int boot = slot(esp_ota_get_boot_partition());
    if (run < 0 || run != boot ||
        !layoutMatches(run, boot, slot(esp_ota_get_next_update_partition(current)))) return false;
    const char* state = runningState(current);
    char elf[65];
    return (strcmp(state, "valid") == 0 || initialState(run, state) || firstRollback(run, state))
        && runningElf(current, elf);
}

// Keep diagnostics available while waiting for a trial. Only a complete
// line read while eligible can open the single-client signed receiver.
inline void poll(bool eligible) {
    static S3LocalConsole input;
    static blinker::ota::WiFiWindow window;
    static bool blocked = false;
    const bool allowed = eligible && !window.active();
    if (!eligible && window.active()) window.cancel();
    else window.poll(millis());
    for (unsigned n = 0; n < 16 && Serial.available() > 0; ++n) {
        const int byte = Serial.read();
        if (byte < 0) break;
        blocked |= !allowed;
        const auto action = input.consume(byte, millis());
        if (byte != '\n') continue;
        const bool ready = !blocked;
        blocked = false;
        if (action == S3LocalConsole::Action::Report) {
            printS3BootEvidence();
        } else if (action == S3LocalConsole::Action::Arm) {
            const bool opened = ready && writableLayout() && window.arm(otaPolicy, millis());
            Serial.println(opened ? "S3OTA/1 open" : "S3OTA/1 refused");
        }
        break;
    }
}

} // namespace s3_maintenance
