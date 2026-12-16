// Only synthetic values from the host fixture cross stdin/stdout. Reuse its
// real Product, Method2 session, frame/fragment processing and proof checks.
static std::vector<uint8_t> readAppBytes() {
    std::string s;
    CHECK(std::cin >> s);
    CHECK(!s.empty() && s.size() <= 404 && s.size() % 2 == 0);
    std::vector<uint8_t> bytes;
    for (size_t i = 0; i < s.size(); i += 2)
        bytes.push_back(static_cast<uint8_t>(std::stoul(s.substr(i, 2), nullptr, 16)));
    CHECK(hex(ByteView(bytes.data(), bytes.size())) == s);
    return bytes;
}

static void appWire() {
    TypedFixture f;
    const auto task = static_cast<uint8_t>(bbp2::MessageKind::TaskManagement);
    const auto hello = static_cast<uint8_t>(bbp2::MessageKind::Hello);
    auto& link = *Esp32NimBleLink::instance;
    for (bool secure : {false, true}) {
        const auto body = readAppBytes();
        f.inject(bbp2::MessageKind::Hello, ByteView(body.data(), body.size()), secure);
        const auto frame = f.reply(secure, hello);
        bbp2::HelloBody answer;
        CHECK(bbp2::decodeHelloBody(frame.body, answer));
        const uint32_t mask = bbp2::FeatureTaskManagement | bbp2::FeatureAdminBleTaskDeviceProof |
            bbp2::FeatureAdminBleTaskTypedGrant;
        CHECK((answer.features & mask) == (secure ? mask : 0U));
        std::cout << hex(frame.body) << '\n';
        if (!secure) f.authenticate();
        else {
            f.expectProof = true;
            link.inboundPacketSize = answer.maxBlePacketSize ? answer.maxBlePacketSize : 20;
        }
    }
    std::cout << hex(f.initiator.secureSession().sessionBinding()) << '\n';
    // The explicit bootstrap is outside the warm-operation measurement.
    // Subsequent operations advance the challenge interval only, not 6 s.
    f.typedInitialize();
    unsigned tag;
    while (std::cin >> tag) {
        CHECK(tag >= 3 && tag <= 12);
        const auto body = readAppBytes();
        hw::now += 250;
        const size_t first = link.injectedPackets;
        const auto prepareSequence = f.record;
        f.inject(bbp2::MessageKind::TaskManagement, ByteView(body.data(), body.size()), true);
        const auto reply = f.reply(true, task);
        CHECK(reply.header.sequence == prepareSequence);
        TaskWireOperation operation;
        ByteView challenge;
        CHECK(decodeTaskCarrier(reply.body, operation, challenge) && operation == TaskWireOperation::Challenge);
        TaskManagementChallenge context;
        CHECK(decodeTaskManagementChallenge(challenge, context));
        const auto challengeBody = hex(reply.body);
        const auto grant = f.typedGrant(context, static_cast<TaskGrantOperationTag>(tag));
        const size_t second = link.injectedPackets, challengePackets = hw::packets.size();
        const auto commitSequence = f.record;
        uint8_t envelope[202];
        ByteView commit;
        CHECK(encodeTaskCarrier(TaskWireOperation::Commit, ByteView(grant.data(), grant.size()),
                                MutableByteSpan(envelope, sizeof(envelope)), commit));
        f.inject(bbp2::MessageKind::TaskManagement, commit, true);
        f.result(context); // Also verifies the DeviceKey MAC with synthetic material.
        CHECK(f.decodedFrames.size() == 2);
        std::cout << challengeBody << ' ' << hex(ByteView(grant.data(), grant.size())) << ' ' << hex(commit);
        for (const auto& frame : f.decodedFrames) {
            bbp2::FrameView v;
            CHECK(bbp2::parseFrame(ByteView(frame.data(), frame.size()), v));
            CHECK(v.header.sequence == commitSequence);
            std::cout << ' ' << hex(v.body);
        }
        std::cout << ' ' << unsigned(prepareSequence) << ' ' << unsigned(commitSequence)
                  << ' ' << second - first << ' ' << challengePackets
                  << ' ' << link.injectedPackets - second << ' ' << hw::packets.size() << '\n';
    }
}

// Model a congested ATT20 handoff. Advance the fixture clock per native
// notification, without sleeps, retries, extending leases or changing storage.
static void slowProofHandoff(unsigned ms) {
    TypedFixture f;
    f.negotiate();
    f.typedInitialize();
    const auto challenge = f.createPrepare();
    const auto grant = f.typedGrant(challenge, TaskGrantOperationTag::Create);
    const auto prior = hw::blobs.at("bl_v2_tasks");
    const auto verified = hw::signatureCalls;
    hw::onSendPacket = [ms]() { hw::now += ms; };
    f.taskRequest(TaskWireOperation::Commit, ByteView(grant.data(), grant.size()));
    hw::onSendPacket = nullptr;
    CHECK(hw::signatureCalls == verified + 1 && hw::blobs.at("bl_v2_tasks") != prior);
    if (ms == 50) {
        CHECK(f.result(challenge).tableRevision == 1 && hw::packets.size() == 18);
    } else {
        // The mutation is durable and the result arrived. The remainder of
        // the proof was suppressed at the original 1 s lease. Never replay.
        const auto frame = f.reply(true, static_cast<uint8_t>(bbp2::MessageKind::TaskManagement));
        TaskWireOperation op;
        ByteView raw;
        CHECK(decodeTaskCarrier(frame.body, op, raw) && op == TaskWireOperation::Result);
        CHECK(f.decodedFrames.size() == 1 && hw::packets.size() == 17);
        const int writes = hw::writes;
        f.poll(20);
        CHECK(hw::packets.size() == 17 && hw::writes == writes && hw::signatureCalls == verified + 1);
    }
}
