#ifndef BLINKER_UNO_WIFI_PROFILE_STARTUP_H
#define BLINKER_UNO_WIFI_PROFILE_STARTUP_H
#include "WifiCredentialStore.h"
namespace blinker {
// Apply WiFiS3's limits before a profile can replace a working network.
inline Result validateUnoWifiStationProfile(const WifiNetworkConfig& config) {
    const Result valid = validateWifiNetworkConfig(config);
    if (!valid) return valid;
    if ((config.authentication != WifiAuthentication::Open &&
         config.authentication != WifiAuthentication::Wpa2Personal) ||
        config.credential.size > 63U) {
        return Result::failure(ErrorCode::UnsupportedFeature);
    }
    return Result::success();
}

// A genuine empty journal waits for physical setup. Never adopt an orphan or
// invent a fallback on a read error. The station will load a selected network.
inline Result prepareUnoWifiButtonFirst(WifiCredentialStore& store) {
    if (!store.ready()) return Result::failure(ErrorCode::NotConfigured);
    if (!store.hasActiveProfile()) return store.verifyInitialNetworkEmpty();
    WifiCredentialProfile current;
    Result result = store.load(current);
    if (result) result = validateUnoWifiStationProfile(current.networkConfig());
    clearWifiCredentialProfile(current);
    return result;
}

// Explicit UNO setup profile only. A Sketch fallback must not overwrite the
// network just committed through the authenticated receiver after cold boot.
inline Result prepareUnoWifiStoredProfile(WifiCredentialStore& store,const WifiNetworkConfig& fallback){
    WifiCredentialProfile current;
    Result r=store.load(current);clearWifiCredentialProfile(current);
    if(r)return r;
    if(r.code()!=ErrorCode::NotFound)return r;
    r=store.verifyInitialNetworkEmpty(); // Orphans/corruption are not empty.
    if(r)r=validateUnoWifiStationProfile(fallback);
    return r?store.commit(fallback):r;
}
}
#endif
