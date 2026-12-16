#include <BlinkerV2/arduino/ota/EspStation.h>
#include <BlinkerV2/arduino/ota/MaintenanceWindow.h>
#include <cstdio>

#define REQUIRE(x) do { if (!(x)) { std::fprintf(stderr, "Line %d: %s\n", __LINE__, #x); return 1; } } while (0)

using namespace blinker::ota;
struct Engine {
    State phase = State::Idle;
    State state() const { return phase; }
    bool busy() const { return phase == State::Image; }
    bool start(const Policy&, uint32_t) { phase = State::Image; return true; }
    State poll(WiFiClient&, uint32_t) { return phase; }
    void cancel() { phase = State::Cancelled; }
};

int main() {
    const Policy policy = {"TESTONLY", 1, {
        0x30,0x59,0x30,0x13,0x06,0x07,0x2a,0x86,0x48,0xce,0x3d,0x02,0x01,
        0x06,0x08,0x2a,0x86,0x48,0xce,0x3d,0x03,0x01,0x07,0x03,0x42,0x00,0x04
    }};
    detail::MaintenanceWindow<detail::EspStation, Engine> window(3344);
    REQUIRE(!window.arm(policy, 0)); // connected with no DHCP address
    WiFi.ip = 0xffffffffU;
    REQUIRE(!window.arm(policy, 1));
    WiFi.ip = 0x01020304;
    WiFi.mode = WIFI_AP_STA;
    REQUIRE(!window.arm(policy, 2) && opens == 0);
    WiFi.mode = WIFI_STA;
    failBind = true;
    REQUIRE(!window.arm(policy, 3) && !window.active());
    failBind = false;
    changeDuringBind = true;
    REQUIRE(!window.arm(policy, 4) && !window.active());
    changeDuringBind = false;
    REQUIRE(window.arm(policy, 5) && bound == WiFi.ip && boundPort == 3344);
    ++WiFi.ip;
    window.poll(6);
    REQUIRE(!window.active() && clientStops == 0);
    REQUIRE(window.arm(policy, 7) && bound == WiFi.ip);
    clientWaiting = true;
    REQUIRE(window.poll(8) == State::Image && window.active());
    ++WiFi.ip;
    REQUIRE(window.poll(9) == State::Cancelled && clientStops == 1);
    REQUIRE(window.arm(policy, 10) && bound == WiFi.ip);
    clientWaiting = true;
    REQUIRE(window.poll(11) == State::Image);
    WiFi.mode = WIFI_AP_STA;
    REQUIRE(window.poll(12) == State::Cancelled && clientStops == 2);
    REQUIRE(!window.active() && !window.arm(policy, 13));
    WiFi.mode = WIFI_STA;
    REQUIRE(window.arm(policy, 14));
    WiFi.statusCode = 0;
    window.poll(15);
    REQUIRE(!window.active() && clientStops == 2);
    return 0;
}
