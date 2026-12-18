#ifndef BLINKER_V2_ARDUINO_WIFI_PRODUCT_H
#define BLINKER_V2_ARDUINO_WIFI_PRODUCT_H

#include "ArduinoRuntime.h"
#if defined(BLINKER_INTERNAL_R4_UNO_BUTTON_FIRST)
// Opt in only on the internal UNO product with a real setup button and
// exactly one authenticated setup transport. Never change manual WiFi.
#if BLINKER_INTERNAL_R4_UNO_BUTTON_FIRST != 1 || !defined(ARDUINO_ARCH_RENESAS_UNO) || \
    ARDUINO_ARCH_RENESAS_UNO != 1 || \
    !defined(ARDUINO_UNOWIFIR4) || ARDUINO_UNOWIFIR4 != 1 || \
    !defined(BLINKER_UNO_WIFI_SETUP_BUTTON_PIN) || \
    (defined(BLINKER_INTERNAL_R4_UNO_WIFI_ADMIN) && defined(BLINKER_INTERNAL_R4_UNO_SECURE_CARRIER)) || \
    (!(defined(BLINKER_INTERNAL_R4_UNO_WIFI_ADMIN) && BLINKER_INTERNAL_R4_UNO_WIFI_ADMIN == 1) && \
     !(defined(BLINKER_INTERNAL_R4_UNO_SECURE_CARRIER) && BLINKER_INTERNAL_R4_UNO_SECURE_CARRIER == 1))
#error "UNO button-first setup requires the internal UNO R4 WiFi board, a button and one setup transport"
#endif
#endif
#if (defined(BLINKER_INTERNAL_R4_UNO_WIFI_ADMIN) && BLINKER_INTERNAL_R4_UNO_WIFI_ADMIN) || (defined(BLINKER_INTERNAL_R4_UNO_SECURE_CARRIER) && BLINKER_INTERNAL_R4_UNO_SECURE_CARRIER)
#include <BlinkerV2/provisioning/UnoWifiProfileStartup.h>
#endif

#include "../ports/arduino/ArduinoClientHttp.h"
#include "../ports/arduino/HardwareRandom.h"
#include "../ports/arduino/PubSubMqtt.h"

#include <BlinkerV2/api/Client.h>
#include <BlinkerV2/control/HttpDeviceKeySessionProvider.h>
#include <BlinkerV2/core/ResourceProfile.h>
#include <BlinkerV2/core/SecureMemory.h>
#include <BlinkerV2/identity/ConfiguredDeviceKeySource.h>
#include <BlinkerV2/identity/DeviceInstanceIdStore.h>
#include <BlinkerV2/interface/IProductLifecycle.h>
#include <BlinkerV2/provisioning/WifiCredential.h>
#include <BlinkerV2/runtime/DeviceKeySessionArena.h>
#include <BlinkerV2/runtime/WifiCloudLifecycle.h>
#include <BlinkerV2/runtime/WifiConnectionLifecycle.h>
#include <BlinkerV2/transport/ManagedMqttTransport.h>
#include <BlinkerV2/transport/MqttFrameTransport.h>

#include <BlinkerV2/arduino/config/OfficialConfig.h>

// Internal control-carrier gate only: no LAN listener/discovery is enabled.
// Set library-wide for probes, never as a public per-Sketch feature promise.
#if defined(BLINKER_INTERNAL_LOCAL_ACCESS_CONTROL) && BLINKER_INTERNAL_LOCAL_ACCESS_CONTROL
#include <BlinkerV2/runtime/LocalAccessCloudTransport.h>
#endif

#include <PubSubClient.h>
#include <string.h>

