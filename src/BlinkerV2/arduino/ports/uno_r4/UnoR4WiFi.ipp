#include <BlinkerV2/core/SecureMemory.h>
#include <BlinkerV2/provisioning/UnoWifiProfileStartup.h>
#include <WiFiS3.h>
#include "UnoR4ModemOwner.h"

#include <string.h>

namespace blinker {

inline RenesasUnoWifiStation::RenesasUnoWifiStation()
    : state_(WifiStationState::Stopped),
      lastError_(ErrorCode::Ok) {}

inline void RenesasUnoWifiStation::fail(ErrorCode error) {
    state_ = WifiStationState::Failed;
    lastError_ = error;
}

inline Result RenesasUnoWifiStation::start(const WifiNetworkConfig& config) {
    if (!renesasUnoModemOwner().networkAllowed()) {
        return Result::failure(ErrorCode::StateConflict);
    }
    if (state_ != WifiStationState::Stopped) {
        return Result::failure(ErrorCode::StateConflict);
    }
    const Result valid = validateUnoWifiStationProfile(config);
    if (!valid) return valid;

    char ssid[kWifiSsidMaxSize + 1U] = {};
    char credential[kWifiCredentialMaxSize + 1U] = {};
    memcpy(ssid, config.ssid.data, config.ssid.size);
    if (!config.credential.empty()) {
        memcpy(credential, config.credential.data, config.credential.size);
    }

    state_ = WifiStationState::Connecting;
    lastError_ = ErrorCode::Ok;
    WiFi.setTimeout(0U);
    if (config.authentication == WifiAuthentication::Open) {
        (void)WiFi.begin(ssid);
    } else {
        (void)WiFi.begin(ssid, credential);
    }

#if defined(BLINKER_UNO_R4_CHECK_ASSOCIATION)
    memcpy(pendingSsid_, ssid, sizeof(ssid));
#endif
    secureZero(MutableByteSpan(
        reinterpret_cast<uint8_t*>(credential), sizeof(credential)));
    secureZero(MutableByteSpan(
        reinterpret_cast<uint8_t*>(ssid), sizeof(ssid)));
    return Result::success();
}

#if defined(BLINKER_UNO_R4_CHECK_ASSOCIATION)
inline void RenesasUnoWifiStation::clearAssociation() {
    check_ = Check::Status;
    secureZero(MutableByteSpan(reinterpret_cast<uint8_t*>(pendingSsid_), sizeof(pendingSsid_)));
}
#endif

inline void RenesasUnoWifiStation::poll() {
    if (state_ == WifiStationState::Stopped ||
        state_ == WifiStationState::Failed) {
        return;
    }
    if (!renesasUnoModemOwner().networkAllowed()) {
        if (renesasUnoModemOwner().quarantined()) fail(ErrorCode::StateConflict);
        return;
    }
#if defined(BLINKER_UNO_R4_CHECK_ASSOCIATION)
    // Zero-wait begin can leave an old association visible. Sample the
    // SSID between connected observations, one SDK query per poll, without
    // extending the lifecycle's join deadline or confirming a stale link.
    if (check_ == Check::Ssid) {
        const char* associated = WiFi.SSID();
        check_ = associated && strncmp(associated, pendingSsid_, sizeof(pendingSsid_)) == 0
                     ? Check::Recheck : Check::Status;
        if (renesasUnoModemOwner().quarantined()) fail(ErrorCode::StateConflict);
        return;
    }
#endif
    const wl_status_t nativeState =
        static_cast<wl_status_t>(WiFi.status());
#if defined(BLINKER_UNO_R4_CHECK_ASSOCIATION)
    if (renesasUnoModemOwner().quarantined()) {
        fail(ErrorCode::StateConflict);
        return;
    }
    if (nativeState != WL_CONNECTED) check_ = Check::Status;
#endif
    if (nativeState == WL_CONNECTED) {
#if defined(BLINKER_UNO_R4_CHECK_ASSOCIATION)
        if (state_ == WifiStationState::Connecting) {
            if (check_ != Check::Recheck) {
                check_ = Check::Ssid;
                return;
            }
            clearAssociation();
        }
#endif
        state_ = WifiStationState::Connected;
        lastError_ = ErrorCode::Ok;
    } else if (nativeState == WL_NO_MODULE) {
        fail(ErrorCode::NotConfigured);
    } else if (nativeState == WL_NO_SSID_AVAIL ||
               nativeState == WL_CONNECT_FAILED ||
               state_ == WifiStationState::Connected) {
        fail(ErrorCode::NotConnected);
    }
}

inline void RenesasUnoWifiStation::stop() {
    if (state_ != WifiStationState::Stopped && renesasUnoModemOwner().networkAllowed()) {
        (void)WiFi.disconnect();
    }
#if defined(BLINKER_UNO_R4_CHECK_ASSOCIATION)
    clearAssociation();
#endif
    state_ = WifiStationState::Stopped;
    lastError_ = ErrorCode::Ok;
}

} // namespace blinker
