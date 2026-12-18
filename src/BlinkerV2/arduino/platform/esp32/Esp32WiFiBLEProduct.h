#ifndef BLINKER_V2_ARDUINO_ESP32_WIFI_BLE_PRODUCT_H
#define BLINKER_V2_ARDUINO_ESP32_WIFI_BLE_PRODUCT_H

#if !defined(ARDUINO_ARCH_ESP32)
#error "Esp32WiFiBLEProduct requires an ESP32 Arduino target"
#endif

#include <sdkconfig.h>
#include <exception>

#if defined(BLINKER_ESP32_PROVISIONING_DUAL) && \
    (BLINKER_ESP32_PROVISIONING_DUAL != 1 || \
     defined(BLINKER_ESP32_PROVISIONING_BLE) || \
     defined(BLINKER_ESP32_PROVISIONING_SOFTAP))
#error "Dual provisioning requires its own selector, not two single-mode selectors"
#endif

#if defined(BLINKER_ESP32_PROVISIONING_BLE) && \
    defined(BLINKER_ESP32_PROVISIONING_SOFTAP)
#error "Select only one ESP32 provisioning transport"
#endif

#if !defined(BLINKER_ESP32_PROVISIONING_BLE) && \
    !defined(BLINKER_ESP32_PROVISIONING_SOFTAP) && \
    !defined(BLINKER_ESP32_PROVISIONING_DUAL)
#define BLINKER_ESP32_PROVISIONING_BLE 1
#endif

#if (defined(BLINKER_ESP32_PROVISIONING_BLE) || defined(BLINKER_ESP32_PROVISIONING_DUAL)) && \
    !defined(CONFIG_NIMBLE_ENABLED) && \
    !defined(CONFIG_BT_NIMBLE_ENABLED)
#error "BLE WiFiProv requires an ESP32 Arduino core built with IDF NimBLE"
#endif

#include "Esp32WiFiPlatform.h"
#include "../../internal/WiFiProduct.h"
#include "../../ports/esp32/Esp32Crypto.h"
#include "../../ports/esp32/Esp32NimBle.h"
#include "../../ports/esp32/Esp32WiFiProv.h"

#include <BlinkerV2/api/BlinkerFacade.h>
#include <BlinkerV2/arduino/config/Esp32WiFiProvOptions.h>
#include <BlinkerV2/arduino/config/Esp32ServerKeys.h>
#include <BlinkerV2/identity/DeviceAccessStore.h>
#include <BlinkerV2/provisioning/ControllerControlCoordinator.h>
#include <BlinkerV2/provisioning/ControllerControlEndpoint.h>
#include <BlinkerV2/provisioning/ControllerGrantVerifier.h>
#include <BlinkerV2/runtime/BleDirectProfile.h>
#include <BlinkerV2/runtime/DeferredProvisioningShutdown.h>
#include <BlinkerV2/runtime/InitialProvisioningWindowIntent.h>
#include <BlinkerV2/security/ControllerHmacSha256Authorizer.h>
#if defined(BLINKER_ENABLE_GATEWAY_FIRMWARE_TRIAL)
#include <BlinkerV2/control/FirmwareTrialProof.h>
#endif
#include <BlinkerV2/security/P256ServerKeyRingVerifier.h>
#include <BlinkerV2/transport/BleFrameTransport.h>
#include <BlinkerV2/arduino/config/TaskConfig.h>
#if BLINKER_ENABLE_ADMIN_BLE_TASK_MANAGEMENT
#if !defined(BLINKER_ENABLE_TASKS) || !BLINKER_ENABLE_TASKS || !defined(BLINKER_INTERNAL_ESP32_PROVISIONED_TASKS) || !BLINKER_INTERNAL_ESP32_PROVISIONED_TASKS
#error "AdminBLE management requires tasks and the internal ESP32 provisioned task profile"
#endif
#if BLINKER_DEVICE_FRAME_SIZE < 212
#error "AdminBLE management requires a full 212-byte frame budget"
#endif
#include <BlinkerV2/runtime/AdminBleTaskTransport.h>
#endif
#if defined(BLINKER_INTERNAL_ESP32_WIFIPROV_REKEY) && BLINKER_INTERNAL_ESP32_WIFIPROV_REKEY
#if defined(BLINKER_ESP32_PROVISIONING_SOFTAP) || defined(BLINKER_ESP32_PROVISIONING_DUAL) || (defined(BLINKER_ENABLE_TASKS) && BLINKER_ENABLE_TASKS)
#error "The restricted ESP32 WiFiProv rekey candidate is BLE-only and excludes the task graph"
#endif
#endif
#if defined(BLINKER_ENABLE_TASKS) && BLINKER_ENABLE_TASKS
#if !defined(BLINKER_INTERNAL_ESP32_PROVISIONED_TASKS) || !BLINKER_INTERNAL_ESP32_PROVISIONED_TASKS
#error "WiFiBLE tasks require the explicit internal provisioned task profile"
#endif
#include "Esp32ProvisionedTaskExtension.h"
#endif

