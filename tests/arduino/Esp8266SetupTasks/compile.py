"""Compile the ESP8266 lab reference with no credentials, upload or serial access."""
import argparse
import hashlib
import json
from pathlib import Path
import subprocess
import re

here = Path(__file__).resolve().parent
repo = here.parents[2]


def verify_storage(directory, objdump, atomic):
    elf = Path(directory) / "Esp8266SetupTasks.ino.elf"
    disassembly = subprocess.check_output([str(objdump), "-d", "-C", str(elf)], text=True, errors="replace")
    functions = dict(re.findall(r"(?ms)^[0-9a-f]+ <blinker::Esp8266EepromBlobBank::(\w+)\(\)(?: const)?>:\n(.*?)(?=^\s*$)", disassembly))
    # The library implementation, not a sketch-side macro, must select the
    # requested storage. Legacy EEPROM symbols can still exist in the ELF.
    flag = functions.get("usesIndependentAtomicBank", "")
    if not re.search(r"\bmovi(?:\.n)?\s+a2,\s*" + str(int(atomic)) + r"\s*\n[^\n]*\bret", flag):
        raise RuntimeError("Storage implementation does not match this profile")
    accessors = ["begin", "deviceInstanceBlob", "wifiSelectorBlob", "wifiSlot0Blob", "wifiSlot1Blob"]
    for name in accessors:
        body = functions.get(name)
        if not body or ("<blinker::esp8266SelectedAtomicStorage()>" in body) != atomic:
            raise RuntimeError(f"Unexpected storage routing for {name}")
    if atomic:
        for banned in ("initializeErasedReferenceMedia", "migrateLegacyReadOnly", "migrateLegacySnapshot"):
            if banned in disassembly:
                raise RuntimeError(f"Unexpected maintenance operation {banned}")
    return accessors


def verify_link(directory, atomic=False, objdump=None):
    linked = (Path(directory) / "Esp8266SetupTasks.ino.map").read_text(errors="replace")
    end = 0x405F6000 if atomic else 0x405F8000
    expected = [("_FS_start", 0x40400000), ("_FS_end", end),
                ("_SPIFFS_end", end), ("_blinker_task_slot0", 0x405F8000),
                ("_blinker_task_slot1", 0x405F9000), ("_EEPROM_start", 0x405FB000)]
    if atomic:
        expected.extend([("_blinker_bank_slot0", 0x405F6000), ("_blinker_bank_slot1", 0x405F7000)])
    for name, at in expected:
        matches = re.findall(r"(?mi)^\s*0x([0-9a-f]+)\s+(?:PROVIDE \()?" + name + r"\s*=", linked)
        if not matches or any(int(value, 16) != at for value in matches):
            raise RuntimeError(f"Unexpected layout for {name}")
    required = ["esp8266_setup11SetupWindow(?:3run|5serve)", "esp8266_setup8Exchange5crypt", "TaskSnapshotBlobStore6commit"]
    if atomic:
        required.extend(["setupAtomicLayoutMatches", "esp8266SelectedAtomicStorage", "stageFirstNetwork",
                         "Esp8266AtomicBank6commit", "SignedReceiver\\S+authorize", "EspUpdate5write"])
        if not re.search(r"(?m)^\s*0x[0-9a-f]+\s+blinkerOtaVerifyP256\s*$", linked):
            raise RuntimeError("OTA signature verifier is missing")
    for name in required:
        if not re.search(r"(?mi)^\s*0x[0-9a-f]+\s+_Z\S*" + name, linked):
            raise RuntimeError(f"Missing linked code for {name}")
    if objdump:
        routes = verify_storage(directory, objdump, atomic)
        image = (Path(directory) / "Esp8266SetupTasks.ino.bin").read_bytes()
        reserved = (len(image) + 4095) & ~4095
        if not len(image) or int.from_bytes(image[4112:4116], "little") != len(image) or reserved * 2 > 0x200000:
            raise RuntimeError("Image length or OTA staging geometry mismatch")
        report = {
            "compileOnly": True, "installable": False, "physicalBoardVerified": False,
            "sha256": hashlib.sha256(image).hexdigest(), "imageBytes": len(image),
            "stagingBytesByLayout": 0x200000 - reserved, "sameSizeRemainingBytes": 0x200000 - 2 * reserved,
            "storage": "atomic" if atomic else "eeprom", "storageRoutesChecked": routes,
            "signedOtaLinkChecked": atomic, "linkedSymbolsChecked": required,
            "physicalOffsets": {name: hex(at - 0x40200000) for name, at in expected},
        }
        (Path(directory) / "layout-check.json").write_text(json.dumps(report, indent=2) + "\n")
        print(json.dumps(report))
    print("ESP8266 setup + task composition and map verified. Compile only; not flashable.")


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("--cli", default="arduino-cli")
    parser.add_argument("--config-file")
    parser.add_argument("--build-path", required=True)
    parser.add_argument("--atomic-ota", action="store_true", help="separate 4M2M lab layout with four reserved sectors")
    parser.add_argument("--pubsub-library", type=Path)
    parser.add_argument("--jobs", type=int, default=1)
    parser.add_argument("--objdump", type=Path, help="ESP8266 Core 3.1.2 xtensa-lx106-elf-objdump")
    args = parser.parse_args()
    if args.atomic_ota and not args.objdump:
        parser.error("--atomic-ota requires --objdump to verify the active storage implementation")
    config = ["--config-file", args.config_file] if args.config_file else []
    # Core 3.1.2. Reserve two sectors *instead of* the last FS block.
    symbols = ["_FS_end=0x405F8000", "_SPIFFS_end=0x405F8000",
               "_blinker_task_slot0=0x405F8000", "_blinker_task_slot1=0x405F9000"]
    flags = f'-I{here.as_posix()} -include {here.as_posix()}/CompileOnly.h'
    if args.atomic_ota:
        symbols[:2] = ["_FS_end=0x405F6000", "_SPIFFS_end=0x405F6000",
                       "_blinker_bank_slot0=0x405F6000", "_blinker_bank_slot1=0x405F7000"]
        buttons = repo / "examples" / "EspWiFiOtaQuickStart"
        flags = f'-I{here.as_posix()} -I{buttons.as_posix()} -include {here.as_posix()}/CompileOnlyAtomic.h'
    libraries = ["--library", str(args.pubsub_library)] if args.pubsub_library else []
    subprocess.run([args.cli, "compile", *config, "--jobs", str(args.jobs), "--library", str(repo), *libraries,
                    "--fqbn", "esp8266:esp8266:nodemcuv2:eesz=4M2M",
                    "--build-path", args.build_path,
                    "--build-property", f'compiler.cpp.extra_flags={flags}',
                    "--build-property", "compiler.c.elf.extra_flags=-Wl," +
                    ",".join("--defsym," + value for value in symbols),
                    str(here)], check=True)
    verify_link(args.build_path, args.atomic_ota, args.objdump)
