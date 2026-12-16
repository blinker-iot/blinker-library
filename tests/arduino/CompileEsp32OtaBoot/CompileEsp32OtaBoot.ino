// Link-only probe. Do not install: there is deliberately no health decision.
#include <BlinkerEsp32OtaBoot.h>

using Decide = blinker::ota::BootDecision (*)(const blinker::ota::BootReview&);
Decide volatile healthDecision = blinker::ota::confirmHealthyBoot;
Decide volatile fallbackDecision = blinker::ota::selectRollback;
blinker::ota::BootReview initialBoot;

void setup() {
    initialBoot = blinker::ota::inspectBoot();
    // Keep both explicit operations in the ELF without calling either one.
    (void)healthDecision;
    (void)fallbackDecision;
}

void loop() {}
