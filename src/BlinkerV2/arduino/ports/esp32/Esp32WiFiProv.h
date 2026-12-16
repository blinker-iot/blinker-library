#ifndef BLINKER_V2_ARDUINO_ESP32_WIFI_PROV_H
#define BLINKER_V2_ARDUINO_ESP32_WIFI_PROV_H

#if !defined(ARDUINO_ARCH_ESP32)
#error "Esp32WiFiProv requires an ESP32 Arduino target"
#endif

#include <BlinkerV2/interface/IWifiCredentialSink.h>
#include <BlinkerV2/provisioning/DeviceKeyProvisioningEndpoint.h>
#if defined(BLINKER_INTERNAL_ESP32_DUAL_PROVISIONED_TASKS) && BLINKER_INTERNAL_ESP32_DUAL_PROVISIONED_TASKS
#include <BlinkerV2/core/SecureMemory.h>
#include <BlinkerV2/interface/IClock.h>
#include <BlinkerV2/provisioning/WifiCredentialStore.h>
#endif

#if defined(BLINKER_INTERNAL_PROVISION_MODE_MAINTENANCE) && BLINKER_INTERNAL_PROVISION_MODE_MAINTENANCE
#if !defined(BLINKER_ESP32_PROVISIONING_DUAL) || BLINKER_ESP32_PROVISIONING_DUAL != 1
#error "Authenticated maintenance requires the complete dual product"
#endif
#include <BlinkerV2/provisioning/ProvisioningModeMaintenance.h>
#include <BlinkerV2/security/ProvisioningNativeSessions.h>
#endif
#include <network_provisioning/manager.h>

#include <stdint.h>
#if defined(BLINKER_ESP32_PROVISIONING_DUAL) && BLINKER_ESP32_PROVISIONING_DUAL == 1
#include <atomic>
#endif

namespace blinker {

#if defined(BLINKER_INTERNAL_ESP32_WIFIPROV_REKEY) && BLINKER_INTERNAL_ESP32_WIFIPROV_REKEY
class Esp32WiFiProvRekeyCandidate;
#endif

enum class Esp32WifiProvState : uint8_t {
    Stopped = 0U,
    Running,
    Complete,
    Fault
};

struct Esp32WifiProvConfig {
    enum : uint32_t { wifiBleWindowMillis = 10UL * 60UL * 1000UL };
    const network_prov_scheme_t* scheme;
    const char* serviceName;
    const char* proofOfPossession;
    const char* serviceKey;

    Esp32WifiProvConfig()
        : scheme(nullptr),
          serviceName(nullptr),
          proofOfPossession(nullptr),
          serviceKey(nullptr) {}
};

// The selected implementation is included only by products that own a
// provisioning phase. This prevents Arduino's global .cpp dependency scan
// from pulling Wi-Fi into BLE-only sketches. ESP32 products select BLE by
// default and may explicitly select SoftAP on constrained deployments.
inline Esp32WifiProvConfig esp32BleWifiProvConfig(
    const char* serviceName,
    const char* proofOfPossession);
inline Esp32WifiProvConfig esp32SoftApWifiProvConfig(
    const char* serviceName,
    const char* proofOfPossession,
    const char* serviceKey);

// This adapter controls the Blinker journal. The SDK applies the station
// configuration before CRED_RECV and owns its separate persistence policy.
class Esp32WifiProvAdapter {
#if defined(BLINKER_INTERNAL_ESP32_DUAL_PROVISIONED_TASKS) && BLINKER_INTERNAL_ESP32_DUAL_PROVISIONED_TASKS
    using NetworkStore = WifiCredentialStore;
#else
    using NetworkStore = IWifiCredentialSink;
#endif
public:
    Esp32WifiProvAdapter(
        DeviceKeyProvisioningEndpoint& deviceKey,
        NetworkStore& wifiCredentials
#if defined(BLINKER_INTERNAL_ESP32_DUAL_PROVISIONED_TASKS) && BLINKER_INTERNAL_ESP32_DUAL_PROVISIONED_TASKS
        , WifiCredentialProfile& pendingWifi, const IClock& clock
#endif
    );
    ~Esp32WifiProvAdapter();

    Result begin(const Esp32WifiProvConfig& config
#if defined(BLINKER_INTERNAL_ESP32_DUAL_PROVISIONED_TASKS) && BLINKER_INTERNAL_ESP32_DUAL_PROVISIONED_TASKS
        , uint32_t windowStartedMs
#endif
#if defined(BLINKER_INTERNAL_ESP32_WIFIPROV_REKEY) && BLINKER_INTERNAL_ESP32_WIFIPROV_REKEY
        , Esp32WiFiProvRekeyCandidate* rekey = nullptr
#endif
    );
#if defined(BLINKER_INTERNAL_PROVISION_MODE_MAINTENANCE) && BLINKER_INTERNAL_PROVISION_MODE_MAINTENANCE
    void setModeMaintenance(ProvisioningModeMaintenance* m) { maintenance_=m; }
    bool maintenanceReady() const { return maintenance_ && state()==Esp32WifiProvState::Running && windowError()==ErrorCode::Ok && nativeStarted_ && endpointReady_ && serviceStarted_ && !dualIsClosing(); }
#endif
    void poll();
    void end();

    // True only after actual manager deinitialization (or no manager start),
    // never because an END request or a bounded shutdown timeout elapsed.
    bool shutdownComplete() const {
#if defined(BLINKER_ESP32_PROVISIONING_DUAL) && BLINKER_ESP32_PROVISIONING_DUAL == 1
        return dualShutdownComplete();
#else
        return !managerInitialized_;
#endif
    }

