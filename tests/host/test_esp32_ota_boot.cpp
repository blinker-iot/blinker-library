#include <BlinkerEsp32OtaBoot.h>
#include "../arduino/C3DualTasksOtaBoot/PowerTrialHealth.h"
#include "../arduino/S3DualTasksPilot/S3TrialWatchdog.h"
#include <BlinkerV2/arduino/ota/EspUpdate.h>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#define CHECK(value) do { if (!(value)) { std::fprintf(stderr, "failed line %d\n", __LINE__); std::abort(); } } while (0)
extern "C" bool verifyRollbackLater(void);
UpdateFixture Update;
EspFixture ESP;

namespace {
using namespace blinker::ota;
uint32_t flashBytes = 0x800000;
esp_partition_t running{ESP_PARTITION_TYPE_APP, 17, 0x210000, 0x200000, 4096};
esp_partition_t previous{ESP_PARTITION_TYPE_APP, 16, 0x10000, 0x200000, 4096};
esp_partition_t metadata{ESP_PARTITION_TYPE_DATA, 0, 0xe000, 8192, 4096};
const esp_partition_t* boot = &running;
esp_ota_img_states_t image = ESP_OTA_IMG_PENDING_VERIFY;
esp_err_t stateResult = ESP_OK;
bool possible = true;
uint8_t slots = 2;
unsigned reads = 0, accepts = 0, rejects = 0;
const char* mode;
bool test(const char* value) { return !std::strcmp(mode, value); }
}

uint32_t EspFixture::getFlashChipSize() const { return flashBytes; }
const esp_partition_t* esp_ota_get_running_partition() { return test("missing") ? nullptr : &running; }
const esp_partition_t* esp_ota_get_boot_partition() { return boot; }
const esp_partition_t* esp_ota_get_next_update_partition(const esp_partition_t* from) {
    CHECK(!from);
    return test("capacity-factory-only") ? nullptr : &previous;
}
esp_err_t esp_partition_read(const esp_partition_t* part, uint32_t offset, void* data, size_t n) {
    if (!test("capacity-factory") && !test("capacity-factory-only")) return ESP_FAIL;
    CHECK(part == &metadata && (offset == 0 || offset == metadata.erase_size) && n == 32);
    std::memset(data, 0xff, n);
    return ESP_OK;
}
const esp_partition_t* esp_partition_find_first(int type, int subtype, const char* label) {
    CHECK(type == ESP_PARTITION_TYPE_DATA && subtype == ESP_PARTITION_SUBTYPE_DATA_OTA && !label);
    return test("missing-metadata") ? nullptr : &metadata;
}
uint8_t esp_ota_get_app_partition_count() { return slots; }
esp_err_t esp_ota_get_state_partition(const esp_partition_t* app, esp_ota_img_states_t* out) {
    CHECK(app == &running);
    ++reads;
    if (stateResult == ESP_OK) *out = image;
    return stateResult;
}
bool esp_ota_check_rollback_is_possible() { return possible; }
esp_err_t esp_ota_mark_app_valid_cancel_rollback() {
    CHECK(++accepts == 1 && !rejects && image == ESP_OTA_IMG_PENDING_VERIFY);
    if (test("confirm-error")) return ESP_FAIL;
    image = ESP_OTA_IMG_VALID;
    if (test("confirm-changed")) boot = &previous;
    if (test("confirm-unreadable") || test("trial-unknown")) stateResult = ESP_FAIL;
    return ESP_OK;
}
esp_err_t esp_ota_mark_app_invalid_rollback() {
    CHECK(++rejects == 1 && !accepts && image == ESP_OTA_IMG_PENDING_VERIFY && possible);
    if (test("rollback-error") || test("watch-unknown")) return ESP_FAIL;
    image = ESP_OTA_IMG_INVALID;
    if (!test("rollback-mismatch")) boot = &previous;
    return ESP_OK;
}

namespace {
constexpr uint32_t startAt = 0xfffffff0U;
constexpr uint32_t waitMs = 120000U;
uint32_t nowMs = startAt;
unsigned starts = 0, restarts = 0;
bool pairOk = true;
struct MonitorPlatform {
    static bool startTask() { ++starts; return !test("watch-allocation"); }
    static uint32_t now() { return nowMs; }
    static void wait() { nowMs += 250; }
    static bool verifiedPair(const BootReview& review) {
        return pairOk && review.bootAddress == boot->address && review.runningAddress == running.address;
    }
    static void restart() {
        CHECK(++restarts == 1);
        CHECK((boot == &running && image == ESP_OTA_IMG_PENDING_VERIFY && !accepts && !rejects) ||
              (boot == &previous && image == ESP_OTA_IMG_INVALID && !accepts && rejects == 1));
    }
};
}

