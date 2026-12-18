#pragma once

// Included after the button product fixture in the two four-slot test programs.
#include <TaskAuthorityFixture.h>

namespace {
constexpr uint64_t due = 1790035380000ULL;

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
}