namespace blinker {
namespace integration {
namespace official_detail {

inline HttpDeviceKeySessionConfig deviceKeySessionConfig() {
    HttpDeviceKeySessionConfig config;
    config.host = StringView(official::controlHost);
    config.port = official::controlPort;
    config.firmwareVersion = StringView(official::firmwareVersion);
    config.httpSecurity = official::cloudSessionTls
                              ? HttpSecurity::Tls
                              : HttpSecurity::PlainTcp;
    config.mqttSecurity = official::mqttTls
                              ? MqttSecurity::Tls
                              : MqttSecurity::PlainTcp;
    return config;
}

inline MqttFrameTransportConfig deviceKeyMqttTransportConfig() {
    MqttFrameTransportConfig config;
    config.maxFrameSize = BLINKER_DEVICE_FRAME_SIZE;
    return config;
}

// Final lower half of the manual/education WiFi graph. Platform supplies only
// storage, WiFi station and two Client-compatible network objects. DeviceKey
// authentication is refreshable and does not persist MQTT credentials.
enum : uint16_t {
    kDeviceKeyMqttPacketBufferSize =
        BLINKER_DEVICE_FRAME_SIZE +
        kDeviceKeyMaximumTopicSize + 9U
};

template <
    typename Platform,
    typename Clock = ArduinoClock,
    uint16_t MqttPacketBufferSize = kDeviceKeyMqttPacketBufferSize>
class DeviceKeyWifiStack {
public:
    typedef typename Platform::CloudSessionClient CloudSessionClient;
    typedef typename Platform::MqttClient MqttClient;
    typedef ArduinoClientHttpAdapter<CloudSessionClient, 97U, 384U, 128U>
        ControlHttp;
#if defined(BLINKER_INTERNAL_LOCAL_ACCESS_CONTROL) && BLINKER_INTERNAL_LOCAL_ACCESS_CONTROL
#if defined(BLINKER_INTERNAL_LAN_WEBSOCKET) && BLINKER_INTERNAL_LAN_WEBSOCKET && !BLINKER_INTERNAL_LAN_ENCRYPTED
    typedef LocalAccessCloudTransport<1U, ManagedMqttTransport, HttpDeviceKeySessionProvider, MqttFrameTransport,
        local_access::SecurityProfile::PlainHmacSha256> CloudTransport;
#else
    typedef LocalAccessCloudTransport<1U> CloudTransport;
#endif
#else
    typedef ManagedMqttTransport CloudTransport;
#endif

    DeviceKeyWifiStack(
        Platform& platform,
        IDeviceKeySource& deviceKey,
        const HttpDeviceKeySessionConfig& sessionConfig =
            deviceKeySessionConfig(),
        MqttSecurity mqttSecurity = official::mqttTls
                                        ? MqttSecurity::Tls
                                        : MqttSecurity::PlainTcp,
        const MqttFrameTransportConfig& mqttConfig =
            deviceKeyMqttTransportConfig())
        : platform_(platform),
          deviceKey_(deviceKey),
          clock_(),
          random_(),
          deviceInstance_(),
          deviceInstanceStore_(platform_.deviceInstanceBlob()),
          wifiProfile_(),
          wifiLifecycle_(
              platform_.wifiCredentials(),
              platform_.wifiStation(),
              clock_,
              wifiProfile_),
          arena_(),
          controlHttp_(
              platform_.controlNetwork(),
              sessionConfig.httpSecurity,
              clock_),
          cloudSession_(
              deviceKey_,
              deviceInstance_,
              random_,
              controlHttp_,
              clock_,
              sessionConfig,
              arena_.requestBuffer(),
              arena_.responseBuffer(),
              arena_.credentialArena()),
          nativeMqtt_(platform_.mqttNetwork()),
          mqttAdapter_(
              nativeMqtt_,
              mqttSecurity,
              MqttPacketBufferSize,
              1U),
          mqttTransport_(
              mqttAdapter_,
              clock_,
              mqttConfig),
#if defined(BLINKER_INTERNAL_LOCAL_ACCESS_CONTROL) && BLINKER_INTERNAL_LOCAL_ACCESS_CONTROL
          managedCloud_(cloudSession_, mqttTransport_),
          localTargets_(),
          cloudTransport_(managedCloud_, mqttTransport_, cloudSession_, deviceInstance_,
                          deviceKey_, random_, clock_, localTargets_),
#else
          cloudTransport_(cloudSession_, mqttTransport_),
#endif
          initialized_(false) {}

    ~DeviceKeyWifiStack() { end(); }

