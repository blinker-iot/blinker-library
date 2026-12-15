#ifndef BLINKER_TRANSPORT_IFRAMETRANSPORT_H
#define BLINKER_TRANSPORT_IFRAMETRANSPORT_H

#include "../core/Result.h"
#include "../core/Authorization.h"
#include "../core/Span.h"
#include "../interface/ITransportLifecycle.h"

namespace blinker {

enum TransportFeature : uint16_t {
    TransportFeatureNone = 0,
    TransportFeatureBinary = 1U << 0,
    TransportFeatureLocal = 1U << 1,
    TransportFeatureCloud = 1U << 2,
    TransportFeatureAuthenticated = 1U << 3,
    TransportFeatureFragmented = 1U << 4,
    // Session peer owns BBP/2 negotiation startup. The device responds to
    // HELLO but must not race it with an unsolicited HELLO of its own.
    TransportFeaturePeerInitiatesHello = 1U << 5
};

struct TransportCapabilities {
    uint16_t maxFrameSize;
    uint16_t features;

    TransportCapabilities() : maxFrameSize(0), features(TransportFeatureNone) {}
};

// Identifies only the source of the current synchronous callback. It is not a
// keepalive, authorization grant, or durable reply handle. Callers must not
// retain a pointer/reference to it after the callback returns.
struct RxContext {
    uint8_t transportId;
    uint32_t sessionId;
    bool encrypted;
    bool bonded;
    bool authenticated;

    RxContext()
        : transportId(0),
          sessionId(0),
          encrypted(false),
          bonded(false),
          authenticated(false) {}
};

enum class SendTargetKind : uint8_t {
    Broadcast = 0,
    Transport,
    Session
};

// A routing address only. Runtime must still verify that the peer exists,
// negotiated the feature, and is authorized before sending application data.
struct SendTarget {
    SendTargetKind kind;
    uint8_t transportId;
    uint32_t sessionId;

    SendTarget()
        : kind(SendTargetKind::Broadcast), transportId(0), sessionId(0) {}
};

typedef void (*FrameReceiver)(
    void* context,
    ByteView frame,
    const RxContext& rx);

typedef void (*FrameSessionHandler)(
    void* context,
    const RxContext& rx);

class IFrameTransport : public ITransportLifecycle {
public:
    virtual ~IFrameTransport() {}

    virtual Result start() = 0;
    virtual void stop() = 0;
    virtual void poll(uint32_t budgetMicros) = 0;
    virtual TransportState state() const = 0;
    virtual TransportCapabilities capabilities() const = 0;
    // Optional product protocol handlers. Runtime filters supported bits and
    // reports its accepted Hello; raw RX/peer claims do not open an extension.
    // No per-peer storage is added to ordinary transports.
    virtual uint32_t protocolFeatures() const { return 0U; }
    // Explicit trusted product composition; authenticated transport alone is insufficient.
    virtual bool adminTaskHandlerInstalled() const { return false; }
    virtual void protocolNegotiated(const RxContext& rx, uint32_t features, uint16_t maximumFrame) {
        (void)rx; (void)features; (void)maximumFrame;
    }
    // Optional bearer-specific Hello limit. The transport itself verifies an
    // active authenticated session and its physical/workspace limits. Zero
    // omits the field for other bearers and legacy 20-byte BLE peers.
    virtual uint16_t negotiatePacketSize(const RxContext& rx, uint16_t requested) {
        (void)rx; (void)requested; return 0U;
    }
    // The frame view is only valid for this call. Implementations must consume
    // it synchronously or copy it into adapter-owned storage before returning.
    // send() must not synchronously invoke the registered receive/session
    // callbacks; adapters defer such events until poll(). Runtime uses one
    // bounded transmit buffer and intentionally does not support send reentry.
    virtual Result send(ByteView frame, const SendTarget& target) = 0;
    // Session transports override this to request physical peer retirement.
    // Connectionless transports intentionally report unsupported.
    virtual Result disconnectSession(uint32_t sessionId) {
        (void)sessionId;
        return Result::failure(ErrorCode::UnsupportedFeature);
    }
    // Monotonic in-process activity marker for transports whose advertising
    // metadata must be refreshed after a completed peer session.
    virtual uint32_t sessionRevision() const { return 0U; }
    // Upper bound, never a grant by itself: Runtime consults this only after
    // transport authentication. Scoped local transports recheck their live
    // lease here; legacy/cloud transports retain their existing behavior.
    // Plain local access also requires TransportFeatureAuthenticated, not an
    // RxContext flag alone. Credential mutation still requires a secure path.
    virtual uint32_t sessionPermissions(uint32_t sessionId) const {
        (void)sessionId;
        return kAuthorizationPermissionAll;
    }
    virtual void setReceiver(FrameReceiver receiver, void* context) = 0;
    // Session-aware transports override this. Connectionless transports can
    // keep the default no-op and use sessionId 0.
    virtual void setSessionHandlers(
        FrameSessionHandler connected,
        FrameSessionHandler disconnected,
        void* context) {
        (void)connected;
        (void)disconnected;
        (void)context;
    }
};

} // namespace blinker

#endif