#include "../../internal/DirectBleExtension.h"

namespace blinker {
namespace integration {
namespace official_detail {

class Esp32WifiBlePlatform : public Esp32WifiNetworkPlatform {
public:
    enum : size_t {
        maximumBlePacketSize = BLINKER_ESP32_NIMBLE_MAX_PACKET_SIZE
    };

    Esp32WifiBlePlatform()
        : Esp32WifiNetworkPlatform(),
          accessBlob_(accessBlobConfig()),
          accessStore_(accessBlob_),
          crypto_(),
          signatureVerifier_(
              crypto_,
              official::serverSigningKeys,
              official::serverSigningKeysCount),
          ble_() {}

    Result begin() {
        Result result = Esp32WifiNetworkPlatform::begin();
        if (result) result = accessBlob_.begin();
        if (!result) end();
        return result;
    }

    void end() {
        ble_.stop();
        accessBlob_.end();
        Esp32WifiNetworkPlatform::end();
    }

    DeviceAccessStore& deviceKeys() { return accessStore_; }
    IDeviceAccessStore& deviceAccessStore() { return accessStore_; }
    static Esp32NvsBlobStoreConfig accessBlobConfig() {
        return esp32BlobStorageConfig("bl_v2_access", "root", DeviceAccessStore::serializedSize);
    }
    IServerSignatureVerifier& serverSignatureVerifier() {
        return signatureVerifier_;
    }
    INoiseCryptoProvider& noiseCrypto() { return crypto_; }
    Esp32NimBleLink& bleLink() { return ble_; }

private:
    Esp32NvsAtomicBlobStore accessBlob_;
    DeviceAccessStore accessStore_;
    Esp32MbedTlsCryptoProvider crypto_;
    P256ServerKeyRingVerifier signatureVerifier_;
    Esp32NimBleLink ble_;

    Esp32WifiBlePlatform(const Esp32WifiBlePlatform&);
    Esp32WifiBlePlatform& operator=(const Esp32WifiBlePlatform&);
};

enum class Esp32WifiBleProductState : uint8_t {
    Stopped = 0U,
    Provisioning,
    Active,
    Fault
};

// One ESP32 product graph: BLE WiFiProv Security1 bootstrap, then WiFi cloud
// plus Direct BBP/2. Provisioning and Direct are sequential owners of the
// ESP-IDF NimBLE Host. SoftAP remains an explicit low-resource fallback.
// The ordinary education profile deliberately uses no Sketch setup secret and
// does not claim active-MITM resistance.
template <typename Platform, typename Extension = NoWifiProductExtension>
class Esp32WifiBleProduct final : public IProductLifecycle {
public:
    typedef DeviceKeyWifiStack<Platform> Stack;
    enum : bool { guardedProvisioning =
#if defined(BLINKER_ESP32_PROVISIONING_DUAL)
        true
#elif defined(BLINKER_INTERNAL_ESP32_WIFIPROV_REKEY) && BLINKER_INTERNAL_ESP32_WIFIPROV_REKEY
        true
#else
        Extension::guardedRoots
#endif
    };
    Esp32WifiBleProduct()
        : platform_(),
          stack_(platform_, platform_.deviceKeys()),
#if defined(BLINKER_INTERNAL_PROVISION_MODE_MAINTENANCE) && BLINKER_INTERNAL_PROVISION_MODE_MAINTENANCE
          maintenance_(platform_.deviceKeys(), stack_.deviceInstance(),stack_.clock(),stack_.random(),this,&maintenanceSwitch),
#endif
          direct_(
              platform_,
              stack_.deviceInstance(),
              stack_.clock(),
              stack_.random()),
          extension_(stack_, *this),
          endpoint_(
              stack_.deviceInstance(),
              platform_.deviceKeys(),
              &platform_.deviceAccessStore()),
#if defined(BLINKER_INTERNAL_ESP32_WIFIPROV_REKEY) && BLINKER_INTERNAL_ESP32_WIFIPROV_REKEY
          rekey_(stack_.deviceInstance(), platform_.deviceKeys(), endpoint_, platform_.wifiCredentials(),
                 stack_.random(), platform_.noiseCrypto(), Platform::accessBlobConfig()),
#endif
          provisioner_(endpoint_, platform_.wifiCredentials()
#if defined(BLINKER_INTERNAL_ESP32_DUAL_PROVISIONED_TASKS) && BLINKER_INTERNAL_ESP32_DUAL_PROVISIONED_TASKS
              , pendingWifi_, stack_.clock()
#endif
          ),
          cloud_(stack_.wifiLifecycle(), stack_.cloudTransport()),
          client_(nullptr),
          serviceName_(),
          provisioningStartedMs_(0U),
          state_(Esp32WifiBleProductState::Stopped),
          lastError_(ErrorCode::Ok), stopPending_(false), shutdown_(),
          initialProvisioning_()
#if defined(BLINKER_ESP32_PROVISIONING_DUAL)
          , provisioningTransport_(ProvisioningTransport::Ble),
          requestedTransport_(ProvisioningTransport::Ble), switchPending_(false),
          switchFromProvisioning_(false)
#endif
          {
#if BLINKER_ENABLE_ADMIN_BLE_TASK_MANAGEMENT
        direct_.configureAdminTasks(extension_.adminBleTaskAdapter(), extension_.adminBleAuthority(), stack_.clock());
#if BLINKER_ENABLE_ADMIN_BLE_TASK_TYPED_GRANTS && defined(BLINKER_INTERNAL_ESP32_DUAL_PROVISIONED_TASKS) && BLINKER_INTERNAL_ESP32_DUAL_PROVISIONED_TASKS
        stack_.setConnectGate([](const void* owner) {
            return static_cast<const DirectBleExtension<Platform>*>(owner)->adminExchangePending();
        }, &direct_);
#endif
#endif
#if defined(BLINKER_INTERNAL_PROVISION_MODE_MAINTENANCE) && BLINKER_INTERNAL_PROVISION_MODE_MAINTENANCE
#if defined(BLINKER_INTERNAL_ESP32_DUAL_PROVISIONED_TASKS) && BLINKER_INTERNAL_ESP32_DUAL_PROVISIONED_TASKS
        direct_.configureModeMaintenance(maintenance_, extension_);
#else
        direct_.configureModeMaintenance(maintenance_);
#endif
#endif
          }

