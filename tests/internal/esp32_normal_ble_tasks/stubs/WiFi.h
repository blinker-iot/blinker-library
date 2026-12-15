#pragma once
#include "Arduino.h"
struct WiFiFixture {struct {bool begin(bool){return true;}} STA;void persistent(bool){}};
inline WiFiFixture WiFi;
