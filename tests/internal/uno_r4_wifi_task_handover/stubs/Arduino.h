#pragma once
#include <Preferences.h>
enum { LOW = 0, HIGH = 1, INPUT_PULLUP = 2 };
inline int buttonLevel = HIGH;
inline void pinMode(int, int) {}
inline int digitalRead(int) { return buttonLevel; }
