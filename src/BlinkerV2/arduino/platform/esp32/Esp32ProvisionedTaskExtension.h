#ifndef BLINKER_ESP32_PROVISIONED_TASK_EXTENSION_H
#define BLINKER_ESP32_PROVISIONED_TASK_EXTENSION_H

#include "Esp32WiFiTaskExtension.h"
#include "../../../runtime/TaskRootOwnerGate.h"
#include "../../../identity/DeviceAccessStore.h"
// Provisioning maintenance uses the same current-admin snapshot even when
// the separate BLE task commands are compiled out.
#if BLINKER_ENABLE_ADMIN_BLE_TASK_MANAGEMENT || (defined(BLINKER_INTERNAL_PROVISION_MODE_MAINTENANCE) && BLINKER_INTERNAL_PROVISION_MODE_MAINTENANCE)
#define BLINKER_ESP32_NEEDS_ADMIN_SNAPSHOT 1
#include "../../../runtime/AdminBlePeerBinding.h"
#else
#define BLINKER_ESP32_NEEDS_ADMIN_SNAPSHOT 0
#endif

namespace blinker {
namespace integration {
namespace official_detail {

// Internal SoftAP/P256 four-slot composition. One original task graph and
// Cloud carrier; fixed BOTH roots, never inferred from an incoming request.
template <typename Stack, size_t Capacity>
class Esp32ProvisionedTaskExtension final :
    public WifiTaskExtension<Stack, Esp32WifiTaskPort<Capacity>, BorrowedTaskProductOwner>,
    public ITaskProductOwner,
    public IDeviceAccessChangeObserver,
    public IInitialCloudKeyInstaller {
    typedef WifiTaskExtension<Stack, Esp32WifiTaskPort<Capacity>, BorrowedTaskProductOwner> Base;
public:
    enum : bool { guardedRoots = true };
    Esp32ProvisionedTaskExtension(Stack& stack, IProductLifecycle& product)
        : Base(stack, product, BorrowedTaskProductOwner(this)),
          access_(stack.platform().deviceKeys()),
#if BLINKER_ESP32_NEEDS_ADMIN_SNAPSHOT
          adminAuthority_(stack.deviceInstance()), adminVersion_(0U),
#endif
          selector_(), gate_(), active_(false), held_(false),
          initialKeyArmed_(false), initialKeyFailed_(false) {
        this->rootSources().controllers = &access_;
        this->rootSources().adminControllerId = ByteView(selector_.controllerId, sizeof(selector_.controllerId));
        this->setTaskReady(false);
        access_.setChangeObserver(this);
    }
    ~Esp32ProvisionedTaskExtension() {
        // Product owns native callback quiescence BEFORE reaching this point.
        access_.setChangeObserver(nullptr);
    }
#if BLINKER_ENABLE_ADMIN_BLE_TASK_MANAGEMENT
    AdminBleCurrentAuthority& adminBleAuthority() { return adminAuthority_; }
    // Read-only observation from the cooperative product loop after run().
    // Never refresh credentials, open task storage or consume a dirty mark.
    // This is a readiness signal only, not authority to dispatch a command.
    bool taskServiceReady() {
        if (!gate_.enterOwner()) return false;
        const bool ready = active_ && !initialKeyArmed_ && !initialKeyFailed_ &&
            !gate_.uncertain() && adminAuthority_.current(this->taskCommandAdapter().rootGeneration()) &&
            this->taskExecutionReady();
        gate_.leaveOwner();
        return ready;
    }
    TaskCommandAdapter& adminBleTaskAdapter() { return this->taskCommandAdapter(); }
#endif
#if defined(BLINKER_INTERNAL_PROVISION_MODE_MAINTENANCE) && BLINKER_INTERNAL_PROVISION_MODE_MAINTENANCE
    bool matchesMaintenanceAdmin(const AdminBlePeerBinding& peer) {
        return adminAuthority_.matches(peer, this->taskCommandAdapter().rootGeneration());
    }
    // Called only from the product's own poll, never a native writer.
    bool canQueueMaintenanceSwitch() {
        return held_ && active_ && !initialKeyArmed_ && !initialKeyFailed_ &&
               !gate_.uncertain() && this->taskManagementReady();
    }
#endif
    void provisioning() { invalidateAdminAuthority(); active_ = false; this->setTaskReady(false); gate_.markDirty(); }
    void active() { active_ = true; gate_.markDirty(); }
    bool enterTaskOwner() override {
        // Inactive/provisioning is normally a no-op owner, but must never
        // bypass a first-key maintenance transaction or reenter dispatch.
        if (initialKeyArmed_) return false;
        held_ = false;
        if (!active_) return true; // Provisioning must not starve the native writer.
        if (!gate_.enterOwner()) return false;
        held_ = true;
        if (gate_.takeDirty()) {
            this->setTaskReady(false);
#if BLINKER_ESP32_NEEDS_ADMIN_SNAPSHOT
            adminAuthority_.invalidate(); adminVersion_ = 0U;
#endif
            selector_ = DeviceAccessAdminSelector();
            this->rootSources().accessEpoch = 0U;
            if (!gate_.uncertain() && !initialKeyFailed_) {
                const Result result = access_.loadAdminSelector(selector_);
                if (result) {
#if BLINKER_ESP32_NEEDS_ADMIN_SNAPSHOT
                    ControllerCredential admin;
                    const Result loaded = access_.loadActive(ByteView(selector_.controllerId, sizeof(selector_.controllerId)),
                        ControllerCredentialDomain::PlatformAccess, selector_.accessEpoch, admin);
                    if (loaded && validateControllerCredential(admin) && admin.permissions == kControllerPermissionAll)
                        adminVersion_ = admin.credentialVersion;
                    clearControllerCredential(admin);
#endif
                    this->rootSources().accessEpoch = selector_.accessEpoch;
                    this->setTaskReady(true);
                }
            }
        }
        return true;
    }
    void stopTaskOwner() override { invalidateAdminAuthority(); }
    void leaveTaskOwner() override {
        if (held_) {
#if BLINKER_ESP32_NEEDS_ADMIN_SNAPSHOT
            if (active_ && !gate_.uncertain() && !initialKeyFailed_ && this->taskManagementReady())
                adminAuthority_.publish(selector_, adminVersion_, this->taskCommandAdapter().rootGeneration());
            else adminAuthority_.invalidate();
#endif
            held_ = false; gate_.leaveOwner();
        }
    }
    Result beginDeviceAccessChange() override {
        const Result result = gate_.beginDeviceAccessChange();
#if BLINKER_ESP32_NEEDS_ADMIN_SNAPSHOT
        // Native mutation owns the original gate before touching owner RAM.
        // A busy refusal cannot invalidate or race the current owner snapshot.
        if (result) {
            adminAuthority_.invalidate();
            gate_.markDirty();
        }
#endif
        return result;
    }
    void endDeviceAccessChange(Result outcome) override { gate_.endDeviceAccessChange(outcome); }
    Result beginCooperativePresenceChange() override {
        if (!active_ || !held_) return Result::failure(ErrorCode::NotConfigured);
#if BLINKER_ESP32_NEEDS_ADMIN_SNAPSHOT
        adminAuthority_.invalidate();
        gate_.markDirty();
#endif
        const Result result = gate_.beginCooperativePresenceChange();
        // Invalidate BEFORE mutation, including later frames in this same poll.
        if (result) this->setTaskReady(false);
        return result;
    }
    void endCooperativePresenceChange(Result outcome) override {
        gate_.endCooperativePresenceChange(outcome);
    }
    Result beginCooperativeInitialCloudKeyChange() override {
        // The product's own synchronous maintenance transaction, NOT a native
        // caller, is the only owner permitted to borrow this dedicated fence.
        if (!initialKeyArmed_ || !Base::initialCloudKeyCommitActive())
            return Result::failure(ErrorCode::NotConfigured);
#if BLINKER_ESP32_NEEDS_ADMIN_SNAPSHOT
        adminAuthority_.invalidate();
        gate_.markDirty();
#endif
        const Result result = gate_.beginCooperativeInitialCloudKeyChange();
        if (result) this->setTaskReady(false);
        return result;
    }
    void endCooperativeInitialCloudKeyChange(Result outcome) override {
        gate_.endCooperativeInitialCloudKeyChange(outcome);
    }
    // Trusted internal composition seam only. A network caller still needs a
    // separately committed Method2/intent binding; this is not that permission.
    // Provisioning is deliberately allowed: tasks must remain uninitialized.
    Result installInitialCloudKeyVerified(const DeviceKey& candidate,
        uint32_t expectedEpoch, const ControllerCredential& expectedAdmin) {
        return installInitialCloudKey(candidate, expectedEpoch, expectedAdmin, nullptr);
    }
    Result installInitialCloudKeyAuthorized(const DeviceKey& candidate,
        uint32_t expectedEpoch, const ControllerCredential& expectedAdmin,
        IInitialCloudKeyCommitGuard& guard) override {
        return installInitialCloudKey(candidate, expectedEpoch, expectedAdmin, &guard);
    }
    bool enterMaintenance() { return gate_.enterOwner(); }
    void leaveMaintenance() { gate_.leaveOwner(); }
    bool quiescent() const { return gate_.idle(); }

private:
    void invalidateAdminAuthority() {
#if BLINKER_ESP32_NEEDS_ADMIN_SNAPSHOT
        adminAuthority_.invalidate();
#endif
    }
    Result installInitialCloudKey(const DeviceKey& candidate,
        uint32_t expectedEpoch, const ControllerCredential& expectedAdmin,
        IInitialCloudKeyCommitGuard* guard) {
        if (initialKeyArmed_ || held_) return Result::failure(ErrorCode::WouldBlock);
        if (initialKeyFailed_) return Result::failure(ErrorCode::StateConflict);
        if (!access_.hasChangeObserver(this)) return Result::failure(ErrorCode::NotConfigured);
        if (!enterMaintenance()) return Result::failure(ErrorCode::WouldBlock);
        invalidateAdminAuthority();
        initialKeyArmed_ = true; // Exclude reentry during every validation/read.
        this->setTaskReady(false); // Stops management and invalidates cached roots BEFORE any write.
        Result result = Result::failure(ErrorCode::StateConflict);
        if (!gate_.uncertain()) {
            DeviceAccessAdminSelector current;
            result = validateControllerCredential(expectedAdmin);
            if (result && (expectedEpoch == 0U || expectedAdmin.domain != ControllerCredentialDomain::PlatformAccess ||
                expectedAdmin.ownershipGeneration != expectedEpoch || expectedAdmin.permissions != kControllerPermissionAll))
                result = Result::failure(ErrorCode::AuthenticationRequired);
            if (result) result = access_.loadAdminSelector(current);
            if (result && (current.accessEpoch != expectedEpoch || !constantTimeEqual(
                ByteView(current.controllerId, sizeof(current.controllerId)), expectedAdmin.id())))
                result = Result::failure(ErrorCode::StateConflict);
            if (result) {
                result = Base::installInitialCloudKeyVerified(access_, candidate, expectedEpoch, expectedAdmin, guard);
            }
        }
        // Known no-write refusals do not retire existing task ownership. Only
        // the original root/TaskStore/port failure state poisons this instance;
        // a same-handle read or stop/start can never clear that uncertainty.
        initialKeyArmed_ = false;
        if (gate_.uncertain() || Base::taskStorageFailed()) initialKeyFailed_ = true;
        gate_.markDirty(); // Original lifecycle refresh, never a Key retry.
        leaveMaintenance();
        return result;
    }
    DeviceAccessStore& access_;
#if BLINKER_ESP32_NEEDS_ADMIN_SNAPSHOT
    AdminBleCurrentAuthority adminAuthority_;
    uint32_t adminVersion_;
#endif
    DeviceAccessAdminSelector selector_;
    TaskRootOwnerGate gate_;
    bool active_, held_, initialKeyArmed_, initialKeyFailed_;
    Esp32ProvisionedTaskExtension(const Esp32ProvisionedTaskExtension&) = delete;
    Esp32ProvisionedTaskExtension& operator=(const Esp32ProvisionedTaskExtension&) = delete;
};

} // namespace official_detail
} // namespace integration
} // namespace blinker
#undef BLINKER_ESP32_NEEDS_ADMIN_SNAPSHOT
#endif