    Result open() {
        if (initialized_) return Result::success();
        platform_.configureSecurity();
        Result result = platform_.begin();
        if (result) {
            result = deviceInstanceStore_.loadOrCreate(
                random_, deviceInstance_);
        }
        if (!result) {
            platform_.end();
            return result;
        }
        initialized_ = true;
        return Result::success();
    }

    Result begin() {
        Result result = open();
        if (!result) return result;

        DeviceKey key;
        result = deviceKey_.load(key);
        clearDeviceKey(key);
        if (!result) end();
        return result;
    }

    void end() {
        if (!initialized_) return;
        platform_.end();
        initialized_ = false;
    }

    bool initialized() const { return initialized_; }
    Platform& platform() { return platform_; }
    const DeviceInstanceId& deviceInstance() const {
        return deviceInstance_;
    }
    Clock& clock() { return clock_; }
    IDeviceKeySource& deviceKeySource() { return deviceKey_; }
    PlatformHardwareRandom& random() { return random_; }
    WifiConnectionLifecycle& wifiLifecycle() { return wifiLifecycle_; }
    CloudTransport& cloudTransport() { return cloudTransport_; }
    HttpDeviceKeySessionProvider& sessionProvider() {
        return cloudSession_;
    }
    MqttFrameTransport& mqttTransport() { return mqttTransport_; }
#if BLINKER_ENABLE_ADMIN_BLE_TASK_TYPED_GRANTS
    void setConnectGate(ConnectionStartGate::Pending pending, const void* owner) {
        controlHttp_.setConnectGate(pending, owner);
        mqttTransport_.setConnectGate(pending, owner);
    }
#endif

private:
    Platform& platform_;
    IDeviceKeySource& deviceKey_;
    Clock clock_;
    PlatformHardwareRandom random_;
    DeviceInstanceId deviceInstance_;
    DeviceInstanceIdStore deviceInstanceStore_;
    WifiCredentialProfile wifiProfile_;
    WifiConnectionLifecycle wifiLifecycle_;
    DeviceKeySessionArena arena_;
    ControlHttp controlHttp_;
    HttpDeviceKeySessionProvider cloudSession_;
    PubSubClient nativeMqtt_;
    PubSubClientAdapter<0U, 96U, 64U, 64U, 96U, 96U> mqttAdapter_;
    MqttFrameTransport mqttTransport_;
#if defined(BLINKER_INTERNAL_LOCAL_ACCESS_CONTROL) && BLINKER_INTERNAL_LOCAL_ACCESS_CONTROL
    ManagedMqttTransport managedCloud_;
    SelfLocalAccessTargetPolicy localTargets_;
#endif
    CloudTransport cloudTransport_;
    bool initialized_;

    DeviceKeyWifiStack(const DeviceKeyWifiStack&);
    DeviceKeyWifiStack& operator=(const DeviceKeyWifiStack&);
};

// Compile-time extension seam: optional transports share the original Client,
// identity and authority. Optional work wraps this lifecycle and/or carrier;
// extensions never duplicate the WiFi state machine, Client or MQTT connection.
struct NoWifiProductExtension {
    enum : bool { guardedRoots = false };
    template <typename Stack> NoWifiProductExtension(Stack&, IProductLifecycle&) {}
    Result attach(Client&) { return Result::success(); }
    Result attachTime(ITimeSync&) { return Result::success(); }
    template <typename Stack> IFrameTransport& carrier(Stack& stack) { return stack.cloudTransport(); }
    IProductLifecycle& lifecycle(IProductLifecycle& base) { return base; }
    uint16_t capabilities() const { return 0U; }
    void provisioning() {}
    void active() {}
    bool enterMaintenance() { return true; }
    void leaveMaintenance() {}
    bool quiescent() const { return true; }
};

// Canonical manual/education WiFi product. It is kept beside its stack so a
// platform wrapper includes one product graph instead of assembling several
// implementation headers.
template <typename Platform, typename Extension = NoWifiProductExtension>
class DeviceKeyWifiProduct final : public IProductLifecycle {
public:
    typedef DeviceKeyWifiStack<Platform> Stack;
    DeviceKeyWifiProduct()
        : platform_(),
          deviceKey_(),
          stack_(platform_, deviceKey_),
          lifecycle_(
              stack_.wifiLifecycle(),
              stack_.cloudTransport()),
          extension_(stack_, *this),
          setupSsid_(),
          setupCredential_(),
          setupSsidSize_(0U),
          setupCredentialSize_(0U),
          configurationError_(ErrorCode::Ok),
          setupConfigured_(false) {}

