#ifndef BLINKER_ARDUINO_OTA_ESP_UPDATE_H
#define BLINKER_ARDUINO_OTA_ESP_UPDATE_H

#include <Arduino.h>
#include "EspOtaSafety.h"
#if defined(ARDUINO_ARCH_ESP32)
#include "Esp32BootGuard.h"
#include <Update.h>
#include <sdkconfig.h>
#include <esp_ota_ops.h>
#include <esp_mac.h>
#include <mbedtls/pk.h>
#elif defined(ARDUINO_ARCH_ESP8266)
#include <Updater.h>
#include <flash_hal.h>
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
        const auto* slot = writableSlot();
        return slot ? slot->size : 0;
    }

private:
    static const esp_partition_t* writableSlot() {
        if (boot_detail::updateHold().load()) return nullptr;
        const esp_partition_t* running = esp_ota_get_running_partition();
        const esp_partition_t* boot = esp_ota_get_boot_partition();
        const esp_partition_t* slot = esp_ota_get_next_update_partition(nullptr);
        const esp_partition_t* metadata = esp_partition_find_first(
            ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_DATA_OTA, nullptr);
        const uint32_t flash = ESP.getFlashChipSize();
        if (!regionFits(running, flash) || !regionFits(slot, flash) || !regionFits(metadata, flash) ||
            !boot || running->type != ESP_PARTITION_TYPE_APP || boot->type != running->type ||
            boot->address != running->address || boot->size != running->size ||
            boot->subtype != running->subtype || !otaSlot(slot) || slot->subtype == running->subtype ||
            overlaps(slot, running) || overlaps(slot, metadata) || overlaps(running, metadata) ||
            metadata->size / metadata->erase_size < 2) return nullptr;
        // Boot selection may fall back to the first app on corrupt otadata.
        // No record is normal only for factory or an initial OTA_0 image.
        const bool factory = running->subtype == ESP_PARTITION_SUBTYPE_APP_FACTORY;
        if (!factory && !otaSlot(running)) return nullptr;
        esp_ota_img_states_t state = ESP_OTA_IMG_INVALID;
        const esp_err_t query = factory ? ESP_ERR_NOT_FOUND : esp_ota_get_state_partition(running, &state);
        if (query == ESP_OK)
            return state == ESP_OTA_IMG_VALID || state == ESP_OTA_IMG_UNDEFINED ? slot : nullptr;
        if (query != ESP_ERR_NOT_FOUND || (!factory && running->subtype != ESP_PARTITION_SUBTYPE_APP_OTA_0))
            return nullptr;
        return cleanOtaRecords(metadata->erase_size, [metadata](uint32_t at, uint8_t* data, size_t n) {
            return esp_partition_read(metadata, at, data, n) == ESP_OK;
        }) ? slot : nullptr;
    }

public:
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
        // The linker reserves the filesystem, task sectors and EEPROM above
        // this space. Do not use this adapter for custom in-gap data sectors.
        return staging8266(ESP.getSketchSize(), FS_PHYS_ADDR, ESP.getFlashChipRealSize(),
                           ESP.getFlashChipSize(), ESP.getFreeSketchSpace());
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
        if (Update.isRunning()) return false;
#if defined(ARDUINO_ARCH_ESP32)
        if (!length) return false;
        const auto* slot = writableSlot();
        if (!slot || length > slot->size || !Update.begin(length, U_FLASH)) return false;
        // IDF partition descriptors remain valid for the application lifetime.
        target_ = slot;
        return true;
#else
        if (length > capacity()) return false;
        if (length < 4128 || (length & 15U) || ESP.getMaxFreeBlockSize() < 5120) return false;
        sketch_.reset(length);
        sleep_ = wifi_get_sleep_type();
        if (Update.begin(length, U_FLASH)) return true;
        restore();
        return false;
#endif
    }

    bool write(uint8_t* data, size_t count) {
#if defined(ARDUINO_ARCH_ESP8266)
        if (!sketch_.consume(data, count)) return false;
#endif
        return Update.write(data, count) == count && !Update.hasError();
    }

    void abort() {
#if defined(ARDUINO_ARCH_ESP32)
        target_ = nullptr;
#endif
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
#if defined(ARDUINO_ARCH_ESP32)
        const auto* target = target_;
        target_ = nullptr;
        // A terminal call may change otadata even on failure. A new receiver
        // in this boot must not retry against a transiently readable old slot.
        if (!target) return false;
        if (boot_detail::updateHold().exchange(true)) {
            abort();
            return false;
        }
        if (!Update.end(false)) return false;
        const auto* boot = esp_ota_get_boot_partition();
        if (!boot || boot->type != target->type || boot->subtype != target->subtype ||
            boot->address != target->address || boot->size != target->size) return false;
        // Invalid otadata can also select OTA_0 by default. Require a
        // recorded state consistent with this build's first-boot policy.
        esp_ota_img_states_t state = ESP_OTA_IMG_INVALID;
        if (esp_ota_get_state_partition(target, &state) != ESP_OK) return false;
#if defined(CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE) && CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE
        return state == ESP_OTA_IMG_NEW;
#else
        return state == ESP_OTA_IMG_UNDEFINED;
#endif
#else
        const bool ok = Update.end(false);
        restore();
        return ok;
#endif
    }

private:
#if defined(ARDUINO_ARCH_ESP32)
    const esp_partition_t* target_ = nullptr;

    static bool otaSlot(const esp_partition_t* part) {
        return part->type == ESP_PARTITION_TYPE_APP &&
            part->subtype >= ESP_PARTITION_SUBTYPE_APP_OTA_MIN &&
            part->subtype < ESP_PARTITION_SUBTYPE_APP_OTA_MAX;
    }

    // Check the complete erase ranges, not just the two starting addresses.
    // Subtraction bounds both ends before overlaps() can add them.
    static bool regionFits(const esp_partition_t* part, uint32_t flash) {
        if (!part || !part->address || !part->size || part->address >= flash ||
            part->size > flash - part->address) return false;
        const uint32_t sector = part->erase_size;
        return sector >= 4096 && !(sector & (sector - 1U)) &&
            !((part->address | part->size) & (sector - 1U));
    }

    static bool overlaps(const esp_partition_t* a, const esp_partition_t* b) {
        return a->address < b->address + b->size && b->address < a->address + a->size;
    }
#endif

    void restore() {
#if defined(ARDUINO_ARCH_ESP8266)
        wifi_set_sleep_type(sleep_);
#endif
    }
#if defined(ARDUINO_ARCH_ESP8266)
    sleep_type_t sleep_ = NONE_SLEEP_T;
    Sketch8266 sketch_;
#endif
};

} } } // namespace blinker::ota::detail
#endif
