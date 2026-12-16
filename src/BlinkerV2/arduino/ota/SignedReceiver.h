#ifndef BLINKER_ARDUINO_OTA_SIGNED_RECEIVER_H
#define BLINKER_ARDUINO_OTA_SIGNED_RECEIVER_H

#include "../../core/Sha256.h"
#include <string.h>

namespace blinker { namespace ota {

enum class State : uint8_t {
    Idle, Manifest, Image, Staged,
    InvalidPolicy, InvalidManifest, WrongTarget, OldSequence, BadSignature,
    NoSpace, InvalidHeader, FlashBusy, WriteFailed, DigestMismatch,
    CommitFailed, Disconnected, Timeout, Cancelled, SequenceUnavailable
};

// A release policy belongs to the running sketch, never the remote sender.
// The 8-byte marker identifies a product AND its exact partition layout.
// Sequence floor = max(current build, last attempted sequence, if retained).
struct Policy {
    char marker[9];
    uint32_t sequenceFloor;
    uint8_t signerSpki[91];  // P-256 SubjectPublicKeyInfo, uncompressed point
};

inline bool configured(const Policy& policy) {
    const uint8_t prefix[] = {
        0x30,0x59,0x30,0x13,0x06,0x07,0x2a,0x86,0x48,0xce,0x3d,0x02,0x01,
        0x06,0x08,0x2a,0x86,0x48,0xce,0x3d,0x03,0x01,0x07,0x03,0x42,0x00,0x04
    };
    if (!policy.sequenceFloor || policy.marker[8] ||
        memcmp(policy.signerSpki, prefix, sizeof(prefix))) return false;
    for (size_t i = 0; i < 8; ++i) {
        const char c = policy.marker[i];
        if (!(c >= 'A' && c <= 'Z') && !(c >= '0' && c <= '9')) return false;
    }
    return true;
}

namespace detail {

inline uint32_t read32(const uint8_t* p) {
    return (uint32_t(p[0]) << 24) | (uint32_t(p[1]) << 16) | (uint32_t(p[2]) << 8) | p[3];
}

// The ordinary receiver has no persistent policy, storage, or startup hooks.
struct BuildSequence {
    template<class P> static bool prepare(Policy&, P&) { return true; }
    template<class P> static bool current(const Policy&, P&) { return true; }
    template<class P> static bool record(const Policy&, P&, uint32_t) { return true; }
};

// Gateway firmware-trial-release.js: 54 signed bytes followed by DER ECDSA.
// This receiver owns no socket and does not select or connect a network.
template<class Platform, class Attempts = BuildSequence>
class SignedReceiver {
public:
    SignedReceiver() = default;
    SignedReceiver(const SignedReceiver&) = delete;
    SignedReceiver& operator=(const SignedReceiver&) = delete;
    ~SignedReceiver() { cancel(); }

    State state() const { return state_; }
    bool busy() const { return state_ == State::Manifest || state_ == State::Image; }
    uint32_t received() const { return received_; }
    uint32_t releaseSequence() const { return sequence_; }

    // LAN: one unsigned byte containing the manifest length, then the signed
    // manifest and exactly the signed image length. One transfer per stream.
    bool start(const Policy& policy, uint32_t now) {
        // Both start overloads share this latch. Update.end() can fail after
        // changing boot metadata. Do not clear the evidence or retry in place.
        if (busy() || state_ == State::Staged || state_ == State::CommitFailed) return false;
        sequence_ = received_ = length_ = 0;
        if (!configured(policy)) {
            state_ = State::InvalidPolicy;
            return false;
        }
        policy_ = policy;
        if (!Attempts::prepare(policy_, platform_)) {
            state_ = State::SequenceUnavailable;
            return false;
        }
        state_ = State::Manifest;
        started_ = lastData_ = now;
        manifestSize_ = manifestUsed_ = 0;
        return true;
    }

    // Gateway: supply the decoded X-Blinker-Firmware-Manifest header and
    // exact Content-Length after validating the authenticated HTTP response.
    bool start(const Policy& policy, uint32_t now, ByteView manifest, uint32_t contentLength) {
        if (!start(policy, now)) return false;
        if (!manifest.data || !validSize(manifest.size) || read32(manifest.data + 12) != contentLength) {
            fail(State::InvalidManifest);
            return false;
        }
        memcpy(manifest_, manifest.data, manifest.size);
        manifestSize_ = manifest.size;
        return authorize() == State::Image;
    }

    State cancel() { return busy() ? fail(State::Cancelled) : state_; }

