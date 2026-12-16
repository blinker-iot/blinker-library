#pragma once
#include <stdint.h>
#include <stddef.h>
using esp_err_t = int;
enum { ESP_OK, ESP_ERR_INVALID_STATE, ESP_ERR_NOT_FOUND, ESP_FAIL };
enum esp_ota_img_states_t {
    ESP_OTA_IMG_NEW, ESP_OTA_IMG_PENDING_VERIFY, ESP_OTA_IMG_VALID, ESP_OTA_IMG_INVALID,
    ESP_OTA_IMG_ABORTED, ESP_OTA_IMG_UNDEFINED
};
enum {
    ESP_PARTITION_TYPE_APP, ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_DATA_OTA = 0,
    ESP_PARTITION_SUBTYPE_APP_FACTORY = 0, ESP_PARTITION_SUBTYPE_APP_OTA_MIN = 16,
    ESP_PARTITION_SUBTYPE_APP_OTA_0 = ESP_PARTITION_SUBTYPE_APP_OTA_MIN,
    ESP_PARTITION_SUBTYPE_APP_OTA_MAX = 32
};
struct esp_partition_t { int type, subtype; uint32_t address, size, erase_size; };
const esp_partition_t* esp_ota_get_running_partition();
const esp_partition_t* esp_ota_get_boot_partition();
const esp_partition_t* esp_ota_get_next_update_partition(const esp_partition_t*);
esp_err_t esp_partition_read(const esp_partition_t*, uint32_t, void*, size_t);
const esp_partition_t* esp_partition_find_first(int, int, const char*);
esp_err_t esp_ota_get_state_partition(const esp_partition_t*, esp_ota_img_states_t*);
uint8_t esp_ota_get_app_partition_count();
bool esp_ota_check_rollback_is_possible();
esp_err_t esp_ota_mark_app_valid_cancel_rollback();
esp_err_t esp_ota_mark_app_invalid_rollback();
// No restart symbol: the boot decision must never reboot the board on its own.
