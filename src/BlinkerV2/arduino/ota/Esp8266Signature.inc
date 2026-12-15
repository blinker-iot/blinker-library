// Included by the existing ESP8266 Arduino implementation unit only.
// ECDSA exceeds the normal ESP8266 loop stack. Use the core's second stack.
#include <StackThunk.h>
#include <bearssl/bearssl_ec.h>

extern "C" bool blinkerOtaVerifyP256(uint8_t* point, const uint8_t* digest,
                                    const uint8_t* signature, size_t length) {
    const br_ec_public_key key = {BR_EC_secp256r1, point, 65};
    const br_ecdsa_vrfy verify = br_ecdsa_vrfy_asn1_get_default();
    return verify && verify(br_ec_get_default(), digest, 32, &key, signature, length) == 1;
}

make_stack_thunk(blinkerOtaVerifyP256);
