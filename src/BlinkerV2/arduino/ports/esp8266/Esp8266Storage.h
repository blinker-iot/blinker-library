#ifndef BLINKER_V2_ARDUINO_PORTS_ESP8266_STORAGE_H
#define BLINKER_V2_ARDUINO_PORTS_ESP8266_STORAGE_H

#if !defined(ARDUINO_ARCH_ESP8266)
#error "Esp8266Storage requires an ESP8266 Arduino target"
#endif

#if defined(BLINKER_ESP8266_ATOMIC_STORAGE_LAYOUT_HEADER)
#include BLINKER_ESP8266_ATOMIC_STORAGE_LAYOUT_HEADER
#endif

#include <BlinkerV2/core/SecureMemory.h>
#include <BlinkerV2/identity/DeviceInstanceIdStore.h>
#include <BlinkerV2/interface/IAtomicBlobStore.h>
#include <BlinkerV2/provisioning/WifiCredentialStore.h>

namespace blinker {

// Manual startup only, before the connection lifecycle loads a generation.
// When A was confirmed and B is still pending, writing C to the inactive
// slot first would destroy the last rollback target. Explicitly abandon B
// before staging C. A power cut between the commits leaves A selected.
// Never infer a valid predecessor from a generation alone.
class Esp8266ManualWifiCredentialStore final : public WifiCredentialStore {
public:
    using WifiCredentialStore::WifiCredentialStore;

    Result commit(const WifiNetworkConfig& config) override {
        if (activeGeneration() <= 1U || activeGeneration() == UINT32_MAX)
            return WifiCredentialStore::commit(config);
        Result result = validateWifiNetworkConfig(config);
        if (!result) return result;

        WifiCredentialProfile profile;
        result = load(profile);
        const bool replacing = result && !profile.confirmed() &&
            !(profile.authentication == config.authentication && profile.hidden() == config.hidden &&
              constantTimeEqual(ByteView(profile.ssid, profile.ssidLength), config.ssid) &&
              constantTimeEqual(ByteView(profile.credential, profile.credentialLength), config.credential));
        clearWifiCredentialProfile(profile);
        if (!result) return result;
        if (replacing) {
            result = loadPrevious(profile);
            const bool rollback = result && profile.confirmed();
            clearWifiCredentialProfile(profile);
            // A missing sibling or an unselected future candidate left by
            // older firmware is not a fallback. Do not promote either one.
            if (!result && result.code() != ErrorCode::NotFound &&
                result.code() != ErrorCode::SequenceConflict) return result;
            if (rollback) {
                result = rollbackToPrevious();
                if (!result) return result;
            }
        }
        return WifiCredentialStore::commit(config);
    }
};

// Four logical blobs share one EEPROM emulation sector. Each blob has two
// CRC-protected generations so an interrupted commit preserves the old value.
class Esp8266EepromBlobBank {
public:
    Esp8266EepromBlobBank();

    bool usesIndependentAtomicBank() const;
    Result begin();
    void end();

    IAtomicBlobStore& deviceInstanceBlob();
    IAtomicBlobStore& wifiSelectorBlob();
    IAtomicBlobStore& wifiSlot0Blob();
    IAtomicBlobStore& wifiSlot1Blob();

private:
    enum BlobId : uint8_t {
        BlobDeviceInstance = 0U,
        BlobWifiSelector,
        BlobWifiSlot0,
        BlobWifiSlot1,
        BlobCount
    };

    class BlobView final : public IAtomicBlobStore {
    public:
        BlobView(Esp8266EepromBlobBank& bank, BlobId id);

        Result load(MutableByteSpan output, size_t& written) override;
        Result replace(ByteView value) override;
        Result clear() override;
        StorageProtection protection() const override;

    private:
        Esp8266EepromBlobBank& bank_;
        BlobId id_;
    };

    enum : size_t {
        kHeaderSize = 16U,
        kEepromSize = 1024U
    };

    static size_t maximumSize(BlobId id);
    static size_t blobOffset(BlobId id);
    static size_t slotSize(BlobId id);
    static size_t slotOffset(BlobId id, uint8_t slot);
    bool readHeader(
        BlobId id,
        uint8_t slot,
        uint8_t& flags,
        uint32_t& sequence,
        uint16_t& length,
        uint32_t& crc) const;
    bool validSlot(
        BlobId id,
        uint8_t slot,
        uint8_t& flags,
        uint32_t& sequence,
        uint16_t& length) const;
    bool newestSlot(
        BlobId id,
        uint8_t& slot,
        uint8_t& flags,
        uint32_t& sequence,
        uint16_t& length) const;
    Result write(BlobId id, uint8_t flags, ByteView value);
    Result load(BlobId id, MutableByteSpan output, size_t& written);

    BlobView deviceInstance_;
    BlobView wifiSelector_;
    BlobView wifiSlot0_;
    BlobView wifiSlot1_;
    bool opened_;
};

} // namespace blinker

#endif
