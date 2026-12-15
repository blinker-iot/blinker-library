#include <BlinkerV2/control/FirmwareTrialProof.h>
#include <cstdlib>
#include <cstring>

namespace {
class TestKey final : public blinker::IDeviceKeySource {
public:
    blinker::Result load(blinker::DeviceKey& key) override {
        ++loads;
        std::memset(key.bytes, 0x17, sizeof(key.bytes));
        return blinker::Result::success();
    }
    blinker::StorageProtection protection() const override { return blinker::StorageProtection{}; }
    unsigned loads = 0;
};

bool matches(const uint8_t* bytes, const char* expected) {
    const char hex[] = "0123456789abcdef";
    for (size_t i = 0; i < 32; ++i) {
        if (hex[bytes[i] >> 4U] != expected[2U * i] || hex[bytes[i] & 15U] != expected[2U * i + 1U]) return false;
    }
    return true;
}
}

int main() {
    using namespace blinker;
    TestKey source;
    DeviceInstanceId instance;
    uint8_t session[16];
    FirmwareTrialProofRequest req{};
    FirmwareTrialProof out{};
    std::memset(req.trialId, 1, sizeof(req.trialId));
    std::memset(instance.bytes, 2, sizeof(instance.bytes));
    std::memset(session, 3, sizeof(session));
    std::memset(req.imageSha256, 8, sizeof(req.imageSha256));
    req.currentSequence = 5;
    req.lastAttemptSequence = 6;
    req.releaseSequence = 7;
    const auto check = [&](FirmwareTrialProofKind kind, const char* expected) {
        req.kind = kind;
        return signFirmwareTrialProof(source, instance, ByteView(session, sizeof(session)), 4, req, out) &&
            matches(out.authenticator, expected) && !std::memcmp(out.sessionId, session, sizeof(session));
    };
    if (!check(FirmwareTrialProofKind::Offer, "9f2eeb0f1ba918bfaa4bb77e1767c590193c66119f0d006ea38392b6d1e9354d") ||
        !check(FirmwareTrialProofKind::Committed, "c803d374c87b720881e7eadb2dc0b5cd9f882c53b432229f7732a15477cdba97") ||
        !check(FirmwareTrialProofKind::RolledBack, "7ac947dfe149d23f26572f1cc21b4db5b8cbd3a052ab620537711d2c6bca096c"))
        return EXIT_FAILURE;
    if (signFirmwareTrialProof(source, instance, ByteView(), 4, req, out) || source.loads != 3) return EXIT_FAILURE;
    for (const auto byte : out.authenticator) if (byte) return EXIT_FAILURE;
    return EXIT_SUCCESS;
}
