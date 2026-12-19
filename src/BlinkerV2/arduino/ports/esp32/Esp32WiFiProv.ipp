#if defined(ARDUINO_ARCH_ESP32)

#include <WiFi.h>
#include <esp_err.h>
#include <esp_wifi.h>
#include <network_provisioning/manager.h>

#if defined(BLINKER_INTERNAL_ESP32_WIFIPROV_REKEY) && BLINKER_INTERNAL_ESP32_WIFIPROV_REKEY
#include "Esp32WiFiProvRekeyCandidate.h"
#endif

#if defined(BLINKER_ESP32_PROVISIONING_DUAL) && BLINKER_ESP32_PROVISIONING_DUAL == 1
#include <network_provisioning/scheme_ble.h>
#include <network_provisioning/scheme_softap.h>
#include <freertos/FreeRTOS.h>
#include <freertos/portmacro.h>
#elif defined(BLINKER_ESP32_PROVISIONING_SOFTAP)
#include <network_provisioning/scheme_softap.h>
#else
#include <network_provisioning/scheme_ble.h>
#endif

#include <stdlib.h>
#include <string.h>

#if defined(CONFIG_ESP_WIFI_REMOTE_ENABLED) && CONFIG_ESP_WIFI_REMOTE_ENABLED
#error "ESP32 WiFiProv requires native ESP32 Wi-Fi"
#endif

#if !defined(CONFIG_NETWORK_PROV_NETWORK_TYPE_WIFI) || \
    !CONFIG_NETWORK_PROV_NETWORK_TYPE_WIFI
#error "ESP32 Network Provisioning Wi-Fi support is disabled"
#endif

#if !defined(CONFIG_ESP_PROTOCOMM_SUPPORT_SECURITY_VERSION_1) || \
    !CONFIG_ESP_PROTOCOMM_SUPPORT_SECURITY_VERSION_1
#error "ESP32 Protocomm Security1 support is disabled"
#endif

