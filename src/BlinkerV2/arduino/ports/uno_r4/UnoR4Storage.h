#ifndef BLINKER_V2_ARDUINO_PORTS_UNO_R4_STORAGE_H
#define BLINKER_V2_ARDUINO_PORTS_UNO_R4_STORAGE_H

#if !defined(ARDUINO_ARCH_RENESAS_UNO) && \
    !defined(ARDUINO_ARCH_RENESAS)
#error "UnoR4Storage requires an Arduino Renesas target"
#endif

#include <BlinkerV2/identity/DeviceAccessStore.h>
#include <BlinkerV2/identity/DeviceInstanceIdStore.h>
#include <BlinkerV2/provisioning/WifiCredentialStore.h>
#include <Preferences.h>
#include "UnoR4ModemOwner.h"

namespace blinker {

template <size_t Capacity>
class RenesasUnoTaskSnapshotBlobStore;

struct RenesasUnoStorageConfig {
    const char* namespaceName;
    bool guardIdentityCreation;

    RenesasUnoStorageConfig() : namespaceName("bl_v2"), guardIdentityCreation(false) {}

    // Factory/maintenance users of the raw bank may install records in a
    // different order. Only products auto-create a device identity at boot.
    static RenesasUnoStorageConfig product() {
        RenesasUnoStorageConfig config;
        config.guardIdentityCreation = true;
        return config;
    }
};

// WiFiS3 Preferences is hosted by the UNO R4 WiFi connectivity module. This
// bank adds the IAtomicBlobStore contract above that plain key-value API: each
// logical blob alternates between two keys and carries generation, CRC and a
// tombstone. A failed replacement therefore leaves one complete prior record.
// The views share one module namespace and must be used single-threaded.
// No Preferences object: its SDK destructor sends an unconditional RPC.
class RenesasUnoPreferencesBlobBank {
public:
    explicit RenesasUnoPreferencesBlobBank(
        const RenesasUnoStorageConfig& config = RenesasUnoStorageConfig());
    ~RenesasUnoPreferencesBlobBank();

    Result begin();
    void end();
    bool opened() const { return opened_; }

    IAtomicBlobStore& wifiSelectorBlob() { return wifiSelector_; }
    IAtomicBlobStore& wifiSlot0Blob() { return wifiSlot0_; }
    IAtomicBlobStore& wifiSlot1Blob() { return wifiSlot1_; }
    IAtomicBlobStore& deviceInstanceBlob() { return deviceInstance_; }
    IAtomicBlobStore& deviceAccessBlob() { return deviceAccess_; }

private:
    enum BlobId : uint8_t {
        BlobWifiSelector = 0U,
        BlobWifiSlot0,
        BlobWifiSlot1,
        BlobDeviceInstance,
        BlobDeviceAccess,
        BlobTaskSnapshot,
        BlobCount
    };

    class BlobView final : public IAtomicBlobStore {
    public:
        BlobView(RenesasUnoPreferencesBlobBank& bank, BlobId id)
            : bank_(bank), id_(id) {}

        Result load(MutableByteSpan output, size_t& written) override {
            return bank_.load(id_, output, written);
        }
        Result replace(ByteView value) override {
            return bank_.replace(id_, value);
        }
        Result clear() override { return bank_.clear(id_); }
        StorageProtection protection() const override {
            return StorageProtection::PlainFlash;
        }

    private:
        RenesasUnoPreferencesBlobBank& bank_;
        BlobId id_;
    };

    struct SlotInfo {
        uint32_t generation;
        uint16_t payloadSize;
        uint8_t state;
        bool present;
        bool valid;
        ErrorCode ioError;

        SlotInfo()
            : generation(0U),
              payloadSize(0U),
              state(0U),
              present(false),
              valid(false),
              ioError(ErrorCode::Ok) {}
    };

    enum : size_t {
        kNamespaceCapacity = 15U,
        kHeaderSize = 16U,
        kCrcSize = 4U,
        // Scratch capacity follows the largest routed blob, not one schema
        // that may legitimately shrink during protocol refinement.
        kMaximumPayloadSize = DeviceAccessStore::serializedSize,
        kMaximumRecordSize =
            kHeaderSize + kMaximumPayloadSize + kCrcSize
    };

    static bool copyNamespace(const char* source, char* destination);
    static size_t maximumSize(BlobId id);
    static uint8_t legacyId(BlobId id);
    static const char* key(BlobId id, uint8_t slot);
    Result verifyIdentityBootstrap(uint32_t generation);
    SlotInfo inspect(
        BlobId id,
        uint8_t slot,
        size_t maximumPayload,
        uint8_t* scratch,
        size_t scratchSize);
    Result newest(
        BlobId id,
        size_t maximumPayload,
        MutableByteSpan scratch,
        MutableByteSpan output,
        size_t& written,
        uint32_t& generation,
        uint8_t& slot,
        uint8_t& state);
    Result writeRecord(
        BlobId id,
        uint8_t slot,
        uint32_t generation,
        uint8_t state,
        ByteView payload,
        size_t maximumPayload,
        MutableByteSpan encoded,
        MutableByteSpan verified);
    Result loadBounded(BlobId id, size_t maximumPayload,
                       MutableByteSpan scratch, MutableByteSpan output,
                       size_t& written, uint32_t budgetMillis = MODEM_TIMEOUT);
    Result replaceBounded(BlobId id, size_t maximumPayload,
                          MutableByteSpan encoded, MutableByteSpan verified,
                          ByteView value, uint32_t budgetMillis = MODEM_TIMEOUT);
    Result clearBounded(BlobId id, size_t maximumPayload,
                        MutableByteSpan encoded, MutableByteSpan verified,
                        uint32_t budgetMillis = MODEM_TIMEOUT);
    Result load(BlobId id, MutableByteSpan output, size_t& written);
    Result replace(BlobId id, ByteView value);
    Result clear(BlobId id);

    char namespaceName_[kNamespaceCapacity + 1U];
    BlobView wifiSelector_;
    BlobView wifiSlot0_;
    BlobView wifiSlot1_;
    BlobView deviceInstance_;
    BlobView deviceAccess_;
    bool configValid_;
    bool opened_;
    bool guardIdentityCreation_;

    template <size_t Capacity>
    friend class RenesasUnoTaskSnapshotBlobStore;

    RenesasUnoPreferencesBlobBank(
        const RenesasUnoPreferencesBlobBank&);
    RenesasUnoPreferencesBlobBank& operator=(
        const RenesasUnoPreferencesBlobBank&);
};

} // namespace blinker

#endif
