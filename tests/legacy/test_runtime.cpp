#define BLINKER_LEGACY_REVISION 3U
#define BLINKER_LEGACY_FIELDS(X) \
    X("count", Int) \
    X("flag", Bool) \
    X("lamp", Button) \
    X("legacyInput", Input) \
    X("level", Slider) \
    X("name", Text) \
    X("reading", Real) \
    X("switch", Button) \
    X("uptime", UInt)
#include <Blinker.h>
#include <BlinkerV2/protocol/bbp2/KeyedBody.h>
#include <BlinkerV2/protocol/bbp2/Messages.h>

#include <cstdlib>
#include <cstring>
#include <iostream>
#include <limits>
#include <string>

#define CHECK(x) do { if (!(x)) { \
    std::cerr << __LINE__ << ": " << #x << '\n'; std::exit(1); \
} } while (false)

namespace {
using namespace blinker;

// Hand the actual runtime a negotiated BBP2 session, not a direct call into
// the adapter. Only the physical transport and platform lifecycle are absent.
struct Peer : IFrameTransport {
    FrameReceiver receiver = nullptr;
    void* context = nullptr;
    uint16_t sequence = 1;
    bool online = false;
    Result start() override { online = true; return Result::success(); }
    void stop() override { online = false; }
    void poll(uint32_t) override {}
    TransportState state() const override {
        return online ? TransportState::Online : TransportState::Stopped;
    }
    TransportCapabilities capabilities() const override {
        TransportCapabilities caps;
        caps.maxFrameSize = 1024;
        caps.features = TransportFeatureBinary | TransportFeatureLocal;
        return caps;
    }
    Result send(ByteView, const SendTarget&) override { return Result::success(); }
    void setReceiver(FrameReceiver cb, void* ctx) override { receiver = cb; context = ctx; }

