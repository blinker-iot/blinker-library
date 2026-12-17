"""Compile the ESP8266 lab reference with no credentials, upload or serial access."""
import argparse
import hashlib
import json
from pathlib import Path
import re
import subprocess
import sys

here = Path(__file__).resolve().parent
repo = here.parents[2]
sys.path.insert(0, str(here.parent / "ClassicEsp32DualOta"))
from xtensa_elf import check_functions, signed_functions, task_functions


SETUP = (
    "_ZN7blinker13esp8266_setup11SetupWindow3runEhRA32_KhPKcRNS_21WifiCredentialProfileEPFvvE",
    "_ZN7blinker13esp8266_setup11SetupWindow5serveERA32_KhPKcRNS_21WifiCredentialProfileEPFvvEj")
STAGE_FIRST = "_ZN7blinker21Esp8266AtomicBlobBank17stageFirstNetworkERNS_7IRandomERKNS_17WifiNetworkConfigE"
ATOMIC_STORAGE = "_ZN7blinker28esp8266SelectedAtomicStorageEv"


def required_functions(atomic, commissioned):
    if commissioned and not atomic:
        raise ValueError("Commissioned tasks require the atomic layout")
    required = {
        **task_functions("Esp8266TaskModule", "NoTaskProductOwner", "j"),
        "Esp8266TaskSnapshotBlobStore::load": "_ZN7blinker28Esp8266TaskSnapshotBlobStore4loadENS_15MutableByteSpanERj",
        "Esp8266TaskSnapshotBlobStore::replace": "_ZN7blinker28Esp8266TaskSnapshotBlobStore7replaceENS_8ByteViewE",
        "Esp8266TaskSnapshotBlobStore::commit": "_ZN7blinker28Esp8266TaskSnapshotBlobStore6commitENS_8ByteViewEb",
        "Esp8266TaskFlash::read": "_ZN7blinker16Esp8266TaskFlash4readEjNS_15MutableByteSpanE",
        "Esp8266TaskFlash::write": "_ZN7blinker16Esp8266TaskFlash5writeEjNS_8ByteViewE",
    }
    if commissioned:
        required.update({
            "continuation::existingNetwork":
                "_ZN12continuation15existingNetworkIN7blinker21Esp8266EepromBlobBankEEEbRT_RA16_KhRNS1_21WifiCredentialProfileE",
            "continuation::ownedTasks":
                "_ZN12continuation10ownedTasksERN7blinker17IEsp8266TaskFlashERKNS0_26Esp8266TaskReferenceLayoutERKNS0_20TaskAuthorityBindingE",
            "continuation::expectedOwner":
                "_ZN12continuation13expectedOwnerERA16_KhS2_N7blinker10StringViewERNS3_20TaskAuthorityBindingE",
        })
    else:
        required.update({
            "SetupWindow::run/serve": SETUP,
            "Exchange::crypt": "_ZN7blinker13esp8266_setup8Exchange5cryptEbj",
        })
    if atomic:
        required.update({
            **signed_functions("WiFiClient", "j"),
            "blinkerOtaVerifyP256": "blinkerOtaVerifyP256",
            "thunk_blinkerOtaVerifyP256": "thunk_blinkerOtaVerifyP256",
            "EspUpdate::write": "_ZN7blinker3ota6detail9EspUpdate5writeEPhj",
            "setupAtomicLayoutMatches": "_ZN7blinker24setupAtomicLayoutMatchesEv",
            "esp8266SelectedAtomicStorage": ATOMIC_STORAGE,
            "Esp8266AtomicBank::load": "_ZN7blinker17Esp8266AtomicBank4loadENS_15MutableByteSpanERj",
            "Esp8266AtomicBank::commit": "_ZN7blinker17Esp8266AtomicBank6commitENS_8ByteViewEb",
        })
        if not commissioned:
            required["Esp8266AtomicBlobBank::stageFirstNetwork"] = STAGE_FIRST
    else:
        required["Esp8266EepromBlobBank::load"] = "_ZN7blinker21Esp8266EepromBlobBank4loadENS0_6BlobIdENS_15MutableByteSpanERj"
        required["Esp8266EepromBlobBank::write"] = "_ZN7blinker21Esp8266EepromBlobBank5writeENS0_6BlobIdEhNS_8ByteViewE"
    return required


def verify_elf(elf, atomic, commissioned):
    forbidden = (*SETUP, STAGE_FIRST) if commissioned else ()
    if not atomic:
        forbidden = (ATOMIC_STORAGE, "blinkerOtaVerifyP256")
    return check_functions(elf, required_functions(atomic, commissioned), forbidden)


def verify_storage(directory, objdump, atomic, name="Esp8266SetupTasks"):
    elf = Path(directory) / (name + ".ino.elf")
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