    ~DeviceKeyWifiProduct() override {
        lifecycle_.stop();
        stack_.end();
        clearNetworkSetup();
    }

    Result configure(
        StringView ssid,
        StringView password,
        StringView deviceKey) {
        if (stack_.initialized() || setupConfigured_) {
            return remember(ErrorCode::AlreadyExists);
        }

#if defined(BLINKER_INTERNAL_R4_UNO_BUTTON_FIRST)
        // Explicit empty strings mean no Sketch fallback. A missing argument
        // or a password without an SSID must still fail ordinary validation.
        if (ssid.data && ssid.empty() && password.data && password.empty()) {
            const Result key = deviceKey_.configure(deviceKey);
            if (!key) return remember(key.code());
            setupConfigured_ = true;
            return Result::success();
        }
#endif
        WifiNetworkConfig network;
        network.ssid = asBytes(ssid);
        network.authentication = password.empty()
                                     ? WifiAuthentication::Open
                                     : WifiAuthentication::Wpa2Personal;
        network.credential = asBytes(password);
        Result result = validateWifiNetworkConfig(network);
        if (result) result = deviceKey_.configure(deviceKey);
        if (!result) return remember(result.code());

        memcpy(setupSsid_, network.ssid.data, network.ssid.size);
        if (!network.credential.empty()) {
            memcpy(
                setupCredential_,
                network.credential.data,
                network.credential.size);
        }
        setupSsidSize_ = static_cast<uint8_t>(network.ssid.size);
        setupCredentialSize_ =
            static_cast<uint8_t>(network.credential.size);
        setupConfigured_ = true;
        return Result::success();
    }

    Result attach(Client& client) override {
        Result result = initialize();
        if (result) result = client.setMonotonicClock(&stack_.clock());
        if (result) {
            // Cloud first in Runtime polling order: consume revocation before
            // a local transport may flush a queued WS record in the same tick.
            result = lifecycle_.attach(client, extension_.carrier(stack_));
            if (result) result = extension_.attach(client);
        }
        if (!result) configurationError_ = result.code();
        return result;
    }

    Result attachTime(Client& client, ITimeSync& service) override {
        Result result = extension_.attachTime(service);
        return result ? client.setTimeSync(service, stack_.clock(), stack_.random()) : result;
    }

    // Internal product selection, not a new Sketch-level composition API.
    IProductLifecycle& lifecycle() { return extension_.lifecycle(*this); }
    Extension& extension() { return extension_; }

    Result start() override {
#if (defined(BLINKER_INTERNAL_R4_UNO_WIFI_ADMIN) && BLINKER_INTERNAL_R4_UNO_WIFI_ADMIN) || (defined(BLINKER_INTERNAL_R4_UNO_SECURE_CARRIER) && BLINKER_INTERNAL_R4_UNO_SECURE_CARRIER)
        // The setup owner stops and restarts this lifecycle without a new
        // attach(). Re-evaluate the selected profile on resume AND cold boot.
        if (stack_.initialized() && lifecycle_.state() == WifiCloudLifecycleState::Stopped) {
            WifiCredentialStore& store = stack_.platform().wifiCredentials();
            WifiCandidateFailurePolicy policy = WifiCandidateFailurePolicy::Retry;
            if (store.activeGeneration() > 1U) {
                WifiCredentialProfile profile;
                const Result selected = store.load(profile);
                const bool candidate = selected && !profile.confirmed();
                clearWifiCredentialProfile(profile);
                if (!selected) return remember(selected.code());
                // Only a verified, usable predecessor permits a selector change.
                // The journal rechecks both records at rollback time.
                if (candidate && store.loadPrevious(profile) && profile.confirmed() &&
                    validateUnoWifiStationProfile(profile.networkConfig())) {
                    policy = WifiCandidateFailurePolicy::Rollback;
                }
                clearWifiCredentialProfile(profile);
            }
            const Result configured = stack_.wifiLifecycle().setCandidateFailurePolicy(policy);
            if (!configured) return remember(configured.code());
        }
#endif
        const Result result = stack_.initialized()
                                  ? lifecycle_.start()
                                  : Result::failure(
                                        ErrorCode::NotConfigured);
        if (!result) configurationError_ = result.code();
        return result;
    }

