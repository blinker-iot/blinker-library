// Exercise one complete UNO product graph across button setup and cold boots.
#include "../r4_task_build_contract/Config.h"
#define BLINKER_UNO_TEST_BUTTON_FIXTURE_ONLY
#include "button_product.cpp"
#include "button_task_seed.h"
#include <optional>

namespace {
unsigned writes = 0;
bool powerValue = false;
bool loseCompletion = false;
void onPower(bool value) {
    ++writes;
    powerValue = value;
    if (loseCompletion) prefs::failNext(prefs::RejectNextPut);
}

struct TaskBoot {
    PropertySpec<bool> spec{"power", readWrite()};
    Property<bool> target{spec};
    DeviceSchema<Property<bool>> schema{target};
    Device device{schema};
    TimeSyncService time;
    Boot boot;
    Product app{device, boot.lifecycle};

    int start() {
        CHECK(integration::official_detail::renesasUnoTaskBuildReady());
        CHECK(target.onWrite(onPower));
        CHECK(boot.product.extension().configure(target));
        CHECK(boot.product.configure("", "", key));
        CHECK(app.begin(&time));
        // The engine loads the snapshot before the adapter restores its
        // verified authority. The first cooperative poll resolves this.
        const auto status = boot.product.extension().taskError();
        CHECK(status == ErrorCode::WouldBlock || status == ErrorCode::Ok);
        return 0;
    }

