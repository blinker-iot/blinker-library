#ifndef BLINKER_UNO_WIFI_ADMIN_PROOF_H
#define BLINKER_UNO_WIFI_ADMIN_PROOF_H

#include "WifiCredential.h"
#include "../core/HmacSha256.h"
#include "../identity/ControllerCredential.h"
#include "../identity/DeviceInstanceId.h"

namespace blinker {

// Local operation, not an enrollment grant, Method2 replacement or cloud API.
enum class UnoWifiPurpose : uint8_t { EmptyNetwork = 1U, ReplaceNetwork = 2U };
enum class UnoWifiProofRole : uint8_t { App = 1U, Device = 2U };
struct UnoWifiProofContext {
    ByteView instance, session, locator, transcript, controllerId;
    ByteView clientNonce, deviceNonce, profileDigest;
    uint32_t epoch, credentialVersion, permissions;
    UnoWifiPurpose purpose;
    UnoWifiProofContext() : epoch(0U), credentialVersion(0U), permissions(0U),
        purpose(UnoWifiPurpose::EmptyNetwork) {}
};

// Canonical network bytes: auth:u8, hidden:0|1, ssidLen:u8, credentialLen:u8,
// then exactly ssid and credential bytes (no C-string conversion).
Result unoWifiProfileDigest(const WifiNetworkConfig& config, MutableByteSpan output);
// HMAC domains exclude the terminating NUL. Device proof excludes profileDigest
// and precedes any password-derived digest; App proof appends profileDigest.
// no raw WiFi credential, controller secret, or account metadata is retained.
Result computeUnoWifiAdminProof(ByteView secret, const UnoWifiProofContext& context,
    UnoWifiProofRole role, MutableByteSpan output);

} // namespace blinker
#endif
