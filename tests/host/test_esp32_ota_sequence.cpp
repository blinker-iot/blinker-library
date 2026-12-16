#include <BlinkerV2/arduino/ota/Esp32Sequence.h>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

// Exercise the real receiver, record codec and Esp32NvsAtomicBlobStore. Only
// the platform signature, flash writer and IDF NVS boundary are simulated.
namespace {
using namespace blinker;
using namespace blinker::ota;
using Journal = ota::detail::NvsAttempts;
using Bytes = std::vector<uint8_t>;
#define CHECK(x) do { if (!(x)) { std::fprintf(stderr, "line %d: %s\n", __LINE__, #x); std::abort(); } } while (0)

const uint8_t identity[] = {2,1,2,3,4,5};
Policy fixturePolicy = {"TESTONLY", 12, {
    0x30,0x59,0x30,0x13,0x06,0x07,0x2a,0x86,0x48,0xce,0x3d,0x02,0x01,
    0x06,0x08,0x2a,0x86,0x48,0xce,0x3d,0x03,0x01,0x07,0x03,0x42,0x00,0x04
}};
std::string mode;
const char* path;
Bytes durable, pending;
unsigned opens, writes, commits, begins, aborts, installs;
bool handleOpen, writable, verifiedAfterCommit;

void seed(uint32_t floor) {
    Policy bound = fixturePolicy;
    bound.sequenceFloor = floor;
    SequenceRecord record;
    CHECK(encodeSequenceRecord(bound, identity, record));
    durable.assign(record.bytes, record.bytes + sizeof(record.bytes));
}

void cut() {
    CHECK(path && !durable.empty());
    std::ofstream file(path, std::ios::binary);
    file.write(reinterpret_cast<const char*>(durable.data()), std::streamsize(durable.size()));
    file.close();
    CHECK(file.good());
    std::_Exit(42);
}

struct Port {
    bool mac(uint8_t* out) const {
        memcpy(out, identity, 6);
        if (mode == "bad-mac") out[5] ^= 1;
        return true;
    }
    bool verify(uint8_t*, const uint8_t*, const uint8_t*, size_t) {
        return mode != "invalid-signature";
    }
    uint32_t capacity() const { return 4096; }
    bool matches(const uint8_t*) const { return true; }
    bool begin(uint32_t size) { ++begins; return size == 256; }
    bool write(uint8_t*, size_t size) {
        CHECK(!writes && !commits);
        if (size > 24 && mode == "before-record") durable[9] ^= 1;
        return size == 24 || mode != "flash-error";
    }
    void abort() { ++aborts; }
    bool commit() {
        CHECK(verifiedAfterCommit && !handleOpen && commits == 1 && writes == 1);
        ++installs;
        if (mode == "cut-activated") cut();
        return mode != "update-error";
    }
};
using Receiver = ota::detail::SignedReceiver<Port, Journal>;

struct Stream {
    uint8_t frame[1 + 62 + 256] = {62};
    size_t offset = 0;
    int available() const { return int(sizeof(frame) - offset); }
    bool connected() const { return false; }
    int read(uint8_t* data, size_t size) {
        CHECK(size && offset + size <= sizeof(frame));
        memcpy(data, frame + offset, size);
        offset += size;
        return int(size);
    }
};

State send(uint8_t seq) {
    Receiver receiver;
    Stream stream;
    uint8_t* manifest = stream.frame + 1;
    uint8_t* image = manifest + 62;
    image[0] = 0xe9;
    image[1] = 1;
    memcpy(manifest, fixturePolicy.marker, 8);
    manifest[11] = seq;
    manifest[14] = 1;
    memcpy(manifest + 16, identity, 6);
    CHECK(sha256(ByteView(image, 256), MutableByteSpan(manifest + 22, 32)));
    manifest[54] = 0x30;
    manifest[55] = 6;
    if (mode == "digest") image[255] ^= 1;
    const bool lan = mode == "lan";
    stream.offset = lan ? 0 : 63;
    if (lan ? receiver.start(fixturePolicy, 0) :
              receiver.start(fixturePolicy, 0, ByteView(manifest, 62), 256)) {
        if (mode == "before-image") durable[10] ^= 1;
        for (uint32_t i = 1; i != 8 && receiver.busy(); ++i) receiver.poll(stream, i);
        CHECK(!receiver.busy());
    }
    return receiver.state();
}
} // namespace

