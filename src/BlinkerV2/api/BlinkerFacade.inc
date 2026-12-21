#include "BlinkerFacade.h"
#include "../core/Utf8.h"

namespace {

blinker::Diagnostics facadeDiagnostics;
uint16_t lastProductStatus = 0U;
bool hasProductStatus = false;

// Match the gateway's Unicode White_Space check without a locale or heap.
// The input has already passed UTF-8 validation and the ASCII control check.
bool alarmIsBlank(blinker::StringView text) {
    const uint8_t* bytes = reinterpret_cast<const uint8_t*>(text.data);
    for (size_t i = 0; i < text.size;) {
        const uint8_t first = bytes[i++];
        if (first == 0x20U) continue;
        if (first == 0xC2U) {
            const uint8_t second = bytes[i++];
            if (second == 0x85U || second == 0xA0U) continue;
        } else if (first == 0xE1U || first == 0xE2U || first == 0xE3U) {
            const uint8_t second = bytes[i++];
            const uint8_t third = bytes[i++];
            if ((first == 0xE1U && second == 0x9AU && third == 0x80U) ||
                (first == 0xE2U && second == 0x80U &&
                 (third <= 0x8AU || third == 0xA8U || third == 0xA9U || third == 0xAFU)) ||
                (first == 0xE2U && second == 0x81U && third == 0x9FU) ||
                (first == 0xE3U && second == 0x80U && third == 0x80U)) continue;
        }
        return false;
    }
    return true;
}

uint16_t packStatus(const blinker::ProductStatus& status) {
    uint16_t packed = static_cast<uint16_t>(status.state) & 0x07U;
    if (status.started) packed |= 1U << 3U;
    if (status.networkReady) packed |= 1U << 4U;
    if (status.localReady) packed |= 1U << 5U;
    if (status.cloudReady) packed |= 1U << 6U;
    packed |= static_cast<uint16_t>(status.lastError) << 8U;
    return packed;
}

const char* errorText(blinker::ErrorCode error) {
    using blinker::ErrorCode;
    switch (error) {
    case ErrorCode::Ok: return "ok";
    case ErrorCode::InvalidArgument: return "invalid argument";
    case ErrorCode::BufferTooSmall: return "buffer too small";
    case ErrorCode::InvalidMagic: return "invalid magic";
    case ErrorCode::UnsupportedVersion: return "unsupported version";
    case ErrorCode::UnsupportedFeature: return "unsupported feature";
    case ErrorCode::InvalidHeader: return "invalid header";
    case ErrorCode::InvalidEncoding: return "invalid encoding";
    case ErrorCode::NonCanonicalEncoding: return "non-canonical encoding";
    case ErrorCode::InvalidUtf8: return "invalid UTF-8";
    case ErrorCode::NestingTooDeep: return "nesting too deep";
    case ErrorCode::TruncatedInput: return "truncated input";
    case ErrorCode::TrailingData: return "trailing data";
    case ErrorCode::CapacityExceeded: return "capacity exceeded";
    case ErrorCode::DuplicateField: return "duplicate field";
    case ErrorCode::ValueOutOfRange: return "value out of range";
    case ErrorCode::AlreadyExists: return "already started or configured";
    case ErrorCode::SequenceConflict: return "sequence conflict";
    case ErrorCode::StateConflict: return "state conflict";
    case ErrorCode::NotFound: return "not found";
    case ErrorCode::NotConfigured: return "not configured";
    case ErrorCode::NotConnected: return "not connected";
    case ErrorCode::WouldBlock: return "would block";
    case ErrorCode::AuthenticationRequired: return "authentication required";
    case ErrorCode::ProtocolError: return "protocol error";
    case ErrorCode::InternalError: return "internal error";
    case ErrorCode::ManifestConflict: return "manifest conflict";
    }
    return "unknown error";
}

} // namespace

blinker::Result blinker::Product::resolvePushTarget(SendTarget& target, const StringView* message) const {
    if (!started_) return Result::failure(ErrorCode::NotConnected);
    const EndpointDescriptor* alarm = device_.endpointRegistry().find("alarm");
    if (alarm == nullptr || alarm->kind != EndpointKind::Event || alarm->type != ValueType::Text) {
        return Result::failure(ErrorCode::NotConfigured);
    }
    if (message != nullptr) {
        if (!message->data || message->empty()) return Result::failure(ErrorCode::InvalidArgument);
        if (message->size > 256U) return Result::failure(ErrorCode::ValueOutOfRange);
        if (!isValidUtf8(*message)) return Result::failure(ErrorCode::InvalidUtf8);
        for (size_t i = 0; i < message->size; ++i) {
            const uint8_t byte = static_cast<uint8_t>(message->data[i]);
            if (byte < 0x20U || byte == 0x7FU) return Result::failure(ErrorCode::InvalidArgument);
        }
        if (alarmIsBlank(*message)) return Result::failure(ErrorCode::InvalidArgument);
    }
    return device_.client().runtime().cloudEventTarget(target)
        ? Result::success() : Result::failure(ErrorCode::NotConnected);
}

bool blinker::Product::pushReady() const {
    SendTarget target;
    return resolvePushTarget(target, nullptr).ok();
}

blinker::Result blinker::Product::push(StringView message) {
    SendTarget target;
    const Result result = resolvePushTarget(target, &message);
    if (!result) return result;
    Client& client = device_.client();
    return client.emitText(device_.endpoints().find("alarm"), message, target);
}

blinker::Diagnostics& blinker::facade_detail::diagnostics() {
    return facadeDiagnostics;
}

void blinker::facade_detail::observeProductStatus(
    const ProductStatus& status) {
    const uint16_t current = packStatus(status);
    const uint16_t previous = hasProductStatus
                                  ? lastProductStatus
                                  : packStatus(ProductStatus());
    hasProductStatus = true;
    lastProductStatus = current;
    facadeDiagnostics.recordProductStatus(previous, current);
}

const char* blinker::BlinkerClass::lastErrorText() const {
    return errorText(lastError_);
}

blinker::BlinkerClass Blinker;
