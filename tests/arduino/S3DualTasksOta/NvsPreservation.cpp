// Keep the SDK from wiping an entire NVS partition on startup errors.
#include <esp_partition.h>

extern "C" esp_err_t __real_esp_partition_erase_range(
    const esp_partition_t*, size_t, size_t);

extern "C" __attribute__((noinline, used)) esp_err_t __wrap_esp_partition_erase_range(
    const esp_partition_t* part, size_t offset, size_t length) {
    if (!part || !length || offset > part->size || length > part->size - offset)
        return ESP_ERR_INVALID_STATE;
    if (part->type == ESP_PARTITION_TYPE_DATA && part->subtype == ESP_PARTITION_SUBTYPE_DATA_NVS &&
        offset == 0 && length == part->size) return ESP_ERR_INVALID_STATE;
    return __real_esp_partition_erase_range(part, offset, length);
}
