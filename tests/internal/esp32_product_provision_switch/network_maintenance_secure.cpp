#define EXCHANGE_NO_MAIN
#include "network_maintenance_exchange.cpp"

namespace {
Bytes requestBody(uint8_t action, uint8_t target, uint8_t operation) {
    Bytes q(60, 0);
    q[0] = 1; q[1] = 1; q[2] = action; q[3] = target;
    q[7] = q[11] = 1;
    memset(q.data() + 12, 0x21, 16);
    memset(q.data() + 28, operation, 16);
    memset(q.data() + 44, operation + action, 16);
    return q;
}

Bytes collectFor(const Bytes& request) {
    Bytes collect{1, 3};
    collect.insert(collect.end(), request.end() - 16, request.end());
    return collect;
}

Bytes direct(Fixture& f, const Bytes& body) {
    bbp2::FrameHeader h;
    h.kind = uint8_t(bbp2::MessageKind::NetworkMaintenance);
    h.flags = bbp2::FlagAckRequired;
    h.sequence = f.record;
    h.bodyLength = uint16_t(body.size());
    Bytes bytes(10 + body.size());
    CHECK(bbp2::encodeHeader(h, MutableByteSpan(bytes.data(), bytes.size())));
    memcpy(bytes.data() + 10, body.data(), body.size());
    const Bytes out = directExchange(f, bytes);
    if (out.empty()) return {};
    bbp2::FrameView parsed;
    CHECK(bbp2::parseFrame(ByteView(out.data(), out.size()), parsed));
    CHECK(parsed.header.flags == bbp2::FlagIsResponse && parsed.header.sequence == h.sequence);
    return Bytes(parsed.body.data, parsed.body.data + parsed.body.size);
}

// Independent peer-side transcript for the CTest fixture. External APP tests
// use the stdio executable, which never calls this helper.
Bytes makeProof(const Bytes& request, const Bytes& challenge) {
    CHECK(challenge.size() == 82 && challenge[0] == 1 && challenge[1] == 0x81);
    Esp32NvsAtomicBlobStore blob{{"instance"}};
    DeviceInstanceId id;
    CHECK(DeviceInstanceIdStore(blob).load(id));
    const char* purpose = request[2] == 1 ? "blinker.provision-mode.mutate.v1" : "blinker.provision-mode.query.v1";
    HmacSha256 mac;
    CHECK(mac.begin(credential().authenticationSecret()));
    CHECK(mac.update(ByteView(reinterpret_cast<const uint8_t*>(purpose), strlen(purpose))));
    CHECK(mac.update(ByteView(id.bytes, sizeof id.bytes)));
    CHECK(mac.update(ByteView(request.data(), request.size())));
    CHECK(mac.update(ByteView(challenge.data() + 2, 48)));
    Bytes proof(50);
    proof[0] = 1; proof[1] = 2;
    memcpy(proof.data() + 2, challenge.data() + 2, 16);
    CHECK(mac.finish(MutableByteSpan(proof.data() + 18, 32)));
    return proof;
}

Bytes nativeStep(Fixture& f, const Bytes& request) {
    CHECK(nativeExchange(request) == Bytes({1, 0x80}));
    f.poll();
    const auto ticket = collectFor(request);
    const auto proof = makeProof(request, nativeExchange(ticket));
    CHECK(nativeExchange(proof) == Bytes({1, 0x80}));
    f.poll();
    auto reply = nativeExchange(ticket);
    CHECK(reply.size() == 117 && reply[0] == 1 && reply[1] == 0x82);
    return reply;
}

// Initialize the test snapshot before the product boots with an independent
// test scope and the actual root digest for this synthetic instance.
void seedOwnedTask() {
    seedPreservedTask();
    auto& bytes = hw::blobs.at("bl_v2_tasks");
    TaskSnapshotHeader header;
    TaskSnapshotRecord task;
    size_t n = 0;
    CHECK(TaskSnapshotCodec::decode(ByteView(bytes.data(), bytes.size()), header, &task, 1, n));
    CHECK(n == 1);
    Esp32NvsAtomicBlobStore instance{{"instance"}}, access{{"bl_v2_access"}};
    PlatformHardwareRandom random;
    DeviceInstanceId id;
    CHECK(DeviceInstanceIdStore(instance).loadOrCreate(random, id));
    DeviceAccessStore root(access);
    auto admin = credential();
    TaskRootSources roots;
    roots.deviceKey = &root;
    roots.controllers = &root;
    roots.accessEpoch = 1;
    roots.adminControllerId = admin.id();
    memcpy(header.authority.deviceInstanceId, id.bytes, sizeof id.bytes);
    CHECK(taskAuthorityRootDigest(id, roots, MutableByteSpan(header.authority.rootDigest, 32)));
    CHECK(TaskSnapshotCodec::encode(header, &task, 1, MutableByteSpan(bytes.data(), bytes.size()), n));
    CHECK(n == bytes.size());
}

void check(const std::string& scenario) {
    const bool limited = scenario == "limited";
    if (limited) fixturePermissions = kControllerPermissionObserve | kControllerPermissionControl;
    seed();
    const uint32_t taskFeatures = bbp2::FeatureTaskManagement | bbp2::FeatureAdminBleTaskDeviceProof |
                                  bbp2::FeatureAdminBleTaskTypedGrant;
#if BLINKER_ENABLE_ADMIN_BLE_TASK_MANAGEMENT
    if (scenario == "task-empty-recovery") {
        Fixture f(true); // Defer the first product poll until the fault is installed.
        auto& service = f.native.extension();
        const auto baseline = hw::blobs;
        const auto writes = hw::writes, clears = hw::clears;
        CHECK(!baseline.count("bl_v2_tasks"));
        unsigned taskLoads = 0;
        // Hide the synthetic access blob only for the management start read,
        // after owner selection and the empty task store load have succeeded.
        decltype(hw::blobs)::node_type hidden;
        bool injected = false;
        hw::onLoad = [&](const std::string& key) {
            if (!hidden.empty()) hw::blobs.insert(std::move(hidden));
            if (key == "bl_v2_tasks") ++taskLoads;
            if (!injected && taskLoads && key == "bl_v2_access") {
                hidden = hw::blobs.extract(key);
                injected = true;
            }
        };
        f.poll();
        if (!hidden.empty()) hw::blobs.insert(std::move(hidden));
        CHECK(injected && service.taskError() == ErrorCode::NotFound);
        CHECK(!service.taskServiceReady());
        f.poll(2);
        CHECK(!service.taskServiceReady()); // No implicit retry.
        CHECK(service.beginDeviceAccessChange());
        service.endDeviceAccessChange(Result::success());
        CHECK(!service.taskServiceReady());
        f.poll(2);
        hw::onLoad = nullptr;
        CHECK(service.taskServiceReady());
        CHECK(service.taskError() == ErrorCode::Ok);
        f.connectDirect();
        f.hello(features);
        f.authenticate();
        CHECK((f.hello(features | taskFeatures, true) & taskFeatures) == taskFeatures);
        (void)f.initializePrepare(); // Verify the admin can open a new exchange without a write.
        CHECK(taskLoads == 1 && baseline == hw::blobs && writes == hw::writes && clears == hw::clears);
        return;
    }
#endif
    const bool taskOccupiesSlot = scenario == "task-occupied-collect";
    if (scenario == "preserve" || taskOccupiesSlot) seedOwnedTask();
    if (scenario == "foreign") seedPreservedTask();
    if (scenario == "task-damaged") {
        seedOwnedTask();
        hw::blobs.at("bl_v2_tasks").back() ^= 1;
    }
    Fixture f;
    const auto baseline = hw::blobs;
    if (scenario == "preserve") CHECK(!baseline.at("bl_v2_tasks").empty());
    const auto writes = hw::writes, clears = hw::clears;
    const auto verify = [&] {
        CHECK(hw::overlaps == 0 && hw::blobs == baseline && hw::writes == writes && hw::clears == clears);
    };
#if BLINKER_ENABLE_ADMIN_BLE_TASK_MANAGEMENT
    auto& taskService = f.native.extension();
    // A limited peer coexists with the original full owner. Service health
    // belongs to that owner; the limited connection is still denied below.
    if (scenario == "task-damaged") {
        CHECK(!taskService.taskServiceReady());
        CHECK(taskService.beginDeviceAccessChange());
        taskService.endDeviceAccessChange(Result::success());
        f.poll(2);
        CHECK(!taskService.taskServiceReady());
        CHECK(taskService.taskError() != ErrorCode::Ok);
        verify();
        return;
    }
    CHECK(taskService.taskServiceReady() == (scenario != "foreign"));
    if (scenario == "task-health") {
        CHECK(taskService.enterMaintenance());
        CHECK(!taskService.taskServiceReady());
        taskService.leaveMaintenance();
        CHECK(taskService.taskServiceReady());
        CHECK(taskService.beginDeviceAccessChange());
        CHECK(!taskService.taskServiceReady());
        taskService.endDeviceAccessChange(Result::success());
        CHECK(!taskService.taskServiceReady()); // Must not refresh the dirty root.
        CHECK(!taskService.taskServiceReady());
        f.poll(2);
        CHECK(taskService.taskServiceReady());
        CHECK(taskService.beginDeviceAccessChange());
        taskService.endDeviceAccessChange(Result::failure(ErrorCode::StateConflict));
        f.poll(2);
        CHECK(!taskService.taskServiceReady());
        verify();
        return;
    }
#endif
    CHECK(!(f.hello(features) & bbp2::FeatureNetworkMaintenance));
    f.authenticate();
    CHECK(!Esp32NimBleLink::instance->session.authenticated);
    CHECK(!(f.hello(bbp2::FeatureAuthentication, true) & bbp2::FeatureNetworkMaintenance));
    const auto request = requestBody(1, 1, 9);
    CHECK(direct(f, request).empty());
    const bool denied = limited || scenario == "foreign";
    auto negotiated = f.hello(features | (taskOccupiesSlot ? taskFeatures : 0U), true);
    CHECK(bool(negotiated & bbp2::FeatureNetworkMaintenance) == !denied);
    if (taskOccupiesSlot) CHECK((negotiated & taskFeatures) == taskFeatures);
    if (denied) {
        CHECK(direct(f, request).empty());
        CHECK(hw::starts == 0);
        verify();
        return;
    }
    // Only the next native dial is made slow. A single connect can outlive
    // both the challenge mailbox and the delivery budget for Accepted.
    struct ResetHook { ~ResetHook(){hw::onCloudConnect = nullptr;} } resetHook;
    unsigned calls = 0;
    auto armSlowDial = [&] {
        hw::onCloudConnect = [&] { ++calls; hw::now += 5100; };
        hw::now += 1100;
        f.poll();
        CHECK(!calls);
    };
    if (scenario == "cloud-idle") {
        armSlowDial();
        f.poll();
        CHECK(calls == 1 && hw::starts == 0);
        verify();
        return;
    }
    const bool partial = scenario == "cloud-partial";
    const bool cloudStart = scenario == "cloud-start" || partial;
    if (cloudStart || scenario == "cloud-limit" || scenario == "cloud-disconnect") armSlowDial();
    unsigned splits = 0;
    if (partial) {
        Esp32NimBleLink::instance->continueAfterFirstFragment = [&] {
            ++splits;
            f.poll();
            CHECK(!calls);
            return true;
        };
    }
    CHECK(direct(f, request) == Bytes({1, 0x80}));
    if (partial) {
        Esp32NimBleLink::instance->continueAfterFirstFragment = nullptr;
        CHECK(splits == 1);
    }
    const auto ticket = collectFor(request);
    if (scenario == "cloud-disconnect") {
        CHECK(!calls);
        auto& link = *Esp32NimBleLink::instance;
        CHECK(link.disconnectSession(link.session.sessionId));
        f.poll(2);
        CHECK(calls == 1 && hw::starts == 0);
        verify();
        return;
    }
    if (scenario == "cloud-limit") {
        // Clearing the mailbox still leaves a live challenge but does not
        // reset the first deferred dial's 3000 ms maximum.
        hw::now += 2000;
        CHECK(direct(f, ticket).size() == 82);
        hw::now += 999;
        f.poll(2);
        CHECK(!calls);
        ++hw::now;
        f.poll(2);
        CHECK(calls == 1 && hw::starts == 0);
        CHECK(direct(f, ticket).empty());
        verify();
        return;
    }
    auto proof = makeProof(request, direct(f, ticket));
    if (scenario == "replay") {
        auto bad = proof;
        bad.back() ^= 1;
        CHECK(direct(f, bad) == Bytes({1, 0x80}));
        CHECK(direct(f, ticket) == Bytes({1, 0xff, uint8_t(ErrorCode::AuthenticationRequired)}));
        CHECK(direct(f, proof).empty());
        CHECK(hw::starts == 0);
        verify();
        return;
    }
    if (scenario == "reconnect") {
        auto& link = *Esp32NimBleLink::instance;
        CHECK(link.disconnectSession(link.session.sessionId));
        f.poll(2);
        link.connect(91);
        f.poll(2);
        CHECK(!(f.hello(features) & bbp2::FeatureNetworkMaintenance));
        f.authenticate();
        CHECK(f.hello(features, true) & bbp2::FeatureNetworkMaintenance);
        CHECK(direct(f, proof).empty());
        // The old nonce is unusable. A new session must still be able to
        // obtain its own challenge without waiting for the old 5-second TTL.
        auto fresh = requestBody(2, 1, 11);
        CHECK(direct(f, fresh) == Bytes({1, 0x80}));
        CHECK(direct(f, collectFor(fresh)).size() == 82);
        CHECK(hw::starts == 0);
        verify();
        return;
    }
    if (scenario == "occupied-collect" || taskOccupiesSlot) {
        // Keep a Task challenge or the Proof's Pending response in the TX
        // slot. Draining either one cannot stand in for Accepted.
        TaskReadPrepare read;
        read.requestId[0] = 7;
        if (taskOccupiesSlot) {
            CHECK(direct(f, proof) == Bytes({1, 0x80}));
            uint8_t bytes[kTaskReadPrepareMaxSize];
            ByteView inner;
            CHECK(encodeTaskReadPrepare(read, MutableByteSpan(bytes, sizeof bytes), inner));
            hw::blockSend = true;
            f.taskRequest(TaskWireOperation::Read, inner);
            CHECK(hw::packets.empty());
        } else {
            hw::blockSend = true;
            CHECK(direct(f, proof).empty());
        }
        CHECK(direct(f, ticket).empty());
        CHECK(hw::starts == 0 && hw::direct);
        hw::blockSend = false;
        f.poll(20);
        auto sent = f.reply(true, uint8_t(taskOccupiesSlot ? bbp2::MessageKind::TaskManagement :
                                         bbp2::MessageKind::NetworkMaintenance));
        if (taskOccupiesSlot) {
            TaskWireOperation op;
            ByteView inner;
            TaskManagementChallenge challenge;
            CHECK(decodeTaskCarrier(sent.body, op, inner) && op == TaskWireOperation::Challenge);
            CHECK(decodeTaskManagementChallenge(inner, challenge));
            CHECK(!memcmp(challenge.requestId, read.requestId, sizeof read.requestId));
        } else CHECK(sent.body.size == 2 && sent.body.data[1] == 0x80);
        CHECK(f.decodedFrames.size() == 1);
        CHECK(hw::starts == 0 && hw::direct);
        const auto resultFor = [&](const Bytes& query) {
            CHECK(direct(f, query) == Bytes({1, 0x80}));
            auto t = collectFor(query);
            auto queryProof = makeProof(query, direct(f, t));
            CHECK(direct(f, queryProof) == Bytes({1, 0x80}));
            auto response = direct(f, t);
            CHECK(response.size() == 117);
            return response;
        };
        auto rejected = resultFor(requestBody(2, 1, 9));
        CHECK(rejected[2] == 5 && rejected[4] == uint8_t(ErrorCode::NotConnected));
        CHECK(resultFor(request)[2] == 5);
        CHECK(hw::starts == 0 && hw::direct);
        CHECK(resultFor(requestBody(1, 1, 10))[2] == 1);
        f.poll(6);
        CHECK(hw::starts == 1 && hw::manager && !hw::direct);
        verify();
        return;
    }
    CHECK(direct(f, proof) == Bytes({1, 0x80}));
    CHECK(hw::starts == 0);
    if (scenario == "blocked" || scenario == "expired" || scenario == "rotated" || scenario == "revoked") {
        hw::blockSend = true;
        CHECK(direct(f, ticket).empty());
        CHECK(hw::starts == 0 && hw::direct);
        verify();
        if (scenario == "rotated" || scenario == "revoked") {
            auto& root = ObservedPlatform::instance->deviceKeys();
            if (scenario == "rotated") {
                DeviceKey key;
                CHECK(root.load(key));
                key.bytes[0] ^= 0x55;
                CHECK(root.replace(key));
            } else CHECK(root.eraseAccess());
            const auto changed = hw::blobs;
            hw::blockSend = false;
            f.poll(20);
            CHECK(hw::starts == 0 && hw::direct && changed == hw::blobs);
            if (!hw::packets.empty()) f.reply(true, uint8_t(bbp2::MessageKind::NetworkMaintenance));
            if (scenario == "revoked") CHECK(direct(f, request).empty());
            return;
        }
        if (scenario == "expired") hw::now += 5001;
        hw::blockSend = false;
        f.poll(20);
        auto late = f.reply(true, uint8_t(bbp2::MessageKind::NetworkMaintenance));
        CHECK(late.body.size == 117 && late.body.data[2] == 1);
        if (scenario == "expired") {
            CHECK(hw::starts == 0 && hw::direct);
            auto q = requestBody(2, 1, 9);
            CHECK(direct(f, q) == Bytes({1, 0x80}));
            auto t = collectFor(q);
            auto proof2 = makeProof(q, direct(f, t));
            CHECK(direct(f, proof2) == Bytes({1, 0x80}));
            auto unknown = direct(f, t);
            CHECK(unknown.size() == 117 && unknown[2] == 4);
        } else CHECK(hw::starts == 1 && hw::manager);
        verify();
        return;
    }
    const bool cloudCollect = scenario == "cloud-collect";
    CHECK(scenario == "handoff" || scenario == "preserve" || cloudStart || cloudCollect);
    if (cloudCollect) armSlowDial();
    bool reentered = false;
    hw::onLinkPoll = [&] {
        if (reentered) return;
        reentered = true;
        CHECK(f.native.switchProvisioningIntent(ProvisioningTransport::Ble).code() == ErrorCode::WouldBlock);
        CHECK(f.product.switchProvisioning(ProvisioningTransport::Ble).code() == ErrorCode::WouldBlock);
    };
    auto accepted = direct(f, ticket);
    hw::onLinkPoll = nullptr;
    CHECK(reentered && hw::packets.size() > 4);
    CHECK(accepted.size() == 117 && accepted[2] == 1 && accepted[3] == 1);
    hw::advanceTime = true;
    f.poll(6);
    CHECK(!hw::direct && hw::manager && hw::starts == 1 && hw::schemes.back() == 1);
    CHECK(!calls);
    openSession();
    auto ready = nativeStep(f, requestBody(2, 1, 9));
    CHECK(ready.size() == 117 && ready[2] == 3 && ready[3] == 1);
    CHECK(!memcmp(accepted.data() + 5, ready.data() + 5, 48));
    CHECK(memcmp(accepted.data() + 53, ready.data() + 53, 32));
    CHECK(nativeStep(f, request)[2] == 3);
    CHECK(hw::starts == 1);
    CHECK(nativeStep(f, requestBody(1, 0, 10))[2] == 1);
    f.poll(6);
    CHECK(hw::starts == 2 && hw::schemes.back() == 0);
#if BLINKER_ENABLE_ADMIN_BLE_TASK_MANAGEMENT
    CHECK(!taskService.taskServiceReady()); // Neither radio handoff proves restoration.
#endif
    reconnect();
    CHECK(nativeStep(f, requestBody(2, 0, 10))[2] == 3);
    verify();
}
}

#ifndef BLINKER_TEST_PILOT_MIGRATION
int main(int argc, char** argv) {
    try {
        CHECK(argc == 2);
        check(argv[1]);
        std::cout << "Method2 + DirectSecure product " << argv[1] << " PASS" << std::endl;
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << std::endl;
        return 42;
    }
}
#endif
