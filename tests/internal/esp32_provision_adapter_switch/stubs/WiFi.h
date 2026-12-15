#pragma once
#include <stdint.h>
extern unsigned persistenceCalls;
struct FakeStation { void begin(bool value) { if(value) throw 1; } };
struct FakeWiFi { FakeStation STA; void persistent(bool value) { if(value) throw 1; ++persistenceCalls; } };
extern FakeWiFi WiFi;
uint32_t millis();
void delay(uint32_t value);