namespace blinker {

#if defined(BLINKER_ESP32_PROVISIONING_SOFTAP) || \
    (defined(BLINKER_ESP32_PROVISIONING_DUAL) && BLINKER_ESP32_PROVISIONING_DUAL == 1)
inline Esp32WifiProvConfig esp32SoftApWifiProvConfig(
    const char* serviceName,
    const char* proofOfPossession,
    const char* serviceKey) {
    Esp32WifiProvConfig config;
    config.scheme = &network_prov_scheme_softap;
    config.serviceName = serviceName;
    config.proofOfPossession = proofOfPossession;
    config.serviceKey = serviceKey;
    return config;
}
#endif
#if !defined(BLINKER_ESP32_PROVISIONING_SOFTAP) || \
    (defined(BLINKER_ESP32_PROVISIONING_DUAL) && BLINKER_ESP32_PROVISIONING_DUAL == 1)
inline Esp32WifiProvConfig esp32BleWifiProvConfig(
    const char* serviceName,
    const char* proofOfPossession) {
    Esp32WifiProvConfig config;
    config.scheme = &network_prov_scheme_ble;
    config.serviceName = serviceName;
    config.proofOfPossession = proofOfPossession;
    return config;
}
#endif

namespace {

static const char kEndpointName[] = "blinker-config";

size_t boundedLength(const uint8_t* value, size_t capacity) {
    size_t length = 0U;
    while (length < capacity && value[length] != 0U) ++length;
    return length;
}

} // namespace

#if defined(BLINKER_ESP32_PROVISIONING_DUAL) && BLINKER_ESP32_PROVISIONING_DUAL == 1
namespace esp32_prov_dual_detail {
// The SDK manager is a process-wide singleton. Tokens are monotonically
// allocated opaque integers, never pointers to a recyclable window object.
// No token is reused, including across adapter instances; exhaustion refuses.
struct Esp32ProvDualRegistry {
    Esp32WifiProvAdapter* owner = nullptr;
    uint32_t epoch = 0U;
    uint32_t active = 0U;
    bool closing = false;
    bool dispatching = false;
};
inline Esp32ProvDualRegistry& dualRegistry() {
    static Esp32ProvDualRegistry value;
    return value;
}
inline portMUX_TYPE& dualMutex() {
    static portMUX_TYPE value = portMUX_INITIALIZER_UNLOCKED;
    return value;
}
struct Esp32ProvDualLock {
    Esp32ProvDualLock() { portENTER_CRITICAL(&dualMutex()); }
    ~Esp32ProvDualLock() { portEXIT_CRITICAL(&dualMutex()); }
};
#if UINTPTR_MAX <= UINT32_MAX
static_assert(sizeof(Esp32ProvDualRegistry) + sizeof(portMUX_TYPE) <= 40U,
              "Dual provisioning singleton exceeds its separate RAM bound");
#endif
}
using esp32_prov_dual_detail::Esp32ProvDualRegistry;
using esp32_prov_dual_detail::Esp32ProvDualLock;
using esp32_prov_dual_detail::dualRegistry;
inline bool Esp32WifiProvAdapter::claimDualWindow() {
    Esp32ProvDualLock lock;
    Esp32ProvDualRegistry& gate = dualRegistry();
    if (gate.owner != nullptr || gate.epoch == UINT32_MAX) return false;
    callbackEpoch_ = ++gate.epoch;
    gate.owner = this; gate.active = 0U; gate.closing = false;
    gate.dispatching = true;
    shutdownPending_ = false; deinitObserved_ = false; deinitDispatched_ = false;
    return true;
}
inline void* Esp32WifiProvAdapter::dualContext() const {
    return reinterpret_cast<void*>(static_cast<uintptr_t>(callbackEpoch_));
}
inline void Esp32WifiProvAdapter::finishDualDispatch() {
    Esp32ProvDualLock lock;
    if (dualRegistry().owner == this) dualRegistry().dispatching = false;
}
inline bool Esp32WifiProvAdapter::finishDualBegin() {
    Esp32ProvDualLock lock;
    Esp32ProvDualRegistry& gate = dualRegistry();
    gate.dispatching = false;
    if (gate.owner != this || gate.closing || deinitObserved_) return false;
    state_ = static_cast<uint8_t>(Esp32WifiProvState::Running);
    return true;
}
inline void Esp32WifiProvAdapter::requestDualClose() {
    Esp32ProvDualLock lock;
    if (dualRegistry().owner == this) dualRegistry().closing = true;
#if defined(BLINKER_INTERNAL_ESP32_DUAL_PROVISIONED_TASKS) && BLINKER_INTERNAL_ESP32_DUAL_PROVISIONED_TASKS
    clearWifiCredentialProfile(pendingWifi_);
#endif
}
inline bool Esp32WifiProvAdapter::dualIsClosing() const {
    Esp32ProvDualLock lock;
    return dualRegistry().owner != this || dualRegistry().closing || deinitObserved_;
}
inline bool Esp32WifiProvAdapter::dualShutdownComplete() const {
    Esp32ProvDualLock lock;
    const Esp32ProvDualRegistry& gate = dualRegistry();
    if (callbackEpoch_ == 0U) return !managerInitialized_;
    return gate.owner == this && gate.epoch == callbackEpoch_ &&
        gate.active == 0U && !gate.dispatching && deinitObserved_ &&
        !managerInitialized_;
}
inline Esp32WifiProvAdapter* Esp32WifiProvAdapter::enterDual(
    void* context, bool lifecycle) {
    Esp32WifiProvAdapter* self;
    {
        Esp32ProvDualLock lock;
        Esp32ProvDualRegistry& gate = dualRegistry();
        const uintptr_t epoch = reinterpret_cast<uintptr_t>(context);
        if (epoch == 0U || epoch != gate.epoch || gate.owner == nullptr ||
            (!lifecycle && (gate.closing || gate.owner->deinitObserved_)) ||
            gate.active == UINT32_MAX) return nullptr;
        ++gate.active;
        self = gate.owner;
    }
#if defined(BLINKER_INTERNAL_ESP32_DUAL_PROVISIONED_TASKS) && BLINKER_INTERNAL_ESP32_DUAL_PROVISIONED_TASKS
    // Pin this epoch before consulting the product clock outside the spinlock.
    // SDK callbacks can run between polls. Admit no new business at expiry,
    // but let already admitted work and END/DEINIT drain normally.
    if (!lifecycle && static_cast<uint32_t>(self->clock_.monotonicMillis() -
            self->windowStartedMs_) >= Esp32WifiProvConfig::wifiBleWindowMillis) {
        leaveDual(self);
        return nullptr;
    }
#endif
    return self;
}
inline void Esp32WifiProvAdapter::leaveDual(Esp32WifiProvAdapter* self) {
    Esp32ProvDualLock lock;
    Esp32ProvDualRegistry& gate = dualRegistry();
    if (gate.owner == self && gate.active != 0U) --gate.active;
}
#endif

inline Esp32WifiProvAdapter::Esp32WifiProvAdapter(
    DeviceKeyProvisioningEndpoint& deviceKey,
    NetworkStore& wifiCredentials
#if defined(BLINKER_INTERNAL_ESP32_DUAL_PROVISIONED_TASKS) && BLINKER_INTERNAL_ESP32_DUAL_PROVISIONED_TASKS
    , WifiCredentialProfile& pendingWifi, const IClock& clock
#endif
    )
    : deviceKey_(deviceKey),
      wifiCredentials_(wifiCredentials),
#if defined(BLINKER_INTERNAL_ESP32_DUAL_PROVISIONED_TASKS) && BLINKER_INTERNAL_ESP32_DUAL_PROVISIONED_TASKS
      pendingWifi_(pendingWifi), clock_(clock),
#endif
      state_(static_cast<uint8_t>(Esp32WifiProvState::Stopped)),
      lastError_(static_cast<uint8_t>(ErrorCode::Ok)),
      keyInstalled_(false),
      credentialsCommitted_(false),
      wifiSucceeded_(false),
      ended_(false),
      managerInitialized_(false),
      serviceStarted_(false),
      stopRequested_(false) {}

inline Esp32WifiProvAdapter::~Esp32WifiProvAdapter() {
    end();
}

inline bool Esp32WifiProvAdapter::validText(
    const char* value,
    size_t minimum,
    size_t maximum) {
    if (value == nullptr || minimum > maximum) return false;
    size_t length = 0U;
    while (value[length] != '\0' && length <= maximum) ++length;
    return length >= minimum && length <= maximum;
}

inline ErrorCode Esp32WifiProvAdapter::mapPlatformError(int error) {
    if (error == ESP_ERR_INVALID_ARG) return ErrorCode::InvalidArgument;
    if (error == ESP_ERR_INVALID_STATE) return ErrorCode::StateConflict;
    if (error == ESP_ERR_NO_MEM) return ErrorCode::CapacityExceeded;
    if (error == ESP_ERR_NOT_SUPPORTED) {
        return ErrorCode::UnsupportedFeature;
    }
    return ErrorCode::InternalError;
}

inline void Esp32WifiProvAdapter::fail(ErrorCode error) {
#if defined(BLINKER_ESP32_PROVISIONING_DUAL) && BLINKER_ESP32_PROVISIONING_DUAL == 1
    uint8_t expected = static_cast<uint8_t>(ErrorCode::Ok);
    windowError_.compare_exchange_strong(expected, static_cast<uint8_t>(
        error == ErrorCode::Ok ? ErrorCode::InternalError : error));
#endif
    lastError_ = static_cast<uint8_t>(
        error == ErrorCode::Ok ? ErrorCode::InternalError : error);
    state_ = static_cast<uint8_t>(Esp32WifiProvState::Fault);
}

inline Result Esp32WifiProvAdapter::begin(
    const Esp32WifiProvConfig& config
#if defined(BLINKER_INTERNAL_ESP32_DUAL_PROVISIONED_TASKS) && BLINKER_INTERNAL_ESP32_DUAL_PROVISIONED_TASKS
    , uint32_t windowStartedMs
#endif
#if defined(BLINKER_INTERNAL_ESP32_WIFIPROV_REKEY) && BLINKER_INTERNAL_ESP32_WIFIPROV_REKEY
    , Esp32WiFiProvRekeyCandidate* rekey
#endif
    ) {
    if (state() != Esp32WifiProvState::Stopped || managerInitialized_) {
        return Result::failure(ErrorCode::StateConflict);
    }
    if (!validText(config.serviceName, 1U, 31U) ||
        (config.proofOfPossession != nullptr &&
         !validText(config.proofOfPossession, 1U, 64U)) ||
        config.scheme == nullptr ||
        (config.serviceKey != nullptr &&
         !validText(config.serviceKey, 8U, 63U))) {
        return Result::failure(ErrorCode::InvalidArgument);
    }
#if defined(BLINKER_ESP32_PROVISIONING_DUAL) && BLINKER_ESP32_PROVISIONING_DUAL == 1
    if (!claimDualWindow()) return Result::failure(ErrorCode::StateConflict);
#if defined(BLINKER_INTERNAL_ESP32_DUAL_PROVISIONED_TASKS) && BLINKER_INTERNAL_ESP32_DUAL_PROVISIONED_TASKS
    // Switching transport inherits the original window, even across millis wrap.
    windowStartedMs_ = windowStartedMs;
#endif
    // Claim excludes old callbacks before a fresh window can clear evidence.
    windowError_ = static_cast<uint8_t>(ErrorCode::Ok);
#endif

    deviceKey_.reset();
    keyInstalled_ = false;
    credentialsCommitted_ = false;
    wifiSucceeded_ = false;
    ended_ = false;
    serviceStarted_ = false;
    stopRequested_ = false;
    lastError_ = static_cast<uint8_t>(ErrorCode::Ok);

#if defined(BLINKER_INTERNAL_ESP32_WIFIPROV_REKEY) && BLINKER_INTERNAL_ESP32_WIFIPROV_REKEY
    // This binary admits only the explicit rooted BLE window; missing PoP
    // or a null candidate cannot silently select the legacy write endpoint.
    if (rekey == nullptr || !validText(config.proofOfPossession, 1U, 64U)) {
#if defined(BLINKER_ESP32_PROVISIONING_DUAL) && BLINKER_ESP32_PROVISIONING_DUAL == 1
        deinitObserved_ = true; finishDualDispatch(); (void)shutdownManager();
#endif
        return Result::failure(ErrorCode::AuthenticationRequired);
    }
    const Result scoped = rekey->beginWindow();
    if (!scoped) {
#if defined(BLINKER_ESP32_PROVISIONING_DUAL) && BLINKER_ESP32_PROVISIONING_DUAL == 1
        deinitObserved_ = true; finishDualDispatch(); (void)shutdownManager();
#endif
        return scoped;
    }
    rekey_ = rekey;
#endif

    // Set the Arduino WiFi preference before low-level initialization.
    // The provisioning SDK can still select its own storage during Apply.
    WiFi.persistent(false);
    (void)WiFi.STA.begin(false);

    network_prov_mgr_config_t manager = {};
    manager.scheme = *config.scheme;
    // Do not use a FREE_BLE/BTDM scheme handler. Those handlers release
    // controller memory irreversibly, while this product starts NimBLE Direct
    // after provisioning has fully stopped and de-initialized.
    manager.app_event_handler.event_cb = &Esp32WifiProvAdapter::onEvent;
    manager.app_event_handler.user_data = this;
#if defined(BLINKER_ESP32_PROVISIONING_DUAL) && BLINKER_ESP32_PROVISIONING_DUAL == 1
    manager.app_event_handler.user_data = dualContext();
#endif

    esp_err_t error = network_prov_mgr_init(manager);
    if (error != ESP_OK) {
#if defined(BLINKER_ESP32_PROVISIONING_DUAL) && BLINKER_ESP32_PROVISIONING_DUAL == 1
        // A failed init never grants authority to deinit a foreign manager.
        deinitObserved_ = true; finishDualDispatch(); (void)shutdownManager();
#endif
#if defined(BLINKER_INTERNAL_ESP32_WIFIPROV_REKEY) && BLINKER_INTERNAL_ESP32_WIFIPROV_REKEY
        releaseRekey();
#endif
        fail(mapPlatformError(error));
        return Result::failure(lastError());
    }
#if defined(BLINKER_ESP32_PROVISIONING_DUAL) && BLINKER_ESP32_PROVISIONING_DUAL == 1
    if (deinitObserved_) {
        finishDualDispatch(); (void)shutdownManager(); fail(ErrorCode::StateConflict);
        return Result::failure(ErrorCode::StateConflict);
    }
#endif
    managerInitialized_ = true;
#if defined(BLINKER_ESP32_PROVISIONING_DUAL) && BLINKER_ESP32_PROVISIONING_DUAL == 1
    if (dualIsClosing()) {
        shutdownPending_ = true; finishDualDispatch(); (void)shutdownManager();
        fail(ErrorCode::WouldBlock); return Result::failure(ErrorCode::WouldBlock);
    }
#endif

#if defined(BLINKER_INTERNAL_PROVISION_MODE_MAINTENANCE) && BLINKER_INTERNAL_PROVISION_MODE_MAINTENANCE
    nativeStarted_=false;endpointReady_=false;
#endif
    error = network_prov_mgr_endpoint_create(kEndpointName);
#if defined(BLINKER_INTERNAL_PROVISION_MODE_MAINTENANCE) && BLINKER_INTERNAL_PROVISION_MODE_MAINTENANCE
    if(error==ESP_OK && maintenance_) error=network_prov_mgr_endpoint_create("blinker-maint-v1");
#endif
    if (error == ESP_OK) {
        error = network_prov_mgr_start_provisioning(
            NETWORK_PROV_SECURITY_1,
            config.proofOfPossession,
            config.serviceName,
            config.serviceKey);
        serviceStarted_ = error == ESP_OK;
    }
    if (error == ESP_OK) {
        error = network_prov_mgr_endpoint_register(
            kEndpointName,
            &Esp32WifiProvAdapter::onRequest,
#if defined(BLINKER_ESP32_PROVISIONING_DUAL) && BLINKER_ESP32_PROVISIONING_DUAL == 1
            dualContext());
#else
            this);
#endif
    }
#if defined(BLINKER_INTERNAL_PROVISION_MODE_MAINTENANCE) && BLINKER_INTERNAL_PROVISION_MODE_MAINTENANCE
    if(error==ESP_OK && maintenance_) {
        error=network_prov_mgr_endpoint_register("blinker-maint-v1", &Esp32WifiProvAdapter::onMaintenance, dualContext());
        endpointReady_=error==ESP_OK;
    }
#endif
    if (error != ESP_OK) {
        const ErrorCode mapped = mapPlatformError(error);
#if defined(BLINKER_ESP32_PROVISIONING_DUAL) && BLINKER_ESP32_PROVISIONING_DUAL == 1
        finishDualDispatch();
#endif
        const bool stopped = shutdownManager();
#if defined(BLINKER_INTERNAL_ESP32_WIFIPROV_REKEY) && BLINKER_INTERNAL_ESP32_WIFIPROV_REKEY
        if (stopped) releaseRekey();
#else
        (void)stopped;
#endif
        fail(mapped);
        return Result::failure(mapped);
    }

#if defined(BLINKER_ESP32_PROVISIONING_DUAL) && BLINKER_ESP32_PROVISIONING_DUAL == 1
    if (!finishDualBegin()) {
        (void)shutdownManager(); fail(ErrorCode::WouldBlock);
        return Result::failure(ErrorCode::WouldBlock);
    }
#else
    state_ = static_cast<uint8_t>(Esp32WifiProvState::Running);
#endif
    return Result::success();
}

