#ifndef BLINKER_INTERNAL_DIRECT_BLE_EXTENSION_H
#define BLINKER_INTERNAL_DIRECT_BLE_EXTENSION_H
// Platform-independent production composition, shared verbatim with host tests.
// Kept once here so host composition exercises the exact production template.
#include <new>
#include "../config/TaskConfig.h"
#include "../../runtime/BleDirectProfile.h"
#include "../../transport/BleFrameTransport.h"
#include "../../security/ControllerHmacSha256Authorizer.h"
#include "../../provisioning/ControllerGrantVerifier.h"
#include "../../provisioning/ControllerControlCoordinator.h"
#include "../../provisioning/ControllerControlEndpoint.h"
#include "../../api/BlinkerFacade.h"
#if BLINKER_ENABLE_ADMIN_BLE_TASK_MANAGEMENT
#include "../../runtime/AdminBleTaskTransport.h"
#endif
#if defined(BLINKER_INTERNAL_PROVISION_MODE_MAINTENANCE) && BLINKER_INTERNAL_PROVISION_MODE_MAINTENANCE
#include "../../runtime/NetworkMaintenanceTransport.h"
#endif
#if defined(BLINKER_INTERNAL_PROVISION_MODE_MAINTENANCE) && BLINKER_INTERNAL_PROVISION_MODE_MAINTENANCE && \
    defined(BLINKER_INTERNAL_ESP32_DUAL_PROVISIONED_TASKS) && BLINKER_INTERNAL_ESP32_DUAL_PROVISIONED_TASKS