    void inject(bbp2::MessageKind kind, ByteView body) {
        uint8_t packet[256] = {};
        CHECK(receiver && online && body.size <= sizeof(packet) - bbp2::kBaseHeaderSize);
        bbp2::FrameHeader header;
        header.kind = static_cast<uint8_t>(kind);
        header.flags = kind == bbp2::MessageKind::Hello ? bbp2::FlagIsResponse : bbp2::FlagNone;
        header.sequence = sequence++;
        header.bodyLength = static_cast<uint16_t>(body.size);
        CHECK(bbp2::encodeHeader(header, MutableByteSpan(packet, sizeof(packet))));
        std::memcpy(packet + bbp2::kBaseHeaderSize, body.data, body.size);
        RxContext rx;
        rx.transportId = 0;
        rx.sessionId = 41;
        rx.authenticated = rx.encrypted = true;
        receiver(context, ByteView(packet, bbp2::kBaseHeaderSize + body.size), rx);
    }
    void hello() {
        bbp2::HelloBody hello;
        hello.role = bbp2::PeerRole::App;
        hello.versions[0] = bbp2::kVersion;
        hello.versionCount = 1;
        hello.features = bbp2::FeatureStateRevision;
        hello.maxFrameSize = 256;
        hello.maxReassemblySize = 256;
        uint8_t bytes[128] = {};
        ByteView body;
        CHECK(bbp2::encodeHelloBody(hello, MutableByteSpan(bytes, sizeof(bytes)), body));
        inject(bbp2::MessageKind::Hello, body);
    }
    template<class Write> void command(Write write) {
        uint8_t bytes[128] = {};
        bbp2::KeyedBodyWriter writer(MutableByteSpan(bytes, sizeof(bytes)));
        ByteView body;
        CHECK(writer.begin(1U));
        CHECK(write(writer));
        CHECK(writer.finish(body));
        inject(bbp2::MessageKind::Command, body);
    }
} peer;

struct Lifecycle : IProductLifecycle {
    Client* client = nullptr;
    Result attach(Client& c) override { client = &c; return c.addTransport(peer); }
    Result start() override { return client->begin(); }
    void poll(uint32_t budget) override { client->poll(budget); }
    void stop() override { client->end(); }
    ProductLifecycleStatus status() const override {
        return ProductLifecycleStatus(ProductLifecycleState::Active);
    }
    ProductCapabilities capabilities() const override { return ProductCapabilities(0U); }
} platform;

EndpointValueView value(StringView key) {
    EndpointValueView current;
    CHECK(Blinker.device().endpoints().find(key).current(current));
    return current;
}

bool flag(StringView key) {
    bool b = false;
    CHECK(value(key).asBool(b));
    return b;
}

int64_t number(StringView key) {
    int64_t n = 0;
    CHECK(value(key).asInt(n));
    return n;
}

std::string label() {
    StringView text;
    CHECK(value("name").asText(text));
    return std::string(text.data, text.size);
}

void reportBranch(bool morning) {
    if (morning) {
        int first = -5;
        CHECK(Blinker.print("count", first));
    } else {
        uint16_t second = 15;
        String key("count");
        CHECK(Blinker.print(key, second));
    }
}

void checkReports() {
    reportBranch(true);
    CHECK(number("count") == -5);
    reportBranch(false);
    CHECK(number("count") == 15);
    CHECK(Blinker.print("count", INT32_MIN));
    CHECK(number("count") == INT32_MIN);
    CHECK(Blinker.print("count", INT32_MAX));
    CHECK(!Blinker.print("count", 2147483648ULL));
    CHECK(!Blinker.print("count", -2147483649LL));
    CHECK(!Blinker.print("count", 2.5));
    CHECK(!Blinker.print("count", "3"));
    CHECK(!Blinker.print("count", true));
    CHECK(number("count") == INT32_MAX);

    CHECK(Blinker.print("uptime", 1));
    CHECK(Blinker.print("uptime", UINT32_MAX));
    CHECK(!Blinker.print("uptime", -1));
    CHECK(!Blinker.print("uptime", 4294967296ULL));
    uint64_t uptime = 0;
    CHECK(value("uptime").asUnsigned(uptime) && uptime == UINT32_MAX);
    CHECK(Blinker.print("flag", false));
    CHECK(!Blinker.print("flag", 1));
    CHECK(!Blinker.print("flag", "on"));
    CHECK(!flag("flag"));
    CHECK(!Blinker.print("missing", 10));
    CHECK(Blinker.lastError() == ErrorCode::NotFound);
    CHECK(!Blinker.device().endpoints().find("missing").valid());

    BlinkerNumber reading("reading");
    CHECK(reading.print(13));
    CHECK(reading.print(12.5f));
    CHECK(!reading.print(std::numeric_limits<double>::infinity()));
    CHECK(!reading.print(std::numeric_limits<double>::quiet_NaN()));
    CHECK(!reading.print(9007199254740992ULL));
    double temperature = 0;
    CHECK(value("reading").asFloat(temperature) && temperature == 12.5);

    BlinkerText name("name");
    CHECK(name.print("short"));
    CHECK(label() == "short");
    CHECK(name.print(String("first"), "second"));
    CHECK(label() == "first\nsecond");
    CHECK(!Blinker.print("name", 1));
    CHECK(!Blinker.print("name", std::string(4096, 'x').c_str()));
    CHECK(label() == "first\nsecond");
    CHECK(!name.color("#123456"));
    CHECK(Blinker.lastError() == ErrorCode::UnsupportedFeature);
}

BlinkerButton lamp("lamp");
BlinkerSlider level("level");
int requests = 0;
String requested;
bool apply = false;
void button(const String& state) {
    ++requests;
    requested = state;
    if (apply) CHECK(lamp.print(state));
}

void checkCommands() {
    using bbp2::KeyedBodyWriter;
    CHECK(lamp.print(BLINKER_CMD_OFF));
    CHECK(!lamp.print("tap"));
    CHECK(!lamp.print(1));
    CHECK(!flag("lamp"));
    peer.hello();
    peer.command([](KeyedBodyWriter& w) { return w.writeBool("lamp", true); });
    CHECK(requests == 1 && requested == "on");
    CHECK(!flag("lamp")); // No automatic state update when hardware has not confirmed.
    apply = true;
    peer.command([](KeyedBodyWriter& w) { return w.writeBool("lamp", true); });
    CHECK(requests == 2 && flag("lamp"));
    peer.command([](KeyedBodyWriter& w) { return w.writeBool("lamp", false); });
    CHECK(requests == 3 && requested == "off" && !flag("lamp"));
    peer.command([](KeyedBodyWriter& w) { return w.writeText("lamp", "on"); });
    CHECK(requests == 3 && !flag("lamp"));
    CHECK(BUILTIN_SWITCH.print("on"));
    CHECK(flag("switch"));

    CHECK(level.attach([](int32_t next) { CHECK(level.print(next)); }));
    peer.command([](KeyedBodyWriter& w) { return w.writeInt("level", -123); });
    CHECK(number("level") == -123);
    peer.command([](KeyedBodyWriter& w) { return w.writeInt("level", 2147483648LL); });
    CHECK(number("level") == -123);
    CHECK(!level.print(-2147483649LL));
    static String input;
    CHECK(Blinker.attachData([](const String& s) { input = s; }));
    peer.command([](KeyedBodyWriter& w) { return w.writeText("legacyInput", "hello"); });
    CHECK(input == "hello");
    CHECK(!Blinker.print("legacyInput", "not state"));
}
} // namespace

namespace blinker { namespace integration {
IProductLifecycle& lifecycle(const WifiDeviceKeyProfile&) { return platform; }
} }

int main() {
    BLINKER_LOG("hidden");
    CHECK(Serial.output.str().empty());
    BLINKER_DEBUG.stream(Serial);
    BLINKER_LOG("value=", 3);
    CHECK(Serial.output.str() == "value=3\n");
    CHECK(!Blinker.print("count", 0));
    CHECK(lamp.attach(button));
    CHECK(Blinker.begin("key", "ssid", "password"));
    CHECK(!Blinker.begin("key", "ssid", "password"));
    CHECK(Blinker.device().endpointRegistry().sealed());
    CHECK(Blinker.device().endpointRegistry().size() == 9U);
    checkReports();
    checkCommands();
    Blinker.run();
    std::cout << "Legacy reports, type safety, state and BBP2 command callbacks passed\n";
}