inline void Esp32WifiProvAdapter::onEvent(
    void* context,
    network_prov_cb_event_t event,
    void* eventData) {
#if defined(BLINKER_ESP32_PROVISIONING_DUAL) && BLINKER_ESP32_PROVISIONING_DUAL == 1
    Esp32WifiProvAdapter* self = enterDual(context,
        event == NETWORK_PROV_END || event == NETWORK_PROV_DEINIT);
    if (self != nullptr) { self->handleEvent(event, eventData); leaveDual(self); }
#else
    Esp32WifiProvAdapter* self =
        static_cast<Esp32WifiProvAdapter*>(context);
    if (self != nullptr) self->handleEvent(event, eventData);
#endif
}

inline void Esp32WifiProvAdapter::handleEvent(
    network_prov_cb_event_t event,
    void* eventData) {
#if defined(BLINKER_INTERNAL_ESP32_DUAL_PROVISIONED_TASKS) && BLINKER_INTERNAL_ESP32_DUAL_PROVISIONED_TASKS
    // END retires credential callbacks, but only DEINIT releases the manager.
    if (event == NETWORK_PROV_END || event == NETWORK_PROV_DEINIT) requestDualClose();
#endif
#if defined(BLINKER_INTERNAL_PROVISION_MODE_MAINTENANCE) && BLINKER_INTERNAL_PROVISION_MODE_MAINTENANCE
    if(event==NETWORK_PROV_START)nativeStarted_=true;
    if(event==NETWORK_PROV_END||event==NETWORK_PROV_DEINIT){nativeStarted_=false;endpointReady_=false;}
#endif
    if (event == NETWORK_PROV_WIFI_CRED_RECV) {
#if defined(BLINKER_INTERNAL_ESP32_WIFIPROV_REKEY) && BLINKER_INTERNAL_ESP32_WIFIPROV_REKEY
        if (rekey_ == nullptr || !rekey_->acceptCredentials()) { fail(ErrorCode::AuthenticationRequired); return; }
#endif
        const Result result = receiveCredentials(eventData);
        if (!result) fail(result.code());
#if defined(BLINKER_INTERNAL_ESP32_DUAL_PROVISIONED_TASKS) && BLINKER_INTERNAL_ESP32_DUAL_PROVISIONED_TASKS
    } else if (event == NETWORK_PROV_WIFI_CRED_FAIL) {
        Esp32ProvDualLock lock;
        clearWifiCredentialProfile(pendingWifi_);
    } else if (event == NETWORK_PROV_WIFI_CRED_SUCCESS) {
        commitConnectedNetwork();
#else
    } else if (event == NETWORK_PROV_WIFI_CRED_SUCCESS) {
        wifiSucceeded_ = true;
#endif
    } else if (event == NETWORK_PROV_END) {
        serviceStarted_ = false;
        stopRequested_ = true;
    } else if (event == NETWORK_PROV_DEINIT) {
        managerInitialized_ = false;
        serviceStarted_ = false;
        ended_ = true;
#if defined(BLINKER_ESP32_PROVISIONING_DUAL) && BLINKER_ESP32_PROVISIONING_DUAL == 1
        deinitObserved_ = true;
#endif
    }
}