    Esp32WifiProvState state() const {
#if defined(BLINKER_ESP32_PROVISIONING_DUAL) && BLINKER_ESP32_PROVISIONING_DUAL == 1
        return static_cast<Esp32WifiProvState>(state_.load());
#else
        return static_cast<Esp32WifiProvState>(state_);
#endif
    }
    ErrorCode lastError() const {
#if defined(BLINKER_ESP32_PROVISIONING_DUAL) && BLINKER_ESP32_PROVISIONING_DUAL == 1
        return static_cast<ErrorCode>(lastError_.load());
#else
        return static_cast<ErrorCode>(lastError_);
#endif
    }
    bool deviceKeyInstalled() const { return keyInstalled_; }
#if defined(BLINKER_ESP32_PROVISIONING_DUAL) && BLINKER_ESP32_PROVISIONING_DUAL == 1
    // First business failure in this claimed window; successful teardown is
    // not evidence that the operation which preceded it succeeded.
    ErrorCode windowError() const {
        return static_cast<ErrorCode>(windowError_.load());
    }
#endif
    bool wifiCredentialsCommitted() const {
        return credentialsCommitted_;
    }

private:
    static void onEvent(
        void* context,
        network_prov_cb_event_t event,
        void* eventData);
    static esp_err_t onRequest(
        uint32_t sessionId,
        const uint8_t* input,
        ssize_t inputSize,
        uint8_t** output,
        ssize_t* outputSize,
        void* context);

#if defined(BLINKER_INTERNAL_PROVISION_MODE_MAINTENANCE) && BLINKER_INTERNAL_PROVISION_MODE_MAINTENANCE
    static esp_err_t onMaintenance(uint32_t,const uint8_t*,ssize_t,uint8_t**,ssize_t*,void*);
    ProvisioningModeMaintenance* maintenance_=nullptr;
    std::atomic<bool> nativeStarted_{false}, endpointReady_{false};
#endif
    void handleEvent(
        network_prov_cb_event_t event,
        void* eventData);
    Result receiveCredentials(const void* eventData);
    bool shutdownManager();
    void fail(ErrorCode error);
    static ErrorCode mapPlatformError(int error);
    static bool validText(
        const char* value,
        size_t minimum,
        size_t maximum);

    DeviceKeyProvisioningEndpoint& deviceKey_;
    NetworkStore& wifiCredentials_;
#if defined(BLINKER_INTERNAL_ESP32_DUAL_PROVISIONED_TASKS) && BLINKER_INTERNAL_ESP32_DUAL_PROVISIONED_TASKS
    WifiCredentialProfile& pendingWifi_;
    const IClock& clock_;
    uint32_t windowStartedMs_ = 0U;
    static bool sameNetwork(const WifiNetworkConfig& a, const WifiNetworkConfig& b);
    Result prepareCandidateSlot(const WifiNetworkConfig& candidate);
    void commitConnectedNetwork();
#endif
#if defined(BLINKER_ESP32_PROVISIONING_DUAL) && BLINKER_ESP32_PROVISIONING_DUAL == 1
    typedef std::atomic<uint8_t> StateByte;
    typedef std::atomic<bool> StateFlag;
    StateByte windowError_{static_cast<uint8_t>(ErrorCode::Ok)};
    uint32_t callbackEpoch_ = 0U;
    StateFlag shutdownPending_{false};
    StateFlag deinitObserved_{false};
    bool deinitDispatched_ = false;
    bool claimDualWindow();
    void finishDualDispatch();
    bool finishDualBegin();
    void requestDualClose();
    bool dualIsClosing() const;
    bool dualShutdownComplete() const;
    void* dualContext() const;
    static Esp32WifiProvAdapter* enterDual(void* context, bool lifecycle);
    static void leaveDual(Esp32WifiProvAdapter* self);
#else
    typedef volatile uint8_t StateByte;
    typedef volatile bool StateFlag;
#endif
    StateByte state_;
    StateByte lastError_;
    StateFlag keyInstalled_;
    StateFlag credentialsCommitted_;
    StateFlag wifiSucceeded_;
    StateFlag ended_;
    StateFlag managerInitialized_;
    StateFlag serviceStarted_;
    StateFlag stopRequested_;
#if defined(BLINKER_INTERNAL_ESP32_WIFIPROV_REKEY) && BLINKER_INTERNAL_ESP32_WIFIPROV_REKEY
    Esp32WiFiProvRekeyCandidate* rekey_ = nullptr;
    void releaseRekey();
#endif

    Esp32WifiProvAdapter(const Esp32WifiProvAdapter&);
    Esp32WifiProvAdapter& operator=(const Esp32WifiProvAdapter&);
};

#if UINTPTR_MAX <= UINT32_MAX
static_assert(
    sizeof(Esp32WifiProvAdapter) <=
#if defined(BLINKER_ESP32_PROVISIONING_DUAL) && BLINKER_ESP32_PROVISIONING_DUAL == 1
#if defined(BLINKER_INTERNAL_ESP32_WIFIPROV_REKEY) && BLINKER_INTERNAL_ESP32_WIFIPROV_REKEY
        44U,
#else
#if defined(BLINKER_INTERNAL_PROVISION_MODE_MAINTENANCE) && BLINKER_INTERNAL_PROVISION_MODE_MAINTENANCE
        48U,
#else
        40U,
#endif
#endif
#else
#if defined(BLINKER_INTERNAL_ESP32_WIFIPROV_REKEY) && BLINKER_INTERNAL_ESP32_WIFIPROV_REKEY
        24U,
#else
        20U,
#endif
#endif
    "ESP32 WiFiProv adapter exceeds its 32-bit ABI gate");
#endif

} // namespace blinker

#include "Esp32WiFiProv.ipp"

#endif