void watchdogCases() {
    S3TrialWatchdog<MonitorPlatform> guard;
    BootTrial trial;
    if (test("watch-stable")) image = ESP_OTA_IMG_VALID;
    if (test("watch-staged")) boot = &previous;
    if (test("watch-no-slot")) possible = false;
    if (test("watch-layout")) pairOk = false;
    trial.begin(startAt, waitMs);
    CHECK(guard.begin(trial.review(), startAt, waitMs) == !test("watch-allocation"));
    CHECK(!guard.begin(trial.review(), startAt, waitMs));
    if (test("watch-stable") || test("watch-staged") || test("watch-no-slot") || test("watch-layout")) {
        CHECK(!starts);
        guard.watch();
        if (trial.state() == TrialState::Waiting) {
            CHECK(guard.claim(nowMs, TrialHealth::Failed));
            guard.finish(trial.poll(nowMs, TrialHealth::Failed));
        }
        CHECK(!restarts && !accepts);
        return;
    }

    CHECK(starts == 1 && trial.state() == TrialState::Waiting);
    CHECK(!guard.claim(nowMs, TrialHealth::Waiting));
    if (test("watch-hang") || test("watch-lost-slot") || test("watch-replaced") ||
        test("watch-read-error") || test("watch-new-selection") || test("watch-lost-layout") ||
        test("watch-same-slot-valid")) {
        if (test("watch-lost-slot")) possible = false;
        if (test("watch-replaced")) running.address += 0x10000;
        if (test("watch-read-error")) stateResult = ESP_FAIL;
        if (test("watch-new-selection")) boot = &previous;
        if (test("watch-lost-layout")) pairOk = false;
        if (test("watch-same-slot-valid")) image = ESP_OTA_IMG_VALID;
        // No application poll at all. A late loop cannot undo the winner.
        guard.watch();
        CHECK(uint32_t(nowMs - startAt) == waitMs);
        CHECK(!guard.claim(nowMs, TrialHealth::Healthy));
        guard.watch();
        CHECK(restarts == unsigned(test("watch-hang")) && !accepts && !rejects);
        return;
    }

    const bool healthy = test("watch-healthy"), expired = test("watch-expired");
    CHECK(healthy || expired || test("watch-failed") || test("watch-allocation") ||
          test("watch-unknown") || test("watch-changed-after-decision"));
    const TrialHealth health = healthy || expired ? TrialHealth::Healthy : TrialHealth::Failed;
    nowMs += expired ? waitMs : 1U;
    CHECK(guard.claim(nowMs, health));
    // Deadline interrupts a loop that has *already* claimed the flash operation.
    if (!test("watch-allocation")) guard.watch();
    CHECK(!restarts);
    const TrialState result = trial.poll(nowMs, health);
    if (test("watch-changed-after-decision")) boot = &running;
    guard.finish(result);
    guard.finish(result);
    nowMs += waitMs;
    guard.watch();
    CHECK(!guard.claim(nowMs, TrialHealth::Failed));
    CHECK(accepts == unsigned(healthy) && rejects == unsigned(!healthy));
    if (healthy) CHECK(result == TrialState::HealthConfirmed && !restarts);
    else if (test("watch-unknown")) CHECK(result == TrialState::OutcomeUnknown && !restarts);
    else CHECK(result == TrialState::RollbackSelected &&
               restarts == unsigned(!test("watch-changed-after-decision")));
}

