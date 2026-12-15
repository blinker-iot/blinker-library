#ifndef BLINKER_INTERFACE_ISESSIONPROVIDER_H
#define BLINKER_INTERFACE_ISESSIONPROVIDER_H

#include "../control/Session.h"
#include "../core/Result.h"

namespace blinker {

enum class SessionProviderState : uint8_t {
    Stopped = 0,
    Idle,
    Requesting,
    Backoff,
    Ready,
    Failed
};

// Synchronous, non-retained hook after I/O and before replacing borrowed views.
// A supporting provider may honor true only while its old credentials are valid.
typedef bool (*SessionCommitGate)(void* context);

// Supplies short-lived MQTT session credentials without exposing how the
// device authenticates. start() may only stage work; DNS/TCP/TLS belongs in
// poll(). Credential views remain owned by the provider until the next
// successful generation or stop().
class ISessionProvider {
public:
    virtual ~ISessionProvider() {}

    virtual Result start() = 0;
    virtual Result requestRefresh() = 0;
    virtual void setNetworkAvailable(bool available) = 0;
    virtual void poll(uint32_t budgetMicros) = 0;
    // Legacy providers keep their original one-phase polling behavior.
    virtual void pollWithCommitGate(uint32_t budgetMicros, SessionCommitGate gate, void* context) {
        (void)gate; (void)context;
        poll(budgetMicros);
    }
    virtual SessionProviderState state() const = 0;
    virtual ErrorCode lastError() const = 0;
    virtual uint32_t credentialGeneration() const = 0;
    virtual Result credentials(SessionCredentials& output) const = 0;
    // Optional: old borrowed credentials remain valid while poll is briefly
    // deferred by an in-flight exchange. Never infer this from credentials().
    virtual bool canDeferRefresh() const { return false; }
    virtual void stop() = 0;
};

} // namespace blinker

#endif
