#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <bcrypt.h>
#include <cstring>

bool verifyProductGrant(const unsigned char* point, const unsigned char* digest,
                        const unsigned char* signature) {
    BCRYPT_ALG_HANDLE algorithm = nullptr;
    BCRYPT_KEY_HANDLE key = nullptr;
    if (BCryptOpenAlgorithmProvider(&algorithm, BCRYPT_ECDSA_P256_ALGORITHM, nullptr, 0) < 0)
        return false;
    struct {
        BCRYPT_ECCKEY_BLOB header;
        UCHAR coordinates[64];
    } blob = {{BCRYPT_ECDSA_PUBLIC_P256_MAGIC, 32}, {}};
    std::memcpy(blob.coordinates, point + 1, sizeof(blob.coordinates));
    const auto imported = BCryptImportKeyPair(algorithm, nullptr, BCRYPT_ECCPUBLIC_BLOB,
        &key, reinterpret_cast<PUCHAR>(&blob), sizeof(blob), 0);
    const bool valid = imported >= 0 && BCryptVerifySignature(key, nullptr,
        const_cast<PUCHAR>(digest), 32, const_cast<PUCHAR>(signature), 64, 0) >= 0;
    if (key) BCryptDestroyKey(key);
    BCryptCloseAlgorithmProvider(algorithm, 0);
    return valid;
}
