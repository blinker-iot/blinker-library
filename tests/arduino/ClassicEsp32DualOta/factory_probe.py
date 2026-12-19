"""Probe the historical single-factory classic ESP32 profile. No upload or OTA package."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import subprocess
import sys

sys.path.insert(0, str(Path(__file__).resolve().parent))
from build import CLASSIC_FLAGS, CONFIG, HERE, ROOT, digest, require, stage_library
from check import verify_elf


PARTITION_SHA = "d1d1203c76d02e33ea0fffff310fd2cf53ae32a9f7ef92bd5346f8d5c983f023"
TABLE_SHA = "cdc538af47591592c06643319fe1337bc480090cfb3795225b3be4e8cfb049ff"
FACTORY_SIZE = 0x1E0000
FQBN = ("esp32:esp32:esp32:CPUFreq=240,FlashMode=dio,FlashFreq=40,FlashSize=2M,"
        "PartitionScheme=custom,PSRAM=disabled,EraseFlash=none")


def compile_command(cli, config, out):
    flags = " ".join(sorted(CLASSIC_FLAGS))
    header = (out / "lib" / CONFIG / "OfficialConfig.h").as_posix()
    properties = [
        "compiler.S.extra_flags=" + flags,
        "compiler.c.extra_flags=" + flags,
        "compiler.cpp.extra_flags=" + flags + " -DBLINKER_OTA_OFFLINE_REFERENCE=1 -include " + header,
        "upload.maximum_size=" + str(FACTORY_SIZE),
        "compiler.c.elf.extra_flags=-Wl,--wrap=esp_partition_erase_range "
        "-Wl,--wrap=protocomm_security1 -Wl,--wrap=protocomm_req_handle",
    ]
    cmd = [cli, "compile", "--config-file", config, "--fqbn", FQBN, "--jobs", "2",
           "--build-path", out / "target", "--library", out / "lib"]
    for prop in properties:
        cmd.extend(["--build-property", prop])
    return cmd + [out / "ClassicDual"]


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
    return {**audit, "partitionSha256": TABLE_SHA, "imageBytes": len(image), "sectorFreeBytes": free,
            "imageSha256": hashlib.sha256(image).hexdigest(), "installable": False, "otaSlots": 0}


def main():
    parser = argparse.ArgumentParser(description=__doc__, allow_abbrev=False)
    for arg in ("cli", "config", "profile", "partitions", "output"):
        parser.add_argument("--" + arg, type=Path, required=True)
    args = parser.parse_args()
    out, cli = args.output.resolve(), args.cli.resolve(strict=True)
    require(not any(c.isspace() for c in str(out)), "use a short output path without spaces")
    require(digest(args.partitions) == PARTITION_SHA, "expected the reference 2 MiB factory CSV")
    policy = sys.stdin.buffer.read(4096)
    require(b"otaPolicy" in policy and len(policy) < 4096, "use run.cjs --factory-probe")
    version = subprocess.check_output([cli, "version"], text=True).strip()
    require("Version: 1.3.1 " in version, "expected Arduino CLI 1.3.1")
    sketch = out / "ClassicDual"
    out.mkdir(parents=True, exist_ok=False)
    for directory in (sketch, out / "cache", out / "tmp"):
        directory.mkdir()
    identity = stage_library(args.profile, out / "lib")
    (sketch / "ClassicDual.ino").write_bytes(b"#include <Arduino.h>\n")
    (sketch / "main.cpp").write_bytes((HERE / "main.cpp").read_bytes())
    wrapper = HERE.parent / "S3DualTasksOta/NvsPreservation.cpp"
    (sketch / wrapper.name).write_bytes(wrapper.read_bytes())
    (sketch / "LocalOtaPolicy.h").write_bytes(policy)
    (sketch / "partitions.csv").write_bytes(args.partitions.read_bytes())
    require(digest(sketch / "partitions.csv") == PARTITION_SHA, "partition input changed")
    inputs = dict(cli=version, source=subprocess.check_output(
        ["git", "rev-parse", "HEAD"], cwd=ROOT, text=True).strip(), fqbn=FQBN,
        flags=sorted(CLASSIC_FLAGS), libraryIdentitySha256=identity,
        inputs={file.name: digest(file) for file in sketch.iterdir()}, installable=False)
    (out / "inputs.json").write_text(json.dumps(inputs, indent=2))
    env = dict(os.environ, ARDUINO_BUILD_CACHE_PATH=str(out / "cache"),
               TMP=str(out / "tmp"), TEMP=str(out / "tmp"), ARDUINO_METRICS_ENABLED="false")
    log = out / "compile.log"
    with log.open("xb") as stream:
        rc = subprocess.run(compile_command(cli, args.config.resolve(strict=True), out),
                            stdin=subprocess.DEVNULL, stdout=stream, stderr=subprocess.STDOUT,
                            env=env, cwd=ROOT, creationflags=subprocess.CREATE_NO_WINDOW).returncode
    target = out / "target"
    staged = target / "partitions.csv"
    elf = target / "ClassicDual.ino.elf"
    report = dict(returncode=rc, logSha256=digest(log), elfPresent=elf.is_file(),
                  exactPartitionCsv=staged.is_file() and digest(staged) == PARTITION_SHA,
                  installable=False, otaSlots=0)
    if rc:
        report["nimbleRequired"] = "BLE WiFiProv requires an ESP32 Arduino core built with IDF NimBLE" in (
            log.read_text(encoding="utf8", errors="replace"))
    else:
        require(report["exactPartitionCsv"], "unexpected partition table selected by Arduino")
        report.update(verify_factory((target / "ClassicDual.ino.partitions.bin").read_bytes(),
                                     (target / "ClassicDual.ino.bin").read_bytes(), elf.read_bytes()))
    (out / "result.json").write_text(json.dumps(report, indent=2))
    print(json.dumps(report))
    return rc


if __name__ == "__main__":
    sys.exit(main())
