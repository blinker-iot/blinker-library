// The real S3 panel, typed callbacks, Device, Client and BBP2 runtime.
// Only the clock, lifecycle and frame transport are in memory.
struct PilotWire final : IFrameTransport {
    FrameReceiver receiver = nullptr;
    void* context = nullptr;
    TransportState link = TransportState::Stopped;
    bbp2::TelemetryStatusBody status;
    unsigned opened = 0, renewed = 0, expired = 0, closed = 0, samples = 0, errors = 0;
    uint32_t epoch = 0, sampleTime = 0, sampleSequence = 0;
    uint16_t helloSequence = 0;
    uint8_t accept[64] = {};
    ByteView manifest;

    Result start() override { link = TransportState::Online; return Result::success(); }
    void stop() override { link = TransportState::Stopped; }
    TransportState state() const override { return link; }
    void poll(uint32_t) override {}
    TransportCapabilities capabilities() const override {
        TransportCapabilities caps;
        caps.maxFrameSize = 256;
        caps.features = TransportFeatureBinary | TransportFeatureCloud | TransportFeatureAuthenticated;
        return caps;
    }
    void setReceiver(FrameReceiver fn, void* arg) override { receiver = fn; context = arg; }
    Result send(ByteView bytes, const SendTarget&) override {
        bbp2::FrameView frame;
        CHECK(bbp2::parseFrame(bytes, frame));
        const auto kind = bbp2::MessageKind(frame.header.kind);
        if (kind == bbp2::MessageKind::Hello) {
            bbp2::HelloBody hello;
            CHECK(bbp2::decodeHelloBody(frame.body, hello));
            CHECK((hello.features & 0x8c3) == 0x8c3);
            helloSequence = frame.header.sequence;
            bbp2::ManifestAcceptBody cached;
            cached.revision = hello.manifestRevision;
            cached.fingerprint = hello.manifestFingerprint;
            CHECK(bbp2::encodeManifestAcceptBody(cached, MutableByteSpan(accept, sizeof(accept)), manifest));
        } else if (kind == bbp2::MessageKind::TelemetryStatus) {
            CHECK(bbp2::decodeTelemetryStatusBody(frame.body, status));
            CHECK(status.streamId == 0x10203040 && status.effectiveIntervalMillis == 60000);
            if (status.status == bbp2::TelemetryStatusCode::Opened) {
                ++opened;
                epoch = status.streamEpoch;
            } else if (status.status == bbp2::TelemetryStatusCode::Renewed) ++renewed;
            else if (status.status == bbp2::TelemetryStatusCode::Closed) ++closed;
            else ++expired;
        } else if (kind == bbp2::MessageKind::TelemetryData) {
            bbp2::TelemetryDataBody data;
            CHECK(frame.header.flags == bbp2::FlagIdMode);
            CHECK(bbp2::decodeTelemetryDataBody(frame.body, data));
            CHECK(data.streamId == 0x10203040 && data.streamEpoch == epoch);
            cbor::Reader reader(data.values);
            size_t size;
            uint64_t key, seconds;
            double temperature;
            CHECK(reader.readMapSize(size) && size == 2);
            CHECK(reader.readUnsigned(key) && key == 4 && reader.readFloat(temperature));
            CHECK(reader.readUnsigned(key) && key == 8 && reader.readUnsigned(seconds) && reader.finished());
            CHECK(temperature == pilot_panel::sampleTemperature() && seconds == pilot_panel::sampleUptime());
            ++samples;
            sampleTime = data.monotonicMillis;
            sampleSequence = data.sampleSequence;
        } else if (kind == bbp2::MessageKind::Error) ++errors;
        return Result::success();
    }
    void receive(bbp2::MessageKind kind, uint8_t flags, uint16_t seq, ByteView body) {
        uint8_t bytes[256];
        bbp2::FrameHeader header;
        header.kind = uint8_t(kind);
        header.flags = flags;
        header.sequence = seq;
        header.bodyLength = uint16_t(body.size);
        CHECK(body.size + bbp2::kBaseHeaderSize <= sizeof(bytes));
        CHECK(bbp2::encodeHeader(header, MutableByteSpan(bytes, sizeof(bytes))));
        memcpy(bytes + bbp2::kBaseHeaderSize, body.data, body.size);
        RxContext source;
        source.authenticated = source.encrypted = true;
        receiver(context, ByteView(bytes, bbp2::kBaseHeaderSize + body.size), source);
    }
    void negotiate() {
        // Rust server_hello(REQUIRED | TELEMETRY, 4), ACK, cached ManifestAccept.
        const uint8_t hello[] = {0xa6,0,2,1,0x81,2,2,0x19,8,0xc3,3,0x19,2,0,4,0x19,2,0,9,4};
        CHECK(helloSequence && manifest.size);
        receive(bbp2::MessageKind::Hello, bbp2::FlagIsResponse, helloSequence, ByteView(hello, sizeof hello));
        bbp2::AckBody ack;
        ack.acknowledgedSequence = helloSequence;
        uint8_t scratch[16];
        ByteView body;
        CHECK(bbp2::encodeAckBody(ack, MutableByteSpan(scratch, sizeof scratch), body));
        receive(bbp2::MessageKind::Ack, bbp2::FlagIsResponse, 1, body);
        receive(bbp2::MessageKind::ManifestAccept, bbp2::FlagAckRequired, 2, manifest);
        CHECK(!errors);
    }
    template<size_t N> void control(uint16_t seq, const uint8_t (&body)[N]) {
        receive(bbp2::MessageKind::TelemetryControl, bbp2::FlagIdMode, seq, ByteView(body, N));
    }
};

