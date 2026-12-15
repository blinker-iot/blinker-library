"""Offline checks for the synthetic ESP32 partition table, app and linked symbols."""
import hashlib
import struct
import subprocess


def capacity(table, image):
    # Check the generated IDF table itself, including the second slot. The IDF
    # size tool may succeed when just one of several OTA slots can hold an app.
    expected = [
        (1, 2, 0x9000, 0x5000, b"nvs"),
        (1, 0, 0xE000, 0x2000, b"otadata"),
        (0, 16, 0x10000, 0x1B0000, b"app0"),
        (0, 17, 0x1C0000, 0x1B0000, b"app1"),
        (1, 130, 0x370000, 0x80000, b"spiffs"),
        (1, 3, 0x3F0000, 0x10000, b"coredump"),
    ]
    entries = b"".join(struct.pack("<HBBII16sI", 0x50AA, *row, 0) for row in expected)
    # MD5 is the ESP-IDF partition table checksum. Firmware signing is separate.
    checksum = hashlib.md5(entries, usedforsecurity=False).digest()
    footer = b"\xeb\xeb" + b"\xff" * 14 + checksum
    if table != (entries + footer).ljust(0xC00, b"\xff"):
        raise ValueError("Unexpected partition layout or table checksum")
    if (len(image) <= 4096 or image[0] != 0xE9 or image[2:4] != b"\x02\x20" or
            image[12:14] != b"\x00\x00" or image[32:36] != b"\x32\x54\xcd\xab"):
        raise ValueError("Expected classic ESP32 4 MiB DIO 40 MHz app")
    required = (len(image) + 4095) & ~4095
    slots = [row[3] for row in expected if row[0] == 0]
    if required > min(slots):
        raise ValueError("Image exceeds an OTA slot")
    return {"appSlotBytes": slots, "freeBytes": min(slots) - len(image),
            "sectorFreeBytes": min(slots) - required, "legacyFreeBytes": 0x140000 - len(image)}


def verify(target, compiler, out):
    result = capacity((out / "partitions.bin").read_bytes(), (out / "ota.bin").read_bytes())
    boot = (target / "bootloader/bootloader.bin").stat().st_size
    if not 0 < boot <= 0x7000:
        raise ValueError("Bootloader does not fit below 0x8000")
    nm = compiler / "xtensa-esp32-elf-nm.exe"
    linked = subprocess.check_output([nm, "-C", "--defined-only", out / "ota.elf"],
                                     encoding="utf8", errors="replace")
    required = ["esp_wifi_init", "ble_gap_adv_start", "network_prov_mgr_start_provisioning",
                "TaskEngine::", "ControllerGrantVerifier::verify", "DeviceProof",
                "mbedtls_ssl_handshake", "SignedReceiver", "MaintenanceWindow",
                "esp_ota_set_boot_partition", "UpdateClass::begin", "__wrap_protocomm_security1",
                "__wrap_protocomm_req_handle", "__wrap_esp_partition_erase_range"]
    missing = [s for s in required if s not in linked]
    if missing:
        raise ValueError(f"Missing symbols: {missing}")
    return {**result, "bootFreeBytes": 0x7000 - boot, "linkedSymbols": required}
