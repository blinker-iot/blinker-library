#ifndef BLINKER_ESP8266_COMPILE_ONLY
#error "Compile-only fixture"
#endif
namespace blinker { namespace official {
static const P256ServerPublicKey serverSigningKeys[] = { P256ServerPublicKey() };
static const size_t serverSigningKeysCount = 1U;
}}