    int sync(uint64_t utc) {
        TimeSyncPeer peer;
        peer.authenticated = true;
        peer.permissions = kAuthorizationPermissionControl;
        peer.features = bbp2::FeatureTimeSync;
        peer.source = WallTimeSource::Server;
        peer.sessionId = 1;
        uint8_t request[32], reply[32];
        size_t size = 0;
        CHECK(time.request(peer, 1, MutableByteSpan(request, sizeof request), size));
        bbp2::TimeResponseView sample;
        CHECK(bbp2::decodeTimeRequest(ByteView(request, size), sample.nonce));
        sample.utcAtReplyMillis = utc;
        sample.uncertaintyMillis = 100;
        CHECK(bbp2::encodeTimeResponse(sample, MutableByteSpan(reply, sizeof reply), size));
        bbp2::FrameView frame;
        frame.header.kind = static_cast<uint8_t>(bbp2::MessageKind::TimeResponse);
        frame.header.sequence = 1;
        frame.header.flags = bbp2::FlagIsResponse;
        frame.body = ByteView(reply, size);
        CHECK(time.receive(peer, frame));
        return 0;
    }
};

int checkSnapshot(TaskProgress first, TaskProgress second = TaskProgress::None) {
    RenesasUnoPreferencesBlobBank bank(RenesasUnoStorageConfig::product());
    CHECK(bank.begin());
    RenesasUnoTaskSnapshotBlobStore<4> blob(bank);
    uint8_t bytes[decltype(blob)::maximumSnapshotSize];
    size_t n = 0, count = 0;
    CHECK(blob.load(MutableByteSpan(bytes, sizeof bytes), n));
    TaskSnapshotHeader h;
    TaskSnapshotRecord records[4];
    CHECK(TaskSnapshotCodec::decode(ByteView(bytes, n), h, records, 4, count));
    CHECK(count == 4 && h.tableRevision == 4);
    for (unsigned i = 0; i < 4; ++i) {
        const auto& r = records[i];
        CHECK(r.taskId == i + 1 && r.enabled && r.timing.utcMillis == due + uint64_t(i) * 86400000ULL);
        const auto expected = i == 0 ? first : (i == 1 ? second : TaskProgress::None);
        CHECK(r.progress == expected);
        CHECK(r.consumedUtcMillis == (expected == TaskProgress::None ? 0 : r.timing.utcMillis));
    }
    return 0;
}

enum class RadioBoot { Disconnected, Retained, RetainedUnknownName, Reattached };

int submitNetwork(Boot& b, Bridge& bridge, Fixture& phone, UnoWifiPurpose purpose) {
    CHECK(b.send(bridge, Fixture::message(1,1), Kind::InitiatorHandshake));
    CHECK(bridge.output.size() == sizeof phone.hello);
    memcpy(phone.hello, bridge.output.data(), sizeof phone.hello);
    auto challenge = Fixture::message(2,2,23);
    challenge[6] = static_cast<uint8_t>(purpose);
    fill(challenge.data()+7,16,112);
    CHECK(b.send(bridge, challenge));
    CHECK(b.send(bridge, phone.auth(false, purpose)));
    CHECK(b.send(bridge, phone.stage()));
    CHECK(!b.product.extension().wifiCommitObserved());
    CHECK(b.send(bridge, Fixture::message(5,5)));
    CHECK(b.send(bridge, Fixture::message(6,6)) && b.product.extension().wifiCommitObserved());
    return 0;
}

int reopenSetup(Boot& b, Bridge& bridge, Fixture& phone) {
    auto& ext = b.product.extension();
    const unsigned before = prefs::state().putCalls;
    CHECK(ext.wifiCommitObserved() && b.lifecycle.status().networkReady);
    // A rejected attempt (expired original button press) cannot erase the
    // previous result. Only the next admitted press owns a fresh result.
    CHECK(!ext.beginSetupWindow(UnoWifiPurpose::ReplaceNetwork,
                                prefs::state().nowMillis - 60000U));
    CHECK(ext.wifiCommitObserved());
    WiFi.disconnectClearsConnected = true;
    for (bool submit : {false, true}) {
        bridge = Bridge{};
        buttonLevel = HIGH;
        b.tick();
        buttonLevel = LOW;
        b.tick();
        b.tick(3000);
        buttonLevel = HIGH;
        CHECK(bridge.state == State::Advertising && bridge.mode == Mode::AdminWifi);
        CHECK(!ext.wifiCommitObserved() && !ext.enrollmentObserved());
        // First cancel without writing. Then re-submit the identical
        // profile. This must report success without another flash write.
        if (submit) CHECK(submitNetwork(b, bridge, phone, UnoWifiPurpose::ReplaceNetwork) == 0);
        bridge.state = State::Closed;
        b.tick();
        CHECK(bridge.state == State::Closed && !ext.requiresRecovery());
        CHECK(ext.wifiCommitObserved() == submit && !ext.enrollmentObserved());
        CHECK(WiFi.beginCalls == (submit ? 3U : 2U) && !strcmp(WiFi.lastSsid, "TEST"));
        CHECK(b.finishJoin() == 0);
        CHECK(!writes && prefs::state().putCalls == before);
    }
    return 0;
}

int provision(std::optional<TaskBoot>& board, bool cutBeforeJoin, prefs::PutMode fault, bool reopen) {
    prefs::reset();
    writes = 0;
    powerValue = false;
    Fixture phone;
    CHECK(seed(phone) == 0);
    prefs::reboot();
    resetDisconnectedRadio();
    {
        Bridge bridge;
        CHECK(board.emplace().start() == 0);
        auto& b = board->boot;
        CHECK(!WiFi.beginCalls && b.press(bridge) && bridge.mode == Mode::AdminWifi);
        CHECK(b.product.extension().taskError() == ErrorCode::Ok);
        CHECK(submitNetwork(b, bridge, phone, UnoWifiPurpose::EmptyNetwork) == 0);
        CHECK(WiFi.beginCalls == 0);
        if (!cutBeforeJoin) {
            b.tick(60000);
            CHECK(bridge.state == State::Closed && !b.product.extension().requiresRecovery());
            CHECK(WiFi.beginCalls == 1 && !strcmp(WiFi.lastSsid, "TEST"));
            CHECK(b.product.extension().taskError() == ErrorCode::Ok);
            const unsigned before = prefs::state().putCalls;
            WiFi.statusResult = WL_CONNECTED;
            b.tick();
            b.tick();
            CHECK(!b.lifecycle.status().networkReady && prefs::state().putCalls == before);
            prefs::failNext(fault);
            b.tick();
            CHECK(b.lifecycle.status().networkReady == (fault == prefs::PutNormally));
            CHECK(prefs::state().putCalls == before + 1);
            if (reopen) CHECK(reopenSetup(b, bridge, phone) == 0);
        }
        CHECK(writes == 0);
        board.reset();
    }

    return 0;
}

int run(std::optional<TaskBoot>& board, bool cutBeforeJoin, prefs::PutMode fault,
        RadioBoot radio = RadioBoot::Disconnected, bool reopen = false) {
    CHECK(provision(board, cutBeforeJoin, fault, reopen) == 0);
    const bool pending = cutBeforeJoin || fault == prefs::RejectNextPut || fault == prefs::CorruptNextPut;
    for (unsigned i = 0; i < 2; ++i) {
        prefs::reboot();
        resetDisconnectedRadio();
        const bool retained = radio != RadioBoot::Disconnected && i == 0;
        if (retained) {
            WiFi.statusResult = WL_IDLE_STATUS;
            WiFi.associatedSsid = radio == RadioBoot::RetainedUnknownName ? "" : "TEST";
        }
        const unsigned bootWrites = prefs::state().putCalls;
        CHECK(board.emplace().start() == 0);
        auto& b = board->boot;
        if (retained) {
            CHECK(WiFi.disconnectCalls == 1 && !WiFi.beginCalls);
            WiFi.associatedSsid = "TEST";
            WiFi.statusResult = WL_CONNECTED;
            for (unsigned j = 0; j < 4; ++j) b.tick(100);
            CHECK(!b.lifecycle.status().networkReady && !WiFi.beginCalls);
            CHECK(!writes && prefs::state().putCalls == bootWrites);
            WiFi.statusResult = WL_DISCONNECTED;
            b.tick();
            CHECK(!WiFi.beginCalls);
            if (radio == RadioBoot::Reattached) {
                WiFi.statusResult = WL_CONNECTED;
                for (unsigned j = 0; j < 5; ++j) b.tick(100);
                CHECK(!b.lifecycle.status().networkReady && !WiFi.beginCalls);
                CHECK(!writes && prefs::state().putCalls == bootWrites);
                WiFi.statusResult = WL_DISCONNECTED;
                b.tick();
                CHECK(!WiFi.beginCalls);
            }
            b.tick();
        }
        CHECK(WiFi.beginCalls == 1 && !strcmp(WiFi.lastSsid, "TEST"));
        CHECK(b.finishJoin() == 0);
        const unsigned before = prefs::state().putCalls;
        CHECK(before == bootWrites + (pending && !i ? 1 : 0));
        CHECK(b.product.extension().taskError() == ErrorCode::Ok);
        b.tick(60000);
        CHECK(prefs::state().putCalls == before && writes == i);
        CHECK(board->sync(due - 60000) == 0);
        b.tick();
        b.tick(59999);
        CHECK(writes == i);
        b.tick(1);
        CHECK(writes == 1 && powerValue);
        CHECK(prefs::state().putCalls == before + (i ? 0 : 2));
        CHECK((b.product.extension().taskError() != ErrorCode::Ok) == (loseCompletion && !i));
        board.reset();
    }
    prefs::reboot();
    return checkSnapshot(loseCompletion ? TaskProgress::Claimed : TaskProgress::Completed);
}

// A failed claim precedes the physical action. On reboot only a durable
// claim consumes the occurrence, even if the modem never acknowledged it.
int interruptedClaim(std::optional<TaskBoot>& board, prefs::PutMode fault) {
    CHECK(provision(board, false, prefs::PutNormally, false) == 0);
    const bool claimed = fault != prefs::RejectNextPut && fault != prefs::CorruptNextPut;
    unsigned expectedCalls = 0;
    for (unsigned boot = 0; boot < 4; ++boot) {
        prefs::reboot();
        resetDisconnectedRadio();
        const auto before = prefs::state().putCalls;
        CHECK(board.emplace().start() == 0);
        auto& b = board->boot;
        CHECK(WiFi.beginCalls == 1 && !strcmp(WiFi.lastSsid, "TEST"));
        CHECK(b.finishJoin() == 0);
        b.tick(60000);
        // Repeat the first UTC interval, then repeat the next day's interval.
        // A missing acknowledgement must not disable the other three rows.
        const uint64_t occurrence = boot < 2 ? due : due + 86400000ULL;
        CHECK(board->sync(occurrence - 60000) == 0);
        b.tick();
        b.tick(59999);
        CHECK(writes == expectedCalls && prefs::state().putCalls == before);
        CHECK(b.product.extension().taskError() == ErrorCode::Ok);
        if (!boot) prefs::failNext(fault);
        b.tick(1);
        const bool execute = (boot == 1 && !claimed) || boot == 2;
        if (execute) ++expectedCalls;
        const auto after = before + (!boot ? 1U : execute ? 2U : 0U);
        CHECK((b.product.extension().taskError() != ErrorCode::Ok) == (boot == 0));
        CHECK(writes == expectedCalls && powerValue == (expectedCalls != 0));
        CHECK(prefs::state().putCalls == after);
        b.tick(60000);
        CHECK(writes == expectedCalls && prefs::state().putCalls == after);
        board.reset();
        prefs::reboot();
        const auto first = claimed ? TaskProgress::Claimed :
            (boot ? TaskProgress::Completed : TaskProgress::None);
        CHECK(checkSnapshot(first, boot >= 2 ? TaskProgress::Completed : TaskProgress::None) == 0);
    }
    return 0;
}
}

int main() {
    // Reconstruct every product object at the same static task-binding address.
    std::optional<TaskBoot> board;
    CHECK(run(board, true, prefs::PutNormally) == 0);
    CHECK(run(board, true, prefs::PutNormally, RadioBoot::Retained) == 0);
    CHECK(run(board, true, prefs::PutNormally, RadioBoot::RetainedUnknownName) == 0);
    CHECK(run(board, true, prefs::PutNormally, RadioBoot::Reattached) == 0);
    CHECK(run(board, false, prefs::PutNormally, RadioBoot::Disconnected, true) == 0);
    for (auto fault : {prefs::PutNormally, prefs::RejectNextPut, prefs::CorruptNextPut,
                       prefs::ApplyButReportFailure, prefs::ApplyButFailReadback, prefs::ApplyButFailMetadata}) {
        CHECK(run(board, false, fault) == 0);
        if (fault != prefs::PutNormally) CHECK(interruptedClaim(board, fault) == 0);
    }
    // A persisted claim and an unacknowledged completion must never actuate
    // the property again, even when the same wall-clock interval repeats.
    loseCompletion = true;
    CHECK(run(board, false, prefs::PutNormally) == 0);
    puts("UNO button setup and four-slot cold recovery passed.");
    return 0;
}
