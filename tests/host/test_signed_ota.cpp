#include <BlinkerV2/arduino/ota/SignedReceiver.h>
#include <BlinkerV2/arduino/ota/MaintenanceWindow.h>
#include <BlinkerV2/arduino/ota/EspOtaSafety.h>
#include "../../examples/EspWiFiOtaQuickStart/OtaButton.h"
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iterator>
#include <vector>

namespace {
using namespace blinker;
using ota::State;
using Bytes = std::vector<uint8_t>;
#define CHECK(condition) do { if (!(condition)) { std::fprintf(stderr, "Line %d: %s\n", __LINE__, #condition); std::abort(); } } while (0)

struct Port {
    static size_t begins, aborts, commits, writes;
    static bool busy, badWrite, badCommit;
    static Bytes stored;
    static uint8_t expectedDigest[32];

    bool mac(uint8_t* out) const {
        const uint8_t identity[] = {2, 1, 2, 3, 4, 5};
        std::memcpy(out, identity, sizeof(identity));
        return true;
    }
    uint32_t capacity() const { return 4096; }
    bool matches(const uint8_t* header) const { return header[12] == 9; }
    bool verify(uint8_t*, const uint8_t* digest, const uint8_t* signature, size_t size) const {
        return size == 8 && signature[7] == 1 && std::memcmp(digest, expectedDigest, 32) == 0;
    }
    bool begin(uint32_t) {
        ++begins;
        if (busy) return false;
        stored.clear();
        return true;
    }
    bool write(uint8_t* data, size_t n) {
        ++writes;
        stored.insert(stored.end(), data, data + n);
        return !badWrite;
    }
    bool commit() { ++commits; return !badCommit; }
    void abort() { ++aborts; }
};

size_t Port::begins, Port::aborts, Port::commits, Port::writes;
bool Port::busy, Port::badWrite, Port::badCommit;
Bytes Port::stored;
uint8_t Port::expectedDigest[32];

using Receiver = ota::detail::SignedReceiver<Port>;

struct Client {
    Bytes data;
    size_t offset = 0;
    size_t chunk = 1;
    bool open = false;
    enum Read { Normal, Error, Oversized } next = Normal;
    int available() const { return int(data.size() - offset); }
    bool connected() const { return open; }
    int read(uint8_t* out, size_t count) {
        CHECK(count && count <= 1024 && count <= data.size() - offset);
        if (next == Error) return -1;
        if (next == Oversized) return int(count + 1);
        const size_t copied = std::min(chunk, count);
        std::memcpy(out, data.data() + offset, copied);
        offset += copied;
        return int(copied);
    }
};

struct Fixture {
    Receiver receiver;
    Client stream;
    ota::Policy policy = {"TESTONLY", 12, {
        0x30,0x59,0x30,0x13,0x06,0x07,0x2a,0x86,0x48,0xce,0x3d,0x02,0x01,
        0x06,0x08,0x2a,0x86,0x48,0xce,0x3d,0x03,0x01,0x07,0x03,0x42,0x00,0x04
    }};
    Bytes image = Bytes(2500, 0x42);

    Fixture() {
        Port::begins = Port::aborts = Port::commits = Port::writes = 0;
        Port::busy = Port::badWrite = Port::badCommit = false;
        Port::stored.clear();
        image[0] = 0xe9; image[1] = 5; image[12] = 9;
        stream.data = {62,'T','E','S','T','O','N','L','Y',0,0,0,13,0,0,9,196,2,1,2,3,4,5};
        stream.data.resize(55);
        CHECK(sha256(ByteView(image.data(), image.size()), MutableByteSpan(stream.data.data() + 23, 32)));
        CHECK(sha256(ByteView(stream.data.data() + 1, 54), MutableByteSpan(Port::expectedDigest, 32)));
        stream.data.insert(stream.data.end(), {0x30,6,2,1,1,2,1,1});
        stream.data.insert(stream.data.end(), image.begin(), image.end());
    }

