// Link test only. No device provisioning, real signer or automatic arming.
#include <BlinkerEsp32OtaSequence.h>

const blinker::ota::Policy policy = {"TESTONLY", 12, {
    0x30,0x59,0x30,0x13,0x06,0x07,0x2a,0x86,0x48,0xce,0x3d,0x02,0x01,
    0x06,0x08,0x2a,0x86,0x48,0xce,0x3d,0x03,0x01,0x07,0x03,0x42,0x00,0x04
}};
blinker::ota::PersistentWiFiWindow window;
volatile bool requestWindow = false;
uint32_t stored = 0;

void setup() {
    blinker::ota::inspectSequence(policy, stored);
}

void loop() {
    if (requestWindow) {
        requestWindow = false;
        window.arm(policy, millis());
    }
    window.poll(millis());
}