    ~Esp32WifiBleProduct() override {
        extension_.lifecycle(*this).stop();
        // A borrowed native callback context cannot be freed while an admitted
        // writer/SDK owner still uses it. Normal stop may remain pending and
        // be polled; destruction has no safe continuation in that condition.
        if (guardedProvisioning && stopPending_) std::terminate();
#if BLINKER_ENABLE_ADMIN_BLE_TASK_MANAGEMENT || (defined(BLINKER_INTERNAL_PROVISION_MODE_MAINTENANCE) && BLINKER_INTERNAL_PROVISION_MODE_MAINTENANCE)
        // Detach wrappers before their borrowed extension/lifecycle owners die.
        if (client_) direct_.detach(*client_);
#endif
#if BLINKER_ENABLE_ADMIN_BLE_TASK_MANAGEMENT
#if BLINKER_ENABLE_ADMIN_BLE_TASK_TYPED_GRANTS && defined(BLINKER_INTERNAL_ESP32_DUAL_PROVISIONED_TASKS) && BLINKER_INTERNAL_ESP32_DUAL_PROVISIONED_TASKS
        stack_.setConnectGate(nullptr, nullptr);
#endif
        direct_.releaseAdminTasks();
#elif defined(BLINKER_INTERNAL_PROVISION_MODE_MAINTENANCE) && BLINKER_INTERNAL_PROVISION_MODE_MAINTENANCE
        direct_.releaseModeMaintenance();
#endif
    }

    Result attach(Client& client) override {
        if (client_ != nullptr) {
            return client_ == &client
                       ? Result::success()
                       : Result::failure(ErrorCode::AlreadyExists);
        }

        Result result = client.setMonotonicClock(&stack_.clock());
        if (result) result = direct_.attach(client);
        if (result) result = cloud_.attach(client, extension_.carrier(stack_));
        if (result) result = extension_.attach(client);
        if (!result) {
            direct_.detach(client);
            lastError_ = result.code();
            return result;
        }
        client_ = &client;
        return Result::success();
    }

    Result attachTime(Client& client, ITimeSync& service) override {
        const Result result = extension_.attachTime(service);
        return result ? client.setTimeSync(service, stack_.clock(), stack_.random()) : result;
    }

    IProductLifecycle& lifecycle() { return extension_.lifecycle(*this); }
    Extension& extension() { return extension_; }

#if defined(BLINKER_ENABLE_GATEWAY_FIRMWARE_TRIAL)
    Result firmwareTrialProof(const FirmwareTrialProofRequest& request, FirmwareTrialProof& output) {
        auto& provider = stack_.sessionProvider();
        return signFirmwareTrialProof(stack_.deviceKeySource(), stack_.deviceInstance(), provider.proofSessionId(),
                                      provider.authenticatedCredentialVersion(), request, output);
    }
#endif

