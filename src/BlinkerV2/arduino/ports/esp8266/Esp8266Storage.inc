#if defined(ARDUINO_ARCH_ESP8266)

#include "Esp8266Storage.h"

#include <BlinkerV2/core/Crc32.h>
#include <EEPROM.h>

namespace blinker {

namespace {

enum : uint8_t {
    kStoredValue = 1U,
    kStoredTombstone = 2U
};

const uint8_t kMagic0 = 0xB2U;
const uint8_t kMagic1 = 0xE6U;
const uint8_t kVersion = 1U;

uint16_t readU16(size_t offset) {
    return static_cast<uint16_t>(EEPROM.read(offset)) |
           static_cast<uint16_t>(EEPROM.read(offset + 1U) << 8U);
}

uint32_t readU32(size_t offset) {
    uint32_t value = 0U;
    for (uint8_t index = 0U; index < 4U; ++index) {
        value |= static_cast<uint32_t>(EEPROM.read(offset + index))
                 << (8U * index);
    }
    return value;
}

void writeU16(size_t offset, uint16_t value) {
    EEPROM.write(offset, static_cast<uint8_t>(value));
    EEPROM.write(offset + 1U, static_cast<uint8_t>(value >> 8U));
}

void writeU32(size_t offset, uint32_t value) {
    for (uint8_t index = 0U; index < 4U; ++index) {
        EEPROM.write(
            offset + index,
            static_cast<uint8_t>(value >> (8U * index)));
    }
}

bool newer(uint32_t left, uint32_t right) {
    return static_cast<int32_t>(left - right) > 0;
}

} // namespace

Esp8266EepromBlobBank::BlobView::BlobView(
    Esp8266EepromBlobBank& bank,
    BlobId id)
    : bank_(bank), id_(id) {}

Result Esp8266EepromBlobBank::BlobView::load(
    MutableByteSpan output,
    size_t& written) {
    return bank_.load(id_, output, written);
}

Result Esp8266EepromBlobBank::BlobView::replace(ByteView value) {
    return bank_.write(id_, kStoredValue, value);
}

Result Esp8266EepromBlobBank::BlobView::clear() {
    return bank_.write(id_, kStoredTombstone, ByteView());
}

StorageProtection Esp8266EepromBlobBank::BlobView::protection() const {
    return StorageProtection::PlainFlash;
}

Esp8266EepromBlobBank::Esp8266EepromBlobBank()
    : deviceInstance_(*this, BlobDeviceInstance),
      wifiSelector_(*this, BlobWifiSelector),
      wifiSlot0_(*this, BlobWifiSlot0),
      wifiSlot1_(*this, BlobWifiSlot1),
      opened_(false) {}

bool Esp8266EepromBlobBank::usesIndependentAtomicBank() const {
#if defined(BLINKER_ESP8266_ATOMIC_STORAGE_LAYOUT_HEADER)
    return true;
#else
    return false;
#endif
}

Result Esp8266EepromBlobBank::begin() {
#if defined(BLINKER_ESP8266_ATOMIC_STORAGE_LAYOUT_HEADER)
    return esp8266SelectedAtomicStorage().begin();
#endif
    if (opened_) return Result::success();
    EEPROM.begin(kEepromSize);
    opened_ = true;
    return Result::success();
}

void Esp8266EepromBlobBank::end() {
#if defined(BLINKER_ESP8266_ATOMIC_STORAGE_LAYOUT_HEADER)
    esp8266SelectedAtomicStorage().end(); return;
#endif
    if (!opened_) return;
    EEPROM.end();
    opened_ = false;
}

IAtomicBlobStore& Esp8266EepromBlobBank::deviceInstanceBlob() {
#if defined(BLINKER_ESP8266_ATOMIC_STORAGE_LAYOUT_HEADER)
    return esp8266SelectedAtomicStorage().deviceInstanceBlob();
#endif
    return deviceInstance_;
}

IAtomicBlobStore& Esp8266EepromBlobBank::wifiSelectorBlob() {
#if defined(BLINKER_ESP8266_ATOMIC_STORAGE_LAYOUT_HEADER)
    return esp8266SelectedAtomicStorage().wifiSelectorBlob();
#endif
    return wifiSelector_;
}

IAtomicBlobStore& Esp8266EepromBlobBank::wifiSlot0Blob() {
#if defined(BLINKER_ESP8266_ATOMIC_STORAGE_LAYOUT_HEADER)
    return esp8266SelectedAtomicStorage().wifiSlot0Blob();
#endif
    return wifiSlot0_;
}

IAtomicBlobStore& Esp8266EepromBlobBank::wifiSlot1Blob() {
#if defined(BLINKER_ESP8266_ATOMIC_STORAGE_LAYOUT_HEADER)
    return esp8266SelectedAtomicStorage().wifiSlot1Blob();
#endif
    return wifiSlot1_;
}

size_t Esp8266EepromBlobBank::maximumSize(BlobId id) {
    switch (id) {
        case BlobDeviceInstance:
            return DeviceInstanceIdStore::serializedSize;
        case BlobWifiSelector:
            return WifiCredentialStore::serializedSelectorSize;
        case BlobWifiSlot0:
        case BlobWifiSlot1:
            return WifiCredentialStore::serializedProfileSize;
        default:
            return 0U;
    }
}

size_t Esp8266EepromBlobBank::slotSize(BlobId id) {
    return kHeaderSize + maximumSize(id);
}

size_t Esp8266EepromBlobBank::blobOffset(BlobId id) {
    size_t offset = 0U;
    for (uint8_t current = 0U; current < static_cast<uint8_t>(id); ++current) {
        offset += 2U * slotSize(static_cast<BlobId>(current));
    }
    return offset;
}

size_t Esp8266EepromBlobBank::slotOffset(BlobId id, uint8_t slot) {
    return blobOffset(id) + static_cast<size_t>(slot) * slotSize(id);
}

bool Esp8266EepromBlobBank::readHeader(
    BlobId id,
    uint8_t slot,
    uint8_t& flags,
    uint32_t& sequence,
    uint16_t& length,
    uint32_t& crc) const {
    const size_t offset = slotOffset(id, slot);
    if (EEPROM.read(offset) != kMagic0 ||
        EEPROM.read(offset + 1U) != kMagic1 ||
        EEPROM.read(offset + 2U) != kVersion) {
        return false;
    }
    flags = EEPROM.read(offset + 3U);
    sequence = readU32(offset + 4U);
    length = readU16(offset + 8U);
    crc = readU32(offset + 12U);
    return flags == kStoredValue || flags == kStoredTombstone;
}

bool Esp8266EepromBlobBank::validSlot(
    BlobId id,
    uint8_t slot,
    uint8_t& flags,
    uint32_t& sequence,
    uint16_t& length) const {
    uint32_t expected = 0U;
    if (!readHeader(id, slot, flags, sequence, length, expected)) {
        return false;
    }
    if (flags == kStoredTombstone) return length == 0U && expected == 0U;
    if (length == 0U || length > maximumSize(id)) return false;

    uint8_t value[WifiCredentialStore::serializedProfileSize] = {};
    const size_t offset = slotOffset(id, slot) + kHeaderSize;
    for (uint16_t index = 0U; index < length; ++index) {
        value[index] = EEPROM.read(offset + index);
    }
    const uint32_t actual = computeCrc32(ByteView(value, length));
    return actual == expected;
}

bool Esp8266EepromBlobBank::newestSlot(
    BlobId id,
    uint8_t& slot,
    uint8_t& flags,
    uint32_t& sequence,
    uint16_t& length) const {
    uint8_t leftFlags = 0U;
    uint8_t rightFlags = 0U;
    uint32_t leftSequence = 0U;
    uint32_t rightSequence = 0U;
    uint16_t leftLength = 0U;
    uint16_t rightLength = 0U;
    const bool left = validSlot(
        id, 0U, leftFlags, leftSequence, leftLength);
    const bool right = validSlot(
        id, 1U, rightFlags, rightSequence, rightLength);
    if (!left && !right) return false;
    slot = !right || (left && newer(leftSequence, rightSequence)) ? 0U : 1U;
    flags = slot == 0U ? leftFlags : rightFlags;
    sequence = slot == 0U ? leftSequence : rightSequence;
    length = slot == 0U ? leftLength : rightLength;
    return true;
}

Result Esp8266EepromBlobBank::write(
    BlobId id,
    uint8_t flags,
    ByteView value) {
    if (!opened_) return Result::failure(ErrorCode::NotConfigured);
    if (flags == kStoredValue &&
        (value.data == nullptr || value.empty())) {
        return Result::failure(ErrorCode::InvalidArgument);
    }
    if (value.size > maximumSize(id)) {
        return Result::failure(ErrorCode::CapacityExceeded);
    }

    uint8_t previousSlot = 0U;
    uint8_t previousFlags = 0U;
    uint32_t sequence = 0U;
    uint16_t previousLength = 0U;
    const bool found = newestSlot(
        id,
        previousSlot,
        previousFlags,
        sequence,
        previousLength);
    const uint8_t slot = found ? static_cast<uint8_t>(previousSlot ^ 1U) : 0U;
    ++sequence;
    const size_t offset = slotOffset(id, slot);

    for (size_t index = 0U; index < value.size; ++index) {
        EEPROM.write(offset + kHeaderSize + index, value.data[index]);
    }
    EEPROM.write(offset, kMagic0);
    EEPROM.write(offset + 1U, kMagic1);
    EEPROM.write(offset + 2U, kVersion);
    EEPROM.write(offset + 3U, flags);
    writeU32(offset + 4U, sequence);
    writeU16(offset + 8U, static_cast<uint16_t>(value.size));
    EEPROM.write(offset + 10U, 0U);
    EEPROM.write(offset + 11U, 0U);
    writeU32(
        offset + 12U,
        flags == kStoredValue ? computeCrc32(value) : 0U);
    if (!EEPROM.commit()) {
        return Result::failure(ErrorCode::InternalError);
    }
    return Result::success();
}

Result Esp8266EepromBlobBank::load(
    BlobId id,
    MutableByteSpan output,
    size_t& written) {
    written = 0U;
    if (!opened_) return Result::failure(ErrorCode::NotConfigured);
    uint8_t slot = 0U;
    uint8_t flags = 0U;
    uint32_t sequence = 0U;
    uint16_t length = 0U;
    if (!newestSlot(id, slot, flags, sequence, length) ||
        flags == kStoredTombstone) {
        return Result::failure(ErrorCode::NotFound);
    }
    if (output.data == nullptr || output.size < length) {
        return Result::failure(ErrorCode::BufferTooSmall);
    }
    const size_t offset = slotOffset(id, slot) + kHeaderSize;
    for (uint16_t index = 0U; index < length; ++index) {
        output.data[index] = EEPROM.read(offset + index);
    }
    written = length;
    return Result::success();
}

} // namespace blinker

#endif
