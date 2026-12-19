// BBP/2 terminal for the gateway's periodic_sketch integration test.
// The host owns the clock and frame transport. No Arduino HAL or credentials.
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <string>
#include "BlinkerV2/api/BlinkerFacade.h"

using namespace blinker;
namespace {
const auto started = std::chrono::steady_clock::now();
uint32_t millis() {
    return static_cast<uint32_t>(std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now() - started).count());
}

class Bridge final : public IClock, public IProductLifecycle {
public:
    uint32_t monotonicMillis() const override { return millis(); }
    bool unixTime(uint64_t&) const override { return false; }

    // Keep lifecycle and transport separate: both interfaces define start/stop.
    class Port final : public IFrameTransport {
    public:
        Result start() override { online = true; return Result::success(); }
        void stop() override { online = false; }
        void poll(uint32_t) override {}
        TransportState state() const override {
            return online ? TransportState::Online : TransportState::Stopped;
        }
        TransportCapabilities capabilities() const override {
            TransportCapabilities caps;
            caps.maxFrameSize = BLINKER_DEVICE_FRAME_SIZE;
            caps.features = TransportFeatureBinary | TransportFeatureAuthenticated | TransportFeatureCloud;
            return caps;
        }
        void setReceiver(FrameReceiver callback, void* data) override {
            receiver = callback;
            context = data;
        }
        Result send(ByteView frame, const SendTarget&) override {
            constexpr char digits[] = "0123456789abcdef";
            if (!online || frame.size > BLINKER_DEVICE_FRAME_SIZE) return Result::failure(ErrorCode::InvalidArgument);
            for (size_t i = 0; i < frame.size; ++i) {
                std::cout.put(digits[frame.data[i] >> 4]);
                std::cout.put(digits[frame.data[i] & 15]);
            }
            std::cout << '\n';
            return Result::success();
        }
        bool accept(const std::string& line) {
            uint8_t packet[BLINKER_DEVICE_FRAME_SIZE];
            if (!online || !receiver || line.empty() || line.size() % 2 || line.size() > 2 * sizeof(packet)) return false;
            auto nibble = [](char ch) {
                if ('0' <= ch && ch <= '9') return ch - '0';
                if ('a' <= ch && ch <= 'f') return ch - 'a' + 10;
                return -1;
            };
            for (size_t i = 0; i < line.size(); i += 2) {
                const int a = nibble(line[i]), b = nibble(line[i + 1]);
                if (a < 0 || b < 0) return false;
                packet[i / 2] = static_cast<uint8_t>(16 * a + b);
            }
            RxContext rx;
            rx.sessionId = 17U; rx.authenticated = true; rx.encrypted = true;
            receiver(context, ByteView(packet, line.size() / 2), rx);
            return true;
        }
    private:
        bool online = false;
        FrameReceiver receiver = nullptr;
        void* context = nullptr;
    } port;

    Result attach(Client& selected) override {
        client = &selected;
        auto r = client->setMonotonicClock(this);
        return r ? client->addTransport(port) : r;
    }
    Result attachTime(Client&, ITimeSync&) override { return Result::success(); }
    Result start() override { return client->begin(); }
    bool ready() const { return client && client->status().cloudReady; }
    void poll(uint32_t budget) override { client->poll(budget); }
    void stop() override { if (client) client->end(); }
    ProductLifecycleStatus status() const override { return ProductLifecycleStatus(ProductLifecycleState::Active); }
    ProductCapabilities capabilities() const override { return ProductCapabilities(ProductCapabilityCloudData); }
private:
    Client* client = nullptr;
} bridge;
} // namespace

// Replace the radio and task installation only. Use the actual pilot's field
// declarations, callbacks, initial state, Hello/manifest, state and sampling.
namespace blinker {
namespace facade_detail {
template <typename First, typename... Rest>
struct EntryProfile<First, Rest...> : LocalEntryProfile<WifiBleProfile> {};
}
namespace integration {
template <> struct TaskSupport<facade_detail::WifiBleProfile> {
    static Result configure(Property<bool>&) { return Result::success(); }
};
IProductLifecycle& lifecycle(facade_detail::WifiBleProfile) { return ::bridge; }
}
}

#include "../../arduino/S3DualTasksPilot/PilotPanel.h"

int main() {
    if (!pilot_panel::begin()) return 2;
    // Empty input advances the event loop. A nonempty line injects exactly
    // one packet. Each batch of output is terminated by a single dot.
    std::string line;
    while (std::getline(std::cin, line)) {
        if (!line.empty() && !bridge.port.accept(line)) return 3;
        Blinker.run();
        pilot_panel::poll(millis(), bridge.ready());
        std::cout << ".\n" << std::flush;
    }
    return std::cin.eof() ? 0 : 4;
}
