#include <BlinkerV2/core/SecureMemory.h>
#include <BlinkerV2/provisioning/WifiCredential.h>
#include <ESP8266WiFi.h>
extern "C" {
#include <user_interface.h>
}

#include <string.h>

namespace blinker {
namespace esp8266_wifi_detail {

inline bool hasUsableAddress() {
    const IPAddress ip = WiFi.localIP();
    return ip[0] != 0 && ip[0] != 127 && ip[0] < 224;
}

inline bool stationReady() {
    return hasUsableAddress() && WiFi.getMode() == WIFI_STA && WiFi.status() == WL_CONNECTED;
}

// Do not borrow the caller's ByteViews or retain another plaintext password
// while the SDK joins. Include both lengths to distinguish adjacent fields.
inline bool fingerprint(ByteView ssid, ByteView password, uint8_t (&out)[kSha256Size]) {
    const uint8_t lengths[] = {uint8_t(ssid.size), uint8_t(password.size)};
    Sha256 hash;
    return hash.update(ByteView(lengths, sizeof lengths)) && hash.update(ssid) &&
           hash.update(password) && hash.finish(MutableByteSpan(out, sizeof out));
}

template<size_t N>
inline ByteView field(const uint8_t (&bytes)[N]) {
    // Full-width SSIDs and hexadecimal PSKs have no trailing NUL in the SDK.
    size_t used = 0;
    while (used < N && bytes[used]) ++used;
    return ByteView(bytes, used);
}
} // namespace esp8266_wifi_detail

inline Esp8266WifiStation::Esp8266WifiStation()
    : state_(WifiStationState::Stopped),
      lastError_(ErrorCode::Ok), pending_() {}

inline void Esp8266WifiStation::clearPending() {
    secureZero(MutableByteSpan(pending_, sizeof pending_));
}

inline bool Esp8266WifiStation::matchesPending() const {
    using namespace esp8266_wifi_detail;
    station_config current = {};
    uint8_t actual[kSha256Size] = {};
    const bool matches = wifi_station_get_config(&current) &&
        fingerprint(field(current.ssid), field(current.password), actual) &&
        constantTimeEqual(ByteView(actual, sizeof actual), ByteView(pending_, sizeof pending_));
    secureZero(MutableByteSpan(reinterpret_cast<uint8_t*>(&current), sizeof current));
    secureZero(MutableByteSpan(actual, sizeof actual));
    return matches;
}

inline void Esp8266WifiStation::fail(ErrorCode error) {
    clearPending();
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
    if (!WiFi.mode(WIFI_STA) ||
        !esp8266_wifi_detail::fingerprint(config.ssid, config.credential, pending_)) {
        fail(ErrorCode::NotConfigured);
        return Result::failure(lastError_);
    }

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
        if (state_ == WifiStationState::Connecting) {
            // Core 3.1.2 can continue after set_config_current failed. An old
            // link must not confirm the selected profile on a second join or
            // a cold boot. Leave retries and deadlines to the lifecycle.
            if (!matchesPending() || !esp8266_wifi_detail::stationReady()) return;
            clearPending();
        } else if (!esp8266_wifi_detail::hasUsableAddress()) {
            // The SDK reports link status and the station address separately.
            // Let the lifecycle retry before using or confirming a lost link.
            fail(ErrorCode::NotConnected);
            return;
        }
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
    clearPending();
    if (state_ != WifiStationState::Stopped) {
        (void)WiFi.disconnect(false);
    }
    state_ = WifiStationState::Stopped;
    lastError_ = ErrorCode::Ok;
}

} // namespace blinker
