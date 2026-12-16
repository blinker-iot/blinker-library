#pragma once

#include <BlinkerV2/arduino/ports/esp8266/Esp8266TaskStorage.h>
#include <BlinkerV2/identity/ConfiguredDeviceKeySource.h>
#include <BlinkerV2/identity/DeviceInstanceIdStore.h>
#include <BlinkerV2/provisioning/TaskAuthorityContract.h>
#include <BlinkerV2/provisioning/WifiCredentialStore.h>

namespace continuation {
using namespace blinker;
using Media = Esp8266TaskSnapshotBlobStore;

// These offsets are part of V1's signed layout, not guessed from flash size.
inline bool exactLayout(const Esp8266TaskReferenceLayout& layout) {
    return layout.explicitlyReserved && layout.flashBytes == 0x400000 &&
           layout.slot0 == 0x3f8000 && layout.slot1 == 0x3f9000;
}

template<class Bank>
bool existingNetwork(Bank& bank, const uint8_t (&expected)[16], WifiCredentialProfile& profile) {
    clearWifiCredentialProfile(profile);
    DeviceInstanceId id;
    if (!bank.begin() || !DeviceInstanceIdStore(bank.deviceInstanceBlob()).load(id) ||
        !constantTimeEqual(ByteView(id.bytes, 16), ByteView(expected, 16))) return false;
    WifiCredentialStoreConfig config;
    config.allowPlainFlash = true;
    WifiCredentialStore wifi(bank.wifiSelectorBlob(), bank.wifiSlot0Blob(), bank.wifiSlot1Blob(), config);
    const bool ok = wifi.begin() && wifi.hasActiveProfile() && wifi.load(profile) &&
                    profile.authentication == WifiAuthentication::Wpa2Personal;
    wifi.end();
    if (!ok) clearWifiCredentialProfile(profile);
    return ok;
}

// Pin the independent ownership tenure and derive the root from the actual
// provisioned DeviceKey. Neither the snapshot nor this check grants authority.
inline bool expectedOwner(const uint8_t (&instance)[16], const uint8_t (&scope)[16],
                          StringView deviceKey, TaskAuthorityBinding& expected) {
    expected = TaskAuthorityBinding();
    ConfiguredDeviceKeySource source;
    if (!source.configure(deviceKey)) return false;
    DeviceInstanceId id;
    memcpy(id.bytes, instance, sizeof id.bytes);
    TaskRootSources roots;
    roots.deviceKey = &source;
    memcpy(expected.deviceInstanceId, instance, sizeof instance);
    memcpy(expected.taskScope, scope, sizeof scope);
    return taskAuthorityRootDigest(id, roots, MutableByteSpan(expected.rootDigest, 32)) &&
           expected.valid();
}

// The normal journal deliberately recovers its latest record after a torn
// write. Before handing over an unknown device, also check the inactive sector
// and erased tails. Never allow the first task mutation to erase foreign data.
struct Inspection {
    alignas(4) uint8_t sector[4096];
    TaskSnapshotRecord records[4];
    static uint32_t u32(const uint8_t* p) {
        return uint32_t(p[0]) << 24 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 8 | p[3];
    }
    bool erased(size_t offset) const {
        for (size_t i = offset; i < sizeof sector; ++i) if (sector[i] != 255) return false;
        return true;
    }
    bool read(IEsp8266TaskFlash& flash, uint32_t at, const TaskAuthorityBinding& owner,
              uint32_t& generation) {
        generation = 0;
        if (!flash.read(at, MutableByteSpan(sector, sizeof sector))) return false;
        if (erased(0)) return true;
        generation = u32(sector + 8);
        const uint32_t size = u32(sector + 12);
        if (u32(sector) != 0x42545431 || sector[4] != 1 || sector[5] != (size == 0) ||
            sector[6] || sector[7] || !generation || generation == UINT32_MAX ||
            size > Media::maximumSnapshotSize || !erased(20 + size) ||
            u32(sector + 16 + size) != computeCrc32(ByteView(sector, 16 + size))) return false;
        if (!size) return generation == 1;
        TaskSnapshotHeader header;
        size_t count = 0;
        return generation > 1 && TaskSnapshotCodec::decode(ByteView(sector + 16, size),
            header, records, 4, count) && !header.retired && header.authority == owner;
    }
    ~Inspection() { secureZero(MutableByteSpan(sector, sizeof sector)); }
};

inline bool ownedTasks(IEsp8266TaskFlash& flash, const Esp8266TaskReferenceLayout& layout,
                       const TaskAuthorityBinding& expected) {
    if (!exactLayout(layout) || !expected.valid()) return false;
    std::unique_ptr<Inspection> check(new (std::nothrow) Inspection);
    uint32_t a = 0, b = 0;
    if (!check || !check->read(flash, layout.slot0, expected, a) ||
        !check->read(flash, layout.slot1, expected, b)) return false;
    // Generation 1 is always the explicit admission in slot 0. Subsequent
    // commits alternate. One blank sibling is possible after a full erase.
    if ((a && !(a & 1U)) || (b & 1U) || (!a && !b)) return false;
    return !a || !b || a + 1 == b || b + 1 == a;
}
} // namespace continuation