#define BLINKER_DIRECT_MAINTENANCE_ADMIN 1
#else
#define BLINKER_DIRECT_MAINTENANCE_ADMIN 0
#endif
namespace blinker { namespace integration { namespace official_detail {
template <typename Platform>
class DirectBleExtension {
public:
    DirectBleExtension(
        Platform& platform,
        const DeviceInstanceId& deviceInstance,
        IClock& clock,
        IRandom& random)
        : platform_(platform),
          access_(platform.deviceAccessStore()),
          directProfile_(
              deviceInstance,
              access_,
              random,
              clock),
          rx_(),
          tx_(),
          packet_(),
          transport_(
              platform.bleLink(),
              clock,
              platform.noiseCrypto(),
              MutableByteSpan(rx_, sizeof(rx_)),
              MutableByteSpan(tx_, sizeof(tx_)),
              MutableByteSpan(packet_, sizeof(packet_)),
              MutableByteSpan(plaintext_, sizeof(plaintext_)),
              transportConfig()),
#if BLINKER_ENABLE_ADMIN_BLE_TASK_MANAGEMENT
          adminPeer_(transport_), adminTransport_(nullptr),
#elif BLINKER_DIRECT_MAINTENANCE_ADMIN
          adminPeer_(transport_),
#endif
          sessions_(),
          authorizer_(
              access_,
              random,
#if BLINKER_ENABLE_ADMIN_BLE_TASK_MANAGEMENT || BLINKER_DIRECT_MAINTENANCE_ADMIN
              adminPeer_,
#else
              transport_,
#endif
              sessions_,
              BLINKER_BLE_MAX_SESSIONS,
              security::ControllerAuthTransportPolicy::EstablishDirectSecure),
          grantVerifier_(platform.serverSignatureVerifier()),
          controlCoordinator_(
              deviceInstance,
              access_,
              access_,
              grantVerifier_,
              &access_),
          controlWorkspace_(),
          controlEndpoint_(
              controlCoordinator_,
              random,
              MutableByteSpan(
                  controlWorkspace_,
                  sizeof(controlWorkspace_))),
          client_(nullptr) {}

#if BLINKER_ENABLE_ADMIN_BLE_TASK_MANAGEMENT
    void configureAdminTasks(TaskCommandAdapter& adapter, IAdminBleCurrentAuthority& authority, IClock& clock) {
        if (adminTransport_ == nullptr)
            adminTransport_ = new (adminStorage_) AdminBleTaskTransport(transport_, clock, adapter, adminPeer_, authority,
                MutableByteSpan(adminWorkspace_, sizeof(adminWorkspace_)), true, &transport_);
    }
#if BLINKER_ENABLE_ADMIN_BLE_TASK_TYPED_GRANTS
    bool adminExchangePending() const {
#if BLINKER_DIRECT_MAINTENANCE_ADMIN
        // Share the same bounded dial delay with task reads and writes.
        if (networkTransport_ && networkTransport_->exchangePending(transport_)) return true;
#endif
        return adminTransport_ && adminTransport_->exchangePending();
    }
#endif
    void releaseAdminTasks() {
#if defined(BLINKER_INTERNAL_PROVISION_MODE_MAINTENANCE) && BLINKER_INTERNAL_PROVISION_MODE_MAINTENANCE
        releaseModeMaintenance();
#endif
        if (adminTransport_) { adminTransport_->~AdminBleTaskTransport(); adminTransport_ = nullptr; }
    }
    ~DirectBleExtension() {
#if defined(BLINKER_INTERNAL_PROVISION_MODE_MAINTENANCE) && BLINKER_INTERNAL_PROVISION_MODE_MAINTENANCE
        releaseModeMaintenance();
#endif
        releaseAdminTasks();
    }
#endif
#if defined(BLINKER_INTERNAL_PROVISION_MODE_MAINTENANCE) && BLINKER_INTERNAL_PROVISION_MODE_MAINTENANCE && !BLINKER_ENABLE_ADMIN_BLE_TASK_MANAGEMENT
    ~DirectBleExtension(){releaseModeMaintenance();}
#endif
#if defined(BLINKER_INTERNAL_PROVISION_MODE_MAINTENANCE) && BLINKER_INTERNAL_PROVISION_MODE_MAINTENANCE
    void releaseModeMaintenance(){if(networkTransport_){networkTransport_->~NetworkMaintenanceTransport();networkTransport_=nullptr;}}
    bool hasQueuedFrame() const { return transport_.queuedFrameCount() != 0; }
    void configureModeMaintenance(ProvisioningModeMaintenance& m) {
        if(!networkTransport_)networkTransport_=new(networkStorage_) NetworkMaintenanceTransport(baseTransport(),m);
    }
#if BLINKER_DIRECT_MAINTENANCE_ADMIN
    template<class Owner>
    void configureModeMaintenance(ProvisioningModeMaintenance& m, Owner& owner) {
        if (!networkTransport_)
            networkTransport_ = new(networkStorage_) NetworkMaintenanceTransport(baseTransport(), m, adminPeer_, owner);
    }
#endif
#endif
    IFrameTransport& localTransport() {
#if defined(BLINKER_INTERNAL_PROVISION_MODE_MAINTENANCE) && BLINKER_INTERNAL_PROVISION_MODE_MAINTENANCE
        if(networkTransport_)return *networkTransport_;
#endif
        return baseTransport();
    }
    IFrameTransport& baseTransport() {
#if BLINKER_ENABLE_ADMIN_BLE_TASK_MANAGEMENT
        if (adminTransport_) return *adminTransport_;
#endif
        return transport_;
    }
    Result prepare() {
        ble::ModeProfile profile;
        Result result = directProfile_.make(
            transport_.sessionRevision(), profile);
        if (result) {
            result = platform_.bleLink().configureBleProfile(profile);
        }
        return result;
    }

    Result poll() {
        if (!directProfile_.refreshDue(
                platform_.bleLink().sessionCount(),
                transport_.sessionRevision())) {
            return Result::success();
        }
        ble::ModeProfile profile;
        Result result = directProfile_.make(
            transport_.sessionRevision(), profile);
        if (result) {
            result = platform_.bleLink().refreshBleProfile(profile);
        }
        if (!result) {
            directProfile_.requestRefresh();
            if (result.code() == ErrorCode::StateConflict ||
                result.code() == ErrorCode::WouldBlock) {
                return Result::success();
            }
        }
        return result;
    }