    // Explicit internal maintenance preparation BEFORE the first attach.
    // It preserves all durable roots/network/tasks; ordinary boot is unchanged.
    // Not a runtime reconfiguration/reset API or an authorization grant.
    Result requestInitialProvisioningWindow() {
        return initialProvisioning_.request(
            client_ == nullptr,
            state_ == Esp32WifiBleProductState::Stopped,
            stopPending_);
    }

    Result start() override {
#if defined(BLINKER_ESP32_PROVISIONING_DUAL)
        if (switchPending_) return Result::failure(ErrorCode::WouldBlock);
#endif
        if (stopPending_ && !finishStop()) return Result::failure(ErrorCode::WouldBlock);
        if (state_ != Esp32WifiBleProductState::Stopped) {
            return Result::failure(ErrorCode::AlreadyExists);
        }
        if (client_ == nullptr) {
            return failStart(ErrorCode::NotConfigured);
        }
        // Consume once even when this startup later fails. Never turn an
        // ordinary reconnect/retry into another maintenance window.
        const bool requestedProvisioning = initialProvisioning_.consume();
        extension_.provisioning();
        shutdown_.reset();

#if defined(BLINKER_INTERNAL_ESP32_WIFIPROV_REKEY) && BLINKER_INTERNAL_ESP32_WIFIPROV_REKEY
        Result result = Esp32WiFiProvRekeyCandidate::requireExistingInstance();
        if (!result) return failStart(result.code());
        result = stack_.open();
#else
        Result result = stack_.open();
#endif
        if (!result) return failStart(result.code());

        DeviceKey current;
        result = platform_.deviceKeys().load(current);
        clearDeviceKey(current);
        const bool hasDeviceKey = result.ok();
        if (!result && result.code() != ErrorCode::NotFound) {
            return failStart(result.code());
        }

#if defined(BLINKER_INTERNAL_ESP32_WIFIPROV_REKEY) && BLINKER_INTERNAL_ESP32_WIFIPROV_REKEY
        if (!hasDeviceKey) return failStart(ErrorCode::NotConfigured);
        if (!requestedProvisioning) {
            result = rekey_.bootMayStartCloud();
            if (!result || !platform_.wifiCredentials().hasActiveProfile())
                return failStart(result ? ErrorCode::NotConfigured : result.code());
            return startActive();
        }
#else
        if (!requestedProvisioning && hasDeviceKey &&
            platform_.wifiCredentials().hasActiveProfile()) {
            return startActive();
        }
#endif

        return startProvisioning(true);
    }

    void poll(uint32_t totalBudgetMicros) override {
#if defined(BLINKER_INTERNAL_PROVISION_MODE_MAINTENANCE) && BLINKER_INTERNAL_PROVISION_MODE_MAINTENANCE
        if(state_==Esp32WifiBleProductState::Provisioning && provisioningWindowExpired())maintenance_.retire();
#if defined(BLINKER_INTERNAL_ESP32_DUAL_PROVISIONED_TASKS) && BLINKER_INTERNAL_ESP32_DUAL_PROVISIONED_TASKS
        // A verified remote intent is dispatched inside the cooperative task
        // owner. Never borrow that owner for external/trusted switch requests.
        const bool taskPoll = state_ == Esp32WifiBleProductState::Active &&
                              extension_.canQueueMaintenanceSwitch();
        maintenance_.poll([](void* owner, ProvisioningTransport target) {
            auto& product = *static_cast<Esp32WifiBleProduct*>(owner);
            return product.queueSwitch(target, product.extension_.canQueueMaintenanceSwitch());
        }, direct_.hasQueuedFrame());
        // Defer radio teardown until the active task owner has been released.
        if (taskPoll && switchPending_) return;
#else
        maintenance_.poll(nullptr, direct_.hasQueuedFrame());
#endif
        if(state_==Esp32WifiBleProductState::Provisioning && !stopPending_ && provisioner_.maintenanceReady())maintenance_.ready();
#endif
        if (stopPending_) {
#if defined(BLINKER_ESP32_PROVISIONING_DUAL)
            cancelSwitchOnWindowError();
            if (switchPending_ && provisioningWindowExpired()) {
                switchPending_ = false;
                state_ = Esp32WifiBleProductState::Fault;
                lastError_ = ErrorCode::NotConnected;
            }
#endif
            const bool stopped = finishStop();
#if defined(BLINKER_ESP32_PROVISIONING_DUAL)
            if (stopped && switchPending_) finishProvisioningSwitch();
#else
            (void)stopped;
#endif
            return;
        }
        if (state_ == Esp32WifiBleProductState::Provisioning) {
            provisioner_.poll();
            const uint32_t elapsed =
                stack_.clock().monotonicMillis() - provisioningStartedMs_;
            if (provisioner_.state() == Esp32WifiProvState::Fault) {
                const ErrorCode error = provisioner_.lastError();
                if (!guardedProvisioning) provisioner_.end();
                enterFault(error);
            } else if (elapsed >= kProvisioningWindowMs) {
                if (!guardedProvisioning) provisioner_.end();
                enterFault(ErrorCode::NotConnected);
            } else if (provisioner_.state() ==
                       Esp32WifiProvState::Complete) {
                provisioner_.end();
                if (!guardedProvisioning ||
                    (provisioner_.shutdownComplete() && provisioner_.state() == Esp32WifiProvState::Stopped)) {
                    (void)startActive();
                } else enterFault(ErrorCode::WouldBlock);
            }
        } else if (state_ == Esp32WifiBleProductState::Active) {
            cloud_.poll(totalBudgetMicros);
#if defined(BLINKER_ESP32_PROVISIONING_DUAL)
            if (switchPending_ || stopPending_) return;
#endif
            const ProductLifecycleStatus current = cloud_.status();
            if (current.state == ProductLifecycleState::Fault) {
                enterFault(current.lastError);
            } else {
                const Result result = direct_.poll();
                if (!result) enterFault(result.code());
            }
        }
    }

