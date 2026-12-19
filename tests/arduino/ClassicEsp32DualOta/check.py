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

PARTITION_SHA = "d1d1203c76d02e33ea0fffff310fd2cf53ae32a9f7ef92bd5346f8d5c983f023"
TABLE_SHA = "cdc538af47591592c06643319fe1337bc480090cfb3795225b3be4e8cfb049ff"
FACTORY_CONFIG_SHA = "a542ceae74597338a39eb13425bbf085584b64285b1c2144dfbdaa00acc01bb5"
FACTORY_SIZE = 0x1E0000


REQUIRED = {
    **task_functions("Esp32TaskModule", "BorrowedTaskProductOwner", "m"),
    **signed_functions("NetworkClient", "m"),
    "Esp32NvsAtomicBlobStore::load": "_ZN7blinker23Esp32NvsAtomicBlobStore4loadENS_15MutableByteSpanERj",
    "Esp32NvsAtomicBlobStore::replace": "_ZN7blinker23Esp32NvsAtomicBlobStore7replaceENS_8ByteViewE",
    "TaskCommandAdapter::receiveAdminCommitWithDeviceProof":
        "_ZN7blinker18TaskCommandAdapter33receiveAdminCommitWithDeviceProofERKNS_17TaskCommandSourceENS_8ByteViewES4_NS_15MutableByteSpanERS4_S5_S6_",
    "TaskCommandAdapter::receive": (
        "_ZN7blinker18TaskCommandAdapter7receiveERKNS_17TaskCommandSourceENS_17TaskWireOperationE"
        "NS_8ByteViewENS_15MutableByteSpanERS5_"),
    "TaskCommandAdapter::serviceConfirmation":
        "_ZN7blinker18TaskCommandAdapter19serviceConfirmationENS_8ByteViewEtNS_15MutableByteSpanE",
    "verifyTypedTaskManagementGrant": (
        "_ZN7blinker30verifyTypedTaskManagementGrantENS_8ByteViewERKNS_16TaskGrantBindingE"
        "NS_21TaskGrantOperationTagEmRNS_24IServerSignatureVerifierERNS_24TypedTaskManagementGrantE"),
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
    "UpdateClass::end": "_ZN11UpdateClass3endEb",
    **{name: name for name in (
        "esp_wifi_init", "ble_gap_adv_start", "network_prov_mgr_start_provisioning",
        "protocomm_ble_start", "protocomm_ble_stop", "protocomm_httpd_start", "protocomm_httpd_stop",
        "__wrap_protocomm_req_handle", "__wrap_esp_partition_erase_range",
        "nvs_get_blob", "nvs_set_blob", "nvs_commit", "mbedtls_ssl_handshake",
        "mbedtls_pk_verify", "mbedtls_ecdsa_verify", "esp_ota_set_boot_partition",
        "esp_ota_get_next_update_partition", "esp_partition_write",
    )},
}


def verify_elf(elf):
    return check_functions(elf, REQUIRED)


def require(ok, label):
    if not ok:
        raise RuntimeError(label)


def verify_factory(table, image, elf):
    require(hashlib.sha256(table).hexdigest() == TABLE_SHA, "unexpected factory partition binary")
    require(len(image) > 4096 and image[:1] == b"\xe9" and image[2:4] == b"\x02\x10" and
            image[12:14] == b"\0\0" and image[32:36] == b"\x32\x54\xcd\xab",
            "expected classic ESP32 2 MiB DIO 40 MHz image")
    free = FACTORY_SIZE - ((len(image) + 4095) & ~4095)
    require(free >= 0, "image exceeds factory partition")
    require(image[23] == 1 and image[-32:] == hashlib.sha256(image[:-32]).digest(),
            "image digest mismatch")
    audit = verify_elf(elf)
    require(image[0xb0:0xd0].hex() == audit["elfSha256"], "ELF digest mismatch")
    # With the same NVS and coredump boundaries, 0x10000..0x1effff is
    # the entire app space. Hypothetical split only: no OTA slots exist.
    ceiling = FACTORY_SIZE // 2
    return {**audit, "partitionSha256": TABLE_SHA, "imageBytes": len(image), "sectorFreeBytes": free,
            "factoryBytes": FACTORY_SIZE, "freeBytes": FACTORY_SIZE - len(image),
            "twoSlotCeilingBytes": ceiling, "twoSlotExcessBytes": max(0, len(image) - ceiling),
            "imageSha256": hashlib.sha256(image).hexdigest(), "installable": False, "otaSlots": 0}


def verify_factory_build(out):
    # The Arduino SDK probe uses different names. This check is specifically
    # for the native NimBLE rebuild and includes its private SDK configuration.
    require(hashlib.sha256((out / "partitions.csv").read_bytes()).hexdigest() == PARTITION_SHA,
            "unexpected factory CSV")
    require(hashlib.sha256((out / "config/sdkconfig.h").read_bytes()).hexdigest() == FACTORY_CONFIG_SHA,
            "unexpected factory SDK configuration")
    result = verify_factory((out / "partitions.bin").read_bytes(), (out / "factory.bin").read_bytes(),
                            (out / "factory.elf").read_bytes())
    return {**result, "sdkconfigSha256": FACTORY_CONFIG_SHA, "factoryCsvSha256": PARTITION_SHA}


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
    return {**result, "bootFreeBytes": 0x7000 - boot,
            "linkedSymbols": verify_linked(compiler, out / "ota.elf")}


def verify_linked(compiler, elf):
    nm = compiler / "xtensa-esp32-elf-nm.exe"
    linked = subprocess.check_output([nm, "-C", "--defined-only", elf],
                                     encoding="utf8", errors="replace")
    required = ["esp_wifi_init", "ble_gap_adv_start", "network_prov_mgr_start_provisioning",
                "TaskEngine::", "ControllerGrantVerifier::verify", "DeviceProof",
                "mbedtls_ssl_handshake", "SignedReceiver", "MaintenanceWindow",
                "esp_ota_set_boot_partition", "UpdateClass::begin", "__wrap_protocomm_security1",
                "__wrap_protocomm_req_handle", "__wrap_esp_partition_erase_range"]
    missing = [s for s in required if s not in linked]
    if missing:
        raise ValueError(f"Missing symbols: {missing}")
    return required


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description="Read-only Classic ESP32 checks (no SDK or rebuild)")
    files = parser.add_mutually_exclusive_group(required=True)
    files.add_argument("--verify-elf", type=Path)
    files.add_argument("--verify-build", type=Path, help="Directory containing partitions.bin, ota.bin and ota.elf")
    files.add_argument("--verify-factory", type=Path, help="Directory from a full IDF --factory-csv build")
    args = parser.parse_args()
    if args.verify_factory:
        audit = verify_factory_build(args.verify_factory)
    elif args.verify_build:
        audit = verify_build(args.verify_build)
    else:
        audit = verify_elf(args.verify_elf.read_bytes())
    print(json.dumps(audit))