void capacityCases() {
    image = ESP_OTA_IMG_VALID;
    esp_partition_t alternate = running;
    // Historical ClassicEsp32DualOta full -Oz image, size only.
    constexpr uint32_t classicBytes = 1413792;
    if (test("capacity-boot-size")) { alternate.size -= 4096; boot = &alternate; }
    else if (test("capacity-boot-subtype")) { alternate.subtype = 16; boot = &alternate; }
    else if (test("capacity-duplicate-slot")) previous.subtype = running.subtype;
    else if (test("capacity-overlap-before")) previous.size += 4096;
    else if (test("capacity-overlap-after")) previous.address = running.address + 0x10000;
    else if (test("capacity-slot-metadata")) metadata.address += 4096;
    else if (test("capacity-running-metadata")) metadata.address = running.address;
    else if (test("capacity-overflow")) previous.address = 0xffff0000;
    else if (test("capacity-past-flash")) previous.address = 0x610000;
    else if (test("capacity-flash-unknown")) flashBytes = 0;
    else if (test("capacity-erase-unknown")) previous.erase_size = 0;
    else if (test("capacity-partial-sector")) previous.size -= 1;
    else if (test("capacity-factory-only")) {
        flashBytes = 0x200000;
        running = {ESP_PARTITION_TYPE_APP, ESP_PARTITION_SUBTYPE_APP_FACTORY, 0x10000, 0x1e0000, 4096};
        slots = 0;
    } else if (test("capacity-factory")) {
        running.subtype = ESP_PARTITION_SUBTYPE_APP_FACTORY;
        slots = 1;
    } else if (test("capacity-classic")) {
        flashBytes = 0x400000;
        running.address = 0x150000;
        running.size = previous.size = 0x140000;
    } else if (test("capacity-next-larger")) {
        flashBytes = 0x400000;
        running.address = 0x10000;
        running.size = 0x140000;
        previous.address = 0x150000;
        previous.size = 0x1b0000;
    } else CHECK(false);
    detail::EspUpdate update;
    if (test("capacity-classic") || test("capacity-next-larger") || test("capacity-factory")) {
        CHECK(update.capacity() == previous.size);
        CHECK(!update.begin(previous.size + 1) && !Update.starts);
        if (test("capacity-classic")) CHECK(!update.begin(classicBytes) && !Update.starts);
        CHECK(update.begin(test("capacity-next-larger") ? classicBytes : previous.size) && Update.starts == 1);
    } else {
        CHECK(!update.begin(4096) && !Update.starts);
        CHECK(!update.capacity());
    }
    CHECK(!accepts && !rejects);
}

void trialCases() {
    BootTrial trial;
    constexpr uint32_t start = 0xfffffff0U;
    CHECK(trial.state() == TrialState::Idle);
    CHECK(trial.poll(start, TrialHealth::Healthy) == TrialState::Idle);
    if (test("trial-bad-timeout")) {
        CHECK(trial.begin(start, 0) == TrialState::Refused);
        BootTrial excessive;
        CHECK(excessive.begin(start, 0x80000000U) == TrialState::Refused);
        CHECK(!reads && !accepts && !rejects);
        return;
    }
    if (test("trial-stable")) image = ESP_OTA_IMG_VALID;
    if (test("trial-new")) image = ESP_OTA_IMG_NEW;
    if (test("trial-staged-no-record")) {
        // First OTA after an initial OTA_0 installation. The running slot
        // has no record, but a different slot is already selected.
        running.subtype = ESP_PARTITION_SUBTYPE_APP_OTA_0;
        previous.subtype = ESP_PARTITION_SUBTYPE_APP_OTA_0 + 1;
        stateResult = ESP_ERR_NOT_FOUND;
        boot = &previous;
        CHECK(trial.begin(start, 100U) == TrialState::Refused);
        CHECK(trial.review().phase == BootPhase::DifferentBootSlot);
        CHECK(trial.review().stateQuery == ESP_ERR_NOT_FOUND && !accepts && !rejects);
        return;
    }
    const TrialState initial = trial.begin(start, 100U);
    if (test("trial-stable") || test("trial-new")) {
        CHECK(initial == (test("trial-stable") ? TrialState::NotPending : TrialState::Refused));
        CHECK(trial.poll(start + 100, TrialHealth::Failed) == initial);
        CHECK(trial.poll(start + 101, TrialHealth::Healthy) == initial);
        CHECK(!accepts && !rejects);
        return;
    }
    CHECK(initial == TrialState::Waiting);
    CHECK(trial.review().phase == BootPhase::PendingVerification);
    CHECK(trial.poll(start + 50, TrialHealth::Waiting) == TrialState::Waiting);
    CHECK(trial.begin(start + 75, 1000U) == TrialState::Waiting);
    CHECK(!accepts && !rejects && !detail::EspUpdate().capacity());
    const bool confirmed = test("trial-healthy");
    const bool expired = test("trial-timeout") || test("trial-late-healthy");
    const bool failed = test("trial-failed");
    const bool uncertain = test("trial-unknown");
    if (test("trial-lost-fallback")) possible = false;
    if (test("trial-changed")) running.address += 0x10000;
    const TrialHealth health = test("trial-timeout") ? TrialHealth::Waiting :
        (failed || !possible) ? TrialHealth::Failed : TrialHealth::Healthy;
    const TrialState observed = trial.poll(start + (expired ? 100 : 99), health);
    if (confirmed) CHECK(observed == TrialState::HealthConfirmed);
    else if (expired || failed) CHECK(observed == TrialState::RollbackSelected);
    else if (uncertain) CHECK(observed == TrialState::OutcomeUnknown);
    else CHECK(observed == TrialState::Refused);
    CHECK(trial.poll(start + 123, TrialHealth::Failed) == observed);
    CHECK(trial.poll(start + 124, TrialHealth::Healthy) == observed);
    CHECK(trial.begin(start + 125, 1000U) == observed);
    CHECK(accepts == unsigned(confirmed || uncertain) && rejects == unsigned(failed || expired));
    if (uncertain) {
        stateResult = ESP_OK;
        CHECK(image == ESP_OTA_IMG_VALID && !detail::EspUpdate().capacity());
    }
}

