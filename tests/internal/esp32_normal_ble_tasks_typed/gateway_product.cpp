// Companion to task_pilot::product in the Rust gateway. The pipe carries
// synthetic instance/key-ring metadata and original cloud task envelopes.
// No signature oracle, precomputed grants or supplied task records.
#include <chrono>
#include <memory>
#include <BlinkerV2/security/P256ServerKeyRingVerifier.h>
#define BLINKER_V2_ARDUINO_ESP32_SERVER_KEYS_H
#define BLINKER_OFFICIAL_HAS_SERVER_SIGNATURE 1
namespace blinker { namespace official {
static uint8_t point[65];
static const P256ServerPublicKey serverSigningKeys[] = {{1U, ByteView(point, sizeof(point))}};
static const size_t serverSigningKeysCount = 1;
}}

bool verifyProductGrant(const unsigned char*, const unsigned char*, const unsigned char*);
namespace blinker {
static Result verifyLoopbackGrant(ByteView key, ByteView digest, ByteView signature) {
    if (key.size == 65 && key.data[0] == 4 && digest.size == 32 && signature.size == 64 &&
        verifyProductGrant(key.data, digest.data, signature.data)) return Result::success();
    return Result::failure(ErrorCode::AuthenticationRequired);
}
}
#define BLINKER_TEST_VERIFY_TASK_GRANT 1
#define main unused_native_fixture_main
#include "../esp32_normal_ble_tasks/runner.cpp"
#undef main

