// Run the Arduino setup/loop entry, including public task binding, rather than
// configuring a separate Product instance in the test.
#include "../r4_task_build_contract/Config.h"
#define BLINKER_UNO_TEST_BUTTON_FIXTURE_ONLY
#define BLINKER_UNO_TEST_BUTTON_SKETCH
#include "button_product.cpp"
#include "button_task_seed.h"
#include <UnoR4ButtonTasksQuickStart.ino>
#include <map>

extern bool fixtureFaulted;
extern unsigned fixtureRpcCalls;

namespace {
// No WiFi has been staged when this media image is taken. Verify all existing
// records by name after re-opening Preferences, including both journal slots.
using Records = std::map<std::string, std::vector<uint8_t>>;
Records existingRecords() {
    Records records;
    for (const auto& entry : prefs::state().entries) {
        if (!entry.present) continue;
        const auto name = std::string(entry.namespaceName) + "/" + entry.key;
        records[name] = std::vector<uint8_t>(entry.value, entry.value + entry.size);
    }
    return records;
}

void tick(uint32_t elapsed = 0) {
    prefs::state().nowMillis += elapsed;
    loop();
}

bool sendMessage(Bridge& bridge, const std::vector<uint8_t>& msg, Kind kind = Kind::Transport) {
    bridge.feed(msg, kind);
    for (unsigned i = 0; i != 32 && bridge.sent != bridge.msg; ++i) tick();
    return bridge.state == State::TransportIdle && bridge.sent == bridge.msg;
}
}

#include "button_clock.h"

int main(int argc, char** argv) {
    prefs::reset();
    resetDisconnectedRadio();
    Fixture phone;
    CHECK(seed(phone) == 0);
    prefs::reboot();
    const auto initial = existingRecords();
    CHECK(!initial.empty());
    Bridge bridge;
    modem.bridge = &bridge;
    buttonLevel = LOW;
    const std::string mode = argc == 2 ? argv[1] : "";
    fixtureFaulted = mode == "rpc-fault";
    ClockCase scenario = ClockCase::None;
    if (mode == "clock") scenario = ClockCase::Online;
    else if (mode == "holdover") scenario = ClockCase::Holdover;
    else if (mode == "reconnect") scenario = ClockCase::Reconnect;
    else if (mode == "late") scenario = ClockCase::Late;
    else if (mode == "no-time") scenario = ClockCase::NoTime;
    else CHECK(argc == 1 || fixtureFaulted);
    WiFiClient::simulateHttp = scenario != ClockCase::None;
    const unsigned before = prefs::state().putCalls;
    setup();
    tick();
    tick(3500);
    CHECK(!bridge.calls && !WiFi.beginCalls);
    buttonLevel = HIGH;
    tick();
    buttonLevel = LOW;
    tick();
    tick(2999);
    CHECK(!bridge.calls);
    tick(1);
    buttonLevel = HIGH;

#if defined(BLINKER_UNO_TEST_EMPTY_KEY)
    CHECK(!R4_DEVICE_KEY[0] && !fixtureRpcCalls);
#else
    CHECK(fixtureRpcCalls);
    if (!fixtureFaulted) {
        auto& product = integration::official_detail::renesasUnoWifiProduct();
        auto& ext = product.extension();
        CHECK(begun && Blinker.status().started && !Blinker.status().networkReady);
        CHECK(bridge.state == State::Advertising && bridge.mode == Mode::AdminWifi);
        CHECK(ext.taskError() == ErrorCode::Ok);
        CHECK(sendMessage(bridge, Fixture::message(1, 1), Kind::InitiatorHandshake));
        CHECK(bridge.output.size() == sizeof phone.hello);
        memcpy(phone.hello, bridge.output.data(), sizeof phone.hello);
        auto challenge = Fixture::message(2, 2, 23);
        challenge[6] = static_cast<uint8_t>(UnoWifiPurpose::EmptyNetwork);
        fill(challenge.data() + 7, 16, 112);
        CHECK(sendMessage(bridge, challenge));
        CHECK(sendMessage(bridge, phone.auth(false, UnoWifiPurpose::EmptyNetwork)));
        CHECK(sendMessage(bridge, phone.stage()));
        CHECK(sendMessage(bridge, Fixture::message(5, 5)));
        CHECK(sendMessage(bridge, Fixture::message(6, 6)));
        CHECK(ext.wifiCommitObserved() && !WiFi.beginCalls);
        tick(60000);
        CHECK(bridge.state == State::Closed && !ext.requiresRecovery());
        CHECK(WiFi.beginCalls == 1 && !strcmp(WiFi.lastSsid, "TEST"));
        WiFi.statusResult = WL_CONNECTED;
        tick();
        tick();
        CHECK(!Blinker.status().networkReady);
        tick();
        CHECK(Blinker.status().networkReady && ext.taskError() == ErrorCode::Ok);
        bool value = true;
        CHECK(power.current(value) && !value);
        if (scenario != ClockCase::None) {
            CHECK(runClock(scenario) == 0);
            CHECK(ext.taskError() == ErrorCode::Ok);
            Blinker.end();
            modem.bridge = nullptr;
            printf("UNO setup, task carrier and scheduled power verified (%s).\n", mode.c_str());
            return 0;
        }
        Blinker.end();
        modem.bridge = nullptr;
        prefs::reboot();
        const auto restored = existingRecords();
        CHECK(restored.size() > initial.size());
        for (const auto& record : initial) {
            const auto found = restored.find(record.first);
            CHECK(found != restored.end() && found->second == record.second);
        }
        puts("UNO sketch accepted button setup with the four-slot task snapshot.");
        return 0;
    }
#endif
    CHECK(!begun && !Blinker.status().started);
    CHECK(!bridge.calls && !WiFi.beginCalls && prefs::state().putCalls == before);
    CHECK(existingRecords() == initial);
    modem.bridge = nullptr;
    puts("UNO sketch rejected unconfigured startup before provisioning.");
    return 0;
}