inline Result Esp32WifiProvAdapter::receiveCredentials(
    const void* eventData) {
    if (eventData == nullptr) {
        return Result::failure(ErrorCode::InvalidArgument);
    }
    const wifi_sta_config_t& native =
        *static_cast<const wifi_sta_config_t*>(eventData);
    const size_t ssidSize = boundedLength(native.ssid, sizeof(native.ssid));
    const size_t credentialSize =
        boundedLength(native.password, sizeof(native.password));

    WifiNetworkConfig candidate;
    candidate.ssid = ByteView(native.ssid, ssidSize);
    candidate.credential = ByteView(native.password, credentialSize);
    candidate.hidden = false;
    if (credentialSize == 0U) {
        candidate.authentication = WifiAuthentication::Open;
    } else if (native.threshold.authmode == WIFI_AUTH_WPA3_PSK) {
        candidate.authentication = WifiAuthentication::Wpa3Personal;
    } else if (native.threshold.authmode == WIFI_AUTH_WPA2_WPA3_PSK) {
        candidate.authentication = WifiAuthentication::Wpa2Wpa3Personal;
    } else {
        candidate.authentication = WifiAuthentication::Wpa2Personal;
    }
#if defined(BLINKER_INTERNAL_ESP32_DUAL_PROVISIONED_TASKS) && BLINKER_INTERNAL_ESP32_DUAL_PROVISIONED_TASKS
    // A failed connection can be followed by a different network in either
    // transport. Writing each attempt would consume both rollback slots.
    const Result valid = validateWifiNetworkConfig(candidate);
    if (!valid) return valid;
    Esp32ProvDualLock lock;
    // SUCCESS consumes this window's only write. Ignore replayed credentials
    // during completion, including while the store callback is still active.
    if (wifiSucceeded_) return Result::success();
    if (dualRegistry().closing || windowError() != ErrorCode::Ok)
        return Result::failure(ErrorCode::StateConflict);
    if (pendingWifi_.ssidLength) {
        // SUCCESS carries no attempt ID. Only an exact duplicate can reuse
        // the pending slot before the manager reports failure or success.
        if (sameNetwork(pendingWifi_.networkConfig(), candidate)) return Result::success();
        clearWifiCredentialProfile(pendingWifi_);
        return Result::failure(ErrorCode::StateConflict);
    }
    pendingWifi_.authentication = candidate.authentication;
    pendingWifi_.ssidLength = static_cast<uint8_t>(ssidSize);
    pendingWifi_.credentialLength = static_cast<uint8_t>(credentialSize);
    memcpy(pendingWifi_.ssid, native.ssid, ssidSize);
    memcpy(pendingWifi_.credential, native.password, credentialSize);
    return Result::success();
#else
    const Result result = wifiCredentials_.commit(candidate);
    if (result) credentialsCommitted_ = true;
    return result;
#endif
}

