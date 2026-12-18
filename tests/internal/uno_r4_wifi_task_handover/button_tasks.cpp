// Exercise one complete UNO product graph across button setup and cold boots.
#include "../r4_task_build_contract/Config.h"
#define BLINKER_UNO_TEST_BUTTON_FIXTURE_ONLY
#include "button_product.cpp"
#include <TaskAuthorityFixture.h>
#include <optional>

namespace {
constexpr uint64_t due = 1790035380000ULL;
unsigned writes = 0;
bool powerValue = false;
bool loseCompletion = false;
void onPower(bool value) {
    ++writes;
    powerValue = value;
    if (loseCompletion) prefs::failNext(prefs::RejectNextPut);
}

// The fixture emulates a previously authorized snapshot under this actual
// DeviceKey and instance, without issuing any grants or contacting a server.
int seed(Fixture& phone) {
    RenesasUnoPreferencesBlobBank bank(RenesasUnoStorageConfig::product());
    CHECK(bank.begin());
    Random random;
    DeviceInstanceId id;
    CHECK(DeviceInstanceIdStore(bank.deviceInstanceBlob()).loadOrCreate(random, id));
    CHECK(DeviceAccessStore(bank.deviceAccessBlob()).bootstrapAccess(7, phone.admin));

    ConfiguredDeviceKeySource deviceKey;
    CHECK(deviceKey.configure(key));
    TaskRootSources roots;
    roots.deviceKey = &deviceKey;
    TaskSnapshotHeader h;
    h.authority = testAuthority();
    memcpy(h.authority.deviceInstanceId, id.bytes, sizeof id.bytes);
    CHECK(taskAuthorityRootDigest(id, roots, MutableByteSpan(h.authority.rootDigest, 32)));
    h.tableRevision = 4;
    h.nextTaskId = 5;
    h.requestId[0] = h.requestDigest[0] = 1;
    TaskSnapshotRecord records[4];
    for (unsigned i = 0; i < 4; ++i) {
        auto& r = records[i];
        r.taskId = i + 1;
        r.definitionRevision = 1;
        r.enabled = true;
        r.keyLength = 5;
        memcpy(r.key, "power", 5);
        r.valueLength = 1;
        r.value[0] = 0xf5;
        r.timing.kind = TaskTimingKind::UtcOnce;
        r.timing.utcMillis = due + uint64_t(i) * 86400000ULL;
    }
    RenesasUnoTaskSnapshotBlobStore<4> blob(bank);
    uint8_t bytes[decltype(blob)::maximumSnapshotSize];
    size_t n = 0;
    CHECK(TaskSnapshotCodec::encode(h, records, 4, MutableByteSpan(bytes, sizeof bytes), n));
    CHECK(blob.replace(ByteView(bytes, n)));
    return 0;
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

int checkSnapshot() {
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
        const auto first = loseCompletion ? TaskProgress::Claimed : TaskProgress::Completed;
        CHECK(r.progress == (i ? TaskProgress::None : first));
        CHECK(r.consumedUtcMillis == (i ? 0 : due));
    }
    return 0;
}

int run(std::optional<TaskBoot>& board, bool cutBeforeJoin, prefs::PutMode fault) {
    prefs::reset();
    writes = 0;
    powerValue = false;
    Fixture phone;
    CHECK(seed(phone) == 0);
    prefs::reboot();
    WiFi.reset();
    {
        Bridge bridge;
        CHECK(board.emplace().start() == 0);
        auto& b = board->boot;
        CHECK(!WiFi.beginCalls && b.press(bridge) && bridge.mode == Mode::AdminWifi);
        CHECK(b.product.extension().taskError() == ErrorCode::Ok);
        CHECK(b.send(bridge, Fixture::message(1,1), Kind::InitiatorHandshake));
        CHECK(bridge.output.size() == sizeof phone.hello);
        memcpy(phone.hello, bridge.output.data(), sizeof phone.hello);
        auto challenge = Fixture::message(2,2,23);
        challenge[6] = static_cast<uint8_t>(UnoWifiPurpose::EmptyNetwork);
        fill(challenge.data()+7,16,112);
        CHECK(b.send(bridge, challenge));
        CHECK(b.send(bridge, phone.auth(false, UnoWifiPurpose::EmptyNetwork)));
        CHECK(b.send(bridge, phone.stage()));
        CHECK(b.send(bridge, Fixture::message(5,5)));
        CHECK(b.send(bridge, Fixture::message(6,6)) && b.product.extension().wifiCommitObserved());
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
        }
        CHECK(writes == 0);
        board.reset();
    }

    const bool pending = cutBeforeJoin || fault == prefs::RejectNextPut || fault == prefs::CorruptNextPut;
    for (unsigned i = 0; i < 2; ++i) {
        prefs::reboot();
        WiFi.reset();
        const unsigned bootWrites = prefs::state().putCalls;
        CHECK(board.emplace().start() == 0);
        auto& b = board->boot;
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
    return checkSnapshot();
}
}

int main() {
    // Reconstruct every product object at the same static task-binding address.
    std::optional<TaskBoot> board;
    CHECK(run(board, true, prefs::PutNormally) == 0);
    for (auto fault : {prefs::PutNormally, prefs::RejectNextPut, prefs::CorruptNextPut,
                       prefs::ApplyButReportFailure, prefs::ApplyButFailReadback, prefs::ApplyButFailMetadata}) {
        CHECK(run(board, false, fault) == 0);
    }
    // A persisted claim and an unacknowledged completion must never actuate
    // the property again, even when the same wall-clock interval repeats.
    loseCompletion = true;
    CHECK(run(board, false, prefs::PutNormally) == 0);
    puts("UNO button setup and four-slot cold recovery passed.");
    return 0;
}
