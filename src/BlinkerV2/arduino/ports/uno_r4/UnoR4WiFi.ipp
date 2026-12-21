#include <BlinkerV2/core/SecureMemory.h>
#include <BlinkerV2/provisioning/UnoWifiProfileStartup.h>
#if defined(BLINKER_UNO_R4_CHECK_ASSOCIATION)
#include <BlinkerV2/runtime/WifiConnectionLifecycle.h>
#include <Arduino.h>
#endif
#include <WiFiS3.h>
#include "UnoR4ModemOwner.h"

#include <string.h>

namespace blinker {

inline RenesasUnoWifiStation::RenesasUnoWifiStation()
    : state_(WifiStationState::Stopped),
      lastError_(ErrorCode::Ok) {}

inline void RenesasUnoWifiStation::fail(ErrorCode error) {
#if defined(BLINKER_UNO_R4_CHECK_ASSOCIATION)
    clearAssociation();
#endif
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

#if defined(BLINKER_UNO_R4_CHECK_ASSOCIATION)
    // A reset of the RA4 need not reset its radio. A connection under the
    // old password would pass even a matching SSID check after begin().
    // Wait for the previous association to end before submitting credentials.
    const uint8_t prior = WiFi.status();
    if (!renesasUnoModemOwner().networkAllowed()) return Result::failure(ErrorCode::StateConflict);
    // On RPC failure WiFiS3 returns IDLE for status() and an empty name
    // for SSID(). Only a known different name rules out the old same-name
    // link. Otherwise require an observed disconnect before trying the key.
    bool retained = prior == WL_CONNECTED;
    if (prior == WL_IDLE_STATUS) {
        const char* ssid = WiFi.SSID();
        if (!renesasUnoModemOwner().networkAllowed()) return Result::failure(ErrorCode::StateConflict);
        retained = !ssid || !ssid[0] ||
                   (strncmp(ssid, reinterpret_cast<const char*>(config.ssid.data),
                            config.ssid.size) == 0 && ssid[config.ssid.size] == '\0');
    }
    if (retained) {
        // The return value alone proves neither disconnection nor bad
        // credentials. Do not roll back on a refused disconnect command.
        (void)WiFi.disconnect();
        if (!renesasUnoModemOwner().networkAllowed()) return Result::failure(ErrorCode::StateConflict);
        memcpy(pendingSsid_, config.ssid.data, config.ssid.size);
        if (!config.credential.empty()) {
            memcpy(pendingCredential_, config.credential.data, config.credential.size);
        }
        state_ = WifiStationState::Connecting;
        lastError_ = ErrorCode::Ok;
        check_ = Check::Disconnecting;
        deferredAt_ = static_cast<uint32_t>(millis());
        return Result::success();
    }
#endif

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
    deferredAt_ = 0U;
    secureZero(MutableByteSpan(reinterpret_cast<uint8_t*>(pendingSsid_), sizeof(pendingSsid_)));
    secureZero(MutableByteSpan(reinterpret_cast<uint8_t*>(pendingCredential_), sizeof(pendingCredential_)));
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
    if (check_ == Check::Disconnecting || check_ == Check::StartPending) {
        // WiFiS3 status() also returns WL_IDLE_STATUS on a failed RPC.
        // The module may have rejoined the old SSID between polls. Recheck
        // before begin(), without restarting the original join window.
        if (nativeState == WL_NO_MODULE) {
            fail(ErrorCode::NotConfigured);
            return;
        }
        if (nativeState != WL_DISCONNECTED && nativeState != WL_CONNECTION_LOST &&
            nativeState != WL_CONNECT_FAILED && nativeState != WL_NO_SSID_AVAIL) {
            check_ = Check::Disconnecting;
            return;
        }
        if (check_ == Check::Disconnecting) {
            check_ = Check::StartPending;
            return;
        }
        // The status RPC itself can cross the UNO product's join deadline.
        // Leave timeout and rollback to the outer lifecycle in this poll.
        if (!renesasUnoModemOwner().networkAllowed() ||
            static_cast<uint32_t>(millis() - deferredAt_) >= WifiConnectionLifecycleConfig().connectionTimeoutMs)
            return;
        WiFi.setTimeout(0U);
        if (pendingCredential_[0]) (void)WiFi.begin(pendingSsid_, pendingCredential_);
        else (void)WiFi.begin(pendingSsid_);
        secureZero(MutableByteSpan(reinterpret_cast<uint8_t*>(pendingCredential_), sizeof(pendingCredential_)));
        check_ = Check::Status;
        if (renesasUnoModemOwner().quarantined()) fail(ErrorCode::StateConflict);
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