#if defined(BLINKER_INTERNAL_ESP32_DUAL_PROVISIONED_TASKS) && BLINKER_INTERNAL_ESP32_DUAL_PROVISIONED_TASKS
inline bool Esp32WifiProvAdapter::sameNetwork(
    const WifiNetworkConfig& a, const WifiNetworkConfig& b) {
    return a.authentication == b.authentication && a.hidden == b.hidden &&
           constantTimeEqual(a.ssid, b.ssid) && constantTimeEqual(a.credential, b.credential);
}

inline Result Esp32WifiProvAdapter::prepareCandidateSlot(const WifiNetworkConfig& candidate) {
    // Generation one has no predecessor. At exhaustion, leave the journal's
    // normal idempotence and SequenceConflict checks in control.
    const uint32_t generation = wifiCredentials_.activeGeneration();
    if (generation <= 1U || generation == UINT32_MAX) return Result::success();
    WifiCredentialProfile profile;
    Result result = wifiCredentials_.load(profile);
    const bool replacingCandidate = result && !profile.confirmed() &&
        !sameNetwork(profile.networkConfig(), candidate);
    clearWifiCredentialProfile(profile);
    if (!replacingCandidate) return result;

    // The station may not have confirmed B before provisioning reopens.
    // Select confirmed A durably before reusing B's slot. A failed write from
    // here on can no longer overwrite A. Never promote B on SDK success.
    result = wifiCredentials_.loadPrevious(profile);
    const bool restore = result && profile.confirmed();
    clearWifiCredentialProfile(profile);
    return restore ? wifiCredentials_.rollbackToPrevious() : result;
}