    // One bounded read per poll, never readBytes(), connect(), delay() or
    // wait for a packet. Flash erase and ECDSA verification are synchronous.
    template<class Client>
    State poll(Client& input, uint32_t now) {
        if (!busy()) return state_;
        if (uint32_t(now - lastData_) >= 10000U || uint32_t(now - started_) >= 180000U)
            return fail(State::Timeout);
        const int available = input.available();
        if (available < 0) return fail(State::Disconnected);
        if (!available) return input.connected() ? state_ : fail(State::Disconnected);

        size_t want = manifestSize_ ? manifestSize_ - manifestUsed_ : 1;
        if (state_ == State::Image)
            want = !writing_ ? kHeaderSize - received_ : length_ - received_;
        if (want > sizeof(buffer_)) want = sizeof(buffer_);
        if (want > size_t(available)) want = size_t(available);
        const int got = input.read(buffer_, want);
        if (got < 0 || size_t(got) > want) return fail(State::Disconnected);
        // The peer may close between available() and read(). Release the
        // active writer now on EOF, but tolerate a live nonblocking stream.
        if (!got) return input.connected() ? state_ : fail(State::Disconnected);
        lastData_ = now;
        if (state_ == State::Image) return writeChunk(size_t(got));
        if (!manifestSize_) {
            if (!validSize(buffer_[0])) return fail(State::InvalidManifest);
            manifestSize_ = buffer_[0];
            return state_;
        }
        memcpy(manifest_ + manifestUsed_, buffer_, size_t(got));
        manifestUsed_ += size_t(got);
        return manifestUsed_ == manifestSize_ ? authorize() : state_;
    }

private:
    enum : size_t { kPrefix = 54, kHeaderSize = 24 };
    static bool validSize(size_t size) { return size >= kPrefix + 8 && size <= kPrefix + 72; }

    State authorize() {
        const uint8_t* signature = manifest_ + kPrefix;
        const size_t size = manifestSize_ - kPrefix;
        if (signature[0] != 0x30 || signature[1] != size - 2) return fail(State::InvalidManifest);
        uint8_t mac[6] = {};
        if (!platform_.mac(mac) || (mac[0] & 1U) ||
            !(mac[0] | mac[1] | mac[2] | mac[3] | mac[4] | mac[5]) ||
            memcmp(manifest_, policy_.marker, 8) || memcmp(manifest_ + 16, mac, 6))
            return fail(State::WrongTarget);
        const uint32_t sequence = read32(manifest_ + 8);
        if (sequence <= policy_.sequenceFloor) return fail(State::OldSequence);
        const uint32_t length = read32(manifest_ + 12);
        if (length < 256) return fail(State::InvalidManifest);
        if (length > platform_.capacity()) return fail(State::NoSpace);
        uint8_t digest[kSha256Size];
        if (!sha256(ByteView(manifest_, kPrefix), MutableByteSpan(digest, sizeof(digest))) ||
            !platform_.verify(policy_.signerSpki, digest, signature, size))
            return fail(State::BadSignature);
        sequence_ = sequence;
        length_ = length;
        hash_.reset();
        state_ = State::Image;
        return state_;
    }

    State writeChunk(size_t count) {
        if (!hash_.update(ByteView(buffer_, count))) return fail(State::DigestMismatch);
        if (!writing_) {
            memcpy(header_ + received_, buffer_, count);
            received_ += uint32_t(count);
            if (received_ < kHeaderSize) return state_;
            if (header_[0] != 0xe9 || !header_[1] || header_[1] > 16 || !platform_.matches(header_))
                return fail(State::InvalidHeader);
            if (!Attempts::current(policy_, platform_)) return fail(State::SequenceUnavailable);
            if (!platform_.begin(length_)) return fail(State::FlashBusy);
            writing_ = true;
            if (!platform_.write(header_, kHeaderSize)) return fail(State::WriteFailed);
            return state_;
        }
        const bool final = count == length_ - received_;
        // Hold the last chunk until the digest is verified. In particular,
        // ESP8266 Update.end(false) must never see a complete untrusted image.
        if (final) {
            uint8_t digest[kSha256Size];
            if (!hash_.finish(MutableByteSpan(digest, sizeof(digest))) ||
                memcmp(digest, manifest_ + 22, sizeof(digest))) return fail(State::DigestMismatch);
        }
        if (!platform_.write(buffer_, count)) return fail(State::WriteFailed);
        received_ += uint32_t(count);
        if (final) {
            // Only a complete, verified image may advance the attempt floor.
            // Once persistence starts, an ambiguous failure is terminal too.
            if (!Attempts::record(policy_, platform_, sequence_)) return fail(State::CommitFailed);
            const bool committed = platform_.commit();
            writing_ = false;
            state_ = committed ? State::Staged : State::CommitFailed;
        }
        return state_;
    }

    State fail(State error) {
        if (writing_) platform_.abort();
        writing_ = false;
        state_ = error;
        return state_;
    }

    Platform platform_;
    Policy policy_{};
    Sha256 hash_;
    State state_ = State::Idle;
    bool writing_ = false;
    uint32_t started_ = 0, lastData_ = 0, received_ = 0, length_ = 0, sequence_ = 0;
    size_t manifestSize_ = 0, manifestUsed_ = 0;
    uint8_t manifest_[kPrefix + 72], header_[kHeaderSize], buffer_[1024];
};

} // namespace detail
} } // namespace blinker::ota
#endif
