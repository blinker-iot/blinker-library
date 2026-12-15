#ifndef BLINKER_ARDUINO_OTA_ESP_SAFETY_H
#define BLINKER_ARDUINO_OTA_ESP_SAFETY_H

#include <stddef.h>
#include <stdint.h>

namespace blinker { namespace ota { namespace detail {

inline uint32_t staging8266(uint32_t sketch, uint32_t fs, uint32_t physical,
                            uint32_t configured, uint32_t reportedFree) {
    // A failed SPI read reports sketch == 0. Core getFreeSketchSpace() then
    // includes the running firmware. Never use that value as the sole bound.
    if (sketch <= 4096 || sketch > fs || (fs & 4095U) || fs > configured ||
        configured > physical || physical > 0x1000000U) return 0;
    const uint32_t free = fs - ((sketch + 4095U) & ~uint32_t(4095U));
    return free == reportedFree ? free : 0;
}

// ESP8266 Core 3.1.2 elf2bin.py inserts size and CRC into the first
// application segment after the eboot sector. Zero both during verification.
class Sketch8266 {
public:
    void reset(uint32_t length) {
        length_ = length;
        pos_ = size_ = check_ = 0;
        crc_ = 0xffffffffU;
    }
    bool consume(const uint8_t* p, size_t count) {
        if (length_ < 4128 || (length_ & 15U) || count > length_ - pos_) return false;
        for (size_t i = 0; i < count; ++i, ++pos_) {
            uint8_t b = p[i];
            if ((pos_ == 4096 && b != 0xe9) ||
                (pos_ == 4097 && (!b || b > 16))) return false;
            if (pos_ >= 4112 && pos_ < 4120) {
                uint32_t& word = pos_ < 4116 ? size_ : check_;
                word |= uint32_t(b) << (8U * (pos_ & 3U));
                b = 0;
            }
            crc_ ^= uint32_t(b) << 24;
            for (unsigned bit = 0; bit < 8; ++bit)
                crc_ = (crc_ << 1) ^ ((crc_ >> 31) ? 0x04c11db7U : 0U);
        }
        return (pos_ < 4116 || size_ == length_) && (pos_ != length_ || crc_ == check_);
    }
private:
    uint32_t length_ = 0, pos_ = 0, size_ = 0, check_ = 0, crc_ = 0;
};

template<class Server>
void stopAndDrain8266(Server& server) {
    // Core WiFiServer::stop() leaves previously accepted clients in
    // _unclaimed. Close the listener first so the queue can only shrink.
    server.stop();
    while (server.hasClient()) {
        auto pending = server.accept();
        (void)pending.stop(1);
    }
}

template<class ReadRecord>
bool cleanOtaRecords(uint32_t sector, ReadRecord readRecord) {
    uint8_t entry[32]; // ESP-IDF esp_ota_select_entry_t
    for (unsigned i = 0; i < 2; ++i) {
        if (!readRecord(i * sector, entry, sizeof(entry))) return false;
        for (uint8_t b : entry) if (b != 0xff) return false;
    }
    return true;
}

} } } // namespace blinker::ota::detail
#endif