    void stop() override {
#if defined(BLINKER_INTERNAL_PROVISION_MODE_MAINTENANCE) && BLINKER_INTERNAL_PROVISION_MODE_MAINTENANCE
        maintenance_.retire();
#endif
#if defined(BLINKER_ESP32_PROVISIONING_DUAL)
        switchPending_ = false;
#endif
        extension_.provisioning();
        if (guardedProvisioning) {
            stopPending_ = true;
            state_ = Esp32WifiBleProductState::Stopped;
            (void)finishStop();
            return;
        }
        provisioner_.end();
        cloud_.stop();
        direct_.resetProfile();
        stack_.end();
        state_ = Esp32WifiBleProductState::Stopped;
        lastError_ = ErrorCode::Ok;
    }

    Result resetAccess() override {
#if defined(BLINKER_INTERNAL_ESP32_WIFIPROV_REKEY) && BLINKER_INTERNAL_ESP32_WIFIPROV_REKEY
        return Result::failure(ErrorCode::UnsupportedFeature);
#else
        if (guardedProvisioning) {
            stop();
            if (stopPending_) return Result::failure(ErrorCode::WouldBlock);
            if (!extension_.quiescent()) return Result::failure(ErrorCode::WouldBlock);
        }
        Result result = stack_.open();
        if (result) result = platform_.deviceKeys().eraseAccess();
        stack_.end();
        return result;
#endif
    }

    Result resetNetwork() override {
#if defined(BLINKER_INTERNAL_ESP32_WIFIPROV_REKEY) && BLINKER_INTERNAL_ESP32_WIFIPROV_REKEY
        return Result::failure(ErrorCode::UnsupportedFeature);
#else
        if (guardedProvisioning) {
            stop();
            if (stopPending_ || !extension_.quiescent()) return Result::failure(ErrorCode::WouldBlock);
        }
        Result result = stack_.open();
        if (result) result = platform_.wifiCredentials().clear();
        stack_.end();
        return result;
#endif
    }

    Result switchProvisioning(ProvisioningTransport transport) override {
#if defined(BLINKER_INTERNAL_PROVISION_MODE_MAINTENANCE) && BLINKER_INTERNAL_PROVISION_MODE_MAINTENANCE
        return maintenance_.trustedSwitch(transport);
#else
        return switchProvisioningIntent(transport);
#endif
    }
    // Intent-only owner hook: no native teardown or callbacks under root fence.
    Result switchProvisioningIntent(ProvisioningTransport transport) {
        return queueSwitch(transport, false);
    }
private:
    Result queueSwitch(ProvisioningTransport transport, bool ownTaskPoll) {
#if defined(BLINKER_ESP32_PROVISIONING_DUAL)
        if (!validProvisioningTransport(transport))
            return Result::failure(ErrorCode::InvalidArgument);
        if (switchPending_ || stopPending_)
            return Result::failure(ErrorCode::WouldBlock);
        if (state_ != Esp32WifiBleProductState::Provisioning &&
            state_ != Esp32WifiBleProductState::Active)
            return Result::failure(ErrorCode::StateConflict);
        if (state_ == Esp32WifiBleProductState::Provisioning) {
            const ErrorCode error = provisioner_.windowError();
            if (error != ErrorCode::Ok) {
#if !defined(BLINKER_INTERNAL_PROVISION_MODE_MAINTENANCE) || !BLINKER_INTERNAL_PROVISION_MODE_MAINTENANCE
                enterFault(error);
#endif
                return Result::failure(error);
            }
            if (provisioningWindowExpired())
                return Result::failure(ErrorCode::NotConnected);
            if (transport == provisioningTransport_) return Result::success();
        }
        if (!(ownTaskPoll && state_ == Esp32WifiBleProductState::Active) && !extension_.quiescent())
            return Result::failure(ErrorCode::WouldBlock);
        if (state_ == Esp32WifiBleProductState::Active)
            provisioningStartedMs_ = stack_.clock().monotonicMillis();
        requestedTransport_ = transport;
        switchFromProvisioning_ = state_ == Esp32WifiBleProductState::Provisioning;
        switchPending_ = true;
        extension_.provisioning();
        shutdown_.reset();
        stopPending_ = true;
        state_ = Esp32WifiBleProductState::Stopped;
        lastError_ = ErrorCode::Ok;
        return Result::success();
#else
        (void)ownTaskPoll;
        (void)transport;
        return Result::failure(ErrorCode::UnsupportedFeature);
#endif
    }

public:
    ProductLifecycleStatus status() const override {
#if defined(BLINKER_ESP32_PROVISIONING_DUAL)
        if (switchPending_) return ProductLifecycleStatus(
            ProductLifecycleState::Starting, ErrorCode::WouldBlock, false);
#endif
        if (stopPending_) return ProductLifecycleStatus(ProductLifecycleState::Fault, ErrorCode::WouldBlock, false);
        if (state_ == Esp32WifiBleProductState::Stopped) {
            return ProductLifecycleStatus();
        }
        if (state_ == Esp32WifiBleProductState::Provisioning) {
            return ProductLifecycleStatus(
                ProductLifecycleState::Provisioning,
                lastError_,
                false);
        }
        if (state_ == Esp32WifiBleProductState::Fault) {
            return ProductLifecycleStatus(
                ProductLifecycleState::Fault,
                lastError_,
                false);
        }
        return cloud_.status();
    }
    bool hasPendingStop() const override { return stopPending_; }