def verify_link(directory, atomic=False, objdump=None, commissioned=False):
    sketch = "Esp8266CommissionedTasks" if commissioned else "Esp8266SetupTasks"
    audit = verify_elf((Path(directory) / (sketch + ".ino.elf")).read_bytes(), atomic, commissioned)
    linked = (Path(directory) / (sketch + ".ino.map")).read_text(errors="replace")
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
    if commissioned:
        required = ["TaskSnapshotBlobStore6commit", "12continuation15existingNetwork",
                    "12continuation10ownedTasks", "12continuation13expectedOwner",
                    "TaskSnapshotCodec6decode", "WifiTaskExtension"]
        if re.search(r"(?mi)^\s*0x[0-9a-f]+\s+_Z\S*(?:stageFirstNetwork|SetupWindow(?:3run|5serve)|"
                     r"installVerifiedFirstNetwork|FirstTaskAdmission|initializeErasedReferenceMedia)", linked):
            raise RuntimeError("Unexpected setup or maintenance code in commissioned image")
    else:
        required = ["esp8266_setup11SetupWindow(?:3run|5serve)", "esp8266_setup8Exchange5crypt", "TaskSnapshotBlobStore6commit"]
    if atomic:
        required.extend(["setupAtomicLayoutMatches", "esp8266SelectedAtomicStorage"])
        if not commissioned:
            required.append("stageFirstNetwork")
        required.extend(["Esp8266AtomicBank6commit", "SignedReceiver\\S+authorize", "EspUpdate5write"])
        if not re.search(r"(?m)^\s*0x[0-9a-f]+\s+blinkerOtaVerifyP256\s*$", linked):
            raise RuntimeError("OTA signature verifier is missing")
    for name in required:
        if not re.search(r"(?mi)^\s*0x[0-9a-f]+\s+_Z\S*" + name, linked):
            raise RuntimeError(f"Missing linked code for {name}")
    if objdump:
        routes = verify_storage(directory, objdump, atomic, sketch)
        image = (Path(directory) / (sketch + ".ino.bin")).read_bytes()
        if commissioned and (image[:1] != b"\xe9" or image[2:4] != b"\x03\x40"):
            raise RuntimeError("Expected V1 generic 4 MiB DOUT 40 MHz")
        reserved = (len(image) + 4095) & ~4095
        if not len(image) or int.from_bytes(image[4112:4116], "little") != len(image) or reserved * 2 > 0x200000:
            raise RuntimeError("Image length or OTA staging geometry mismatch")
        report = {
            **audit,
            "compileOnly": True, "installable": False, "physicalBoardVerified": False,
            "sha256": hashlib.sha256(image).hexdigest(), "imageBytes": len(image),
            "stagingBytesByLayout": 0x200000 - reserved, "sameSizeRemainingBytes": 0x200000 - 2 * reserved,
            "storage": "atomic" if atomic else "eeprom", "storageRoutesChecked": routes,
            "signedOtaLinkChecked": atomic, "linkedSymbolsChecked": required,
            "physicalOffsets": {name: hex(at - 0x40200000) for name, at in expected},
        }
        (Path(directory) / "layout-check.json").write_text(json.dumps(report, indent=2) + "\n")
        print(json.dumps(report))
    print(f"{sketch} composition and map verified. Compile only; not flashable.")


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("--cli", default="arduino-cli")
    parser.add_argument("--config-file")
    action = parser.add_mutually_exclusive_group(required=True)
    action.add_argument("--build-path")
    action.add_argument("--verify-elf", type=Path, help="check an existing linked ELF only, without building or writing")
    parser.add_argument("--atomic-ota", action="store_true", help="separate 4M2M lab layout with four reserved sectors")
    parser.add_argument("--commissioned", action="store_true", help="V1 continuation only, without setup or admission")
    parser.add_argument("--pubsub-library", type=Path)
    parser.add_argument("--jobs", type=int, default=1)
    parser.add_argument("--objdump", type=Path, help="ESP8266 Core 3.1.2 xtensa-lx106-elf-objdump")
    args = parser.parse_args()
    if args.commissioned and not args.atomic_ota:
        parser.error("--commissioned requires --atomic-ota")
    if args.verify_elf:
        print(json.dumps(verify_elf(args.verify_elf.read_bytes(), args.atomic_ota, args.commissioned)))
        sys.exit(0)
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
    sketch, fqbn = here, "esp8266:esp8266:nodemcuv2:eesz=4M2M"
    if args.commissioned:
        sketch = here.parent / "Esp8266CommissionedTasks"
        fqbn = "esp8266:esp8266:generic:eesz=4M2M,FlashMode=dout,FlashFreq=40,xtal=80"
        flags = (f'-I{sketch.as_posix()} -I{here.as_posix()} -include {here.as_posix()}/CompileOnlyAtomic.h '
                 '-DBLINKER_ESP8266_COMMISSIONED_TASKS=1')
    subprocess.run([args.cli, "compile", *config, "--jobs", str(args.jobs), "--library", str(repo), *libraries,
                    "--fqbn", fqbn,
                    "--build-path", args.build_path,
                    "--build-property", f'compiler.cpp.extra_flags={flags}',
                    "--build-property", "compiler.c.elf.extra_flags=-Wl," +
                    ",".join("--defsym," + value for value in symbols),
                    str(sketch)], check=True)
    verify_link(args.build_path, args.atomic_ota, args.objdump, args.commissioned)
