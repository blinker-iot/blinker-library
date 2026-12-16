#pragma once
// Only type-check unrelated crypto functions in the real EspUpdate adapter.
struct mbedtls_pk_context {};
enum { MBEDTLS_PK_ECDSA, MBEDTLS_MD_SHA256 };
void mbedtls_pk_init(mbedtls_pk_context*);
int mbedtls_pk_parse_public_key(mbedtls_pk_context*, const uint8_t*, size_t);
bool mbedtls_pk_can_do(mbedtls_pk_context*, int);
int mbedtls_pk_verify(mbedtls_pk_context*, int, const uint8_t*, size_t, const uint8_t*, size_t);
void mbedtls_pk_free(mbedtls_pk_context*);