void businessChecks() {
    constexpr uint32_t start = 0xfffffff0U;
    PowerTrialHealth app;
    for (uint32_t i = 0; i < 5; ++i)
        CHECK(app.observe(start + 1000U * i, false, true, 500U + i) == TrialHealth::Waiting);
    CHECK(app.observe(start + 5000U, false, true, 505U) == TrialHealth::Healthy);
    CHECK(app.observe(start + 5001U, true, true, 505U) == TrialHealth::Failed);
    CHECK(app.observe(start + 5002U, false, false, 505U) == TrialHealth::Waiting);
    CHECK(app.observe(start + 6000U, false, true, 506U) == TrialHealth::Waiting);
    CHECK(app.observe(start + 12000U, false, true, 512U) == TrialHealth::Waiting);
    for (uint32_t i = 1; i <= 6; ++i)
        CHECK(app.observe(start + 12000U + i * 1000U, false, true, 512U) == TrialHealth::Waiting);
    CHECK(app.observe(start + 19000U, false, true, 480U) == TrialHealth::Waiting);
    CHECK(app.observe(start + 20000U, false, true, 520U) == TrialHealth::Waiting);
    CHECK(app.observe(start + 21000U, false, true, 0) == TrialHealth::Waiting);
}

// Each CTest process models one boot. The real decision guard is boot-wide.
void businessTrial() {
    const bool recovered = test("trial-business-recover");
    const bool late = test("trial-business-late");
    const bool wrap = test("trial-business-wrap");
    CHECK(recovered || late || wrap);
    const uint32_t origin = wrap ? 0xfffff000U : 1000U;
    BootTrial coupled;
    PowerTrialHealth continuity;
    CHECK(coupled.begin(origin, 120000U) == TrialState::Waiting);
    auto observe = [&](uint32_t elapsed, bool ready) {
        const uint32_t now = origin + elapsed;
        const TrialHealth verdict = continuity.observe(now, false, ready, 1000U + elapsed / 1000U);
        if (elapsed == 120000U) CHECK(verdict == (wrap ? TrialHealth::Healthy : TrialHealth::Waiting));
        return coupled.poll(now, verdict);
    };
    // Model a loss of readiness during provisioning, without a radio switch.
    for (uint32_t elapsed = 0; elapsed <= 4000U; elapsed += 1000U)
        CHECK(observe(elapsed, true) == TrialState::Waiting);
    CHECK(!accepts && !rejects);
    CHECK(observe(4500U, false) == TrialState::Waiting);

    // Recovery must restart the five-second health window while retaining
    // the original deadline. Even a healthy verdict at that instant is late.
    const uint32_t resumed = recovered ? 5000U : late ? 116000U : 115000U;
    const uint32_t decision = recovered ? 10000U : 120000U;
    for (uint32_t elapsed = resumed; elapsed < decision; elapsed += 1000U) {
        CHECK(observe(elapsed, true) == TrialState::Waiting);
        CHECK(!accepts && !rejects);
    }
    if (recovered) {
        CHECK(observe(decision, true) == TrialState::HealthConfirmed);
        CHECK(accepts == 1 && !rejects && image == ESP_OTA_IMG_VALID);
    } else {
        CHECK(observe(decision, true) == TrialState::RollbackSelected);
        CHECK(!accepts && rejects == 1 && image == ESP_OTA_IMG_INVALID && boot == &previous);
    }
    const TrialState terminal = coupled.state();
    CHECK(observe(121000U, true) == terminal);
    CHECK(coupled.poll(uint32_t(origin + 122000U), TrialHealth::Failed) == terminal);
    CHECK(accepts == unsigned(recovered) && rejects == unsigned(!recovered));
    CHECK(!restarts); // Selecting fallback does not itself prove a reboot.
}

