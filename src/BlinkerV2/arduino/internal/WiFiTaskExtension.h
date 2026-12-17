#ifndef BLINKER_ARDUINO_WIFI_TASK_EXTENSION_H
#define BLINKER_ARDUINO_WIFI_TASK_EXTENSION_H

#include "../../api/TaskProductLifecycle.h"
#include "../../runtime/TaskTimeEnvironment.h"
#include "../../runtime/TaskCloudTransport.h"
#include "../../interface/IDeviceAccessStore.h"
#include "../config/TaskConfig.h"
#include <type_traits>

namespace blinker {
namespace integration {
namespace official_detail {

// One optional task graph for all manual-WiFi products. The port supplies only
// its store-owning/borrowing module and trusted signature implementation.
// Identity, clock, Client, MQTT, authority and lifecycle remain the original ones.
template <typename Stack, typename Port, typename Owner = NoTaskProductOwner>
class WifiTaskExtension {
public:
    WifiTaskExtension(Stack& stack, IProductLifecycle& wifi, Owner owner = Owner())
        : authority_(), environment_(&TaskAuthorityCache::read, &authority_),
          target_(nullptr, 0U),
          tasks_(environment_, target_, policy(), Port::storage(stack)), crypto_(),
          verifier_(crypto_, Port::keys(), Port::keyCount()), roots_(roots(stack)),
#if BLINKER_ENABLE_TASK_LIST
          listRecords_(), list_(listRecords_, BLINKER_TASK_CAPACITY),
#endif
          session_(tasks_.engine(), authority_, stack.random(), verifier_, stack.clock(), 15000U, 250U
#if BLINKER_ENABLE_TASK_LIST
                   , &list_
#endif
                   ),
          adapter_(session_, authority_, tasks_.engine(), stack.deviceInstance(), roots_), workspace_(),
          carrier_(stack.cloudTransport(), stack.mqttTransport(), stack.clock(), adapter_,
                   MutableByteSpan(workspace_, sizeof(workspace_))),
          lifecycle_(wifi, tasks_, target_, &adapter_, owner) {}
    ~WifiTaskExtension() { stopOnDestruction(std::integral_constant<bool, Owner::stopOnDestruction>()); }

    template <typename... T>
    Result configure(Property<T>&... properties) { return configureTaskProperties(target_, properties...); }
    Result attach(Client&) { return Result::success(); }
    Result attachTime(ITimeSync& time) { return environment_.attach(time); }
    IFrameTransport& carrier(Stack&) { return carrier_; }
    IProductLifecycle& lifecycle(IProductLifecycle&) { return lifecycle_; }
    uint16_t capabilities() const { return 0U; }
    ErrorCode taskError() const { return lifecycle_.taskError(); }

protected:
    void setTaskReady(bool ready) { lifecycle_.setTaskReady(ready); }
    // Shared original adapter: local and cloud must never own separate sessions/stores.
    bool taskManagementReady() const { TaskAuthorityBinding root; return lifecycle_.managementReady() && authority_.root(root).ok(); }
    // A loaded module can be recovering, awaiting another owner, or retired.
    // None of those states establishes a usable timer service at trial boot.
    bool taskExecutionReady() {
        const TaskEngineState state = tasks_.engine().state();
        return (state == TaskEngineState::Empty || state == TaskEngineState::Ready) &&
               !taskStorageFailed() && taskManagementReady();
    }
    TaskCommandAdapter& taskCommandAdapter() { return adapter_; }
    TaskRootSources& rootSources() { return roots_; }
    bool initialCloudKeyCommitActive() const { return tasks_.initialCloudKeyCommitActive(); }
    bool taskStorageFailed() const { return tasks_.taskStorageFailed(); }
    // Product-internal verified transaction; not a Facade/Sketch or wire API.
    Result installInitialCloudKeyVerified(IDeviceAccessStore& access,
        const DeviceKey& candidate, uint32_t expectedEpoch,
        const ControllerCredential& expectedAdmin,
        IInitialCloudKeyCommitGuard* guard = nullptr) {
        return tasks_.installInitialCloudKeyVerified(access, candidate, expectedEpoch, expectedAdmin, guard);
    }

private:
    void stopOnDestruction(std::true_type) { lifecycle_.stop(); }
    void stopOnDestruction(std::false_type) {}
    static TaskRootSources roots(Stack& stack) {
        TaskRootSources value; value.deviceKey = &stack.deviceKeySource(); return value;
    }
    static TaskWritePolicy policy() {
        TaskWritePolicy value;
        value.windowMillis = BLINKER_TASK_WINDOW_MS;
        value.writesPerWindow = BLINKER_TASK_WRITES;
        value.minimumStartMillis = BLINKER_TASK_MIN_START_MS;
        value.maximumCommitMillis = BLINKER_TASK_MAX_COMMIT_MS;
        return value;
    }
    typedef typename Port::Module Module;
    TaskAuthorityCache authority_;
    TaskTimeEnvironment environment_;
    TaskPropertyTarget target_;
    Module tasks_;
    typename Port::Crypto crypto_;
    typename Port::Verifier verifier_;
    TaskRootSources roots_;
#if BLINKER_ENABLE_TASK_LIST
    TaskSnapshotRecord listRecords_[BLINKER_TASK_CAPACITY];
    TaskListSnapshot list_;
#endif
    TaskManagementSession session_;
    TaskCommandAdapter adapter_;
    uint8_t workspace_[kTaskCarrierFrameMaxSize];
    TaskCloudTransport<typename Stack::CloudTransport> carrier_;
    TaskProductLifecycle<Module, Owner> lifecycle_;
    WifiTaskExtension(const WifiTaskExtension&) = delete;
    WifiTaskExtension& operator=(const WifiTaskExtension&) = delete;
};

} // namespace official_detail
} // namespace integration
} // namespace blinker
#endif
