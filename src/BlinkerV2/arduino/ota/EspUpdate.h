#ifndef BLINKER_ARDUINO_OTA_ESP_UPDATE_H
#define BLINKER_ARDUINO_OTA_ESP_UPDATE_H

#include <Arduino.h>
#if defined(ARDUINO_ARCH_ESP32)
#include <Update.h>
#include <esp_ota_ops.h>
#include <esp_mac.h>
#include <mbedtls/pk.h>
#elif defined(ARDUINO_ARCH_ESP8266)
#include <Updater.h>
#include <StackThunk.h>
#include <eboot_command.h>
extern "C" {
#include <user_interface.h>
bool thunk_blinkerOtaVerifyP256(uint8_t*, const uint8_t*, const uint8_t*, size_t);
}
#else
#error "BlinkerOTA requires an ESP32-family or ESP8266 Arduino core"
#endif

namespace blinker { namespace ota { namespace detail {

class EspUpdate {
public:
#if defined(ARDUINO_ARCH_ESP32)
    bool mac(uint8_t* out) const {
        return esp_efuse_mac_get_default(out) == ESP_OK;
    }

    uint32_t capacity() const {
        const esp_partition_t* running = esp_ota_get_running_partition();
        const esp_partition_t* boot = esp_ota_get_boot_partition();
        const esp_partition_t* slot = esp_ota_get_next_update_partition(nullptr);
        if (!running || !boot || !slot || running->address != boot->address ||
            slot->address == running->address || slot->type != ESP_PARTITION_TYPE_APP) return 0;
        esp_ota_img_states_t state;
        if (esp_ota_get_state_partition(running, &state) == ESP_OK &&
            (state == ESP_OTA_IMG_PENDING_VERIFY || state == ESP_OTA_IMG_NEW)) return 0;
        return slot->size;
    }

    bool matches(const uint8_t* header) const {
        const uint16_t chip = uint16_t(header[12]) | (uint16_t(header[13]) << 8);
        const unsigned flash = header[3] >> 4;
        return chip == CONFIG_IDF_FIRMWARE_CHIP_ID && flash <= 7 &&
            (0x100000UL << flash) == ESP.getFlashChipSize();
    }

    bool verify(uint8_t* spki, const uint8_t* digest, const uint8_t* signature, size_t length) const {
        mbedtls_pk_context key;
        mbedtls_pk_init(&key);
        const bool ok = mbedtls_pk_parse_public_key(&key, spki, 91) == 0 &&
            mbedtls_pk_can_do(&key, MBEDTLS_PK_ECDSA) &&
            mbedtls_pk_verify(&key, MBEDTLS_MD_SHA256, digest, 32, signature, length) == 0;
        mbedtls_pk_free(&key);
        return ok;
    }
#else
    bool mac(uint8_t* out) const {
        return wifi_get_macaddr(STATION_IF, out);
    }

    uint32_t capacity() const {
        eboot_command cmd = {};
        if (eboot_command_read(&cmd) == 0 && cmd.action == ACTION_COPY_RAW) return 0;
        const uint32_t free = ESP.getFreeSketchSpace();
        // The linker reserves the filesystem, task sectors and EEPROM above
        // this space. Do not use this adapter for custom in-gap data sectors.
        return free > ESP.getFlashChipRealSize() ? 0 : (free & ~uint32_t(4095));
    }

    bool matches(const uint8_t* header) const {
        // Uncompressed ESP8266 image. The first segment contains eboot at
        // 0x4010xxxx. Reject ESP32 app and merged flash images before begin.
        const uint32_t flash = ESP.magicFlashChipSize(header[3] >> 4);
        return header[6] == 0x10 && header[7] == 0x40 && header[10] == 0x10 &&
            header[11] == 0x40 && header[2] == ESP.getFlashChipMode() &&
            flash && flash == ESP.getFlashChipSize() && flash <= ESP.getFlashChipRealSize();
    }

    bool verify(uint8_t* spki, const uint8_t* digest, const uint8_t* signature, size_t length) const {
        // Arduino allocates 6200 bytes for this stack on the first reference.
        if (stack_thunk_get_refcnt() == 0 && ESP.getMaxFreeBlockSize() < 7168) return false;
        stack_thunk_add_ref();
        const bool ok = thunk_blinkerOtaVerifyP256(spki + 26, digest, signature, length);
        stack_thunk_del_ref();
        return ok;
    }
#endif

    bool begin(uint32_t length) {
        if (Update.isRunning() || length > capacity()) return false;
#if defined(ARDUINO_ARCH_ESP8266)
        if (ESP.getMaxFreeBlockSize() < 5120) return false;
        sleep_ = wifi_get_sleep_type();
#endif
        if (Update.begin(length, U_FLASH)) return true;
        restore();
        return false;
    }

    bool write(uint8_t* data, size_t count) {
        return Update.write(data, count) == count && !Update.hasError();
    }

    void abort() {
        if (Update.isRunning()) {
#if defined(ARDUINO_ARCH_ESP32)
            Update.abort();
#else
            // The receiver has withheld the final chunk or a write failed.
            // Only end a partial/failed update; never finalize on cancel.
            if (!Update.isFinished() || Update.hasError()) Update.end(false);
#endif
        }
        restore();
    }

    bool commit() {
        const bool ok = Update.end(false);
        restore();
        return ok;
    }

private:
    void restore() {
#if defined(ARDUINO_ARCH_ESP8266)
        wifi_set_sleep_type(sleep_);
#endif
    }
#if defined(ARDUINO_ARCH_ESP8266)
    sleep_type_t sleep_ = NONE_SLEEP_T;
#endif
};

} } } // namespace blinker::ota::detail
#endif
