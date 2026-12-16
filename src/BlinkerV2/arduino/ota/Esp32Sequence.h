#ifndef BLINKER_ARDUINO_OTA_ESP32_SEQUENCE_H
#define BLINKER_ARDUINO_OTA_ESP32_SEQUENCE_H

#include "SignedReceiver.h"
#include "../ports/esp32/Esp32Storage.h"
#include <atomic>

namespace blinker { namespace ota {

// A factory tool can use this encoding without opening a store. The product
// never seeds missing records: an erased device cannot establish its history.
struct SequenceRecord { uint8_t bytes[40]; };

inline bool encodeSequenceRecord(const Policy& policy, const uint8_t (&mac)[6], SequenceRecord& out) {
    if (!configured(policy) || (mac[0] & 1U) ||
        !(mac[0] | mac[1] | mac[2] | mac[3] | mac[4] | mac[5])) return false;
    uint8_t* bytes = out.bytes;
    memcpy(bytes, "BOS1", 4);
    for (unsigned i = 0; i < 4; ++i) bytes[4 + i] = uint8_t(policy.sequenceFloor >> (24 - i * 8));
    Sha256 hash;
    return hash.update(ByteView(bytes, 8)) && hash.update(ByteView(mac, 6)) &&
        hash.update(ByteView(reinterpret_cast<const uint8_t*>(policy.marker), 8)) &&
        hash.update(ByteView(policy.signerSpki, sizeof(policy.signerSpki))) &&
        hash.finish(MutableByteSpan(bytes + 8, kSha256Size));
}

namespace detail {

// Use the initialized default NVS only. Never initialize, erase, migrate or
// repair it here. Keep the name fixed across both boot slots and all versions.
class NvsAttempts {
    static Esp32NvsBlobStoreConfig config() {
        Esp32NvsBlobStoreConfig value;
        value.namespaceName = "bl_v2_ota";
        value.key = "attempt";
        value.maximumSize = sizeof(SequenceRecord);
        return value;
    }
    static bool load(Esp32NvsAtomicBlobStore& db, SequenceRecord& out) {
        size_t count = 0;
        return db.load(MutableByteSpan(out.bytes, sizeof(out.bytes)), count) && count == sizeof(out.bytes);
    }
    static bool same(const SequenceRecord& a, const SequenceRecord& b) {
        return memcmp(a.bytes, b.bytes, sizeof(a.bytes)) == 0;
    }
    static bool readOnly(SequenceRecord& out) {
        Esp32NvsAtomicBlobStore db(config());
        return db.beginReadOnly() && load(db, out);
    }
    static bool replace(const SequenceRecord& oldRecord, const SequenceRecord& next) {
        // The caller is the sole OTA owner. Recheck on both handles before
        // replacing, then close and verify through a fresh read-only handle.
        SequenceRecord actual;
        if (!readOnly(actual) || !same(oldRecord, actual)) return false;
        Esp32NvsAtomicBlobStore db(config());
        if (!db.begin() || !load(db, actual) || !same(oldRecord, actual) ||
            !db.replace(ByteView(next.bytes, sizeof(next.bytes)))) return false;
        db.end();
        return readOnly(actual) && same(next, actual);
    }
    static std::atomic<bool>& sealed() {
        static std::atomic<bool> value{false};
        return value;
    }

public:
    // Read-only diagnostics remain available after an uncertain write. They
    // do not override the same-boot seal, even when they show the new value.
    template<class P>
    static bool inspect(const Policy& policy, P& platform, uint32_t& floor) {
        SequenceRecord stored, expected;
        uint8_t mac[6];
        if (!configured(policy) || !platform.mac(mac) || !readOnly(stored)) return false;
        Policy bound = policy;
        bound.sequenceFloor = read32(stored.bytes + 4);
        if (bound.sequenceFloor < policy.sequenceFloor ||
            !encodeSequenceRecord(bound, mac, expected) || !same(stored, expected)) return false;
        floor = bound.sequenceFloor;
        return true;
    }

    template<class P>
    static bool prepare(Policy& policy, P& platform) {
        if (sealed().load()) return false;
        uint32_t stored = 0;
        if (!inspect(policy, platform, stored)) {
            sealed().store(true);
            return false;
        }
        policy.sequenceFloor = stored;
        return stored != UINT32_MAX;
    }

    template<class P>
    static bool current(const Policy& policy, P& platform) {
        Policy copy = policy;
        return prepare(copy, platform) && copy.sequenceFloor == policy.sequenceFloor;
    }

    template<class P>
    static bool record(const Policy& policy, P& platform, uint32_t sequence) {
        // One terminal attempt per boot, across new receiver instances too.
        // Never clear the seal after an NVS or Update.end() error.
        if (sealed().exchange(true) || sequence <= policy.sequenceFloor) return false;
        uint8_t mac[6];
        SequenceRecord previous, next;
        Policy advanced = policy;
        advanced.sequenceFloor = sequence;
        return platform.mac(mac) && encodeSequenceRecord(policy, mac, previous) &&
               encodeSequenceRecord(advanced, mac, next) && replace(previous, next);
    }
};

} } } // namespace blinker::ota::detail
#endif