    void poll(uint32_t totalBudgetMicros) override {
        lifecycle_.poll(totalBudgetMicros);
    }

    void stop() override { lifecycle_.stop(); }

    ProductLifecycleStatus status() const override {
        ProductLifecycleStatus current = lifecycle_.status();
        if (configurationError_ != ErrorCode::Ok &&
            current.state == ProductLifecycleState::Stopped) {
            current.state = ProductLifecycleState::Fault;
            current.lastError = configurationError_;
        }
        return current;
    }

    ProductCapabilities capabilities() const override {
        return ProductCapabilities(lifecycle_.capabilities().flags | extension_.capabilities());
    }

private:
    static ByteView asBytes(StringView value) {
        return ByteView(
            reinterpret_cast<const uint8_t*>(value.data), value.size);
    }

    Result initialize() {
        if (stack_.initialized()) return Result::success();
        if (configurationError_ != ErrorCode::Ok || !setupConfigured_) {
            return Result::failure(
                configurationError_ == ErrorCode::Ok
                    ? ErrorCode::NotConfigured
                    : configurationError_);
        }

        Result result = stack_.wifiLifecycle().setCandidateFailurePolicy(
            WifiCandidateFailurePolicy::Retry);
        if (result) result = stack_.begin();
        if (result) {
            WifiNetworkConfig network;
            network.ssid = ByteView(setupSsid_, setupSsidSize_);
            network.authentication = setupCredentialSize_ == 0U
                                         ? WifiAuthentication::Open
                                         : WifiAuthentication::Wpa2Personal;
            network.credential = ByteView(
                setupCredential_, setupCredentialSize_);
#if defined(BLINKER_INTERNAL_R4_UNO_BUTTON_FIRST)
            WifiCredentialStore& store = stack_.platform().wifiCredentials();
            result = setupSsidSize_ == 0U ? prepareUnoWifiButtonFirst(store)
                                           : prepareUnoWifiStoredProfile(store, network);
#elif (defined(BLINKER_INTERNAL_R4_UNO_WIFI_ADMIN) && BLINKER_INTERNAL_R4_UNO_WIFI_ADMIN) || (defined(BLINKER_INTERNAL_R4_UNO_SECURE_CARRIER) && BLINKER_INTERNAL_R4_UNO_SECURE_CARRIER)
            result = prepareUnoWifiStoredProfile(stack_.platform().wifiCredentials(),network);
#else
            result = stack_.platform().wifiCredentials().commit(network);
#endif
        }
        clearNetworkSetup();
        if (!result) {
            stack_.end();
            configurationError_ = result.code();
        }
        return result;
    }

    Result remember(ErrorCode error) {
        configurationError_ = error;
        return Result::failure(error);
    }

    void clearNetworkSetup() {
        secureZero(MutableByteSpan(setupSsid_, sizeof(setupSsid_)));
        secureZero(MutableByteSpan(
            setupCredential_, sizeof(setupCredential_)));
        setupSsidSize_ = 0U;
        setupCredentialSize_ = 0U;
    }

    Platform platform_;
    ConfiguredDeviceKeySource deviceKey_;
    Stack stack_;
    BasicWifiCloudLifecycle<WifiConnectionLifecycle, typename Stack::CloudTransport> lifecycle_;
    Extension extension_;
    uint8_t setupSsid_[kWifiSsidMaxSize];
    uint8_t setupCredential_[kWifiCredentialMaxSize];
    uint8_t setupSsidSize_;
    uint8_t setupCredentialSize_;
    ErrorCode configurationError_;
    bool setupConfigured_;

    DeviceKeyWifiProduct(const DeviceKeyWifiProduct&);
    DeviceKeyWifiProduct& operator=(const DeviceKeyWifiProduct&);
};

} // namespace official_detail
} // namespace integration
} // namespace blinker

#endif