    ProductCapabilities capabilities() const override {
        return ProductCapabilities(static_cast<uint16_t>(
            ProductCapabilityCloudData |
            direct_.capabilities() |
            extension_.capabilities()
#if defined(BLINKER_ESP32_PROVISIONING_DUAL)
            | ProductCapabilityProvisioningSwitch
#endif
#if !defined(BLINKER_INTERNAL_ESP32_WIFIPROV_REKEY) || !BLINKER_INTERNAL_ESP32_WIFIPROV_REKEY
            |
            ProductCapabilityAccessReset |
            ProductCapabilityNetworkReset
#endif
        ));
    }

private:
    enum : uint32_t {
        kProvisioningWindowMs = Esp32WifiProvConfig::wifiBleWindowMillis
    };

    static Esp32WifiProvConfig provisioningConfig(
        const char* serviceName
#if defined(BLINKER_ESP32_PROVISIONING_DUAL)
        , ProvisioningTransport transport
#endif
        ) {
#if defined(BLINKER_ESP32_PROVISIONING_DUAL)
        if (transport == ProvisioningTransport::Ble)
            return esp32BleWifiProvConfig(serviceName, official::wifiProvProofOfPossession());
        if (transport == ProvisioningTransport::SoftAp)
            return esp32SoftApWifiProvConfig(serviceName, official::wifiProvProofOfPossession(), nullptr);
        return Esp32WifiProvConfig();
#elif defined(BLINKER_ESP32_PROVISIONING_SOFTAP)
        return esp32SoftApWifiProvConfig(
            serviceName, official::wifiProvProofOfPossession(), nullptr);
#else
        return esp32BleWifiProvConfig(
            serviceName, official::wifiProvProofOfPossession());
#endif
    }

    Result startProvisioning(bool newWindow) {
#if defined(BLINKER_ESP32_PROVISIONING_DUAL)
        if (newWindow) provisioningStartedMs_ = stack_.clock().monotonicMillis();
        if (provisioningWindowExpired()) return failStart(ErrorCode::NotConnected);
        // A new manager needs a new teardown request, including partial begin
        // failures. Never reset while the previous epoch is still unresolved.
        if (stopPending_ || !provisioner_.shutdownComplete() ||
            provisioner_.state() != Esp32WifiProvState::Stopped)
            return failStart(ErrorCode::WouldBlock);
        shutdown_.reset();
#endif
#if defined(BLINKER_INTERNAL_PROVISION_MODE_MAINTENANCE) && BLINKER_INTERNAL_PROVISION_MODE_MAINTENANCE
        if(!maintenance_.open(provisioningTransport_, !newWindow))return failStart(ErrorCode::WouldBlock);
        provisioner_.setModeMaintenance(&maintenance_);
#endif
        makeServiceName(stack_.deviceInstance(), serviceName_);
        const Esp32WifiProvConfig config = provisioningConfig(serviceName_
#if defined(BLINKER_ESP32_PROVISIONING_DUAL)
            , provisioningTransport_
#endif
        );
        const Result result = provisioner_.begin(config
#if defined(BLINKER_INTERNAL_ESP32_DUAL_PROVISIONED_TASKS) && BLINKER_INTERNAL_ESP32_DUAL_PROVISIONED_TASKS
            , provisioningStartedMs_
#endif
#if defined(BLINKER_INTERNAL_ESP32_WIFIPROV_REKEY) && BLINKER_INTERNAL_ESP32_WIFIPROV_REKEY
            , &rekey_
#endif
        );
        if (!result) return failStart(result.code());
#if defined(BLINKER_ESP32_PROVISIONING_DUAL)
        if (provisioningWindowExpired()) return failStart(ErrorCode::NotConnected);
#else
        (void)newWindow;
        provisioningStartedMs_ = stack_.clock().monotonicMillis();
#endif
        state_ = Esp32WifiBleProductState::Provisioning;
        lastError_ = ErrorCode::Ok;
        return Result::success();
    }

#if defined(BLINKER_ESP32_PROVISIONING_DUAL)
    void cancelSwitchOnWindowError() {
        // The adapter retains a failed window's first error until the next
        // manager claim. An Active product has already retired that window.
        // Only a handoff from a live provisioning window can inherit its error.
        if (!switchPending_ || !switchFromProvisioning_) return;
        const ErrorCode error = provisioner_.windowError();
        if (error == ErrorCode::Ok) return;
        switchPending_ = false;
        state_ = Esp32WifiBleProductState::Fault;
        lastError_ = error;
    }