inline void Esp32WifiProvAdapter::commitConnectedNetwork() {
    WifiCredentialProfile connected;
    {
        Esp32ProvDualLock lock;
        if (dualRegistry().closing || wifiSucceeded_ || windowError() != ErrorCode::Ok ||
            !pendingWifi_.ssidLength) return;
        wifiSucceeded_ = true;
        connected = pendingWifi_;
        clearWifiCredentialProfile(pendingWifi_);
    }
    // Keep this callback admitted until storage returns, but never perform
    // NVS I/O with the radio registry's critical section held.
    const WifiNetworkConfig candidate = connected.networkConfig();
    Result result = prepareCandidateSlot(candidate);
    if (result) result = wifiCredentials_.commit(candidate);
    clearWifiCredentialProfile(connected);
    if (result) credentialsCommitted_ = true;
    else fail(result.code());
}
#endif

#if defined(BLINKER_INTERNAL_PROVISION_MODE_MAINTENANCE) && BLINKER_INTERNAL_PROVISION_MODE_MAINTENANCE
inline esp_err_t Esp32WifiProvAdapter::onMaintenance(uint32_t session,const uint8_t* input,ssize_t size,uint8_t** output,ssize_t* written,void* context) {
    if(!output||!written||size<0||size>ssize_t(ProvisioningModeMaintenance::maximumRequest))return ESP_ERR_INVALID_ARG;
    *output=nullptr;*written=0;
    auto*self=enterDual(context,false);if(!self)return ESP_ERR_INVALID_STATE;
    struct Exit{Esp32WifiProvAdapter*s;~Exit(){leaveDual(s);}}exit{self};
    if(!self->maintenance_||!self->maintenanceReady())return ESP_ERR_INVALID_STATE;
    // Native Collect releases a switch intent while copying the response.
    // Reserve the caller-owned output first so an allocation failure cannot
    // switch radios with ESP_ERR_NO_MEM as the only reply.
    const size_t capacity = size == 18 ? ProvisioningModeMaintenance::maximumResponse : 2U;
    auto* response = static_cast<uint8_t*>(malloc(capacity));
    if (!response) return ESP_ERR_NO_MEM;
    // Reap a closed connection before withCurrent holds the registry lock.
    // The new request still needs its own live decryption witness below.
    if(input && size == ssize_t(ProvisioningModeMaintenance::requestSize) && input[0]==1 && input[1]==1)
        self->maintenance_->retireBeforeNativeBegin(session);
    size_t n=0;
    Result r=Result::failure(ErrorCode::AuthenticationRequired);
    const bool observed=ProvisioningNativeSessions::instance().withCurrent(session,[&](uint32_t generation){
        r=self->maintenance_->receive(session,generation,ByteView(input,size_t(size)),MutableByteSpan(response,capacity),n);
    });
    if(!observed){free(response);return ESP_ERR_INVALID_STATE;}
    if(!r) {
        // Fixed PENDING poll result; no radio, auth/store or secret access here.
        if(r.code()!=ErrorCode::WouldBlock){free(response);return ESP_FAIL;}
        response[0]=1;response[1]=0x80;n=2;
    }
    *output=response;*written=ssize_t(n);return ESP_OK;
}
#endif

