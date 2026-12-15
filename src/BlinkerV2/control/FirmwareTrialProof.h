#ifndef BLINKER_CONTROL_FIRMWARETRIALPROOF_H
#define BLINKER_CONTROL_FIRMWARETRIALPROOF_H

#include "../core/HmacSha256.h"
#include "../identity/DeviceInstanceId.h"
#include "../interface/IDeviceKeySource.h"
#include <cstring>

namespace blinker {

enum class FirmwareTrialProofKind : uint8_t { Offer, Committed, RolledBack };

struct FirmwareTrialProofRequest {
    FirmwareTrialProofKind kind;
    uint8_t trialId[16];
    uint32_t currentSequence;
    uint32_t lastAttemptSequence;
    uint32_t releaseSequence;
    uint8_t imageSha256[32];
};

struct FirmwareTrialProof {
    uint8_t sessionId[16];
    uint8_t authenticator[32];
};

namespace firmware_trial_detail {
inline bool nonzero(ByteView view) {
    uint8_t bits = 0;
    for (size_t i = 0; i < view.size; ++i) bits |= view.data[i];
    return bits != 0;
}

inline void be32(uint32_t value, uint8_t* bytes) {
    for (unsigned i = 0; i < 4; ++i) bytes[i] = static_cast<uint8_t>(value >> ((3U - i) * 8U));
}
} // namespace firmware_trial_detail

inline Result signFirmwareTrialProof(IDeviceKeySource& source, const DeviceInstanceId& instance,
                                    ByteView session, uint32_t credentialVersion,
                                    const FirmwareTrialProofRequest& request, FirmwareTrialProof& output) {
    output = FirmwareTrialProof{};
    using namespace firmware_trial_detail;
    const ByteView trial(request.trialId, sizeof(request.trialId));
    const ByteView digest(request.imageSha256, sizeof(request.imageSha256));
    if (!credentialVersion || session.size != sizeof(output.sessionId) || !session.data || !nonzero(session) ||
        !isValidDeviceInstanceId(instance) || !nonzero(trial)) return Result::failure(ErrorCode::InvalidArgument);
    const bool offer = request.kind == FirmwareTrialProofKind::Offer;
    if (offer ? !request.currentSequence :
        ((request.kind != FirmwareTrialProofKind::Committed && request.kind != FirmwareTrialProofKind::RolledBack) ||
            !request.releaseSequence || !nonzero(digest))) return Result::failure(ErrorCode::InvalidArgument);

    static constexpr char offerDomain[] = "blinker-device-ota/offer/v1";
    static constexpr char bootDomain[] = "blinker-device-ota/boot/v1";
    uint8_t fields[12];
    be32(credentialVersion, fields);
    be32(offer ? request.currentSequence : request.releaseSequence, fields + 4);
    if (offer) be32(request.lastAttemptSequence, fields + 8);
    else fields[8] = request.kind == FirmwareTrialProofKind::Committed ? 1 : 2;

    DeviceKey key;
    auto result = source.load(key);
    HmacSha256 hmac;
    if (result) result = validateDeviceKey(key);
    if (result) result = hmac.begin(ByteView(key.bytes, sizeof(key.bytes)));
    clearDeviceKey(key);
    if (result) result = hmac.update(ByteView(reinterpret_cast<const uint8_t*>(offer ? offerDomain : bootDomain),
        offer ? sizeof(offerDomain) : sizeof(bootDomain)));
    if (result) result = hmac.update(trial);
    if (result) result = hmac.update(ByteView(instance.bytes, sizeof(instance.bytes)));
    if (result) result = hmac.update(session);
    if (result) result = hmac.update(ByteView(fields, offer ? sizeof(fields) : 9U));
    if (result && !offer) result = hmac.update(digest);
    if (result) result = hmac.finish(MutableByteSpan(output.authenticator, sizeof(output.authenticator)));
    if (result) std::memcpy(output.sessionId, session.data, sizeof(output.sessionId));
    return result;
}

} // namespace blinker
#endif
