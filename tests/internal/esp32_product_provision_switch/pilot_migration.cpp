// One real product lifecycle from the manual WiFi store to native provisioning,
// DirectSecure and typed Tasks4. HAL, radio, time and signature primitive are
// synthetic. No preloaded access root, task snapshot or server connection.
#define BLINKER_TEST_PILOT_MIGRATION 1
#define BLINKER_V2_WIFI_PROV_POP "synthetic-pilot-only"
#include "network_maintenance_secure.cpp"
#include "../esp32_normal_ble_tasks_list/runner.cpp"
#include <BlinkerWiFiBLE.h>
#include <BlinkerV2/model/Manifest.h>
#include "../../arduino/S3DualTasksPilot/PilotPanel.h"

namespace {
std::string panelHex(ByteView bytes) {
    const char* hex = "0123456789abcdef";
    std::string value;
    for (size_t i = 0; i < bytes.size; ++i) {
        value += hex[bytes.data[i] >> 4];
        value += hex[bytes.data[i] & 15];
    }
    return value;
}

auto panelSchema() {
    using namespace pilot_panel;
    return makeDeviceSchema(power, level, count, temperature, preciseValue,
                            statusText, refresh, uptimeSeconds
#if defined(BLINKER_INTERNAL_S3_PILOT_DISPLAY_MODE)
                            , displayMode, displayLine
#endif
                            );
}

#include "pilot_periodic.h"

void checkPanelManifest(bool exportPages = false) {
    using namespace pilot_panel;
    const auto schema = panelSchema();
    EndpointRegistry registry(schema.endpointTable());
    CHECK(registry.seal());
    uint8_t hash[kSha256Size] = {};
    CHECK(computeManifestFingerprint(1U, registry, MutableByteSpan(hash, sizeof(hash))));
    const auto digest = panelHex(ByteView(hash, sizeof(hash)));
    std::cout << "pilot manifest " << registry.size() << " " << digest << '\n';
    // Measured on the eight-field pilot before adding the optional selector.
    const std::string original = "8c0ebbb94e7fca268bb5216588a149c7eaeca57ef3da1277888b56746a0b233d";
#if defined(BLINKER_INTERNAL_S3_PILOT_DISPLAY_MODE)
    CHECK(digest != original && registry.size() == 10);
    CHECK(digest == "3e0eacfca7adb56e91af489b136de646b46a3fbad3aae6472aba3633a880408c");
    CHECK(registry.at(8) == &displayModeSpec.field() && registry.at(9) == &displayLineSpec.field());
    for (size_t i = 0; i <= displayChoiceCount; ++i) {
        const auto choice = i < displayChoiceCount ? displayChoices[i] : StringView("bogus!");
        uint8_t buffer[16];
        cbor::Writer writer(MutableByteSpan(buffer, sizeof(buffer)));
        CHECK(writer.writeText(choice));
        CHECK(validateEndpointValue(displayModeSpec.field(), writer.view(), cbor::Type::Text,
                                    AccessWrite).ok() == (i < displayChoiceCount));
        CHECK(!validateEndpointValue(displayLineSpec.field(), writer.view(), cbor::Type::Text, AccessWrite));
    }
#else
    CHECK(registry.size() == 8 && digest == original);
#endif
    uint16_t cursor = 0;
    while (cursor < registry.size()) {
        uint8_t bytes[192];
        ByteView encoded;
        uint16_t next = 0;
        CHECK(encodeManifestPage(1U, registry, ByteView(hash, sizeof(hash)), cursor,
                                 MutableByteSpan(bytes, sizeof(bytes)), encoded, next));
        ManifestPageView page;
        CHECK(decodeManifestPage(encoded, page));
        CHECK(next > cursor && next == page.nextCursor && page.totalFields == registry.size());
        if (exportPages) std::cout << "page " << panelHex(encoded) << '\n';
        cursor = next;
    }
}

#if defined(BLINKER_INTERNAL_S3_PILOT_DISPLAY_MODE)
void checkDisplay(size_t choice, const char* line) {
    using namespace pilot_panel;
    StringView text;
    CHECK(displayMode.current(text) && text.size == displayChoices[choice].size &&
          !memcmp(text.data, displayChoices[choice].data, text.size));
    CHECK(displayLine.current(text) && std::string(text.data, text.size) == line);
}
#endif

void testPanel() {
    // Run the actual sketch's field registration and reports in a fresh process.
    namespace panel = pilot_panel;
    checkPanelManifest();
    seed();
    CHECK(panel::begin());
    for (int i = 0; i < 6; ++i) Blinker.run();
    CHECK(esp32WifiBleProduct().extension().taskServiceReady());
    CHECK(!Blinker.status().cloudReady);
    bool power = true;
    int32_t level = 0;
    uint32_t count = 0;
    float temperature = 0;
    double precise = 0;
    StringView text;
    CHECK(panel::power.current(power) && !power);
    CHECK(panel::level.current(level) && level == 100);
    CHECK(panel::statusText.current(text) && std::string(text.data, text.size) == "ready");
#if defined(BLINKER_INTERNAL_S3_PILOT_DISPLAY_MODE)
    checkDisplay(0, "100% / #0");
    std::string input(panel::displayChoices[1].data, panel::displayChoices[1].size);
    CHECK(panel::onDisplayMode(StringView(input.data(), input.size())));
    input.assign(input.size(), 'X');
    CHECK(!panel::onDisplayMode(StringView(input.data(), input.size())));
    checkDisplay(1, "100%");
#endif
    // No manual snapshot here. The first local read can precede cloud login.
    CHECK(panel::temperature.current(temperature) && temperature == panel::sampleTemperature());
    CHECK(panel::count.current(count) && count == 0);
    const auto first = temperature;
    hw::now = 4999;
    panel::poll(hw::now, false);
    CHECK(panel::temperature.current(temperature) && temperature == first);
    hw::now = 5000;
    // Blinker.run() can service a sample before the sketch's next poll().
    CHECK(panel::sampleTemperature() != first);
    panel::poll(hw::now, false);
    CHECK(panel::temperature.current(temperature) && temperature == panel::sampleTemperature());
    CHECK(panel::count.current(count) && count == 0);
    panel::onPower(true);
    panel::onLevel(73);
#if defined(BLINKER_INTERNAL_S3_PILOT_DISPLAY_MODE)
    checkDisplay(1, "73%");
    CHECK(panel::onDisplayMode(panel::displayChoices[2]));
    checkDisplay(2, "#0");
#endif
    std::string message(48, 'X');
    panel::onStatus(StringView(message.data(), message.size()));
    message.clear();
    hw::now = 10000;
    panel::poll(hw::now, false);
    CHECK(panel::temperature.current(temperature) && temperature == panel::sampleTemperature());
    CHECK(panel::count.current(count) && count == 0);
    hw::now = UINT32_MAX - 95;
    panel::poll(hw::now, true);
    CHECK(panel::count.current(count) && count == 1);
    CHECK(panel::temperature.current(temperature) && temperature == panel::sampleTemperature());
    CHECK(panel::preciseValue.current(precise) && precise > 3.141592653589793);
    CHECK(panel::statusText.current(text) && std::string(text.data, text.size) == std::string(48, 'X'));
    CHECK(panel::power.current(power) && power);
    CHECK(panel::level.current(level) && level == 73);
    hw::now = 4903;
    panel::poll(hw::now, true);
    CHECK(panel::count.current(count) && count == 1);
    hw::now = 4904;
    panel::poll(hw::now, true);
    CHECK(panel::count.current(count) && count == 2);
    panel::onRefresh();
    CHECK(panel::count.current(count) && count == 3);
#if defined(BLINKER_INTERNAL_S3_PILOT_DISPLAY_MODE)
    checkDisplay(2, "#3");
    CHECK(panel::onDisplayMode(panel::displayChoices[0]));
    checkDisplay(0, "73% / #3");
#endif
    panel::onStatus(StringView(""));
    hw::now = 4905;
    panel::poll(hw::now, false);
    hw::now = 9904;
    panel::poll(hw::now, false);
    CHECK(panel::count.current(count) && count == 3);
    CHECK(panel::power.current(power) && power);
    CHECK(panel::temperature.current(temperature) && temperature == panel::sampleTemperature());
    hw::now = 9905;
    panel::poll(hw::now, true);
    CHECK(panel::count.current(count) && count == 4);
    CHECK(panel::statusText.current(text) && text.size == 0);
    CHECK(panel::power.current(power) && power);
#if defined(BLINKER_INTERNAL_S3_PILOT_DISPLAY_MODE)
    checkDisplay(0, "73% / #4");
    panel::onLevel(100);
    panel::currentCount = UINT32_MAX;
    const std::string full(48, 'Y');
    panel::onStatus(StringView(full.data(), full.size()));
    CHECK(panel::snapshot());
    checkDisplay(0, "100% / #4294967295");
    CHECK(panel::statusText.current(text) && std::string(text.data, text.size) == full);
    CHECK(panel::power.current(power) && power);
    CHECK(esp32WifiBleProduct().extension().taskServiceReady());
#endif
    Blinker.end();
}

constexpr char ssid[] = "fixture-lab";
constexpr char password[] = "fixture-network";

std::string testKey() {
    // Same synthetic bytes expected by the existing result/proof verifier.
    DeviceKey deviceKey;
    for (size_t i = 0; i < sizeof(deviceKey.bytes); ++i) deviceKey.bytes[i] = uint8_t(i + 1);
    char buf[kDeviceKeyTextSize + 1];
    StringView text;
    CHECK(encodeDeviceKey(deviceKey, MutableCharSpan(buf, sizeof(buf)), text));
    return std::string(text.data, text.size);
}

void manualBoot() {
    CHECK(hw::blobs.empty());
    PropertySpec<bool> spec{"power", readWrite()};
    Property<bool> power{spec};
    DeviceSchema<Property<bool>> schema{power};
    Device device{schema};
    DeviceKeyWifiProduct<Esp32WifiNetworkPlatform> manual;
    const auto key = testKey();
    CHECK(manual.configure(StringView(ssid), StringView(password), StringView(key.data(), key.size())));
    CHECK(power.onWrite(+[](bool){}));
    Product product{device, manual.lifecycle()};
    CHECK(product.begin());
    for (int i = 0; i < 6; ++i) product.run();
    CHECK(product.status().networkReady);
    product.end();
    CHECK(!hw::manager && !hw::direct);
    CHECK(hw::blobs.size() == 3 && hw::blobs.count("instance") &&
          hw::blobs.count("selector") && hw::blobs.count("wifi0"));
    Esp32NvsAtomicBlobStore selector{{"selector"}}, first{{"wifi0"}}, second{{"wifi1"}};
    WifiCredentialStore store(selector, first, second);
    WifiCredentialProfile confirmed;
    CHECK(store.begin() && store.load(confirmed) && confirmed.confirmed());
    CHECK(confirmed.ssidLength == sizeof(ssid)-1 && !memcmp(confirmed.ssid, ssid, sizeof(ssid)-1));
    CHECK(confirmed.credentialLength == sizeof(password)-1 &&
          !memcmp(confirmed.credential, password, sizeof(password)-1));
}

Bytes configExchange(const Bytes& request) {
    auto endpoint = hw::endpoints.at("blinker-config");
    uint8_t* result = nullptr;
    ssize_t size = 0;
    CHECK(ProvisioningNativeSessions::instance().request([&] {
        CHECK(hooks.decrypt((void*)0x1234, activeSession, nullptr, 0, nullptr, nullptr) == ESP_OK);
        CHECK(endpoint.first(activeSession, request.data(), request.size(),
                             &result, &size, endpoint.second) == ESP_OK);
    }));
    CHECK(result && size >= 3 && size <= 24);
    Bytes response(result, result + size);
    free(result);
    return response;
}

void getInfo(bool installed) {
    Esp32NvsAtomicBlobStore store{{"instance"}};
    DeviceInstanceId id;
    CHECK(DeviceInstanceIdStore(store).load(id));
    const auto reply = configExchange({2, 1});
    CHECK(reply.size() == 24 && reply[0] == 2 && reply[1] == 1 && reply[2] == 0);
    CHECK(reply[3] == (installed ? 7 : 2));
    CHECK(!memcmp(reply.data() + 4, id.bytes, sizeof(id.bytes)));
    CHECK(!reply[20] && !reply[21] && !reply[22] && reply[23] == (installed ? 1 : 0));
}

void bootstrap() {
    const auto key = testKey();
    Bytes request{2, 3};
    request.insert(request.end(), key.begin(), key.end());
    const auto admin = credential();
    request.insert(request.end(), {0, 0, 0, 1});
    request.insert(request.end(), admin.controllerId, admin.controllerId + sizeof(admin.controllerId));
    request.insert(request.end(), {0, 0, 0, 1});
    request.insert(request.end(), admin.secret, admin.secret + sizeof(admin.secret));
    CHECK(request.size() == kDeviceKeyProvisioningBootstrapRequestSize);
    const auto before = hw::writes;
    CHECK(configExchange(request) == Bytes({2, 3, 0}));
    CHECK(hw::writes == before + 1 && hw::blobs.count("bl_v2_access"));
    CHECK(!hw::blobs.count("bl_v2_tasks"));
}

void finishProvisioning(ListFixture& f, bool withWifi) {
    if (withWifi) {
        wifi_sta_config_t config{};
        memcpy(config.ssid, ssid, sizeof(ssid));
        memcpy(config.password, password, sizeof(password));
        hw::emit(NETWORK_PROV_WIFI_CRED_RECV, &config);
        hw::emit(NETWORK_PROV_WIFI_CRED_SUCCESS);
    }
    CHECK(hooks.close_transport_session((void*)0x1234, activeSession) == ESP_OK);
    hw::emit(NETWORK_PROV_END);
    hw::emit(NETWORK_PROV_DEINIT);
    f.poll(6);
    CHECK(!hw::manager && !hw::overlaps);
}

// Only the second row is enabled in the interrupted scenario. Observe the
// actual persisted record even during the software property's write callback.
constexpr uint32_t countdownMs = 3000;
unsigned powerCalls = 0;
void checkCountdown(uint32_t revision, uint32_t sequence, TaskProgress progress) {
    const auto& bytes = hw::blobs.at("bl_v2_tasks");
    TaskSnapshotHeader header;
    TaskSnapshotRecord rows[4];
    size_t count = 0;
    CHECK(TaskSnapshotCodec::decode(ByteView(bytes.data(), bytes.size()), header, rows, 4, count));
    CHECK(count == 4 && header.tableRevision == revision);
    for (size_t i = 0; i < count; ++i) {
        const auto& row = rows[i];
        CHECK(row.taskId == i + 1 && row.definitionRevision == 1 && row.enabled == (i == 1));
        CHECK(row.startSequence == (i == 1 ? sequence : 0));
        CHECK(row.progress == (i == 1 ? progress : TaskProgress::None));
    }
}

void observePower(bool value) {
    ++powerCalls;
    CHECK(value && powerCalls == 1);
    checkCountdown(6, 2, TaskProgress::Claimed);
}

void startCountdown(ListFixture& f, uint32_t revision) {
    TaskMutation m;
    m.kind = TaskMutationKind::Start;
    m.taskId = 2;
    m.expectedRevision = revision;
    m.requestId[0] = uint8_t(2 + revision);
    uint8_t buf[kTaskMutationPrepareMaxSize];
    ByteView body;
    CHECK(encodeTaskMutationPrepare(m, MutableByteSpan(buf, sizeof(buf)), body));
    const auto challenge = f.prepare(TaskWireOperation::Mutation, body);
    const auto result = f.commitTyped(challenge, TaskGrantOperationTag::Start, revision);
    CHECK(result.kind == TaskManagementResultKind::Mutation && !result.mutation.replayed);
    CHECK(result.count == 4 && result.tableRevision == revision + 1 && result.mutation.taskId == 2);
}

void fillTasks(ListFixture& f, bool arm) {
    CHECK(f.native.extension().taskServiceReady() && !hw::blobs.count("bl_v2_tasks"));
    f.negotiate();
    hw::now += 60000;
    const auto init = f.commitTyped(f.initializePrepare(), TaskGrantOperationTag::Init);
    CHECK(init.kind == TaskManagementResultKind::Authority && !init.count && !init.tableRevision);
    CHECK(hw::blobs.count("bl_v2_tasks"));
    for (uint32_t revision = 0; revision < 4; ++revision) {
        hw::now += 6000;
        TaskMutation m;
        m.requestId[0] = uint8_t(2 + revision);
        m.expectedRevision = revision;
        m.definition.enabled = arm && revision == 1;
        m.definition.timing.durationMillis = m.definition.enabled ? countdownMs : 1800000 + revision;
        m.definition.keyLength = 5;
        memcpy(m.definition.key, "power", 5);
        m.definition.valueLength = 1;
        m.definition.value[0] = revision % 2 ? 0xf5 : 0xf4;
        uint8_t buf[kTaskMutationPrepareMaxSize];
        ByteView body;
        CHECK(encodeTaskMutationPrepare(m, MutableByteSpan(buf, sizeof(buf)), body));
        auto c = f.prepare(TaskWireOperation::Mutation, body);
        auto r = f.commitTyped(c, TaskGrantOperationTag::Create, revision);
        CHECK(r.kind == TaskManagementResultKind::Mutation && !r.mutation.replayed);
        CHECK(r.count == revision + 1 && r.tableRevision == revision + 1 && r.mutation.taskId == revision + 1);
    }
    CHECK(f.verifiedMacPairs == 5);
    if (arm) {
        hw::now += 6000;
        startCountdown(f, 4);
        checkCountdown(5, 1, TaskProgress::CountdownArmed);
        CHECK(f.verifiedMacPairs == 6 && powerCalls == 0);
    }
}

void readRows(ListFixture& fresh, uint32_t revision, uint32_t sequence, TaskProgress progress) {
    const auto before = hw::blobs;
    const auto writes = hw::writes;
    TaskReadPrepare query;
    query.list = true;
    hw::now += 6000;
    size_t offset = 0;
    while (offset < 4) {
        query.index = uint32_t(offset);
        hw::now += 300;
        auto challenge = fresh.readPrepare(query);
        auto result = fresh.commitTyped(challenge, TaskGrantOperationTag::List);
        CHECK(result.kind == TaskManagementResultKind::List && result.count == 4 && result.tableRevision == revision);
        if (!offset) memcpy(query.snapshotId, challenge.nonce, sizeof(query.snapshotId));
        CHECK(!memcmp(result.list.snapshotId, query.snapshotId, sizeof(query.snapshotId)));
        CHECK(result.list.offset == offset);
        query.expectedRevision = result.tableRevision;
        cbor::Reader reader(ByteView(result.list.records, result.list.recordsLength));
        size_t count = 0;
        CHECK(reader.readArraySize(count) && count && offset + count <= 4);
        for (size_t i = 0; i < count; ++i, ++offset) {
            TaskSnapshotRecord record;
            CHECK(taskListRecordAt(result.list, i, record));
            const bool enabled = sequence != 0 && offset == 1;
            CHECK(record.taskId == offset + 1 && record.enabled == enabled && record.definitionRevision == 1);
            CHECK(record.startSequence == (enabled ? sequence : 0));
            CHECK(record.progress == (enabled ? progress : TaskProgress::None));
            CHECK(record.timing.durationMillis == (enabled ? countdownMs : 1800000 + offset));
            CHECK(record.keyLength == 5 && !memcmp(record.key, "power", 5));
            CHECK(record.valueLength == 1 && record.value[0] == (offset % 2 ? 0xf5 : 0xf4));
        }
    }
    CHECK(hw::blobs == before && hw::writes == writes && !hw::clears);
}

void checkRestored() {
    const auto before = hw::blobs;
    const auto writes = hw::writes, starts = hw::starts;
    ListFixture fresh;
    CHECK(hw::starts == starts && !hw::manager && hw::direct && fresh.native.extension().taskServiceReady());
    fresh.negotiate();
    readRows(fresh, 4, 0, TaskProgress::None);
    CHECK(hw::blobs == before && hw::writes == writes && !hw::clears);
}

void checkInterrupted() {
    checkCountdown(5, 1, TaskProgress::CountdownArmed);
    const auto before = hw::blobs;
    const auto writes = hw::writes, starts = hw::starts;
    ListFixture fresh(true);
    CHECK(fresh.power.onWrite(observePower));
    fresh.poll(4);
    const auto joinFailures = hw::wifiJoinFailures;
    if (hw::wifiUnavailable) CHECK(joinFailures && !fresh.product.status().networkReady);
    // The product cannot acknowledge a healthy task service before the first
    // cold-boot write credit durably records the interrupted countdown.
    hw::now += 5999;
    fresh.poll(2);
    CHECK(!fresh.native.extension().taskServiceReady() && !powerCalls);
    CHECK(hw::writes == writes && hw::blobs == before);
    ++hw::now;
    fresh.poll(3);
    CHECK(fresh.native.extension().taskServiceReady() && !powerCalls);
    CHECK(hw::starts == starts && !hw::manager && hw::direct && hw::writes == writes + 1);
    checkCountdown(5, 1, TaskProgress::Interrupted);
    fresh.connectDirect();
    fresh.negotiate();
    readRows(fresh, 5, 1, TaskProgress::Interrupted);
    if (hw::wifiUnavailable) {
        CHECK(hw::wifiJoinFailures > joinFailures && !fresh.product.status().networkReady);
    }
    // Let the original start cooldown and the write budget replenish. Merely
    // waiting, reading and reconnecting must not resume the old countdown.
    hw::now += 30000;
    fresh.poll(3);
    CHECK(!powerCalls && hw::writes == writes + 1);
    startCountdown(fresh, 5);
    if (hw::wifiUnavailable) CHECK(!fresh.product.status().networkReady && hw::direct);
    checkCountdown(6, 2, TaskProgress::CountdownArmed);
    hw::now += countdownMs - 1;
    fresh.poll(2);
    CHECK(!powerCalls && hw::writes == writes + 2);
    ++hw::now;
    fresh.poll(3);
    CHECK(powerCalls == 1 && hw::writes == writes + 4);
    checkCountdown(6, 2, TaskProgress::Completed);
    readRows(fresh, 6, 2, TaskProgress::Completed);
    if (hw::wifiUnavailable) {
        CHECK(!fresh.product.status().networkReady && hw::direct && !hw::manager && hw::starts == starts);
    }
    CHECK(powerCalls == 1 && hw::writes == writes + 4 && hw::blobs.size() == before.size());
    for (const auto& item : before)
        if (item.first != "bl_v2_tasks") CHECK(hw::blobs.at(item.first) == item.second);
}

void migrate(const std::string& scenario) {
    const bool interrupted = scenario == "roundtrip-interrupted" || scenario == "roundtrip-wifi-unavailable";
    manualBoot();
    const auto original = hw::blobs;
    const auto writes = hw::writes;
    Esp32NvsAtomicBlobStore store{{"instance"}};
    DeviceInstanceId id;
    CHECK(DeviceInstanceIdStore(store).load(id));
    std::string service = "BLINKER_";
    const char* hexDigits = "0123456789ABCDEF";
    for (size_t i = 0; i < 6; ++i) {
        service += hexDigits[id.bytes[i] >> 4];
        service += hexDigits[id.bytes[i] & 15];
    }
    hw::onProvisioningStart = [service](int security, const char* pop, const char* name, const char* key) {
        CHECK(security == NETWORK_PROV_SECURITY_1 && pop && !strcmp(pop, BLINKER_V2_WIFI_PROV_POP));
        CHECK(name && name == service && !key);
    };
    {
        ListFixture f(true);
        if (interrupted) CHECK(f.power.onWrite(observePower));
        f.poll(4);
        CHECK(hw::manager && !hw::direct && hw::schemes == std::vector<int>({0}));
        CHECK(!f.native.extension().taskServiceReady());
        openSession();
        getInfo(false);
        if (scenario == "softap") {
            const auto denied = requestBody(1, 1, 9);
            CHECK(nativeExchange(denied) == Bytes({1, 0x80}));
            f.poll();
            CHECK(nativeExchange(collectFor(denied)) ==
                  Bytes({1, 0xff, uint8_t(ErrorCode::AuthenticationRequired)}));
        }
        CHECK(hw::starts == 1 && hw::blobs == original && hw::writes == writes);
        if (scenario == "wifi-only") {
            const auto key = testKey();
            Bytes install{2, 2};
            install.insert(install.end(), key.begin(), key.end());
            CHECK(configExchange(install) == Bytes({2, 2, 8}));
            finishProvisioning(f, true);
            CHECK(!hw::direct && f.product.status().state == ProductLifecycleState::Fault);
            CHECK(hw::blobs == original && hw::writes == writes);
            return;
        }
        bootstrap();
        if (scenario == "softap" || scenario == "softap-no-info" || scenario == "softap-reconnect" || interrupted) {
            getInfo(true);
            CHECK(nativeStep(f, requestBody(1, 1, 10))[2] == 1);
            f.poll(6);
            CHECK(hw::schemes == std::vector<int>({0, 1}) && !hw::direct && hw::manager);
            reconnect();
            if (scenario != "softap-no-info") getInfo(true);
            if (interrupted) {
                CHECK(nativeStep(f, requestBody(2, 1, 10))[2] == 3);
                CHECK(nativeStep(f, requestBody(1, 0, 12))[2] == 1);
                f.poll(6);
                CHECK(hw::schemes == std::vector<int>({0, 1, 0}) && hw::manager && !hw::direct);
                CHECK(!f.native.extension().taskServiceReady());
                reconnect();
                getInfo(true);
                CHECK(nativeStep(f, requestBody(2, 0, 12))[2] == 3);
                CHECK(hw::writes == writes + 1 && !hw::blobs.count("bl_v2_tasks"));
            }
            if (scenario == "softap-reconnect") {
                // The first route disappears after a status challenge.
                // Reconnect, read the same identity and query the original
                // operation, without another switch or any intervening poll.
                auto query = requestBody(2, 1, 10);
                CHECK(nativeExchange(query) == Bytes({1, 0x80}));
                f.poll();
                CHECK(nativeExchange(collectFor(query)).size() == 82);
                reconnect();
                getInfo(true);
                query[44] ^= 1;
                CHECK(nativeStep(f, query)[2] == 3);
                CHECK(hw::schemes == std::vector<int>({0, 1}) && hw::manager && !hw::direct);
            }
        }
        finishProvisioning(f, scenario != "bootstrap-only");
        CHECK(hw::writes == writes + 1 && !hw::clears);
        for (const auto& item : original) CHECK(hw::blobs.at(item.first) == item.second);
        if (scenario == "bootstrap-only" || scenario == "softap-no-info") {
            CHECK(!hw::direct && f.product.status().state == ProductLifecycleState::Fault);
        } else {
            CHECK(hw::direct && f.product.status().networkReady);
            f.connectDirect();
            fillTasks(f, interrupted);
        }
    }
    CHECK(!hw::manager && !hw::direct && !hw::overlaps);
}

// The task target is deliberately process-global. Cross a process boundary
// for a new cold boot. Only pass synthetic HAL storage through CMake's pipe.
void saveStore() {
    CHECK(!hw::blobs.empty());
    for (const auto& item : hw::blobs) {
        std::cout << item.first << ' ' << item.second.size();
        for (const auto byte : item.second) std::cout << ' ' << unsigned(byte);
        std::cout << '\n';
    }
    std::cout << "END\n";
}

void resume(const std::string& scenario) {
    std::string key;
    while (std::cin >> key && key != "END") {
        CHECK(key == "instance" || key == "selector" || key == "wifi0" ||
              key == "bl_v2_access" || key == "bl_v2_tasks");
        size_t size = 0;
        CHECK((std::cin >> size) && size > 0 && size <= 4096 && !hw::blobs.count(key));
        auto& data = hw::blobs[key];
        for (size_t i = 0; i < size; ++i) {
            unsigned byte = 0;
            CHECK((std::cin >> byte) && byte < 256);
            data.push_back(uint8_t(byte));
        }
    }
    CHECK(key == "END" && hw::blobs.count("instance") && hw::blobs.count("wifi0") &&
          hw::blobs.count("selector") && !hw::writes && !hw::clears);
    if (scenario == "wifi-only") {
        CHECK(hw::blobs.size() == 3);
        ListFixture fresh(true);
        fresh.poll(4);
        CHECK(!hw::direct && hw::manager && hw::schemes == std::vector<int>({0}));
        CHECK(!hw::writes && !hw::blobs.count("bl_v2_access"));
    } else if (scenario == "bootstrap-only" || scenario == "softap-no-info") {
        // A new boot can use an already durable root and retained network,
        // even though the incomplete provisioning window itself failed.
        const int starts = hw::starts;
        ListFixture fresh;
        fresh.negotiate();
        CHECK(hw::direct && !hw::manager && hw::starts == starts);
        CHECK(fresh.native.extension().taskServiceReady() && !hw::blobs.count("bl_v2_tasks"));
    } else if (scenario == "roundtrip-interrupted") {
        checkInterrupted();
    } else if (scenario == "roundtrip-wifi-unavailable") {
        // Already provisioned dual product. Only the AP disappears, before
        // product startup. Keep both installed roots and the confirmed profile.
        unsigned cloudDials = 0;
        struct ResetOffline {
            ~ResetOffline() { hw::onCloudConnect = nullptr; hw::wifiUnavailable = false; }
        } resetOffline;
        hw::wifiUnavailable = true;
        hw::onCloudConnect = [&cloudDials] { ++cloudDials; };
        checkInterrupted();
        CHECK(!cloudDials);
    } else {
        CHECK(scenario == "ble" || scenario == "softap" || scenario == "softap-reconnect");
        checkRestored();
    }
}

} // namespace

int main(int argc, char** argv) {
    try {
        CHECK(argc == 3);
        if (std::string(argv[1]) == "panel" && std::string(argv[2]) == "periodic") {
            testPilotPeriodic();
            return 0;
        }
        if (std::string(argv[1]) == "panel" && std::string(argv[2]) == "manifest") {
            checkPanelManifest(true);
            return 0;
        }
        if (std::string(argv[1]) == "panel" && std::string(argv[2]) == "readings") {
            testPanel();
            return 0;
        }
        if (std::string(argv[1]) == "migrate") {
            migrate(argv[2]);
            CHECK(!hw::overlaps && !hw::clears);
            saveStore();
            return 0;
        }
        CHECK(std::string(argv[1]) == "resume");
        resume(argv[2]);
        CHECK(!hw::overlaps && !hw::clears);
        std::cout << "S3 pilot host " << argv[2] << " PASS\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << "\n";
        return 1;
    }
}
