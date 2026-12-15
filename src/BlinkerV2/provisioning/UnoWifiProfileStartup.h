#ifndef BLINKER_UNO_WIFI_PROFILE_STARTUP_H
#define BLINKER_UNO_WIFI_PROFILE_STARTUP_H
#include "WifiCredentialStore.h"
namespace blinker {
// Explicit UNO setup profile only. A Sketch fallback must not overwrite the
// network just committed through the authenticated receiver after cold boot.
inline Result prepareUnoWifiStoredProfile(WifiCredentialStore& store,const WifiNetworkConfig& fallback){
    WifiCredentialProfile current;
    Result r=store.load(current);clearWifiCredentialProfile(current);
    if(r)return r;
    if(r.code()!=ErrorCode::NotFound)return r;
    r=store.verifyInitialNetworkEmpty(); // Orphans/corruption are not empty.
    return r?store.commit(fallback):r;
}
}
#endif
