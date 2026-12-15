#ifndef BLINKER_ESP8266_SETUP_EXCHANGE_H
#define BLINKER_ESP8266_SETUP_EXCHANGE_H
#if !defined(BLINKER_ESP8266_SETUP_LAB) || BLINKER_ESP8266_SETUP_LAB != 1
#error "ESP8266 lab setup is opt-in"
#endif

#include <BlinkerV2/core/SecureMemory.h>
#include <BlinkerV2/interface/IRandom.h>
#include <BlinkerV2/provisioning/InitialCloudWifiConfigWire.h>
#include <BlinkerV2/provisioning/WifiCredentialStore.h>
#include <bearssl/bearssl.h>
#include <string.h>

namespace blinker { namespace esp8266_setup {

// Only this exact Compact JWE (RFC 7516/7518), dir + A256GCM, no zip or
// key selection. Type separates these messages from any other application.
// {"alg":"dir","enc":"A256GCM","typ":"blinker-esp8266-v1"}
static const char header[] =
    "eyJhbGciOiJkaXIiLCJlbmMiOiJBMjU2R0NNIiwidHlwIjoiYmxpbmtlci1lc3A4MjY2LXYxIn0";
static const char alphabet[] =
    "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_";

inline size_t encodedLength(size_t bytes) { return (bytes * 4U + 2U) / 3U; }

inline void encode(const uint8_t* input, size_t size, char* output) {
    uint32_t value = 0;
    unsigned bits = 0;
    for (size_t i = 0; i < size; ++i) {
        value = (value << 8) | input[i];
        bits += 8;
        while (bits >= 6) {
            bits -= 6;
            *output++ = alphabet[(value >> bits) & 63];
        }
    }
    if (bits) *output = alphabet[(value << (6 - bits)) & 63];
}

inline bool decode(const char* input, size_t length, uint8_t* output, size_t bytes) {
    if (!bytes || length != encodedLength(bytes)) return false;
    uint32_t value = 0;
    unsigned bits = 0;
    for (size_t i = 0; i < length; ++i) {
        const char* p = input[i] ? strchr(alphabet, input[i]) : nullptr;
        if (!p) return false;
        value = (value << 6) | uint32_t(p - alphabet);
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            *output++ = uint8_t(value >> bits);
        }
    }
    return (value & ((1U << bits) - 1U)) == 0;
}

template<typename T> inline void wipe(T& value) {
    secureZero(MutableByteSpan(reinterpret_cast<uint8_t*>(&value), sizeof(value)));
}

class Exchange {
public:
    enum : size_t { maxPlain = 17 + 8 + 32 + 63, maxToken = 280 };
    enum : uint32_t { windowMs = 120000U };
    explicit Exchange(IRandom& random) : random_(random) {}
    ~Exchange() { close(); }
    Exchange(const Exchange&) = delete;
    Exchange& operator=(const Exchange&) = delete;

    // The physical gate belongs to the setup-only sketch. A fresh instance is
    // required for any new window, even following an unsuccessful POST.
    bool open(uint32_t now, const uint8_t (&key)[32]) {
        if (state_ != Idle || !nonzero(key, 32)) return false;
        memcpy(key_, key, 32);
        started_ = now;
        state_ = Hello;
        return true;
    }

    bool active(uint32_t now) {
        if (uint32_t(now - started_) >= windowMs) close();
        return state_ == Hello || state_ == Set;
    }

    void close() {
        state_ = Closed;
        wipe(key_);
        wipe(challenge_);
        wipe(phone_);
        wipe(payload_);
        wipe(iv_);
        wipe(tag_);
    }

