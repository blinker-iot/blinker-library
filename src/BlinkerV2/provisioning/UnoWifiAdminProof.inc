#include "UnoWifiAdminProof.h"
#include "../core/SecureMemory.h"

namespace blinker {
namespace uno_wifi_proof_detail {
bool nonzero(ByteView value, size_t size) {
    if (value.data == nullptr || value.size != size) return false;
    uint8_t sum = 0U;
    for (size_t i = 0U; i < size; ++i) sum |= value.data[i];
    return sum != 0U;
}
void put32(uint8_t* out, uint32_t value) {
    for (size_t i = 0; i < 4U; ++i) out[i] = static_cast<uint8_t>(value >> (24U - 8U * i));
}
}
Result unoWifiProfileDigest(const WifiNetworkConfig& config, MutableByteSpan output) {
    Result result = validateWifiNetworkConfig(config);
    if (!result) return result;
    const uint8_t header[] = { static_cast<uint8_t>(config.authentication),
        static_cast<uint8_t>(config.hidden ? 1U : 0U),
        static_cast<uint8_t>(config.ssid.size), static_cast<uint8_t>(config.credential.size) };
    Sha256 hash;
    result = hash.update(ByteView(header, sizeof(header)));
    if (result) result = hash.update(config.ssid);
    if (result) result = hash.update(config.credential);
    return result ? hash.finish(output) : result;
}
Result computeUnoWifiAdminProof(ByteView secret, const UnoWifiProofContext& c,
    UnoWifiProofRole role, MutableByteSpan output) {
    using namespace uno_wifi_proof_detail;
    if (!nonzero(secret, 32U) || !nonzero(c.instance, 16U) ||
        !nonzero(c.session, 16U) || !nonzero(c.locator, 8U) ||
        !nonzero(c.transcript, 32U) || !nonzero(c.controllerId, 16U) ||
        !nonzero(c.clientNonce, 16U) || !nonzero(c.deviceNonce, 16U) ||
        (role == UnoWifiProofRole::App && !nonzero(c.profileDigest, 32U)) ||
        c.epoch == 0U || c.credentialVersion == 0U ||
        c.permissions != kControllerPermissionAll ||
        (c.purpose != UnoWifiPurpose::EmptyNetwork && c.purpose != UnoWifiPurpose::ReplaceNetwork) ||
        (role != UnoWifiProofRole::App && role != UnoWifiProofRole::Device))
        return Result::failure(ErrorCode::InvalidArgument);
    static const char app[] = "BLINKER-UNO-WIFI-ADMIN-APP/1";
    static const char device[] = "BLINKER-UNO-WIFI-ADMIN-DEVICE/1";
    const char* domain = role == UnoWifiProofRole::App ? app : device;
    const size_t domainSize = role == UnoWifiProofRole::App ? sizeof(app)-1U : sizeof(device)-1U;
    uint8_t prefix[] = {1U, static_cast<uint8_t>(c.purpose)};
    uint8_t metadata[13] = { static_cast<uint8_t>(ControllerCredentialDomain::PlatformAccess) };
    put32(metadata+1U, c.epoch); put32(metadata+5U, c.credentialVersion); put32(metadata+9U, c.permissions);
    HmacSha256 hmac;
    Result result = hmac.begin(secret);
    if (result) result = hmac.update(ByteView(reinterpret_cast<const uint8_t*>(domain), domainSize));
    if (result) result = hmac.update(ByteView(prefix, sizeof(prefix)));
    const ByteView fields[] = {c.instance,c.session,c.locator,c.transcript,c.controllerId,
        ByteView(metadata,sizeof(metadata)),c.clientNonce,c.deviceNonce};
    for (size_t i=0U; result && i<sizeof(fields)/sizeof(fields[0]); ++i) result=hmac.update(fields[i]);
    // The device authenticates BEFORE any password-derived digest is sent.
    if (result && role == UnoWifiProofRole::App) result=hmac.update(c.profileDigest);
    if (result) result=hmac.finish(output);
    secureZero(MutableByteSpan(metadata,sizeof(metadata)));
    return result;
}
} // namespace blinker