    void resetProfile() { directProfile_.reset(); }

#if defined(BLINKER_ESP32_PROVISIONING_DUAL)
    Result retireForProvisioning() {
#if BLINKER_ENABLE_ADMIN_BLE_TASK_MANAGEMENT
        // Retire the wrapper/session before asking the original HAL owner to stop.
        // Disabled products retain the original direct-HAL shutdown sequence.
        if (adminTransport_) adminTransport_->stop();
#endif
        const Result result = platform_.bleLink().tryStop();
        if (!result) return result;
        return platform_.bleLink().shutdownComplete()
            ? Result::success() : Result::failure(ErrorCode::WouldBlock);
    }
#endif

    Result attach(Client& client) {
        if (client_ != nullptr) {
            return client_ == &client
                       ? Result::success()
                       : Result::failure(ErrorCode::AlreadyExists);
        }

        const Result result = client.addTransport(
            localTransport(), TransportLifecyclePolicy::Managed,
            TransportAccess(&authorizer_, &controlEndpoint_));
        if (!result) return result;
        client_ = &client;
        return Result::success();
    }

    void detach(Client& client) {
        if (client_ != &client) return;
        if (client.removeTransport(localTransport())) client_ = nullptr;
    }

    uint16_t capabilities() const {
        return ProductCapabilityDirectBleData;
    }

private:
    static BleFrameTransportConfig transportConfig() {
        BleFrameTransportConfig config;
        config.maxFrameSize = BLINKER_DEVICE_FRAME_SIZE;
        return config;
    }

#if defined(BLINKER_INTERNAL_PROVISION_MODE_MAINTENANCE) && BLINKER_INTERNAL_PROVISION_MODE_MAINTENANCE
    alignas(NetworkMaintenanceTransport) unsigned char networkStorage_[sizeof(NetworkMaintenanceTransport)];
    NetworkMaintenanceTransport* networkTransport_=nullptr;
#endif
    Platform& platform_;
    IDeviceAccessStore& access_;
    BleDirectProfileProvider directProfile_;
    enum : size_t {
        directRecordSize =
            BLINKER_DEVICE_FRAME_SIZE + security::kDirectSecureOverhead
    };
    uint8_t rx_[directRecordSize * BLINKER_BLE_MAX_SESSIONS];
    uint8_t tx_[directRecordSize * BLINKER_BLE_MAX_TX_FRAMES];
    uint8_t packet_[Platform::maximumBlePacketSize];
    uint8_t plaintext_[BLINKER_DEVICE_FRAME_SIZE];
    BleFrameTransport transport_;
#if BLINKER_ENABLE_ADMIN_BLE_TASK_MANAGEMENT || BLINKER_DIRECT_MAINTENANCE_ADMIN
    AdminBlePeerController adminPeer_;
#endif
#if BLINKER_ENABLE_ADMIN_BLE_TASK_MANAGEMENT
    alignas(AdminBleTaskTransport) unsigned char adminStorage_[sizeof(AdminBleTaskTransport)];
    uint8_t adminWorkspace_[212];
    AdminBleTaskTransport* adminTransport_;
#endif
    security::ControllerAuthSession sessions_[BLINKER_BLE_MAX_SESSIONS];
    security::ControllerHmacSha256Authorizer authorizer_;
    ControllerGrantVerifier grantVerifier_;
    ControllerControlCoordinator controlCoordinator_;
    uint8_t controlWorkspace_[kControllerControlWorkspaceSize];
    ControllerControlEndpoint controlEndpoint_;
    Client* client_;

    DirectBleExtension(const DirectBleExtension&);
    DirectBleExtension& operator=(const DirectBleExtension&);
};


}}}
#undef BLINKER_DIRECT_MAINTENANCE_ADMIN
#endif