extern "C" esp_err_t nvs_open(const char* name, nvs_open_mode_t flags, nvs_handle_t* handle) {
    CHECK(!handleOpen && !strcmp(name, "bl_v2_ota"));
    if (mode == "missing") { CHECK(flags == NVS_READONLY); return ESP_ERR_NVS_NOT_FOUND; }
    writable = flags == NVS_READWRITE;
    if (writable) {
        ++opens;
        if (mode == "rw-changed") durable[8] ^= 1;
    }
    *handle = 1;
    handleOpen = true;
    return ESP_OK;
}
extern "C" esp_err_t nvs_open_from_partition(const char*, const char*, nvs_open_mode_t, nvs_handle_t*) {
    std::abort();
}
extern "C" void nvs_close(nvs_handle_t handle) {
    CHECK(handle == 1 && handleOpen);
    handleOpen = writable = false;
}
extern "C" esp_err_t nvs_get_blob(nvs_handle_t handle, const char* key, void* data, size_t* len) {
    CHECK(handleOpen && handle == 1 && !strcmp(key, "attempt"));
    if (commits && mode == "readback-error") return ESP_ERR_NVS_INVALID_HANDLE;
    if (data) {
        CHECK(*len == durable.size());
        memcpy(data, durable.data(), durable.size());
        if (commits && !writable) verifiedAfterCommit = true;
    }
    *len = durable.size();
    return ESP_OK;
}
extern "C" esp_err_t nvs_set_blob(nvs_handle_t handle, const char* key, const void* data, size_t len) {
    CHECK(handleOpen && writable && handle == 1 && !strcmp(key, "attempt") && len == 40);
    CHECK(++writes == 1 && !installs);
    if (mode == "write-error") return ESP_ERR_NVS_NOT_ENOUGH_SPACE;
    const uint8_t* bytes = static_cast<const uint8_t*>(data);
    pending.assign(bytes, bytes + len);
    if (mode == "cut-before") cut();
    if (mode == "cut-torn") { memcpy(durable.data(), data, 16); cut(); }
    return ESP_OK;
}
extern "C" esp_err_t nvs_erase_key(nvs_handle_t, const char*) { std::abort(); }
extern "C" esp_err_t nvs_commit(nvs_handle_t handle) {
    CHECK(handle == 1 && handleOpen && writable && ++commits == 1 && !installs);
    durable = pending;
    if (mode == "readback-changed") durable[8] ^= 1;
    if (mode == "cut-after") cut();
    return mode == "commit-uncertain" ? ESP_ERR_NVS_INVALID_HANDLE : ESP_OK;
}

int main(int argc, char** argv) {
    CHECK(argc == 2 || argc == 3);
    mode = argv[1];
    path = argc == 3 ? argv[2] : nullptr;
    seed(12);
    // Independent SHA-256 vector for the synthetic fixture's BOS1 encoding.
    const uint8_t check[] = {
        0x6f,0x64,0x5b,0x60,0x36,0x2a,0x4f,0xa4,0x7c,0x31,0xb6,0x66,0x41,0xe6,0xe7,0xcf,
        0xc7,0xe3,0x8b,0xd7,0x97,0xba,0xa1,0x3f,0xeb,0x80,0xf7,0x0c,0xed,0x0f,0x73,0xef
    };
    CHECK(durable.size() == 40 && memcmp(durable.data() + 8, check, 32) == 0);
    if (mode.find("recover-") == 0) {
        std::ifstream file(path, std::ios::binary);
        CHECK(file.good());
        durable.assign(std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>());
    }
    if (mode == "corrupt") durable.back() ^= 1;
    if (mode == "short") durable.pop_back();
    if (mode == "long") durable.push_back(0);
    if (mode == "erased") durable.assign(40, 0xff);
    if (mode == "bad-marker") fixturePolicy.marker[0] = 'X';
    if (mode == "bad-key") fixturePolicy.signerSpki[90] ^= 1;
    if (mode == "stale") seed(11);
    if (mode == "maximum") seed(UINT32_MAX);
    if (mode == "replay") seed(13);
    CHECK(!opens && !writes && !commits);
    const State result = send(13);
    CHECK(!handleOpen);
    if (mode == "replay" || mode == "recover-after" || mode == "recover-activated") {
        CHECK(result == State::OldSequence && !begins && !opens);
        CHECK(send(14) == State::Staged && commits == 1 && installs == 1);
    } else if (mode == "confirmed" || mode == "recover-before" || mode == "lan") {
        CHECK(result == State::Staged && installs == 1 && commits == 1 && !aborts);
        CHECK(send(14) == State::SequenceUnavailable && begins == 1);
    } else if (mode == "before-record" || mode == "rw-changed" || mode == "write-error" ||
               mode == "commit-uncertain" || mode == "readback-error" ||
               mode == "readback-changed" || mode == "update-error") {
        CHECK(result == State::CommitFailed && begins == 1);
        CHECK(installs == unsigned(mode == "update-error") && aborts + installs == 1);
        if (mode == "before-record" || mode == "rw-changed") CHECK(!writes && !commits);
        if (mode == "commit-uncertain") {
            Port port;
            uint32_t floor = 0;
            CHECK(Journal::inspect(fixturePolicy, port, floor) && floor == 13);
        }
        CHECK(send(14) == State::SequenceUnavailable && begins == 1);
    } else {
        if (mode == "digest") CHECK(result == State::DigestMismatch && aborts == 1);
        else if (mode == "flash-error") CHECK(result == State::WriteFailed && aborts == 1);
        else if (mode == "invalid-signature") CHECK(result == State::BadSignature);
        else CHECK(result == State::SequenceUnavailable);
        CHECK(begins == unsigned(mode == "digest" || mode == "flash-error") &&
              !opens && !writes && !commits && !installs);
    }
    return 0;
}