    bool provisioningWindowExpired() {
        return static_cast<uint32_t>(stack_.clock().monotonicMillis() -
                   provisioningStartedMs_) >= kProvisioningWindowMs;
    }

    void finishProvisioningSwitch() {
        cancelSwitchOnWindowError();
        if (!switchPending_) return;
        if (provisioningWindowExpired()) {
            switchPending_ = false;
            (void)failStart(ErrorCode::NotConnected);
            return;
        }
        provisioningTransport_ = requestedTransport_;
        switchPending_ = false;
        const Result opened = stack_.open();
        if (!opened) { (void)failStart(opened.code()); return; }
        (void)startProvisioning(false);
    }
#endif

    static void makeServiceName(
        const DeviceInstanceId& instance,
        char (&output)[32U]) {
        static const char hex[] = "0123456789ABCDEF";
        static const char prefix[] = "BLINKER_";
        size_t cursor = 0U;
        for (size_t index = 0U; index < sizeof(prefix) - 1U; ++index) {
            output[cursor++] = prefix[index];
        }
        for (size_t index = 0U; index < 6U; ++index) {
            output[cursor++] = hex[instance.bytes[index] >> 4U];
            output[cursor++] = hex[instance.bytes[index] & 0x0FU];
        }
        output[cursor] = '\0';
    }

    Result startActive() {
        Result result = direct_.prepare();
        if (result) result = stack_.begin();
        if (result) result = cloud_.start();
        if (!result) return failStart(result.code());
#if defined(BLINKER_INTERNAL_PROVISION_MODE_MAINTENANCE) && BLINKER_INTERNAL_PROVISION_MODE_MAINTENANCE
        if(!maintenance_.open(static_cast<ProvisioningTransport>(2)))return failStart(ErrorCode::WouldBlock);
#endif
        state_ = Esp32WifiBleProductState::Active;
        extension_.active(); // Next cooperative task-owner cycle, never this transition tick.
        lastError_ = ErrorCode::Ok;
        return Result::success();
    }

    Result failStart(ErrorCode error) {
        enterFault(error);
        return Result::failure(lastError_);
    }

    void enterFault(ErrorCode error) {
#if defined(BLINKER_INTERNAL_PROVISION_MODE_MAINTENANCE) && BLINKER_INTERNAL_PROVISION_MODE_MAINTENANCE
        maintenance_.retire();
#endif
#if defined(BLINKER_ESP32_PROVISIONING_DUAL)
        switchPending_ = false;
#endif
        if (guardedProvisioning) {
            extension_.provisioning();
            lastError_ = error == ErrorCode::Ok ? ErrorCode::InternalError : error;
            state_ = Esp32WifiBleProductState::Fault;
            stopPending_ = true;
            (void)finishStop();
            return;
        }
        provisioner_.end();
        cloud_.stop();
        direct_.resetProfile();
        stack_.end();
        lastError_ = error == ErrorCode::Ok
                         ? ErrorCode::InternalError
                         : error;
        state_ = Esp32WifiBleProductState::Fault;
    }

