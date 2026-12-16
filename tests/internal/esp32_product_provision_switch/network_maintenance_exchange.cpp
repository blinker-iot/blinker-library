// Real product, Method2, DirectSecure and BLE fragmentation. The existing
// host HAL substitutes the radio, native Security1 and crypto primitives.
// The APP supplies all maintenance frames, proofs and operation identifiers.
#define main existing_ble_tasks_main
#include "../esp32_normal_ble_tasks/runner.cpp"
#undef main
#include "network_maintenance_hooks.h"
#include <memory>

using Bytes = std::vector<uint8_t>;
static constexpr uint32_t activeSession = 7;

namespace {
struct NativeBoot {
    PropertySpec<bool> spec{"power", readWrite()};
    Property<bool> power{spec};
    DeviceSchema<Property<bool>> schema{power};
    Device device{schema};
    TimeSyncService time;
    ActualProduct native;
    Product product{device, native.lifecycle()};

    NativeBoot() {
        CHECK(power.onWrite(+[](bool){}));
        CHECK(native.extension().configure(power));
        CHECK(product.begin(&time));
        CHECK(hw::manager && !hw::direct && hw::starts == 1 && hw::schemes.back() == 0);
    }
    ~NativeBoot() {
        product.end();
        for (int i = 0; i < 8 && native.hasPendingStop(); ++i) product.run();
    }
};

void openSession() {
    CHECK(hooks.new_transport_session((void*)0x1234, activeSession) == 0);
}

void reconnect() {
    CHECK(hooks.close_transport_session((void*)0x1234, activeSession) == 0);
    openSession();
}

std::string hex(ByteView bytes) {
    const char* alphabet = "0123456789abcdef";
    std::string out;
    for (size_t i = 0; i < bytes.size; ++i) {
        out += alphabet[bytes.data[i] >> 4];
        out += alphabet[bytes.data[i] & 15];
    }
    return out;
}

int digit(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return 10 + c - 'a';
    if (c >= 'A' && c <= 'F') return 10 + c - 'A';
    return -1;
}

Bytes decode(const std::string& in) {
    if (in.empty() || in.size() % 2 || in.size() > 424) return {};
    Bytes bytes(in.size() / 2);
    for (size_t i = 0; i < bytes.size(); ++i) {
        int a = digit(in[2*i]), b = digit(in[2*i+1]);
        if (a < 0 || b < 0) return {};
        bytes[i] = uint8_t(a * 16 + b);
    }
    return bytes;
}

Bytes nativeExchange(const Bytes& in) {
    auto endpoint = hw::endpoints.at("blinker-maint-v1");
    uint8_t* output = nullptr;
    ssize_t n = 0;
    int code = -1;
    CHECK(ProvisioningNativeSessions::instance().request([&]{
        CHECK(hooks.decrypt((void*)0x1234, activeSession, nullptr, 0, nullptr, nullptr) == 0);
        code = endpoint.first(activeSession, in.data(), in.size(), &output, &n, endpoint.second);
    }));
    if (code != ESP_OK) {
        CHECK(!output && !n);
        CHECK(code == ESP_FAIL || code == ESP_ERR_INVALID_STATE || code == ESP_ERR_INVALID_ARG);
        return {};
    }
    CHECK(output && n > 0 && n <= 117);
    Bytes result(output, output + n);
    free(output);
    return result;
}


constexpr uint32_t features = bbp2::FeatureAuthentication | bbp2::FeatureNetworkMaintenance;

Bytes directExchange(Fixture& f, const Bytes& frame) {
    if (frame.size() < 4 || frame[3] != uint8_t(bbp2::MessageKind::NetworkMaintenance)) return {};
    uint8_t encrypted[320];
    ByteView record;
    CHECK(f.initiator.secureSession().seal(f.crypto, ByteView(frame.data(), frame.size()),
                                          MutableByteSpan(encrypted, sizeof encrypted), record));
    hw::packets.clear();
    Esp32NimBleLink::instance->inject(record, f.record++);
    f.poll(20);
    if (hw::packets.empty()) return {};
    f.reply(true, uint8_t(bbp2::MessageKind::NetworkMaintenance));
    return f.replyBytes;
}

void run(bool direct) {
    std::unique_ptr<Fixture> normal;
    std::unique_ptr<NativeBoot> provisioning;
    if (direct) {
        seed();
        normal.reset(new Fixture());
        CHECK(!(normal->hello(features) & bbp2::FeatureNetworkMaintenance));
        normal->authenticate();
        CHECK(normal->hello(features, true) & bbp2::FeatureNetworkMaintenance);
    } else {
        seedPreservedTask();
        openSession();
        provisioning.reset(new NativeBoot());
        seed();
    }
    // All polls, including after handoff, run on the very same product.
    Product& product = normal ? normal->product : provisioning->product;
    const auto baseline = hw::blobs;
    const auto writes = hw::writes, clears = hw::clears;
    int previousStarts = hw::starts;
    DeviceInstanceId instance;
    Esp32NvsAtomicBlobStore blob{{"instance"}};
    CHECK(DeviceInstanceIdStore(blob).load(instance));
    std::cout << "READY " << hex(ByteView(instance.bytes, sizeof instance.bytes)) << std::endl;
    std::string line;
    while (std::getline(std::cin, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line == "QUIT") {
            CHECK(hw::overlaps == 0 && hw::blobs == baseline && hw::writes == writes && hw::clears == clears);
            std::cout << "DONE" << std::endl;
            return;
        }
        if (line == "STATUS" || line == "SETTLE") {
            if (line == "SETTLE") {
                for (int i = 0; i < 6; ++i) product.run();
                if (previousStarts != hw::starts) {
                    CHECK(hw::starts == previousStarts + 1 && !hw::direct && hw::manager);
                    previousStarts = hw::starts;
                    if (direct) {
                        direct = false;
                        openSession();
                    } else reconnect();
                }
            }
            CHECK(hw::overlaps == 0 && hw::direct != hw::manager);
            std::cout << "STATE " << (hw::direct ? 2 : hw::schemes.back()) << " " << hw::starts << std::endl;
        } else if (line == "RECONNECT" || line == "EXPIRE") {
            if (line == "EXPIRE") hw::now += 5001;
            else if (direct) {
                auto& link = *Esp32NimBleLink::instance;
                CHECK(link.disconnectSession(link.session.sessionId));
                link.connect(91);
                normal->poll(2);
                CHECK(!(normal->hello(features) & bbp2::FeatureNetworkMaintenance));
                normal->authenticate();
                CHECK(normal->hello(features, true) & bbp2::FeatureNetworkMaintenance);
            } else reconnect();
            std::cout << "OK" << std::endl;
        } else {
            const Bytes input = decode(line);
            const Bytes out = input.empty() ? Bytes() :
                (direct ? directExchange(*normal, input) : nativeExchange(input));
            if (out.empty()) {
                std::cout << "DROP" << std::endl;
                continue;
            }
            if (!direct && out == Bytes({1, 0x80})) product.run();
            std::cout << hex(ByteView(out.data(), out.size())) << std::endl;
        }
    }
    throw std::runtime_error("Missing QUIT");
}
}

#ifndef EXCHANGE_NO_MAIN
int main(int argc, char** argv) {
    try {
        CHECK(argc == 2 && (std::string(argv[1]) == "direct" || std::string(argv[1]) == "native"));
        run(std::string(argv[1]) == "direct");
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << std::endl;
        return 42;
    }
}
#endif
