#include <BlinkerV2/core/SecureMemory.h>
#include <WiFi.h>
#include <esp_wifi.h>

#include <string.h>

namespace blinker {

inline Esp32WifiStation::Esp32WifiStation()
    : state_(WifiStationState::Stopped),
      lastError_(ErrorCode::Ok) {}

inline void Esp32WifiStation::clearPendingSsid() {
    secureZero(MutableByteSpan(
        reinterpret_cast<uint8_t*>(pendingSsid_), sizeof(pendingSsid_)));
}

inline bool Esp32WifiStation::matchesPendingSsid() const {
    // Arduino's cached WL_CONNECTED can still describe the previous AP
    // during handover. Query the association, not the requested STA config.
    wifi_ap_record_t ap = {};
    static_assert(sizeof(ap.ssid) >= sizeof(pendingSsid_), "AP SSID must include a terminator");
    return esp_wifi_sta_get_ap_info(&ap) == 0 &&
           strncmp(reinterpret_cast<const char*>(ap.ssid), pendingSsid_,
                   sizeof(pendingSsid_)) == 0;
}

inline void Esp32WifiStation::fail(ErrorCode error) {
    clearPendingSsid();
    state_ = WifiStationState::Failed;
    lastError_ = error;
}

inline Result Esp32WifiStation::start(const WifiNetworkConfig& config) {
    if (state_ != WifiStationState::Stopped) {
        return Result::failure(ErrorCode::StateConflict);
    }
    const Result valid = validateWifiNetworkConfig(config);
    if (!valid) return valid;

    wifi_auth_mode_t minimumSecurity = WIFI_AUTH_OPEN;
    if (config.authentication == WifiAuthentication::Wpa3Personal) {
        minimumSecurity = WIFI_AUTH_WPA3_PSK;
    } else if (config.authentication != WifiAuthentication::Open) {
        // WPA2/WPA3 transition networks are also admitted by a WPA2 floor.
        minimumSecurity = WIFI_AUTH_WPA2_PSK;
    }
    // WifiCredentialStore is the single durable source. Do not let Arduino's
    // WiFi layer retain a second copy in SDK NVS or run a competing retry
    // loop; WifiConnectionLifecycle owns reconnect policy.
    WiFi.persistent(false);
    WiFi.setAutoReconnect(false);
    WiFi.setMinSecurity(minimumSecurity);

    char credential[kWifiCredentialMaxSize + 1U] = {};
    memcpy(pendingSsid_, config.ssid.data, config.ssid.size);
    pendingSsid_[config.ssid.size] = '\0';
    if (!config.credential.empty()) {
        memcpy(credential, config.credential.data, config.credential.size);
    }

    state_ = WifiStationState::Connecting;
    lastError_ = ErrorCode::Ok;
    const wl_status_t nativeState =
        config.authentication == WifiAuthentication::Open
            ? WiFi.begin(pendingSsid_)
            : WiFi.begin(pendingSsid_, credential);

    secureZero(MutableByteSpan(
        reinterpret_cast<uint8_t*>(credential), sizeof(credential)));

    if (nativeState == WL_CONNECT_FAILED) {
        fail(ErrorCode::NotConnected);
        return Result::failure(lastError_);
    }
    return Result::success();
}

inline void Esp32WifiStation::poll() {
    if (state_ == WifiStationState::Stopped ||
        state_ == WifiStationState::Failed) {
        return;
    }
    const bool wasConnected = state_ == WifiStationState::Connected;
    const wl_status_t nativeState = WiFi.status();
    if (nativeState == WL_CONNECTED) {
        if (!wasConnected) {
            // Unknown or stale associations stay pending under the original
            // deadline. Avoid an SDK transaction on every online poll.
            if (!matchesPendingSsid() || WiFi.status() != WL_CONNECTED) return;
            clearPendingSsid();
        }
        state_ = WifiStationState::Connected;
        lastError_ = ErrorCode::Ok;
    } else if (nativeState == WL_NO_SHIELD) {
        fail(ErrorCode::NotConfigured);
    } else if (wasConnected) {
        fail(ErrorCode::NotConnected);
    }
    // WL_NO_SSID_AVAIL and WL_CONNECT_FAILED can be transient while the
    // asynchronous ESP32 association is still starting. The portable WiFi
    // lifecycle owns the bounded connection timeout, so keep polling until it
    // either observes WL_CONNECTED or expires that deadline.
}

inline void Esp32WifiStation::stop() {
    clearPendingSsid();
    if (state_ != WifiStationState::Stopped) {
        // Arduino's disconnect() is a no-op until its connected bit is set,
        // but an association attempt may still be active. Cancel it at the
        // ESP-IDF boundary before the lifecycle starts another attempt.
        (void)esp_wifi_disconnect();
    }
    state_ = WifiStationState::Stopped;
    lastError_ = ErrorCode::Ok;
}

} // namespace blinker
