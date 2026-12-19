#pragma once

#include "S3BootEvidence.h"
#include "S3LocalConsole.h"
#include <BlinkerWiFiOTA.h>
#include "LocalOtaPolicy.h"

namespace s3_maintenance {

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
