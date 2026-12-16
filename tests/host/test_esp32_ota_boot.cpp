#include <BlinkerEsp32OtaBoot.h>
#include <BlinkerV2/arduino/ota/EspUpdate.h>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#define CHECK(value) do { if (!(value)) { std::fprintf(stderr, "failed line %d\n", __LINE__); std::abort(); } } while (0)
extern "C" bool verifyRollbackLater(void);
UpdateFixture Update;

namespace {
using namespace blinker::ota;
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

const esp_partition_t* esp_ota_get_running_partition() { return test("missing") ? nullptr : &running; }
const esp_partition_t* esp_ota_get_boot_partition() { return boot; }
const esp_partition_t* esp_ota_get_next_update_partition(const esp_partition_t* from) {
    CHECK(!from);
    return &previous;
}
esp_err_t esp_partition_read(const esp_partition_t*, uint32_t, void*, size_t) { return ESP_FAIL; }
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
    if (test("confirm-unreadable")) stateResult = ESP_FAIL;
    return ESP_OK;
}
esp_err_t esp_ota_mark_app_invalid_rollback() {
    CHECK(++rejects == 1 && !accepts && image == ESP_OTA_IMG_PENDING_VERIFY && possible);
    if (test("rollback-error")) return ESP_FAIL;
    image = ESP_OTA_IMG_INVALID;
    if (!test("rollback-mismatch")) boot = &previous;
    return ESP_OK;
}

int main(int argc, char** argv) {
    CHECK(argc == 2);
    mode = argv[1];
    const BootReview noHook = inspectBoot();
    CHECK(noHook.phase == BootPhase::HookNotObserved && reads == 0);
    CHECK(confirmHealthyBoot(noHook) == BootDecision::Refused);
    CHECK(selectRollback(noHook) == BootDecision::Refused);
    CHECK(verifyRollbackLater());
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