    bool finishStop() {
#if defined(BLINKER_ESP32_PROVISIONING_DUAL)
        cancelSwitchOnWindowError();
        provisioner_.poll();
#endif
        const bool nativeStopped = shutdown_.poll(provisioner_);
#if defined(BLINKER_ESP32_PROVISIONING_DUAL)
        // Native retirement closes the last in-flight writer before this read.
        // end() may clear its status, but must not erase the window's first error.
        cancelSwitchOnWindowError();
#endif
        cloud_.stop();
        direct_.resetProfile();
        if (!nativeStopped || provisioner_.state() != Esp32WifiProvState::Stopped)
            return false; // Timeout/END request is not native-owner release.
        if (!extension_.enterMaintenance()) return false;
#if defined(BLINKER_ESP32_PROVISIONING_DUAL)
        const Result directStopped = direct_.retireForProvisioning();
        if (!directStopped) {
            extension_.leaveMaintenance();
            if (directStopped.code() != ErrorCode::WouldBlock &&
                state_ != Esp32WifiBleProductState::Fault) {
                switchPending_ = false;
                state_ = Esp32WifiBleProductState::Fault;
                lastError_ = directStopped.code();
            }
            return false;
        }
#endif
        stack_.end();
        extension_.leaveMaintenance();
        stopPending_ = false;
        if (state_ == Esp32WifiBleProductState::Stopped) lastError_ = ErrorCode::Ok;
        return true;
    }

    Platform platform_;
    DeviceKeyWifiStack<Platform> stack_;
#if defined(BLINKER_INTERNAL_PROVISION_MODE_MAINTENANCE) && BLINKER_INTERNAL_PROVISION_MODE_MAINTENANCE
    ProvisioningModeMaintenance maintenance_; // Outlives Direct wrapper and native adapter.
#endif
    DirectBleExtension<Platform> direct_;
    Extension extension_; // Outlives provisioner_ during reverse-order destruction.
    DeviceKeyProvisioningEndpoint endpoint_;
#if defined(BLINKER_INTERNAL_ESP32_WIFIPROV_REKEY) && BLINKER_INTERNAL_ESP32_WIFIPROV_REKEY
    Esp32WiFiProvRekeyCandidate rekey_; // Outlives all SDK callbacks/provisioner_.
#endif
#if defined(BLINKER_INTERNAL_PROVISION_MODE_MAINTENANCE) && BLINKER_INTERNAL_PROVISION_MODE_MAINTENANCE
    static Result maintenanceSwitch(void* owner,ProvisioningTransport target) {
        return static_cast<Esp32WifiBleProduct*>(owner)->switchProvisioningIntent(target);
    }
#endif
#if defined(BLINKER_INTERNAL_ESP32_DUAL_PROVISIONED_TASKS) && BLINKER_INTERNAL_ESP32_DUAL_PROVISIONED_TASKS
    // One bounded RAM candidate that outlives the manager callbacks.
    static_assert(sizeof(WifiCredentialProfile) <= 104U, "Unexpected WiFi candidate size");
    WifiCredentialProfile pendingWifi_;
#endif
    Esp32WifiProvAdapter provisioner_;
    BasicWifiCloudLifecycle<WifiConnectionLifecycle,
        typename DeviceKeyWifiStack<Platform>::CloudTransport> cloud_;
    Client* client_;
    char serviceName_[32U];
    uint32_t provisioningStartedMs_;
    Esp32WifiBleProductState state_;
    ErrorCode lastError_;
    bool stopPending_;
    DeferredProvisioningShutdown shutdown_;
    InitialProvisioningWindowIntent initialProvisioning_;
#if defined(BLINKER_ESP32_PROVISIONING_DUAL)
    ProvisioningTransport provisioningTransport_, requestedTransport_;
    bool switchPending_ : 1;
    bool switchFromProvisioning_ : 1;
#endif

    Esp32WifiBleProduct(const Esp32WifiBleProduct&);
    Esp32WifiBleProduct& operator=(const Esp32WifiBleProduct&);
};

#if defined(BLINKER_ENABLE_TASKS) && BLINKER_ENABLE_TASKS
typedef Esp32WifiBleProduct<Esp32WifiBlePlatform,
    Esp32ProvisionedTaskExtension<DeviceKeyWifiStack<Esp32WifiBlePlatform>, BLINKER_TASK_CAPACITY> >
#else
typedef Esp32WifiBleProduct<Esp32WifiBlePlatform>
#endif
    Esp32OfficialWifiBleProduct;

inline Esp32OfficialWifiBleProduct& esp32WifiBleProduct() {
    static Esp32OfficialWifiBleProduct instance;
    return instance;
}

} // namespace official_detail

#if defined(BLINKER_ENABLE_TASKS) && BLINKER_ENABLE_TASKS
template <>
struct TaskSupport<facade_detail::WifiBleProfile> {
    template <typename... T>
    static Result configure(Property<T>&... properties) {
        return official_detail::esp32WifiBleProduct().extension().configure(properties...);
    }
};
#endif

inline IProductLifecycle& lifecycle(facade_detail::WifiBleProfile) {
    return official_detail::esp32WifiBleProduct().lifecycle();
}

} // namespace integration
} // namespace blinker

#endif