inline esp_err_t Esp32WifiProvAdapter::onRequest(
    uint32_t sessionId,
    const uint8_t* input,
    ssize_t inputSize,
    uint8_t** output,
    ssize_t* outputSize,
    void* context) {
    if (context == nullptr || output == nullptr || outputSize == nullptr ||
        inputSize < 0) {
        return ESP_ERR_INVALID_ARG;
    }
    *output = nullptr;
    *outputSize = 0;

#if defined(BLINKER_ESP32_PROVISIONING_DUAL) && BLINKER_ESP32_PROVISIONING_DUAL == 1
    Esp32WifiProvAdapter* current = enterDual(context, false);
    if (current == nullptr) return ESP_ERR_INVALID_STATE;
    // Every return below releases the same admitted epoch's callback count.
    struct Exit { Esp32WifiProvAdapter* self; ~Exit() { leaveDual(self); } } exit{current};
    Esp32WifiProvAdapter& self = *current;
#else
    Esp32WifiProvAdapter& self =
        *static_cast<Esp32WifiProvAdapter*>(context);
#endif
#if defined(BLINKER_INTERNAL_PROVISION_MODE_MAINTENANCE) && BLINKER_INTERNAL_PROVISION_MODE_MAINTENANCE
    if(self.maintenance_ && !self.maintenance_->beginConfigCallback())return ESP_ERR_INVALID_STATE;
    struct RootExit{ProvisioningModeMaintenance*m;~RootExit(){if(m)m->endConfigCallback();}}rootExit{self.maintenance_};
#endif
#if defined(BLINKER_INTERNAL_ESP32_WIFIPROV_REKEY) && BLINKER_INTERNAL_ESP32_WIFIPROV_REKEY
    if (self.rekey_ == nullptr || static_cast<size_t>(inputSize) > kWifiprovRekeyInstallRequestSize)
        return ESP_ERR_INVALID_STATE;
    uint8_t* const allocated = static_cast<uint8_t*>(malloc(kWifiprovRekeySuccessResponseSize));
    if (allocated == nullptr) return ESP_ERR_NO_MEM;
    size_t written = 0U;
    const Result handled = self.rekey_->handle(sessionId, ByteView(input, static_cast<size_t>(inputSize)),
        MutableByteSpan(allocated, kWifiprovRekeySuccessResponseSize), written);
    if (!handled || written == 0U || written > kWifiprovRekeySuccessResponseSize) {
        free(allocated);
        return ESP_FAIL;
    }
    *output = allocated;
    *outputSize = static_cast<ssize_t>(written);
    return ESP_OK;
#else
    (void)sessionId;
    uint8_t response[kDeviceKeyProvisioningMaxResponseSize] = {};
    size_t written = 0U;
    const Result result = self.deviceKey_.handle(
        ByteView(input, static_cast<size_t>(inputSize)),
        MutableByteSpan(response, sizeof(response)),
        written);
    if (!result) return ESP_FAIL;

    uint8_t* allocated = static_cast<uint8_t*>(malloc(written));
    if (allocated == nullptr) return ESP_ERR_NO_MEM;
    memcpy(allocated, response, written);
    *output = allocated;
    *outputSize = static_cast<ssize_t>(written);
    if (written >= kDeviceKeyProvisioningStatusResponseSize &&
        response[2] == static_cast<uint8_t>(
            DeviceKeyProvisioningStatus::Success)) {
        const uint8_t operation = response[1];
        if (operation == static_cast<uint8_t>(
                             DeviceKeyProvisioningOperation::Install) ||
            operation == static_cast<uint8_t>(
                             DeviceKeyProvisioningOperation::Bootstrap)) {
            self.keyInstalled_ = true;
        } else if (
            operation == static_cast<uint8_t>(
                             DeviceKeyProvisioningOperation::GetInfo) &&
            written >= kDeviceKeyProvisioningInfoResponseSize &&
            (response[3] & kDeviceKeyProvisioningHasDeviceKey) != 0U) {
            // Network-only reconfiguration preserves the durable DeviceKey.
            // A successful GetInfo is sufficient proof that cloud identity is
            // ready; requiring a redundant Install would rotate or rewrite an
            // unrelated credential merely to complete WiFi provisioning.
            self.keyInstalled_ = true;
        }
    }
    return ESP_OK;
#endif
}

inline void Esp32WifiProvAdapter::poll() {
#if defined(BLINKER_ESP32_PROVISIONING_DUAL) && BLINKER_ESP32_PROVISIONING_DUAL == 1
    if (shutdownPending_ || state() == Esp32WifiProvState::Fault) {
        (void)shutdownManager(); return;
    }
#endif
    if (state() == Esp32WifiProvState::Stopped ||
        state() == Esp32WifiProvState::Complete) {
        return;
    }
    if (state() == Esp32WifiProvState::Fault && !ended_ &&
        managerInitialized_ && !stopRequested_) {
        stopRequested_ = true;
        network_prov_mgr_stop_provisioning();
    }
    if (!ended_) return;

    if (!shutdownManager()) return;
    if (state() == Esp32WifiProvState::Fault) {
#if defined(BLINKER_INTERNAL_ESP32_WIFIPROV_REKEY) && BLINKER_INTERNAL_ESP32_WIFIPROV_REKEY
        releaseRekey();
#endif
        return;
    }
#if defined(BLINKER_INTERNAL_ESP32_WIFIPROV_REKEY) && BLINKER_INTERNAL_ESP32_WIFIPROV_REKEY
    if (rekey_ == nullptr || !credentialsCommitted_ || !wifiSucceeded_) {
        releaseRekey();
        fail(ErrorCode::NotConfigured);
        return;
    }
    const Result complete = rekey_->finishSuccessfulWindow();
    releaseRekey();
    if (!complete) { fail(complete.code()); return; }
#else
    if (!keyInstalled_ || !credentialsCommitted_ || !wifiSucceeded_) {
        fail(ErrorCode::NotConfigured);
        return;
    }
#endif
    lastError_ = static_cast<uint8_t>(ErrorCode::Ok);
    state_ = static_cast<uint8_t>(Esp32WifiProvState::Complete);
}