    State drain() {
        for (uint32_t now = 1; receiver.busy() && now < 4000; ++now) receiver.poll(stream, now);
        CHECK(!receiver.busy());
        return receiver.state();
    }
    State run() {
        CHECK(receiver.start(policy, 0));
        return drain();
    }
};

struct Station {
    static bool connected, waiting, listenerOk;
    static size_t probes, opens, accepts, replies, clientCloses, serverCloses;
    static Client group;
    static const char* lastReply;
    explicit Station(uint16_t port) { CHECK(port == 3233); }
    bool online() { ++probes; return connected; }
    bool listen() { ++opens; return listenerOk; }
    bool accept() { ++accepts; return waiting; }
    Client& client() { return group; }
    void reply(const char* reply) { lastReply = reply; ++replies; }
    void closeClient() { ++clientCloses; }
    void stop() { ++serverCloses; }
};
bool Station::connected = false, Station::waiting = false, Station::listenerOk = false;
size_t Station::probes, Station::opens, Station::accepts, Station::replies;
size_t Station::clientCloses, Station::serverCloses;
Client Station::group;
const char* Station::lastReply = "";

void wifiMaintenanceWindow() {
    Fixture f;
    ota::detail::MaintenanceWindow<Station,Receiver> window;
    size_t normalBusiness = 0;
    for (uint32_t i = 0; i < 100000; ++i) {
        ++normalBusiness;
        CHECK(window.poll(i) == State::Idle);
    }
    CHECK(normalBusiness == 100000 && !Station::probes && !Station::opens && !Station::accepts);
    CHECK(!window.arm(ota::Policy{}, 0) && !Station::probes);
    CHECK(!window.arm(f.policy, 0) && !Station::opens);
    Station::connected = true;
    CHECK(!window.arm(f.policy, 0) && !window.active());
    Station::listenerOk = true;
    CHECK(window.arm(f.policy, 0xfffffff0U));
    CHECK(!window.arm(f.policy, 50000));
    window.poll(59983);
    CHECK(window.active() && Station::accepts == 1);
    window.poll(59984);
    CHECK(!window.active() && Station::serverCloses == 1 && !Station::clientCloses);

    CHECK(window.arm(f.policy, 100));
    Station::waiting = true;
    Station::group.open = true;
    for (uint32_t i = 0; i < 10000; ++i) {
        ++normalBusiness;
        CHECK(window.poll(100+i) == State::Manifest);
    }
    CHECK(Station::accepts == 2 && !Port::begins);
    CHECK(window.poll(10100) == State::Timeout);
    CHECK(!window.active() && !Station::replies && Station::clientCloses == 1);
    CHECK(window.arm(f.policy, 20000));
    Station::group = f.stream;
    Station::group.chunk = 1024;
    for (int i = 0; i < 4; ++i) window.poll(20001);
    CHECK(Port::begins == 1 && !Port::commits);
    Station::connected = false;
    CHECK(window.poll(20002) == State::Cancelled);
    CHECK(Port::aborts == 1 && Station::clientCloses == 2 && !Station::replies);
    const size_t probes = Station::probes;
    for (uint32_t i = 0; i < 10000; ++i) window.poll(20003+i);
    CHECK(Station::probes == probes && !window.active() && Station::serverCloses == 3);

    Station::connected = true;
    Station::group = f.stream;
    Station::group.chunk = 1024;
    CHECK(window.arm(f.policy, 40000));
    for (uint32_t i = 0; i < 10 && window.active(); ++i) window.poll(40001+i);
    CHECK(window.state() == State::Staged && Port::commits == 1 && Station::replies == 1);
    CHECK(!std::strcmp(Station::lastReply, "STAGED\n"));
    CHECK(!window.active() && !window.arm(f.policy, 40012));
    CHECK(Station::clientCloses == 3 && Station::serverCloses == 4);
}

void buttonMaintenanceWindow() {
    Fixture f;
    ota::detail::MaintenanceWindow<Station,Receiver> window;
    OtaButton button;
    Station::connected = Station::listenerOk = true;
    Station::waiting = false;
    const size_t opens = Station::opens;
    const auto sample = [&](uint32_t now, bool pressed) {
        const bool enabled = !window.active() && (!pressed || Station::connected);
        if (button.request(pressed, enabled, now)) window.arm(f.policy, now);
        window.poll(now);
    };
    sample(0, true);
    sample(6000, true);
    sample(6100, false);
    sample(6200, true);
    sample(8199, true);
    sample(8200, false);
    CHECK(!window.active() && Station::opens == opens);
    sample(0xfffffff0U, true);
    sample(1983, true);
    CHECK(!window.active());
    sample(1984, true);
    CHECK(window.active() && Station::opens == opens + 1);
    Station::connected = false;
    sample(2000, true);
    Station::connected = true;
    sample(2010, true);
    sample(5000, true);
    CHECK(!window.active() && Station::opens == opens + 1);
    sample(5010, false);
    sample(5020, true);
    Station::connected = false;
    sample(5900, true);
    Station::connected = true;
    sample(8000, true);
    CHECK(!window.active());
    sample(8100, false);
    sample(8200, true);
    sample(10200, true);
    CHECK(window.active() && Station::opens == opens + 2);
    sample(70200, true);
    sample(74500, true);
    CHECK(!window.active() && Station::opens == opens + 2);
}

void uncertainCommit() {
    for (bool fromGateway : {false, true}) {
        Fixture f;
        Port::badCommit = true;
        const ByteView manifest(f.stream.data.data() + 1, 62);
        if (fromGateway) {
            CHECK(f.receiver.start(f.policy, 0, manifest, 2500));
            f.stream.offset = 63;
        } else CHECK(f.receiver.start(f.policy, 0));
        CHECK(f.drain() == State::CommitFailed);
        CHECK(!f.receiver.start(f.policy, 4100));
        CHECK(!f.receiver.start(f.policy, 4200, manifest, 2500));
        CHECK(!f.receiver.start(ota::Policy{}, 4300));
        CHECK(f.receiver.cancel() == State::CommitFailed);
        CHECK(f.receiver.poll(f.stream, 4400) == State::CommitFailed);
        CHECK(f.receiver.releaseSequence() == 13 && f.receiver.received() == f.image.size());
        CHECK(Port::begins == 1 && Port::commits == 1 && !Port::aborts);
    }
    for (bool commitFailure : {false, true}) {
        Fixture f;
        ota::detail::MaintenanceWindow<Station,Receiver> window;
        Station::connected = Station::waiting = Station::listenerOk = true;
        Station::group = f.stream;
        Station::group.chunk = 1024;
        if (!commitFailure) Station::group.data[0] = 0;
        Port::badCommit = commitFailure;
        const size_t replies = Station::replies, closes = Station::clientCloses;
        CHECK(window.arm(f.policy, 0));
        for (uint32_t n=1; n<20 && window.active(); ++n) window.poll(n);
        CHECK(!window.active() && Station::replies == replies + 1 && Station::clientCloses == closes + 1);
        CHECK(!std::strcmp(Station::lastReply, commitFailure ? "OUTCOME_UNKNOWN\n" : "NOT_STAGED\n"));
        if (commitFailure) {
            CHECK(!window.arm(f.policy, 20) && window.cancel() == State::CommitFailed);
            CHECK(window.releaseSequence() == 13 && window.received() == f.image.size());
            CHECK(Port::commits == 1 && !Port::aborts);
        } else CHECK(!Port::begins && !Port::commits);
    }
}

void stationLifetime() {
    Fixture f;
    const size_t stops = Station::serverCloses, closes = Station::clientCloses;
    Station::connected = Station::waiting = Station::listenerOk = true;
    {
        ota::detail::MaintenanceWindow<Station,Receiver> window;
        CHECK(window.arm(f.policy, 0));
    }
    CHECK(Station::serverCloses == stops + 1 && Station::clientCloses == closes);
    {
        ota::detail::MaintenanceWindow<Station,Receiver> window;
        CHECK(window.arm(f.policy, 0));
        Station::group = f.stream;
        Station::group.chunk = 1024;
        for (int i=0; i<4; ++i) window.poll(1);
        CHECK(Port::begins == 1 && window.active());
    }
    CHECK(Station::serverCloses == stops + 2 && Station::clientCloses == closes + 1);
    CHECK(Port::aborts == 1 && !Port::commits);

    struct Pending {
        int* closed;
        void stop(unsigned timeout) { CHECK(timeout == 1); ++*closed; }
    };
    struct Server {
        bool accepting = true;
        int pending = 3, closed = 0;
        void stop() { accepting = false; }
        bool hasClient() { CHECK(!accepting); return pending > 0; }
        Pending accept() { CHECK(!accepting && pending > 0); --pending; return {&closed}; }
    } server;
    ota::detail::stopAndDrain8266(server);
    CHECK(!server.accepting && !server.pending && server.closed == 3);
    ota::detail::stopAndDrain8266(server);
    CHECK(server.closed == 3);
}

bool valid8266(const Bytes& data, size_t chunk) {
    ota::detail::Sketch8266 check;
    check.reset(uint32_t(data.size()));
    for (size_t pos=0; pos<data.size(); pos+=chunk)
        if (!check.consume(data.data()+pos, std::min(chunk, data.size()-pos))) return false;
    return !data.empty();
}

void layoutIntegrity() {
    using ota::detail::staging8266;
    CHECK(staging8266(530512, 0x200000, 0x400000, 0x400000, 1564672) == 1564672);
    CHECK(staging8266(511168, 0xeb000, 0x100000, 0x100000, 450560) == 450560);
    CHECK(!staging8266(0, 0x200000, 0x400000, 0x400000, 0x200000)); // failed SPI read
    CHECK(!staging8266(530512, 0x200000, 0x400000, 0x400000, 0x200000));
    CHECK(!staging8266(530512, 0x200000, 0x100000, 0x400000, 1564672));
    CHECK(!staging8266(530512, 0x200000, 0x400000, 0x100000, 1564672));
    CHECK(!staging8266(0x200001, 0x200000, 0x400000, 0x400000, 0xfffff000U));
    CHECK(!staging8266(530512, 0x200001, 0x400000, 0x400000, 1564673));
    CHECK(!staging8266(0xffffffffU, 0x200000, 0x400000, 0x400000, 0x200000));

    // Exercise the size/CRC fields in isolation. Reference CRC from Core
    // 3.1.2 elf2bin.py crc8266() with the eight placeholder bytes cleared.
    Bytes raw(4128, 0);
    raw[0] = raw[4096] = 0xe9;
    raw[1] = raw[4097] = 1;
    const uint8_t fields[] = {0x20,0x10,0,0,0xbb,0x40,0x6d,0x1c};
    std::memcpy(raw.data()+4112, fields, sizeof(fields));
    CHECK(valid8266(raw, 1) && valid8266(raw, 1024) && valid8266(raw, 53));
    for (unsigned pos : {30U,4096U,4097U,4112U,4116U,4127U}) {
        raw[pos] ^= 1;
        CHECK(!valid8266(raw, 17));
        raw[pos] ^= 1;
    }
    raw.resize(raw.size() + 16);
    CHECK(!valid8266(raw, 1024));
    raw.resize(4112);
    CHECK(!valid8266(raw, 1));

    // A missing otadata record is only safe if both sectors are readable
    // and both selection records are pristine.
    for (unsigned mode=0; mode<4; ++mode) {
        unsigned reads = 0;
        auto read = [&](uint32_t at, uint8_t* p, size_t n) {
            CHECK(at == 4096*reads && n == 32);
            ++reads;
            std::memset(p, 0xff, n);
            if ((mode == 1 && !at) || (mode == 2 && at)) p[31] = 0;
            return mode != 3 || !at;
        };
        CHECK(ota::detail::cleanOtaRecords(4096, read) == (mode == 0));
        if (mode == 0) CHECK(reads == 2);
    }
}

void rejectBeforeFlash() {
    struct Mutation { size_t index; uint8_t value; State reason; };
    const Mutation cases[] = {
        {0, 0, State::InvalidManifest}, {0, 127, State::InvalidManifest}, {1, 'X', State::WrongTarget},
        {12, 12, State::OldSequence}, {13, 1, State::NoSpace}, {15, 0, State::InvalidManifest},
        {17, 4, State::WrongTarget}, {23, 0, State::BadSignature}, {55, 0x31, State::InvalidManifest},
        {62, 2, State::BadSignature}, {63, 0x1f, State::InvalidHeader}, {64, 0, State::InvalidHeader},
        {75, 5, State::InvalidHeader}
    };
    for (const auto& test : cases) {
        Fixture f;
        f.stream.data[test.index] = test.value;
        CHECK(f.run() == test.reason);
        CHECK(!Port::begins && !Port::writes && !Port::commits && !Port::aborts);
    }
    Fixture invalid;
    invalid.policy.signerSpki[0] ^= 1;
    CHECK(!invalid.receiver.start(invalid.policy, 0));
    CHECK(invalid.receiver.state() == State::InvalidPolicy);
}

void successfulFrames() {
    const size_t chunks[] = {1, 2, 7, 24, 391, 1024, 8192};
    for (const auto size : chunks) {
        Fixture f;
        f.stream.chunk = size;
        CHECK(f.run() == State::Staged);
        CHECK(Port::begins == 1 && Port::commits == 1 && !Port::aborts);
        CHECK(f.receiver.releaseSequence() == 13 && f.receiver.received() == f.image.size());
        CHECK(Port::stored == f.image);
        CHECK(!f.receiver.start(f.policy, 9));
        CHECK(f.receiver.cancel() == State::Staged);
    }
    Fixture gateway;
    const ByteView manifest(gateway.stream.data.data() + 1, 62);
    CHECK(!gateway.receiver.start(gateway.policy, 0, manifest, 2501));
    CHECK(gateway.receiver.start(gateway.policy, 0, manifest, 2500));
    gateway.stream.offset = 63;
    CHECK(gateway.drain() == State::Staged && Port::stored == gateway.image);
}

void retryAfterFailure() {
    enum Fault { ShortHeader, ZeroAtEof, ReadError, Overread, Truncated, Corrupt, LastWrite };
    for (bool gateway : {false, true}) {
        for (Fault fault : {ShortHeader, ZeroAtEof, ReadError, Overread, Truncated, Corrupt, LastWrite}) {
            Fixture f;
            Client clean = f.stream;
            const ByteView manifest(clean.data.data() + 1, 62);
            if (gateway) {
                CHECK(f.receiver.start(f.policy, 0, manifest, 2500));
                f.stream.offset = 63;
            } else CHECK(f.receiver.start(f.policy, 0));
            if (fault == ShortHeader) f.stream.data.resize(63 + 23);
            if (fault == Truncated) f.stream.data.pop_back();
            if (fault == Corrupt) f.stream.data.back() ^= 1;
            f.stream.chunk = 17;
            if (fault == ReadError || fault == Overread || fault == ZeroAtEof) {
                for (int i = 0; i < 20 && f.receiver.busy() && !Port::begins; ++i)
                    f.receiver.poll(f.stream, 1);
                CHECK(Port::begins == 1 && f.receiver.state() == State::Image);
                // available() may stay positive across a short or failed read.
                f.stream.chunk = 0;
                f.stream.open = true;
                CHECK(f.receiver.poll(f.stream, 2) == State::Image && !Port::aborts);
                if (fault == ZeroAtEof) f.stream.open = false;
                else f.stream.next = fault == ReadError ? Client::Error : Client::Oversized;
                CHECK(f.receiver.poll(f.stream, 3) == State::Disconnected);
            } else {
                if (fault == LastWrite) {
                    for (int i = 0; i < 200 && f.receiver.busy() && f.stream.available() > 17; ++i)
                        f.receiver.poll(f.stream, 1);
                    CHECK(f.receiver.state() == State::Image && f.stream.available() > 0);
                    Port::badWrite = true;
                }
                const State expected = fault == Corrupt ? State::DigestMismatch :
                    fault == LastWrite ? State::WriteFailed : State::Disconnected;
                CHECK(f.drain() == expected);
            }
            CHECK(!Port::commits && Port::aborts == (fault == ShortHeader ? 0U : 1U));
            const size_t aborts = Port::aborts;
            Port::badWrite = false;
            f.policy.sequenceFloor = 13;
            clean.data[12] = 14;
            CHECK(sha256(ByteView(manifest.data, 54), MutableByteSpan(Port::expectedDigest, 32)));
            f.stream = clean;
            // Reuse the receiver via the other public entry point. A new
            // stream cannot inherit header bytes or the unfinished digest.
            if (!gateway) {
                CHECK(f.receiver.start(f.policy, 0, manifest, 2500));
                f.stream.offset = 63;
            } else CHECK(f.receiver.start(f.policy, 0));
            CHECK(!f.receiver.received());
            f.stream.chunk = 53;
            CHECK(f.drain() == State::Staged && Port::stored == f.image);
            CHECK(f.receiver.releaseSequence() == 14);
            CHECK(!f.receiver.start(f.policy, 5000, manifest, 2500));
            CHECK(!f.receiver.start(f.policy, 5001));
            CHECK(f.receiver.poll(f.stream, 5002) == State::Staged);
            CHECK(Port::commits == 1 && Port::aborts == aborts);
        }
    }
}

void failedFrames() {
    {
        Fixture f;
        f.stream.data.back() ^= 1;
        CHECK(f.run() == State::DigestMismatch);
        CHECK(Port::stored.size() == f.image.size() - 1 && Port::aborts == 1 && !Port::commits);
    }
    {
        Fixture f;
        f.stream.data.pop_back();
        CHECK(f.run() == State::Disconnected && Port::aborts == 1 && !Port::commits);
    }
    {
        Fixture f;
        Port::busy = true;
        CHECK(f.run() == State::FlashBusy && !Port::aborts && !Port::writes);
    }
    {
        Fixture f;
        Port::badWrite = true;
        CHECK(f.run() == State::WriteFailed && Port::aborts == 1 && !Port::commits);
    }
    {
        Fixture f;
        Port::badCommit = true;
        CHECK(f.run() == State::CommitFailed && Port::commits == 1 && !Port::aborts);
    }
    {
        Fixture f;
        f.stream.data.resize(110);
        f.stream.open = true;
        CHECK(f.receiver.start(f.policy, 0xfffffff0U));
        while (f.stream.available()) f.receiver.poll(f.stream, 2);
        CHECK(f.receiver.poll(f.stream, 10001) == State::Image && !Port::aborts);
        CHECK(f.receiver.poll(f.stream, 10002) == State::Timeout && Port::aborts == 1);
    }
    {
        Fixture f;
        CHECK(f.receiver.start(f.policy, 0));
        while (!Port::begins) f.receiver.poll(f.stream, 1);
        CHECK(!f.receiver.start(f.policy, 2));
        CHECK(f.receiver.cancel() == State::Cancelled && Port::aborts == 1);
        CHECK(f.receiver.cancel() == State::Cancelled && Port::aborts == 1);
    }
}
} // namespace

int main(int argc, char** argv) {
    wifiMaintenanceWindow();
    buttonMaintenanceWindow();
    uncertainCommit();
    stationLifetime();
    layoutIntegrity();
    for (int i=1; i<argc; ++i) {
        std::ifstream file(argv[i], std::ios::binary);
        CHECK(file.is_open());
        Bytes image((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
        CHECK(valid8266(image, 1024) && valid8266(image, 37));
        image.back() ^= 1;
        CHECK(!valid8266(image, 1024));
    }
    rejectBeforeFlash();
    successfulFrames();
    failedFrames();
    retryAfterFailure();
    return 0;
}
