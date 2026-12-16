// Pipe-only host bridge for the production sender and embedded receiver.
// The peer provides P-256 verification (Node crypto), never a private key.
#include <BlinkerV2/arduino/ota/MaintenanceWindow.h>
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>
#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#endif

namespace {
using namespace blinker;
using ota::State;
using Bytes = std::vector<uint8_t>;
#define CHECK(expr) do { if (!(expr)) { std::fprintf(stderr, "Failure at %d\n", __LINE__); std::exit(1); } } while (0)

struct Stream {
    Bytes data;
    size_t pos = 0;
    int available() const { return int(data.size() - pos); }
    bool connected() const { return available() > 0; }
    int read(uint8_t* out, size_t count) {
        CHECK(count && count <= 1024 && count <= size_t(available()));
        // Deliberately fragment the envelope, application header and body.
        const size_t n = std::min(count, pos < 256 ? size_t(3) : size_t(769));
        std::memcpy(out, data.data() + pos, n);
        pos += n;
        return int(n);
    }
} stream;
std::string response;
struct Transport {
    explicit Transport(uint16_t port) { CHECK(port == 3233); }
    bool online() const { return true; }
    bool listen() { return true; }
    bool accept() { return true; }
    Stream& client() { return stream; }
    void closeClient() {}
    void stop() {}
    void reply(const char* text) {
        CHECK(response.empty());
        response = text;
    }
};

void hex(const uint8_t* data, size_t n) {
    for (size_t i = 0; i < n; ++i) std::fprintf(stderr, "%02x", unsigned(data[i]));
}

Bytes flash;
int begins, commits, aborts;
bool failCommit;
struct C3 {
    bool mac(uint8_t* out) const {
        const uint8_t id[] = {2, 1, 2, 3, 4, 5};
        std::memcpy(out, id, sizeof(id));
        return true;
    }
    uint32_t capacity() const { return 0x1a0000; }
    bool matches(const uint8_t* header) const {
        return header[12] == 5 && header[13] == 0 && (header[3] >> 4) == 2;
    }
    bool verify(uint8_t* spki, const uint8_t* digest, const uint8_t* sig, size_t n) const {
        std::fprintf(stderr, "VERIFY ");
        hex(spki, 91);
        hex(digest, 32);
        hex(sig, n);
        std::fprintf(stderr, "\n");
        std::fflush(stderr);
        const int valid = std::getchar();
        CHECK(valid == 0 || valid == 1);
        return valid == 1;
    }
    bool begin(uint32_t) { CHECK(++begins == 1); return true; }
    bool write(uint8_t* data, size_t n) {
        flash.insert(flash.end(), data, data + n);
        return true;
    }
    void abort() { CHECK(++aborts == 1 && !commits); }
    bool commit() { CHECK(++commits == 1 && !aborts); return !failCommit; }
};
using Receiver = ota::detail::SignedReceiver<C3>;

const char* name(State state) {
    switch (state) {
    case State::Staged: return "Staged";
    case State::CommitFailed: return "CommitFailed";
    case State::InvalidManifest: return "InvalidManifest";
    case State::WrongTarget: return "WrongTarget";
    case State::OldSequence: return "OldSequence";
    case State::BadSignature: return "BadSignature";
    case State::DigestMismatch: return "DigestMismatch";
    case State::Disconnected: return "Disconnected";
    default: return "Unexpected";
    }
}
} // namespace

int main(int argc, char** argv) {
#ifdef _WIN32
    CHECK(_setmode(_fileno(stdin), _O_BINARY) != -1);
    CHECK(_setmode(_fileno(stdout), _O_BINARY) != -1);
#endif
    CHECK(argc == 6);
    const size_t length = std::strtoul(argv[1], nullptr, 10);
    const size_t manifestBytes = std::strtoul(argv[2], nullptr, 10);
    const uint32_t contentLength = uint32_t(std::strtoul(argv[3], nullptr, 10));
    failCommit = std::strcmp(argv[4], "fail") == 0;
    CHECK(length >= 256 && length <= 0x198000 + 127 && manifestBytes <= 126);
    const uint32_t floor = uint32_t(std::strtoul(argv[5], nullptr, 10));
    ota::Policy policy = {"BLKC3O02", floor, {}};
    CHECK(std::fread(policy.signerSpki, 1, 91, stdin) == 91);
    stream.data.resize(length);
    CHECK(std::fread(stream.data.data(), 1, length, stdin) == length);
    State state;
    uint32_t now = 0, sequence;
    if (!manifestBytes) {
        ota::detail::MaintenanceWindow<Transport, Receiver> window;
        CHECK(window.arm(policy, now));
        while (window.active() && now < 10000) window.poll(++now);
        CHECK(!window.active());
        state = window.state();
        sequence = window.releaseSequence();
        if (commits) CHECK(!window.arm(policy, now));
    } else {
        // Decoded gateway header and response body, after HTTP authorization.
        Receiver receiver;
        stream.pos = manifestBytes;
        const ByteView manifest(stream.data.data(), manifestBytes);
        receiver.start(policy, now, manifest, contentLength);
        while (receiver.busy() && now < 10000) receiver.poll(stream, ++now);
        CHECK(!receiver.busy());
        state = receiver.state();
        sequence = receiver.releaseSequence();
        if (commits) CHECK(!receiver.start(policy, now, manifest, contentLength));
    }
    if (commits) {
        const size_t offset = manifestBytes ? manifestBytes : 1u + stream.data[0];
        CHECK(flash.size() + offset == length);
        CHECK(std::memcmp(flash.data(), stream.data.data() + offset, flash.size()) == 0);
    }
    std::fprintf(stderr, "STATE %s %u %d %d %d %lu\n", name(state), unsigned(sequence),
                 begins, commits, aborts, static_cast<unsigned long>(flash.size()));
    std::fwrite(response.data(), 1, response.size(), stdout);
    return 0;
}