namespace {
std::vector<uint8_t> unhex(const std::string& line) {
    CHECK(!line.empty() && line.size() % 2 == 0 && line.size() <= (kTaskCarrierMaxSize + 2) * 2);
    auto digit = [](char c) {
        if ('0' <= c && c <= '9') return c - '0';
        CHECK('a' <= c && c <= 'f');
        return c - 'a' + 10;
    };
    std::vector<uint8_t> data;
    for (size_t i = 0; i < line.size(); i += 2)
        data.push_back(static_cast<uint8_t>(digit(line[i]) * 16 + digit(line[i+1])));
    return data;
}
void send(ByteView v) {
    constexpr char digits[] = "0123456789abcdef";
    for (size_t i = 0; i < v.size; ++i)
        std::cout << digits[v.data[i] >> 4] << digits[v.data[i] & 15];
    std::cout << std::endl;
}
struct Instance : IRandom {
    const uint8_t* id = nullptr;
    Result fill(MutableByteSpan bytes) override {
        CHECK(bytes.size == 16);
        memcpy(bytes.data, id, 16);
        return Result::success();
    }
};

enum class Mode { Continuous, Restore, ColdWrite };

int drive(Mode mode) {
    std::string line;
    CHECK(std::getline(std::cin, line));
    auto setup = unhex(line);
    CHECK(setup.size() == 16 + sizeof(official::point));
    memcpy(official::point, setup.data()+16, sizeof(official::point));
    Instance origin;
    origin.id = setup.data();
    Esp32NvsAtomicBlobStore storage{{"instance"}};
    DeviceInstanceIdStore instances(storage);
    DeviceInstanceId id;
    CHECK(instances.loadOrCreate(origin, id));
    seed();
    auto f = std::make_unique<Fixture>();
    TaskCommandSource source;
    source.generation = 1; source.session = 1; source.transport = 201;
    source.role = TaskResultKey::DeviceKey;

    // As on a board past startup, allow the initial write budget to fill.
    // Advance subsequent deadlines only by real elapsed time.
    using Time = std::chrono::steady_clock;
    auto started = Time::now();
    uint32_t epoch = hw::now + BLINKER_TASK_WINDOW_MS;
    uint8_t expected[32] = {};
    uint16_t pending = 0;
    unsigned confirmed = 0;
    unsigned rejected = 0;
    TaskManagementChallenge challenge;
    DeviceKey fixtureKey;
    CHECK(ObservedPlatform::instance->deviceKeys().load(fixtureKey));
    unsigned restored = 0;
    std::vector<uint8_t> coldSnapshot;
    bool writing = false;
    std::cout << "ready" << std::endl;
    while (std::getline(std::cin, line)) {
        auto input = unhex(line);
        CHECK(input.size() > 2);
        const uint16_t sequence = static_cast<uint16_t>(input[0] * 256 + input[1]);
        TaskWireOperation op;
        ByteView inner;
        CHECK(decodeTaskCarrier(ByteView(input.data()+2, input.size()-2), op, inner));
        hw::now = epoch + static_cast<uint32_t>(
            std::chrono::duration_cast<std::chrono::milliseconds>(Time::now()-started).count());
        auto& adapter = f->native.extension().adminBleTaskAdapter();
        adapter.poll();
        if (op == TaskWireOperation::ServiceConfirmed) {
            CHECK(pending && sequence == pending);
            CHECK(constantTimeEqual(inner, ByteView(expected, sizeof(expected))));
            pending = 0;
            if (mode != Mode::Continuous && writing && coldSnapshot.empty()) {
                // Recreate the product over the exact same emulated NVS after
                // each write. Keep the outer MQTT transport and signing keys.
                const auto snapshot = hw::blobs.at("bl_v2_tasks");
                f.reset();
                hw::now = 0;
                f = std::make_unique<Fixture>();
                CHECK(snapshot == hw::blobs.at("bl_v2_tasks"));
                ++source.generation;
                ++restored;
                started = Time::now();
                epoch = hw::now;
                if (mode == Mode::ColdWrite) coldSnapshot = snapshot;
                else epoch += BLINKER_TASK_WINDOW_MS;
            }
            writing = false;
            std::cout << "confirmed " << ++confirmed << std::endl;
            continue;
        }
        CHECK(!pending && sequence && taskWireRequest(op));
        if (op != TaskWireOperation::Commit)
            writing = op == TaskWireOperation::Mutation;
        uint8_t reply[kTaskManagementResultMaxSize], wire[kTaskCarrierMaxSize];
        ByteView response, carrier;
        const auto result = adapter.receive(source, op, inner, MutableByteSpan(reply, sizeof(reply)), response);
        if (!result) std::cerr << "adapter op " << unsigned(op) << " error " << unsigned(result.code()) << '\n';
        CHECK(result);
        if (op == TaskWireOperation::Commit) {
            TaskManagementResult verified;
            CHECK(verifyTaskManagementResult(response, challenge, TaskResultKey::DeviceKey,
                ByteView(fixtureKey.bytes, sizeof(fixtureKey.bytes)), verified));
            if (verified.kind == TaskManagementResultKind::Rejected) {
                CHECK(mode == Mode::ColdWrite && writing && restored == 1 && !rejected);
                CHECK(verified.rejection == TaskMutationRejection::WriteBudget);
                CHECK(hw::blobs.at("bl_v2_tasks") == coldSnapshot);
                ++rejected;
                writing = false; // The gateway releases a rejection without confirmation.
            } else {
                CHECK(adapter.serviceConfirmation(response, sequence, MutableByteSpan(expected, sizeof(expected))));
                pending = sequence;
            }
        } else {
            CHECK(decodeTaskManagementChallenge(response, challenge));
        }
        CHECK(encodeTaskCarrier(op == TaskWireOperation::Commit ? TaskWireOperation::Result : TaskWireOperation::Challenge,
                             response, MutableByteSpan(wire, sizeof(wire)), carrier));
        send(carrier);
    }
    CHECK(std::cin.eof() && confirmed > 0 && pending == 0 && confirmed + rejected == hw::signatureCalls);
    if (mode == Mode::ColdWrite) {
        CHECK(restored == 1 && !coldSnapshot.empty() && rejected == 1);
        CHECK(hw::blobs.at("bl_v2_tasks") != coldSnapshot);
        std::cerr << "DEVICE_TIMER refused=" << rejected << '\n';
    }
    if (mode == Mode::Restore) CHECK(restored == 2);
    if (mode != Mode::Continuous) std::cerr << "DEVICE_TIMER restored=" << restored << '\n';
    return 0;
}
}
int main(int argc, char** argv) {
    std::set_terminate([](){std::_Exit(95);});
    Mode mode = Mode::Continuous;
    if (argc == 2 && std::string(argv[1]) == "--reopen") mode = Mode::Restore;
    else if (argc == 2 && std::string(argv[1]) == "--cold-reopen") mode = Mode::ColdWrite;
    else if (argc != 1) return 2;
    try { return drive(mode); }
    catch (const std::exception& e) { std::cerr << e.what() << '\n'; return 1; }
}
