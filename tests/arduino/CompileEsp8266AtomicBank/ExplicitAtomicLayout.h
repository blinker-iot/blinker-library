#pragma once
#include "../../../src/BlinkerV2/arduino/ports/esp8266/Esp8266AtomicStorage.h"
namespace blinker {inline Esp8266AtomicStorage& esp8266SelectedAtomicStorage(){
 static const Esp8266AtomicBankLayout layout={0xf7000,0xf8000,0x100000,true,{{0,0xeb000},{0,0xeb000},{0xf9000,0xfb000},{0xeb000,0xf7000},{0xfb000,0xfc000},{0xfc000,0x100000}}};
 static Esp8266AtomicStorage storage(layout);return storage;
}}
