"""Offline checks for the synthetic ESP32 partition table, app and linked symbols."""
import argparse
import hashlib
import json
from pathlib import Path
import struct
import subprocess
import sys

sys.path.insert(0, str(Path(__file__).resolve().parent))
from xtensa_elf import check_functions, signed_functions, task_functions


REQUIRED = {
    **task_functions("Esp32TaskModule", "BorrowedTaskProductOwner", "m"),
    **signed_functions("NetworkClient", "m"),
    "Esp32NvsAtomicBlobStore::load": "_ZN7blinker23Esp32NvsAtomicBlobStore4loadENS_15MutableByteSpanERj",
    "Esp32NvsAtomicBlobStore::replace": "_ZN7blinker23Esp32NvsAtomicBlobStore7replaceENS_8ByteViewE",
    "TaskCommandAdapter::receiveAdminCommitWithDeviceProof":
        "_ZN7blinker18TaskCommandAdapter33receiveAdminCommitWithDeviceProofERKNS_17TaskCommandSourceENS_8ByteViewES4_NS_15MutableByteSpanERS4_S5_S6_",
    "ControllerGrantVerifier::verify":
        "_ZN7blinker23ControllerGrantVerifier6verifyENS_8ByteViewES1_RKNS_34ControllerGrantVerificationContextENS_15MutableByteSpanERNS_15ControllerGrantE",
    "NetworkMaintenanceTransport::receiveThunk":
        "_ZN7blinker27NetworkMaintenanceTransport12receiveThunkEPvNS_8ByteViewERKNS_9RxContextE",
    # Current poll takes the dispatch callback and pending-TX state. The
    # archived 4 MiB reference predates both arguments.
    "ProvisioningModeMaintenance::poll": (
        "_ZN7blinker27ProvisioningModeMaintenance4pollEPFNS_6ResultEPvNS_21ProvisioningTransportEEb",
        "_ZN7blinker27ProvisioningModeMaintenance4pollEv"),
    "Esp32WifiBleProduct<4>::switchProvisioning": (
        "_ZN7blinker11integration15official_detail19Esp32WifiBleProductINS1_20Esp32WifiBlePlatform"
        "ENS1_29Esp32ProvisionedTaskExtensionINS1_18DeviceKeyWifiStackIS3_NS1_12ArduinoClockELt361EEE"
        "Lj4EEEE18switchProvisioningENS_21ProvisioningTransportE"),
    "buildTaskListPage": "_ZN7blinker17buildTaskListPageENS_8ByteViewEPKNS_18TaskSnapshotRecordEjmjRNS_12TaskListPageE",
    "UpdateClass::begin": "_ZN11UpdateClass5beginEjiihPKc",
    "UpdateClass::write": "_ZN11UpdateClass5writeEPhj",
    **{name: name for name in (
        "esp_wifi_init", "ble_gap_adv_start", "network_prov_mgr_start_provisioning",
        "protocomm_ble_start", "protocomm_ble_stop", "protocomm_httpd_start", "protocomm_httpd_stop",
        "__wrap_protocomm_req_handle", "__wrap_esp_partition_erase_range",
        "nvs_get_blob", "nvs_set_blob", "nvs_commit", "mbedtls_ssl_handshake",
        "mbedtls_pk_verify", "mbedtls_ecdsa_verify", "esp_ota_set_boot_partition",
    )},
}


def verify_elf(elf):
    return check_functions(elf, REQUIRED)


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


def verify_application(table, image, elf):
    result = capacity(table, image)
    # This profile always emits an appended image digest and passes
    # --elf-sha256-offset 0xb0. Never attribute a smaller BIN to another ELF.
    if image[23] != 1 or image[-32:] != hashlib.sha256(image[:-32]).digest():
        raise ValueError("Missing or incorrect image digest")
    audit = verify_elf(elf)
    if image[0xb0:0xd0].hex() != audit["elfSha256"]:
        raise ValueError("Application/ELF digest mismatch")
    return {**result, **audit, "imageBytes": len(image), "installable": False,
            "partitionSha256": hashlib.sha256(table).hexdigest(),
            "imageSha256": hashlib.sha256(image).hexdigest()}


def verify_build(out):
    return verify_application((out / "partitions.bin").read_bytes(),
                              (out / "ota.bin").read_bytes(), (out / "ota.elf").read_bytes())


def verify(target, compiler, out):
    result = verify_build(out)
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


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description="Read-only Classic ESP32 checks (no SDK or rebuild)")
    files = parser.add_mutually_exclusive_group(required=True)
    files.add_argument("--verify-elf", type=Path)
    files.add_argument("--verify-build", type=Path, help="Directory containing partitions.bin, ota.bin and ota.elf")
    args = parser.parse_args()
    print(json.dumps(verify_build(args.verify_build) if args.verify_build else verify_elf(args.verify_elf.read_bytes())))
