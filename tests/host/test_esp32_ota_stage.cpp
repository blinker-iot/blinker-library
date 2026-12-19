#include <BlinkerV2/arduino/ota/EspUpdate.h>
#include <BlinkerV2/arduino/ota/MaintenanceWindow.h>
#include <cstdio>
#include <cstdlib>
#include <cstring>

// The host substitutes the radio, the platform verifier and the SDK. Use
// the production receiver, ESP writer, digest, window and wire response.
#define CHECK(expr) do { if (!(expr)) { std::fprintf(stderr, "Line %d: %s\n", __LINE__, #expr); std::exit(1); } } while (0)
UpdateFixture Update;
EspFixture ESP;

namespace {
using namespace blinker;
using ota::State;
const char* mode;
bool test(const char* name) { return !std::strcmp(mode, name); }
const esp_partition_t running{ESP_PARTITION_TYPE_APP, 17, 0x210000, 0x200000, 4096};
const esp_partition_t target{ESP_PARTITION_TYPE_APP, 16, 0x10000, 0x200000, 4096};
const esp_partition_t metadata{ESP_PARTITION_TYPE_DATA, 0, 0xe000, 8192, 4096};
esp_partition_t selected = target;
const esp_partition_t* boot = &running;
unsigned ends = 0, writes = 0, stateReads = 0;
bool onlineNow = true;
const char* replyText = nullptr;
const ota::Policy fixturePolicy = {"TESTONLY", 12, {
    0x30,0x59,0x30,0x13,0x06,0x07,0x2a,0x86,0x48,0xce,0x3d,0x02,0x01,
    0x06,0x08,0x2a,0x86,0x48,0xce,0x3d,0x03,0x01,0x07,0x03,0x42,0x00,0x04
}};
struct Stream {
    uint8_t bytes[63+256] = {62,'T','E','S','T','O','N','L','Y',0,0,0,13,0,0,1,0,2,1,2,3,4,5};
    size_t pos = 0;
    Stream() {
        const uint8_t signature[] = {0x30,6,2,1,1,2,1,1};
        std::memcpy(bytes + 55, signature, sizeof(signature));
        bytes[63] = 0xe9; bytes[64] = 1; bytes[66] = 0x30; // 8 MiB
        CHECK(sha256(ByteView(bytes + 63, 256), MutableByteSpan(bytes + 23, 32)));
    }
    int available() const { return int(sizeof(bytes) - pos); }
    bool connected() const { return available() > 0; }
    int read(uint8_t* data, size_t count) {
        CHECK(count && count <= size_t(available()));
        std::memcpy(data, bytes + pos, count);
        pos += count;
        return int(count);
    }
};
struct Transport {
    Stream stream;
    explicit Transport(uint16_t) {}
    Stream& client() { return stream; }
    bool online() const { return onlineNow; }
    bool listen() { return true; }
    bool accept() { return true; }
    void stop() {}
    void closeClient() {}
    void reply(const char* s) { CHECK(!replyText); replyText = s; }
};
struct HostWriter : ota::detail::EspUpdate {
    bool verify(uint8_t*, const uint8_t*, const uint8_t*, size_t) const { return true; }
};
}

uint32_t EspFixture::getFlashChipSize() const { return 0x800000; }
esp_err_t esp_efuse_mac_get_default(uint8_t* out) {
    const uint8_t id[] = {2,1,2,3,4,5};
    std::memcpy(out, id, sizeof(id));
    return ESP_OK;
}
const esp_partition_t* esp_ota_get_running_partition() { return &running; }
const esp_partition_t* esp_ota_get_next_update_partition(const esp_partition_t*) { return &target; }
const esp_partition_t* esp_ota_get_boot_partition() { return boot; }
const esp_partition_t* esp_partition_find_first(int, int, const char*) { return &metadata; }
esp_err_t esp_partition_read(const esp_partition_t*, uint32_t, void*, size_t) { return ESP_FAIL; }
esp_err_t esp_ota_get_state_partition(const esp_partition_t* app, esp_ota_img_states_t* out) {
    if (app == &running) { *out = ESP_OTA_IMG_VALID; return ESP_OK; }
    CHECK(ends == 1 && app->address == target.address);
    ++stateReads;
    if (test("no-record")) return ESP_ERR_NOT_FOUND;
    if (test("read-error")) return ESP_FAIL;
    const bool rollback = (CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE == 1) != test("wrong-policy");
    *out = rollback ? ESP_OTA_IMG_NEW : ESP_OTA_IMG_UNDEFINED;
    if (test("old-valid")) *out = ESP_OTA_IMG_VALID;
    if (test("pending")) *out = ESP_OTA_IMG_PENDING_VERIFY;
    if (test("invalid")) *out = ESP_OTA_IMG_INVALID;
    return ESP_OK;
}
size_t UpdateFixture::write(uint8_t*, size_t count) { CHECK(isRunning()); ++writes; return count; }
bool UpdateFixture::hasError() const { return false; }
void UpdateFixture::abort() {
    CHECK((test("reconnect") || test("held")) && !ends && isRunning());
    running = false;
}
bool UpdateFixture::end(bool partial) {
    CHECK(!partial && isRunning() && starts == (test("reconnect") ? 2U : 1U) && writes == starts + 1);
    CHECK(++ends == 1);
    running = false;
    if (test("end-failed")) return false;
    if (test("wrong-address")) selected.address += 0x10000;
    if (test("wrong-size")) selected.size -= 4096;
    if (test("wrong-subtype")) selected.subtype += 2;
    if (!test("unchanged")) boot = test("unreadable") ? nullptr : &selected;
    return true;
}

int main(int argc, char** argv) {
    CHECK(argc == 2);
    mode = argv[1];
    using Engine = ota::detail::SignedReceiver<HostWriter>;
    using Window = ota::detail::MaintenanceWindow<Transport, Engine>;
    if (test("reconnect")) {
        Window first;
        CHECK(first.arm(fixturePolicy, 0));
        for (uint32_t now = 1; now <= 3; ++now) first.poll(now);
        CHECK(Update.isRunning() && first.received() == 24);
        onlineNow = false;
        CHECK(first.poll(4) == State::Cancelled && !first.active());
        CHECK(!Update.isRunning() && !ends && !replyText);
        onlineNow = true;
    }
    Window window;
    CHECK(window.arm(fixturePolicy, 0));
    for (uint32_t now = 1; now < 8 && window.active(); ++now) {
        if (test("held") && Update.isRunning()) ota::boot_detail::updateHold().store(true);
        window.poll(now);
    }
    CHECK(!window.active() && !Update.isRunning() && ends == (test("held") ? 0U : 1U) && replyText);
    const bool success = test("selected") || test("reconnect");
    CHECK(!std::strcmp(replyText, success ? "STAGED\n" : "OUTCOME_UNKNOWN\n"));
    CHECK(window.state() == (success ? State::Staged : State::CommitFailed));
    CHECK(window.received() == 256 && window.releaseSequence() == 13);
    CHECK(!window.arm(fixturePolicy, 100));
    if (success) CHECK(stateReads == 1);
    // Even a later apparently normal boot selection does not clear the
    // result or authorize a second attempt through a newly constructed writer.
    boot = &running;
    CHECK(!HostWriter().begin(256) && Update.starts == (test("reconnect") ? 2U : 1U));
    return 0;
}