int main(int argc, char** argv) {
    CHECK(argc == 2);
    mode = argv[1];
    const BootReview noHook = inspectBoot();
    CHECK(noHook.phase == BootPhase::HookNotObserved && reads == 0);
    CHECK(confirmHealthyBoot(noHook) == BootDecision::Refused);
    CHECK(selectRollback(noHook) == BootDecision::Refused);
    CHECK(verifyRollbackLater());
    if (!std::strncmp(mode, "watch-", 6)) { watchdogCases(); return 0; }
    if (!std::strncmp(mode, "capacity-", 9)) { capacityCases(); return 0; }
    if (test("trial-business")) { businessChecks(); return 0; }
    if (!std::strncmp(mode, "trial-business-", 15)) { businessTrial(); return 0; }
    if (!std::strncmp(mode, "trial-", 6)) { trialCases(); return 0; }
    if (test("single-slot")) slots = 1;
    if (test("small-metadata")) metadata.size = 4096;
    if (test("factory")) running.subtype = ESP_PARTITION_SUBTYPE_APP_FACTORY;
    if (test("staged")) boot = &previous;
    if (test("bad-query")) stateResult = ESP_FAIL;
    if (test("empty-record")) stateResult = ESP_ERR_NOT_FOUND;
    if (test("stable")) image = ESP_OTA_IMG_VALID;
    if (test("new")) image = ESP_OTA_IMG_NEW;
    if (test("aborted")) image = ESP_OTA_IMG_ABORTED;
    if (test("no-fallback")) possible = false;
    const BootReview review = inspectBoot();
    CHECK(!accepts && !rejects);
    if (test("stable")) CHECK(detail::EspUpdate().capacity() == previous.size);
    if (test("missing") || test("missing-metadata") || test("single-slot") ||
        test("small-metadata") || test("factory")) CHECK(review.phase == BootPhase::LayoutUnavailable);
    else if (test("staged")) CHECK(review.phase == BootPhase::DifferentBootSlot);
    else if (test("bad-query")) CHECK(review.phase == BootPhase::ReadFailed);
    else if (test("empty-record")) CHECK(review.phase == BootPhase::NoRecord);
    else if (test("stable") || test("new") || test("aborted")) CHECK(review.phase == BootPhase::NotPending);
    else {
        CHECK(review.phase == BootPhase::PendingVerification);
        CHECK(!detail::EspUpdate().begin(4096) && !Update.starts);
        if (test("stale-review")) running.address += 0x10000;
        else if (test("lost-fallback") || test("no-fallback")) {
            possible = false;
            CHECK(selectRollback(review) == BootDecision::Refused);
            CHECK(!accepts && !rejects);
            return 0;
        } else {
            const bool rollback = test("rollback") || test("rollback-error") || test("rollback-mismatch");
            const BootDecision result = rollback ? selectRollback(review) : confirmHealthyBoot(review);
            if (test("confirm")) CHECK(result == BootDecision::HealthConfirmed);
            else if (test("rollback")) CHECK(result == BootDecision::RollbackSelected);
            else {
                CHECK(test("confirm-error") || test("confirm-unreadable") || test("confirm-changed") ||
                      test("rollback-error") || test("rollback-mismatch"));
                CHECK(result == BootDecision::OutcomeUnknown);
            }
            CHECK(accepts == unsigned(!rollback) && rejects == unsigned(rollback));
            if (test("confirm-error") || test("rollback-error")) {
                CHECK(confirmHealthyBoot(review) == BootDecision::AlreadyAttempted);
                CHECK(selectRollback(review) == BootDecision::AlreadyAttempted);
            }
            CHECK(accepts + rejects == 1);
            // A fresh receiver sees the old fallback as the next writable slot.
            // Even if the SDK later reports VALID, only a verified confirmation
            // may re-enable updates in this boot after a decision attempt.
            if (test("confirm-unreadable"))
                CHECK(stateResult == ESP_FAIL && image == ESP_OTA_IMG_VALID && boot == &running);
            stateResult = ESP_OK;
            image = ESP_OTA_IMG_VALID;
            boot = &running;
            CHECK(inspectBoot().phase == BootPhase::NotPending);
            const bool allowed = result == BootDecision::HealthConfirmed;
            CHECK(detail::EspUpdate().begin(4096) == allowed);
            if (!allowed) CHECK(!detail::EspUpdate().begin(0));
            CHECK(Update.starts == unsigned(allowed));
            CHECK(detail::EspUpdate().capacity() == (allowed ? previous.size : 0));
            return 0;
        }
    }
    CHECK(confirmHealthyBoot(review) == BootDecision::Refused);
    CHECK(selectRollback(review) == BootDecision::Refused);
    CHECK(!accepts && !rejects);
    return 0;
}
