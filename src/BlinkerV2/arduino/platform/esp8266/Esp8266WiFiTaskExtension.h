#ifndef BLINKER_ESP8266_WIFI_TASK_EXTENSION_H
#define BLINKER_ESP8266_WIFI_TASK_EXTENSION_H
#include "Esp8266TaskModule.h"
#include "../../ports/esp8266/Esp8266TaskCrypto.h"
#include "../../ports/esp8266/Esp8266TaskServerKeys.h"
#include "../../internal/WiFiTaskExtension.h"
namespace blinker { namespace integration { namespace official_detail {
template<size_t Capacity> struct Esp8266WifiTaskPort {
 typedef Esp8266TaskModule<Capacity> Module;typedef Esp8266TaskCrypto Crypto;
 typedef P256ServerKeyRingVerifier Verifier;
 template<typename Stack>static Esp8266TaskSnapshotBlobStore& storage(Stack& stack){return stack.platform().taskStorage();}
 static const P256ServerPublicKey* keys(){return official::serverSigningKeys;}
 static size_t keyCount(){return official::serverSigningKeysCount;}
};
template<typename Stack,size_t Capacity>using Esp8266WifiTaskExtension=WifiTaskExtension<Stack,Esp8266WifiTaskPort<Capacity>>;
}}}
#endif
