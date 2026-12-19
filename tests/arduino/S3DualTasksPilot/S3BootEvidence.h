#pragma once

// One read-only startup record for the company S3Cloud application. It does
// not arm OTA, confirm a trial, change boot selection or wait for the console.
#include <Arduino.h>
#include <esp_app_desc.h>
#include <esp_flash.h>
#include <esp_ota_ops.h>
#include <esp_partition.h>
#include <stdio.h>
#include <string.h>

#if !defined(ARDUINO_ARCH_ESP32) || !defined(CONFIG_IDF_TARGET_ESP32S3) || !CONFIG_IDF_TARGET_ESP32S3
#error "S3BootEvidence requires an ESP32-S3 target"
#endif

namespace s3_boot_evidence {

// Only disclose addresses which match the two expected internal app slots.
inline int slot(const esp_partition_t* part) {
    if (!part || !esp_flash_default_chip || part->flash_chip != esp_flash_default_chip ||
        part->type != ESP_PARTITION_TYPE_APP || part->size != 0x300000U) return -1;
    if (part->subtype == ESP_PARTITION_SUBTYPE_APP_OTA_0 && part->address == 0x10000U)
        return 0;
    if (part->subtype == ESP_PARTITION_SUBTYPE_APP_OTA_1 && part->address == 0x400000U)
        return 1;
    return -1;
}

inline const char* address(int index) {
    return index == 0 ? "00010000" : index == 1 ? "00400000" : "-";
}

inline bool layoutMatches(int run, int boot, int next) {
    if (run < 0 || boot < 0 || next < 0 || next == run ||
        esp_ota_get_app_partition_count() != 2) return false;
    const auto* meta = esp_partition_find_first(
        ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_DATA_OTA, nullptr);
    return meta && meta->flash_chip == esp_flash_default_chip &&
        meta->address == 0xe000U && meta->size == 0x2000U;
}

inline const char* runningState(const esp_partition_t* running) {
    esp_ota_img_states_t state = ESP_OTA_IMG_UNDEFINED;
    const esp_err_t rc = esp_ota_get_state_partition(running, &state);
    if (rc == ESP_ERR_NOT_FOUND) return "no_record";
    if (rc != ESP_OK) return "unreadable";
    switch (state) {
        case ESP_OTA_IMG_NEW: return "new";
        case ESP_OTA_IMG_PENDING_VERIFY: return "pending_verify";
        case ESP_OTA_IMG_VALID: return "valid";
        case ESP_OTA_IMG_INVALID: return "invalid";
        case ESP_OTA_IMG_ABORTED: return "aborted";
        case ESP_OTA_IMG_UNDEFINED: return "undefined";
        default: return "unreadable";
    }
}

// Compare the descriptor in mapped memory with the descriptor read from
// the running partition. This is the embedded ELF digest, not a BIN digest.
inline bool runningElf(const esp_partition_t* running, char (&hex)[65]) {
    const esp_app_desc_t* mapped = esp_app_get_description();
    esp_app_desc_t flash = {};
    if (!mapped || mapped->magic_word != ESP_APP_DESC_MAGIC_WORD ||
        esp_ota_get_partition_description(running, &flash) != ESP_OK ||
        memcmp(mapped, &flash, sizeof(flash)) != 0) return false;
    static_assert(sizeof(flash.app_elf_sha256) == 32, "unexpected ELF identifier");
    const char digits[] = "0123456789abcdef";
    bool notZero = false;
    bool notErased = false;
    for (size_t i = 0; i < sizeof(flash.app_elf_sha256); ++i) {
        const uint8_t byteValue = flash.app_elf_sha256[i];
        notZero |= byteValue != 0;
        notErased |= byteValue != 0xff;
        hex[2 * i] = digits[byteValue >> 4];
        hex[2 * i + 1] = digits[byteValue & 0x0f];
    }
    hex[64] = '\0';
    return notZero && notErased;
}

// Arduino-ESP32 3.3.11 boot_app0.bin selects app0 with an UNDEFINED
// state. A missing record alone can also mean a damaged OTA partition.
// For a first rollback the original entry is unchanged, and the other
// record must be exactly sequence 2, failed state, and the matching CRC.
inline bool initialMetadata(bool factoryImage, uint8_t failedState = 0) {
    const auto* meta = esp_partition_find_first(
        ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_DATA_OTA, nullptr);
    if (!meta || !esp_flash_default_chip || meta->flash_chip != esp_flash_default_chip ||
        meta->address != 0xe000U || meta->size != 0x2000U) return false;
    const uint8_t sequence[] = {1, 0, 0, 0};
    const uint8_t crc[] = {0x9a, 0x98, 0x43, 0x47};
    const uint8_t secondCrc[] = {0x74, 0x37, 0xf6, 0x55};
    uint8_t block[256];
    for (size_t at = 0; at < 0x2000U; at += sizeof(block)) {
        if (esp_partition_read(meta, at, block, sizeof(block)) != ESP_OK) return false;
        for (size_t i = 0; i < sizeof(block); ++i) {
            const size_t pos = at + i;
            uint8_t expected = 0xff;
            if (factoryImage) {
                if (pos < 4) expected = sequence[pos];
                else if (pos >= 28 && pos < 32) expected = crc[pos - 28];
                else if (pos >= 4096 && pos < 4100) expected = 0;
                if (failedState) {
                    if (pos == 4096) expected = 2;
                    if (pos >= 4120 && pos < 4124) expected = pos == 4120 ? failedState : 0;
                    if (pos >= 4124 && pos < 4128) expected = secondCrc[pos - 4124];
                }
            }
            if (block[i] != expected) return false;
        }
    }
    return true;
}

inline bool initialState(int run, const char* state) {
    if (run != 0) return false;
    if (strcmp(state, "undefined") == 0) return initialMetadata(true);
    if (strcmp(state, "no_record") == 0) return initialMetadata(false);
    return false;
}

inline bool firstRollback(int run, const char* state) {
    if (run != 0 || strcmp(state, "undefined") != 0) return false;
    const auto* current = esp_ota_get_running_partition();
    if (slot(current) != 0 || slot(esp_ota_get_boot_partition()) != 0) return false;
    const auto* next = esp_ota_get_next_update_partition(current);
    esp_ota_img_states_t other = ESP_OTA_IMG_UNDEFINED;
    return slot(next) == 1 && esp_ota_get_state_partition(next, &other) == ESP_OK &&
        (other == ESP_OTA_IMG_INVALID || other == ESP_OTA_IMG_ABORTED) &&
        initialMetadata(true, static_cast<uint8_t>(other));
}

}  // namespace s3_boot_evidence

inline void printS3BootEvidence() {
    namespace evidence = s3_boot_evidence;
    const auto* running = esp_ota_get_running_partition();
    const int run = evidence::slot(running);
    const int boot = evidence::slot(esp_ota_get_boot_partition());
    const int next = run < 0 ? -1 : evidence::slot(esp_ota_get_next_update_partition(running));
    const bool layout = evidence::layoutMatches(run, boot, next);
    const char* state = layout ? evidence::runningState(running) : "unreadable";
    char elf[65];
    const bool known = layout && evidence::runningElf(running, elf);
    const char* check = !layout ? "layout" : !known ? "desc" : boot != run ? "boot_diff" :
        strcmp(state, "valid") == 0 ? "ok" : evidence::initialState(run, state) ? "initial" :
        evidence::firstRollback(run, state) ? "recovered" : "state";
    char line[176];
    snprintf(line, sizeof(line), "S3BOOT/1 check=%s run=%s boot=%s next=%s state=%s elf=%s",
             check, evidence::address(run), evidence::address(boot), evidence::address(next),
             state, known ? elf : "-");
    Serial.println(line);
}