inline void Esp32WifiProvAdapter::end() {
#if defined(BLINKER_ESP32_PROVISIONING_DUAL) && BLINKER_ESP32_PROVISIONING_DUAL == 1
    const bool first = !shutdownPending_.exchange(true);
    requestDualClose();
    bool stopped = shutdownManager();
    if (!stopped && first) {
        const uint32_t startedAt = millis();
        while (!stopped && static_cast<uint32_t>(millis() - startedAt) < 3000U) {
            delay(1U); stopped = shutdownManager();
        }
    }
    if (!stopped) {
        // Cleanup latency is not a business failure. Preserve windowError_,
        // including a business WouldBlock reported by an in-flight callback.
        lastError_ = static_cast<uint8_t>(ErrorCode::WouldBlock);
        state_ = static_cast<uint8_t>(Esp32WifiProvState::Fault);
        return;
    }
    shutdownPending_ = false;
#else
    if (!shutdownManager()) {
        fail(ErrorCode::WouldBlock);
        return;
    }
#endif
#if defined(BLINKER_INTERNAL_ESP32_WIFIPROV_REKEY) && BLINKER_INTERNAL_ESP32_WIFIPROV_REKEY
    releaseRekey();
#endif
    deviceKey_.reset();
    keyInstalled_ = false;
    credentialsCommitted_ = false;
    wifiSucceeded_ = false;
    ended_ = false;
    stopRequested_ = false;
    lastError_ = static_cast<uint8_t>(ErrorCode::Ok);
    state_ = static_cast<uint8_t>(Esp32WifiProvState::Stopped);
}

#if defined(BLINKER_INTERNAL_ESP32_WIFIPROV_REKEY) && BLINKER_INTERNAL_ESP32_WIFIPROV_REKEY
inline void Esp32WifiProvAdapter::releaseRekey() {
    if (rekey_ == nullptr) return;
    rekey_->endWindow();
    rekey_ = nullptr;
}
#endif

inline bool Esp32WifiProvAdapter::shutdownManager() {
#if defined(BLINKER_ESP32_PROVISIONING_DUAL) && BLINKER_ESP32_PROVISIONING_DUAL == 1
    bool stop = false, deinit = false;
    {
        Esp32ProvDualLock lock;
        Esp32ProvDualRegistry& gate = dualRegistry();
        if (callbackEpoch_ == 0U) return !managerInitialized_;
        if (gate.owner != this || gate.epoch != callbackEpoch_) return false;
        gate.closing = true;
        if (gate.active != 0U || gate.dispatching) return false;
        if (!managerInitialized_) {
            if (!deinitObserved_) return false;
            gate.owner = nullptr; callbackEpoch_ = 0U; return true;
        }
        if (serviceStarted_ && !stopRequested_) {
            stopRequested_ = true; stop = true;
        } else if (!serviceStarted_ && !stopRequested_ && !deinitDispatched_) {
            deinitDispatched_ = true; deinit = true;
        } else return false;
        gate.dispatching = true;
    }
    // Never call the SDK with the callback registry's critical section held.
    if (stop) network_prov_mgr_stop_provisioning();
    if (deinit) network_prov_mgr_deinit();
    finishDualDispatch();
    Esp32ProvDualLock lock;
    Esp32ProvDualRegistry& gate = dualRegistry();
    if (gate.owner != this || gate.epoch != callbackEpoch_ || gate.active != 0U ||
        gate.dispatching || managerInitialized_ || !deinitObserved_) return false;
    gate.owner = nullptr; callbackEpoch_ = 0U;
    return true;
#else
    if (!managerInitialized_) return true;
    if (serviceStarted_ && !stopRequested_) {
        stopRequested_ = true;
        network_prov_mgr_stop_provisioning();
    }
    if (stopRequested_ && !ended_) {
        // Arduino-ESP32 owns manager de-initialization from its global
        // NETWORK_PROV_END handler. Wait for NETWORK_PROV_DEINIT so Direct
        // NimBLE cannot start while that handler still owns the BLE host.
        const uint32_t startedAt = millis();
        while (!ended_ &&
               static_cast<uint32_t>(millis() - startedAt) < 3000U) {
            delay(1U);
        }
        if (!ended_) return false;
    }
    if (!managerInitialized_) return true;

    // Initialization can fail before the service starts, so no END event will
    // transfer cleanup to Arduino-ESP32. This is the adapter-owned path.
    network_prov_mgr_deinit();
    managerInitialized_ = false;
    serviceStarted_ = false;
    ended_ = true;
    return true;
#endif
}

} // namespace blinker

#endif // ARDUINO_ARCH_ESP32