    // At most two POSTs. First authenticate the phone and challenge it with
    // fresh board entropy. Only the matching SET may emit one WPA2 candidate.
    bool receive(uint32_t now, const char* token, size_t length, char (&reply)[maxToken],
                 WifiCredentialProfile& candidate, bool& accepted) {
        accepted = false;
        clearWifiCredentialProfile(candidate);
        size_t size = 0;
        bool ok = active(now) && token && length <= maxToken &&
                  unpack(token, length, size) && crypt(false, size);
        if (ok && state_ == Hello && size == 17 && payload_[0] == 1 &&
            nonzero(payload_ + 1, 16) && fill(challenge_)) {
            memcpy(phone_, payload_ + 1, 16);
            state_ = Set;
            ok = respond(2, reply);
        } else if (ok && state_ == Set && size > 17 && payload_[0] == 3 &&
                   constantTimeEqual(ByteView(challenge_, 16), ByteView(payload_ + 1, 16))) {
            ok = parseSet(ByteView(payload_ + 17, size - 17), candidate) && respond(4, reply);
            accepted = ok;
            close();
        } else {
            ok = false;
        }
        wipe(payload_);
        if (!ok) {
            close();
            clearWifiCredentialProfile(candidate);
            wipe(reply);
        }
        return ok;
    }

private:
    enum State { Idle, Hello, Set, Closed };
    State state_ = Idle;
    IRandom& random_;
    uint32_t started_ = 0;
    uint8_t key_[32] = {}, phone_[16] = {}, challenge_[16] = {};
    uint8_t iv_[12] = {}, tag_[16] = {}, payload_[maxPlain] = {};

    static bool nonzero(const uint8_t* data, size_t size) {
        uint8_t bits = 0;
        for (size_t i = 0; i < size; ++i) bits |= data[i];
        return bits != 0;
    }

    template<size_t N> bool fill(uint8_t (&bytes)[N]) {
        return random_.fill(MutableByteSpan(bytes, N)) && nonzero(bytes, N);
    }

    static bool parseSet(ByteView frame, WifiCredentialProfile& profile) {
        if (!validateInitialCloudWifiConfigWire(frame) || frame.size < 7 ||
            frame.data[0] != 8 || frame.data[1] != 2) return false;
        const size_t ssid = frame.data[5];
        const size_t password = 8U + ssid;
        if (frame.size < password + 8U) return false; // no open networks
        profile.authentication = WifiAuthentication::Wpa2Personal;
        profile.ssidLength = uint8_t(ssid);
        profile.credentialLength = uint8_t(frame.size - password);
        memcpy(profile.ssid, frame.data + 6, ssid);
        memcpy(profile.credential, frame.data + password, profile.credentialLength);
        return true;
    }

    bool unpack(const char* token, size_t length, size_t& size) {
        const size_t n = sizeof(header) - 1;
        const size_t start = n + 2 + 16 + 1;
        const size_t fixed = start + 1 + 22;
        if (length <= fixed || memcmp(token, header, n) || token[n] != '.' ||
            token[n + 1] != '.' || token[start - 1] != '.' || token[length - 23] != '.') return false;
        size = (length - fixed) * 3 / 4;
        return size <= sizeof(payload_) && decode(token + n + 2, 16, iv_, sizeof(iv_)) &&
               nonzero(iv_, sizeof(iv_)) && decode(token + start, length - fixed, payload_, size) &&
               decode(token + length - 22, 22, tag_, sizeof(tag_));
    }

    bool crypt(bool seal, size_t size) {
        br_aes_ct_ctr_keys aes;
        br_gcm_context gcm;
        br_aes_ct_ctr_init(&aes, key_, sizeof(key_));
        br_gcm_init(&gcm, &aes.vtable, br_ghash_ctmul32);
        br_gcm_reset(&gcm, iv_, sizeof(iv_));
        br_gcm_aad_inject(&gcm, header, sizeof(header) - 1);
        br_gcm_flip(&gcm);
        br_gcm_run(&gcm, seal ? 1 : 0, payload_, size);
        if (seal) br_gcm_get_tag(&gcm, tag_);
        const bool ok = seal || br_gcm_check_tag(&gcm, tag_) == 1;
        wipe(aes);
        wipe(gcm);
        return ok;
    }

    bool respond(uint8_t kind, char (&out)[maxToken]) {
        payload_[0] = kind;
        memcpy(payload_ + 1, phone_, 16);
        memcpy(payload_ + 17, challenge_, 16);
        if (!fill(iv_) || !crypt(true, 33)) return false;
        size_t n = sizeof(header) - 1;
        memcpy(out, header, n);
        out[n++] = '.';
        out[n++] = '.';
        encode(iv_, 12, out + n);
        n += 16;
        out[n++] = '.';
        encode(payload_, 33, out + n);
        n += 44;
        out[n++] = '.';
        encode(tag_, 16, out + n);
        out[n + 22] = 0;
        return true;
    }
};

}} // blinker::esp8266_setup
#endif