struct PilotLifecycle final : IProductLifecycle, IClock {
    PilotWire wire;
    Client* client = nullptr;
    uint32_t monotonicMillis() const override { return hw::now; }
    bool unixTime(uint64_t&) const override { return false; }
    Result attach(Client& target) override {
        client = &target;
        CHECK(client->setMonotonicClock(this));
        return client->addTransport(wire);
    }
    Result start() override { return client->begin(); }
    void stop() override { client->end(); }
    void poll(uint32_t budget) override { client->poll(budget); }
    ProductLifecycleStatus status() const override { return ProductLifecycleStatus(ProductLifecycleState::Active); }
    ProductCapabilities capabilities() const override { return ProductCapabilities(ProductCapabilityCloudData); }
};

void testPilotPeriodic() {
    const auto schema = panelSchema();
    Device device(schema);
    PilotLifecycle life;
    auto& wire = life.wire;
    Product product(device, life);
    hw::now = 0;
    CHECK(pilot_panel::temperature.onSample(pilot_panel::sampleTemperature));
    CHECK(pilot_panel::uptimeSeconds.onSample(pilot_panel::sampleUptime));
    CHECK(product.begin());
    product.run();
    wire.negotiate();
    // Exact src/protocol/telemetry.rs bodies: stream 0x10203040, lease 30s,
    // interval 60s, field IDs 4 and 8. The first request crosses two renewals.
    const uint8_t open[] = {0xa5,0,0,1,0x1a,0x10,0x20,0x30,0x40,3,0x19,0x75,0x30,4,0x19,0xea,0x60,5,0x82,4,8};
    const uint8_t renew[] = {0xa4,0,1,1,0x1a,0x10,0x20,0x30,0x40,2,1,3,0x19,0x75,0x30};
    const uint8_t close[] = {0xa3,0,2,1,0x1a,0x10,0x20,0x30,0x40,2,2};
    wire.control(3, open);
    CHECK(wire.opened == 1 && wire.epoch == 1 && wire.status.leaseMillis == 30000);
    product.run();
    CHECK(wire.samples == 1 && wire.sampleSequence == 1 && wire.sampleTime == 0);
    hw::now = 21000;
    wire.control(4, renew);
    product.run();
    hw::now = 42000;
    wire.control(5, renew);
    product.run();
    CHECK(wire.renewed == 2 && wire.samples == 1);
    hw::now = 60000;
    product.run();
    CHECK(wire.samples == 2 && wire.sampleSequence == 2 && wire.sampleTime == 60000);
    // The transport can deliver a queued Renew before pollTelemetry notices
    // that the 42s + 30s deadline has passed.
    hw::now = 72000;
    wire.control(6, renew);
    product.run();
    std::cout << "deadline=72000 renewed=" << wire.renewed << " expired=" << wire.expired
              << " samples=" << wire.samples << " errors=" << wire.errors << '\n';
    CHECK(wire.renewed == 2 && wire.expired == 1);
    CHECK(device.telemetryCounters().leasesExpired == 1);
    hw::now = 120000;
    product.run();
    CHECK(wire.samples == 2);
    wire.control(7, open);
    CHECK(wire.opened == 2 && wire.epoch == 2);
    product.run();
    CHECK(wire.samples == 3 && wire.sampleSequence == 1 && wire.sampleTime == 120000);
    wire.control(8, renew); // late packet from epoch 1
    CHECK(wire.renewed == 2);
    wire.control(9, close);
    CHECK(wire.closed == 1);
    hw::now = 180000;
    product.run();
    CHECK(wire.expired == 1 && wire.samples == 3);
    // If a delayed control arrives when the next sample is already due,
    // the old epoch must not publish even one extra sample.
    wire.control(10, open);
    product.run();
    CHECK(wire.epoch == 3 && wire.samples == 4);
    const uint8_t renewThird[] = {0xa4,0,1,1,0x1a,0x10,0x20,0x30,0x40,2,3,3,0x19,0x75,0x30};
    hw::now = 209999;
    wire.control(11, renewThird);
    product.run();
    CHECK(wire.renewed == 3 && wire.status.streamEpoch == 3);
    hw::now = 240000; // one millisecond late
    wire.control(12, renewThird);
    product.run();
    CHECK(wire.renewed == 3 && wire.expired == 2 && wire.samples == 4);
    CHECK(device.telemetryCounters().leasesExpired == 2);
    CHECK(device.telemetryCounters().samplesSent == 4);
    product.end();
}
