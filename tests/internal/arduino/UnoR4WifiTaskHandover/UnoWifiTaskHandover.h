#pragma once
// Shared host/ARM test graph. One bank, no BLE, cloud, enrollment or grants.
#include <BlinkerV2/arduino/ports/uno_r4/UnoR4TaskStorage.h>
#include <BlinkerV2/provisioning/UnoWifiProfileStartup.h>
#include <BlinkerV2/provisioning/UnoWifiProvisioningApplication.h>
#include <BlinkerV2/runtime/TaskEngine.h>

namespace uno_handover {
using namespace blinker;

class Graph : private IUnoWifiSetupAdmission {
    static WifiCredentialStoreConfig storageConfig() {
        WifiCredentialStoreConfig value;
        value.allowPlainFlash = true;
        return value;
    }
    static TaskWritePolicy policy() {
        TaskWritePolicy p;
        p.windowMillis = 60000;
        p.writesPerWindow = 10;
        p.minimumStartMillis = 30000;
        p.maximumCommitMillis = 1000;
        return p;
    }
    // The caller owns the physical/transport gate. Exercise the profile and
    // modem checks that must still hold at the time of the queued write.
    uint32_t physicalOpenedAt() const { return openedAt; }
    Result validate(UnoWifiPurpose purpose) override {
        if (!window || clock_.monotonicMillis() - openedAt >= 60000U ||
            purpose != expected || renesasUnoModemOwner().quarantined())
            return Result::failure(ErrorCode::StateConflict);
        if (purpose == UnoWifiPurpose::EmptyNetwork) return wifi.verifyInitialNetworkEmpty();
        WifiCredentialProfile current;
        Result r = wifi.load(current);
        clearWifiCredentialProfile(current);
        return r;
    }
    IClock& clock_;
public:
    RenesasUnoPreferencesBlobBank bank;
    DeviceInstanceId id;
    DeviceAccessStore access;
    WifiCredentialStore wifi;
    RenesasUnoTaskSnapshotBlobStore<4> blob;
    uint8_t scratch[RenesasUnoTaskSnapshotBlobStore<4>::maximumSnapshotSize];
    TaskSnapshotStore snapshots;
    TaskSnapshotRecord records[4];
    TaskRuntimeSlot slots[4];
    TaskEngine tasks;
    UnoWifiProvisioningApplication app;
    UnoWifiPurpose expected = UnoWifiPurpose::EmptyNetwork;
    bool window = false;
    uint32_t openedAt = 0;

    Graph(IRandom& random, IClock& clock, ITaskEnvironment& environment, ITaskTarget& target)
        : clock_(clock), bank(RenesasUnoStorageConfig::product()), access(bank.deviceAccessBlob()),
          wifi(bank.wifiSelectorBlob(), bank.wifiSlot0Blob(), bank.wifiSlot1Blob(), storageConfig()),
          blob(bank), snapshots(blob, MutableByteSpan(scratch, sizeof scratch)),
          tasks(snapshots, environment, target, records, slots, 4, policy()),
          app(id, random, clock, access, wifi, *this) {}
    ~Graph() {
        app.endSession();
        wifi.end();
        bank.end();
    }
    // Mirror DeviceKeyWifiStack::open and BleProduct::initialize. Unlike the
    // existing-only recovery probe, these paths can actually create an ID.
    Result openProduct(IRandom& random, bool wifiProduct = true) {
        Result r = bank.begin();
        if (r && wifiProduct) r = wifi.begin();
        if (r) r = DeviceInstanceIdStore(bank.deviceInstanceBlob()).loadOrCreate(random, id);
        return r;
    }
    Result openExisting() {
        Result r = bank.begin();
        if (r) r = DeviceInstanceIdStore(bank.deviceInstanceBlob()).load(id);
        if (r) r = wifi.begin();
        return r;
    }
    Result coldStart(const WifiNetworkConfig& fallback) {
        Result r = openExisting();
        if (r) r = prepareUnoWifiStoredProfile(wifi, fallback);
        if (r) r = tasks.begin();
        return r;
    }
};
} // namespace uno_handover
