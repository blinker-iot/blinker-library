#include <BlinkerV2/core/SecureMemory.h>
#include <BlinkerV2/provisioning/WifiCredential.h>
#include <ESP8266WiFi.h>

#include <string.h>

namespace blinker {

inline Esp8266WifiStation::Esp8266WifiStation()
    : state_(WifiStationState::Stopped),
      lastError_(ErrorCode::Ok) {}

inline void Esp8266WifiStation::fail(ErrorCode error) {
    state_ = WifiStationState::Failed;
    lastError_ = error;
}

inline Result Esp8266WifiStation::start(const WifiNetworkConfig& config) {
    if (state_ != WifiStationState::Stopped) {
        return Result::failure(ErrorCode::StateConflict);
    }
    const Result valid = validateWifiNetworkConfig(config);
    if (!valid) return valid;

    WiFi.persistent(false);
    WiFi.mode(WIFI_STA);

    char ssid[kWifiSsidMaxSize + 1U] = {};
    char credential[kWifiCredentialMaxSize + 1U] = {};
    memcpy(ssid, config.ssid.data, config.ssid.size);
    if (!config.credential.empty()) {
        memcpy(credential, config.credential.data, config.credential.size);
    }

    state_ = WifiStationState::Connecting;
    lastError_ = ErrorCode::Ok;
    const wl_status_t nativeState =
        config.authentication == WifiAuthentication::Open
            ? WiFi.begin(ssid)
            : WiFi.begin(ssid, credential);

    secureZero(MutableByteSpan(
        reinterpret_cast<uint8_t*>(credential), sizeof(credential)));
    secureZero(MutableByteSpan(
        reinterpret_cast<uint8_t*>(ssid), sizeof(ssid)));

    if (nativeState == WL_CONNECT_FAILED) {
        fail(ErrorCode::NotConnected);
        return Result::failure(lastError_);
    }
    return Result::success();
}

inline void Esp8266WifiStation::poll() {
    if (state_ == WifiStationState::Stopped ||
        state_ == WifiStationState::Failed) {
        return;
    }
    const wl_status_t nativeState = WiFi.status();
    if (nativeState == WL_CONNECTED) {
        state_ = WifiStationState::Connected;
        lastError_ = ErrorCode::Ok;
    } else if (nativeState == WL_NO_SHIELD) {
        fail(ErrorCode::NotConfigured);
    } else if (nativeState == WL_NO_SSID_AVAIL ||
               nativeState == WL_CONNECT_FAILED ||
               state_ == WifiStationState::Connected) {
        fail(ErrorCode::NotConnected);
    }
}

inline void Esp8266WifiStation::stop() {
    if (state_ != WifiStationState::Stopped) {
        (void)WiFi.disconnect(false);
    }
    state_ = WifiStationState::Stopped;
    lastError_ = ErrorCode::Ok;
}

} // namespace blinker
