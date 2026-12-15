#ifndef BLINKER_ESP8266_TASK_CRYPTO_H
#define BLINKER_ESP8266_TASK_CRYPTO_H
#if !defined(ARDUINO_ARCH_ESP8266)
#error "ESP8266 target required"
#endif
#include <bearssl/bearssl.h>
#include "../../../security/P256Signature.h"
namespace blinker {
// Core3.1.2 BearSSL signature-only seam; no Noise/session owner is introduced.
class Esp8266TaskCrypto final : public IP256DigestVerifier {
public:
 Result verifyDigest(ByteView key,ByteView digest,ByteView signature) override {
  if(!digest.data||digest.size!=kP256DigestSize||
     !isCanonicalP256PublicKey(key)||!isCanonicalP256Signature(signature))
   return Result::failure(ErrorCode::AuthenticationRequired);
  br_ec_public_key publicKey;
  publicKey.curve=BR_EC_secp256r1;
  publicKey.q=const_cast<unsigned char*>(key.data);
  publicKey.qlen=key.size;
  return br_ecdsa_i15_vrfy_raw(br_ec_get_default(),digest.data,digest.size,
   &publicKey,signature.data,signature.size)==1
   ?Result::success():Result::failure(ErrorCode::AuthenticationRequired);
 }
};
}
#endif
