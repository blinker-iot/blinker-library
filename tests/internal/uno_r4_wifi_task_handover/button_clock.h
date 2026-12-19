#pragma once

// Same sketch, session provider, MQTT carrier, time service and TaskEngine as
// the product. Reply at the two local SDK boundaries. Never connect a socket.
namespace {
enum class ClockCase { None, Online, Holdover, Late, Reconnect, NoTime };

int sessionReply(bool challenge) {
    for (unsigned n = 0; n < 32 && (!WiFiClient::pending ||
             !WiFiClient::pending->reply.empty()); ++n) tick();
    auto* socket = WiFiClient::pending;
    CHECK(socket && socket->reply.empty());
    const auto& http = socket->request;
    const auto split = http.find("\r\n\r\n");
    CHECK(split != std::string::npos);
    const ByteView body(reinterpret_cast<const uint8_t*>(http.data() + split + 4),
                        http.size() - split - 4);
    uint8_t encoded[256];
    ByteView reply;
    const uint8_t challengeId[kDeviceKeyChallengeIdSize] = {1};
    if (challenge) {
        CHECK(http.find("POST /api/v2/device-auth/challenges ") == 0);
        DeviceKeyChallengeRequest request;
        CHECK(decodeDeviceKeyChallengeRequest(body, request));
        const uint8_t nonce[kDeviceKeyNonceSize] = {2};
        DeviceKeyChallengeResponse answer;
        answer.requestId = request.requestId;
        answer.challengeId = ByteView(challengeId, sizeof challengeId);
        answer.serverNonce = ByteView(nonce, sizeof nonce);
        answer.credentialVersion = 7;
        answer.expiresInSeconds = 120;
        CHECK(encodeDeviceKeyChallengeResponse(answer, MutableByteSpan(encoded, sizeof encoded), reply));
    } else {
        CHECK(http.find("POST /api/v2/device-sessions ") == 0);
        DeviceKeySessionRequest request;
        CHECK(decodeDeviceKeySessionRequest(body, request));
        CHECK(request.challengeId.size == sizeof challengeId &&
              !memcmp(request.challengeId.data, challengeId, sizeof challengeId));
        const uint8_t session[kDeviceKeySessionIdSize] = {3};
        DeviceKeySessionResponse answer;
        answer.requestId = request.requestId;
        answer.credentialVersion = 7;
        answer.broker = BrokerKind::Blinker;
        answer.host = StringView("mqtt.example.invalid");
        answer.port = 1883;
        answer.clientId = StringView("uno-test");
        answer.username = StringView("fixture");
        answer.password = StringView("fixture");
        answer.publishTopic = StringView("/test/up");
        answer.subscribeTopic = StringView("/test/down");
        answer.sessionId = ByteView(session, sizeof session);
        answer.expiresInSeconds = 600;
        answer.refreshAfterSeconds = 300;
        CHECK(encodeDeviceKeySessionResponse(answer, MutableByteSpan(encoded, sizeof encoded), reply));
    }
    socket->reply = "HTTP/1.1 200 OK\r\nContent-Type: application/cbor\r\nContent-Length: " +
        std::to_string(reply.size) + "\r\n\r\n";
    socket->reply.append(reinterpret_cast<const char*>(reply.data), reply.size);
    return 0;
}

int replyToPacket(bbp2::MessageKind kind, ClockCase scenario = ClockCase::Online) {
    using namespace bbp2;
    for (unsigned n = 0; n < 32; ++n) {
        tick();
        auto* mqtt = PubSubClient::active;
        if (!mqtt || !mqtt->connected()) continue;
        CHECK(mqtt->down == "/test/down");
        for (const auto& packet : mqtt->packets) {
            FrameView frame;
            CHECK(parseFrame(ByteView(packet.data(), packet.size()), frame));
            if (frame.header.kind != static_cast<uint8_t>(kind)) continue;
            uint8_t data[BLINKER_DEVICE_FRAME_SIZE];
            MutableByteSpan body(data + kBaseHeaderSize, sizeof data - kBaseHeaderSize);
            FrameHeader h;
            h.flags = FlagIsResponse;
            h.sequence = frame.header.sequence;
            if (kind == MessageKind::Hello) {
                HelloBody hello;
                CHECK(decodeHelloBody(frame.body, hello));
                CHECK(hello.role == PeerRole::Device && (hello.features & FeatureTimeSync) &&
                      (hello.features & FeatureTaskManagement));
                hello.role = PeerRole::Server;
                if (scenario == ClockCase::NoTime) hello.features &= ~uint32_t(FeatureTimeSync);
                ByteView encoded;
                CHECK(encodeHelloBody(hello, body, encoded));
                h.kind = static_cast<uint8_t>(MessageKind::Hello);
                h.bodyLength = static_cast<uint16_t>(encoded.size);
            } else {
                TimeResponseView sample;
                CHECK(decodeTimeRequest(frame.body, sample.nonce));
                sample.utcAtReplyMillis = due - 60000;
                sample.uncertaintyMillis = 100;
                size_t size = 0;
                CHECK(encodeTimeResponse(sample, body, size));
                h.kind = static_cast<uint8_t>(MessageKind::TimeResponse);
                h.bodyLength = static_cast<uint16_t>(size);
            }
            CHECK(encodeHeader(h, MutableByteSpan(data, sizeof data)));
            if (scenario == ClockCase::Late) tick(kTimeSyncMaxRttMillis + 1);
            mqtt->inject(mqtt->down.data(), data, kBaseHeaderSize + h.bodyLength);
            return 0;
        }
    }
    CHECK(false && "missing BBP request");
}

// No grant or write. The real task adapter must resume after setup, recover
// the persisted authority and accept catalog read preparation on the carrier.
int readChallenge(uint8_t id) {
    auto& mqtt = *PubSubClient::active;
    const auto previous = mqtt.packets.size();
    TaskReadPrepare request;
    request.requestId[0] = id;
    request.catalog = true;
    uint8_t payload[kTaskReadPrepareMaxSize], data[kTaskCarrierFrameMaxSize];
    ByteView inner, body;
    CHECK(encodeTaskReadPrepare(request, MutableByteSpan(payload, sizeof payload), inner));
    CHECK(encodeTaskCarrier(TaskWireOperation::Read, inner,
          MutableByteSpan(data + bbp2::kBaseHeaderSize, kTaskCarrierMaxSize), body));
    bbp2::FrameHeader h;
    h.kind = static_cast<uint8_t>(bbp2::MessageKind::TaskManagement);
    h.sequence = id;
    h.bodyLength = static_cast<uint16_t>(body.size);
    CHECK(bbp2::encodeHeader(h, MutableByteSpan(data, sizeof data)));
    mqtt.inject(mqtt.down.data(), data, bbp2::kBaseHeaderSize + h.bodyLength);
    tick();
    for (auto i = previous; i < mqtt.packets.size(); ++i) {
        const auto& packet = mqtt.packets[i];
        bbp2::FrameView response;
        CHECK(bbp2::parseFrame(ByteView(packet.data(), packet.size()), response));
        if (response.header.kind != h.kind) continue;
        CHECK(response.header.sequence == h.sequence && response.header.flags == bbp2::FlagIsResponse);
        TaskWireOperation op;
        CHECK(decodeTaskCarrier(response.body, op, inner) && op == TaskWireOperation::Challenge);
        TaskManagementChallenge challenge;
        CHECK(decodeTaskManagementChallenge(inner, challenge));
        CHECK(!memcmp(challenge.requestId, request.requestId, sizeof request.requestId));
        CHECK(!memcmp(challenge.authority.taskScope, testAuthority().taskScope, 16));
        uint8_t digest[32];
        CHECK(taskReadPrepareDigest(request, ByteView(challenge.authority.rootDigest, 32),
              MutableByteSpan(digest, sizeof digest)));
        CHECK(!memcmp(digest, challenge.operationDigest, sizeof digest));
        return 0;
    }
    CHECK(false && "no task challenge after setup");
}

int runClock(ClockCase scenario) {
    const auto beforeJoin = existingRecords();
    const unsigned before = prefs::state().putCalls;
    CHECK(sessionReply(true) == 0);
    CHECK(sessionReply(false) == 0);
    CHECK(replyToPacket(bbp2::MessageKind::Hello,
          scenario == ClockCase::NoTime ? scenario : ClockCase::Online) == 0);
    WallClockSnapshot time;
    bool on = true;
    CHECK(Blinker.status().cloudReady && !Blinker.timeStatus(time));
    if (scenario == ClockCase::NoTime) {
        CHECK(readChallenge(17) == 0);
        for (unsigned i = 0; i < 61; ++i) tick(1000);
        CHECK(Blinker.status().cloudReady && !Blinker.timeStatus(time));
        CHECK(power.current(on) && !on && prefs::state().putCalls == before);
        CHECK(existingRecords() == beforeJoin);
        return 0;
    }
    if (scenario == ClockCase::Late) {
        CHECK(replyToPacket(bbp2::MessageKind::TimeRequest, scenario) == 0);
        CHECK(!Blinker.timeStatus(time));
        // Leave only the next, independently correlated time request.
        PubSubClient::active->packets.clear();
        tick(30000 - bbp2::kTimeSyncMaxRttMillis - 1);
        CHECK(!Blinker.timeStatus(time));
    }
    CHECK(replyToPacket(bbp2::MessageKind::TimeRequest) == 0);
    tick();
    CHECK(Blinker.timeStatus(time) && time.source == WallTimeSource::Server &&
          time.utcMillis == due - 60000);
    CHECK(readChallenge(17) == 0);
    const bool dropNetwork = scenario == ClockCase::Holdover;
    const bool reconnect = scenario == ClockCase::Reconnect;
    if (dropNetwork || reconnect) {
        WiFi.statusResult = WL_CONNECTION_LOST;
        tick();
        CHECK(!Blinker.status().networkReady && !Blinker.status().cloudReady);
    }
    if (reconnect) {
        // The previous uncommitted read must not occupy the new connection
        // even before the original 15-second challenge expires.
        auto& mqtt = *PubSubClient::active;
        CHECK(!mqtt.connected());
        mqtt.packets.clear();
        tick(5000);
        CHECK(WiFi.beginCalls == 2 && !strcmp(WiFi.lastSsid, "TEST"));
        WiFi.statusResult = WL_CONNECTED;
        CHECK(replyToPacket(bbp2::MessageKind::Hello) == 0);
        CHECK(Blinker.status().cloudReady && mqtt.subscribeCalls == 2);
        CHECK(readChallenge(18) == 0);
    }
    for (unsigned i = reconnect ? 5 : 0; i < 59; ++i) tick(1000);
    tick(999);
    CHECK(Blinker.timeStatus(time) && time.utcMillis == due - 1);
    CHECK(power.current(on) && !on && prefs::state().putCalls == before);
    tick(1);
    CHECK(power.current(on) && on && prefs::state().putCalls == before + 2);
    CHECK(Blinker.status().networkReady == !dropNetwork);
    tick(100);
    CHECK(prefs::state().putCalls == before + 2);
    // Both journal slots were written (claim, completion) and no network,
    // administrator or identity material changed in the process.
    auto after = existingRecords();
    auto unchanged = beforeJoin;
    for (const auto* slot : {"bl_v2/ts0", "bl_v2/ts1"}) {
        CHECK(after.count(slot) && (!unchanged.count(slot) || after.at(slot) != unchanged.at(slot)));
        after.erase(slot);
        unchanged.erase(slot);
    }
    CHECK(after == unchanged);
    return 0;
}
}
