// Offline ARM link probe only. No transport, credentials, connected board,
// setup action or executable path from setup()/loop() into the graph.
#if !defined(ARDUINO_UNOR4_WIFI) || !defined(BLINKER_UNO_HANDOVER_LINK_ONLY) || BLINKER_UNO_HANDOVER_LINK_ONLY != 1
#error "Requires the UNO R4 WiFi offline link profile"
#endif
#include <BlinkerV2Advanced.h>
#include <UnoWifiTaskHandover.h>

namespace uno_handover {
struct Inputs {
    IRandom& random;
    IClock& clock;
    ITaskEnvironment& environment;
    ITaskTarget& target;
    const WifiNetworkConfig& fallback;
    ByteView locator, transcript, request;
    MutableByteSpan work, output;
};

static void compose(Inputs& input) {
    static Graph graph(input.random, input.clock, input.environment, input.target);
    if (!graph.openProduct(input.random)) return;
    if (!graph.coldStart(input.fallback)) return;
    graph.window = true;
    graph.openedAt = input.clock.monotonicMillis();
    graph.expected = UnoWifiPurpose::ReplaceNetwork;
    if (!graph.app.beginSession(input.locator)) return;
    ByteView reply;
    if (!graph.app.handle(input.request, input.work, input.output, reply)) return;
    if (!graph.app.secureSessionReady(input.transcript)) return;
    graph.app.poll();
    graph.app.endSession();
    graph.window = false;
    if (!graph.app.requiresRecovery()) {
        TaskPollReport report;
        graph.tasks.poll(report);
    }
}
// Retain the real graph through a volatile pointer read. There is no caller,
// even if this compile-only sketch were installed by mistake.
static void (*volatile keep)(Inputs&) = compose;
}

void setup() { (void)uno_handover::keep; }
void loop() {}
