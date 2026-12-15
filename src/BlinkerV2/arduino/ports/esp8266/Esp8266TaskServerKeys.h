#ifndef BLINKER_ESP8266_TASK_SERVER_KEYS_H
#define BLINKER_ESP8266_TASK_SERVER_KEYS_H

#include "../../../security/P256ServerKeyRingVerifier.h"
#if !defined(BLINKER_INTERNAL_ESP8266_TASKS) || BLINKER_INTERNAL_ESP8266_TASKS != 1
#error "Explicit ESP8266 task profile required"
#endif

// A product supplies its own public P-256 key ring. The build header must
// define blinker::official::serverSigningKeys and serverSigningKeysCount.
// Never fall back to a development signing authority.
#ifndef BLINKER_ESP8266_TASK_SERVER_KEYS_HEADER
#error "Configure BLINKER_ESP8266_TASK_SERVER_KEYS_HEADER for this product"
#else
#include BLINKER_ESP8266_TASK_SERVER_KEYS_HEADER
#define BLINKER_OFFICIAL_HAS_SERVER_SIGNATURE 1
static_assert(blinker::official::serverSigningKeysCount > 0,
              "ESP8266 task verification requires at least one server key");
#endif
#endif
