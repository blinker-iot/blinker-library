"""Offline link comparison using the retained C3 application build, never a board."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import subprocess as sp
from concurrent.futures import ThreadPoolExecutor

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[2]
SLOT = 0x1a0000
LIMIT = 0x198000


def require(value, reason):
    if not value:
        raise RuntimeError(reason)


def digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def load(path):
    return json.loads(path.read_text(encoding="utf-8-sig"))


def capture(*args):
    return sp.check_output(args, encoding="utf-8", errors="replace")


def main():
    parser = argparse.ArgumentParser(description=__doc__, allow_abbrev=False)
    for name in ("sdk", "runtime", "stage", "output"):
        parser.add_argument("--" + name, type=Path, required=True)
    args = parser.parse_args()
    esp, target, stage, out = (p.resolve() for p in (args.sdk, args.runtime, args.stage, args.output))
    require(out.is_relative_to(ROOT / "build") and not out.exists(), "use a fresh library build path")
    original = stage / "first-ota/work"
    library = stage / "app/lib/src"
    previous = load(original / "verified.json")
    units = load(original / "units.json")
    require(previous["source"] == units["id"] and units["libraryUnits"] == 17 and
            previous["gpio"] == 13 and previous["activeHigh"] and previous["property"] == "power" and
            previous["tasks"] == 4 and previous["adminModeMaintenance"] and previous["typedProof"] and
            previous["tls"] and previous["signedOtaReceiver"] and previous["slotBytes"] == SLOT and
            previous["gatewayLimit"] == LIMIT and previous["windowSeconds"] == 60, "wrong product")
    for name, expected in previous["profileSha256"].items():
        require(digest(library / "BlinkerV2/arduino/config" / name) == expected, name)
    require(digest(original / "COM13_power.cpp") == previous["productSourceSha256"] ==
            "6034b286abf31d3f9066dae738ad24a5a71808c29e845220f6aecdffdca6e382",
            "original sketch")
    require(digest(target / "C3TypedRuntime.ino.partitions.bin") ==
            "e1d0c2c121b9bb6218fd8bf1ded42271d1af87ba586e583faf1b3bc75c46faa7", "layout")
    sdk = esp / "hardware/esp32/3.3.11"
    ld = esp / "tools/esp32c3-libs/3.3.11"
    flags = (ld / "flags/ld_flags").read_text()
    require(flags.split().count("-fno-lto") == 1 and
            flags.replace("-fno-lto", "") == (original / "ld_flags").read_text(), "link flags")
    tool = lambda name: esp / ("tools/esp-rv32/2601/bin/riscv32-esp-elf-" + name + ".exe")
    gcc = tool("g++")
    require(capture(gcc, "-dumpfullversion").strip() == "14.2.0", "compiler")
    esptool = esp / "tools/esptool_py/5.3.1/esptool.exe"
    argv = next(row["arguments"] for row in load(target / "compile_commands.json")
                if row["file"].endswith("C3TypedRuntime.ino.cpp"))
    require(len(argv) == 69 and Path(argv[0] + ".exe").resolve() == gcc and
            Path(argv[30]).name == "OfficialConfig.h" and argv[52].startswith("-I") and
            argv[59].startswith("-I") and all(Path(x[1:]).stat().st_size == 0 for x in argv[64:66]),
            "compile recipe")
    objects = [Path(line[5:].strip()) for line in
               (target / "C3TypedRuntime.ino.map").read_text(errors="replace").splitlines()
               if line.startswith("LOAD ")][:21]
    objects[2] = original / "business-lto.a"
    update = [original / (n + ".o") for n in ("Updater.cpp", "Updater_Signing.cpp")]
    require(digest(objects[2]) == units["archive"] and [digest(p) for p in update] == units["update"],
            "retained library and updater")
    for p in objects[1:2] + objects[3:]:
        require(p.is_relative_to(target) and digest(p) == previous["sdkInputs"][p.name], p.name)

    # Use the same new, unissued test public key for both builds. The Node
    # process exits without exporting a private key or signing anything.
    policy = sp.check_output(["node", "-e", """
      const key = require('node:crypto').generateKeyPairSync('ec', {namedCurve:'prime256v1'}).publicKey;
      const pub = key.export({type:'spki',format:'der'});
      process.stdout.write(require('./tools/signed-ota.cjs').policy({marker:'LABC3B01',sequence:'12'},pub));
    """], cwd=ROOT)
    out.mkdir(parents=True, exist_ok=False)

    def build(kind):
        work = out / kind
        work.mkdir()
        trial = kind == "trial"
        env = {**os.environ, "TMP": str(work), "TEMP": str(work)}

        def run(log, cmd):
            with (work / (log + ".log")).open("xb") as fp:
                rc = sp.run(cmd, cwd=work, env=env, stdout=fp, stderr=sp.STDOUT).returncode
            require(not rc, kind + "/" + log + ".log")

        (work / "LocalOtaPolicy.h").write_bytes(policy)
        compile_args = argv[:66]
        compile_args[0] = gcc
        compile_args[30] = library / "BlinkerV2/arduino/config/OfficialConfig.h"
        compile_args[52] = "-I" + str(work)
        compile_args[59] = "-I" + str(library)
        compile_args.insert(52, "-I" + str(sdk / "libraries/Update/src"))
        compile_args += ["-DBLINKER_INTERNAL_PROVISION_MODE_MAINTENANCE=1", "-Oz", "-msave-restore"]
        sources = [original / "COM13_power.cpp"]
        if trial:
            # Select the new hook explicitly. Keep the existing product library,
            # TLS config, core, wrapping and non-sketch LTO inputs unchanged.
            (work / "BlinkerEsp32OtaBoot.h").write_bytes((ROOT / "src/BlinkerEsp32OtaBoot.h").read_bytes())
            (work / "PowerTrialHealth.h").write_bytes((HERE / "PowerTrialHealth.h").read_bytes())
            compile_args += ["-DBLINKER_C3_TRIAL_COMPILE_ONLY=1"]
            sources = [HERE / "main.cpp", HERE.parent / "CompileEsp32OtaBoot/BootPolicy.cpp"]
        sketch = []
        for source in sources:
            obj = work / (source.name + ".o")
            # Retained sources outside the build may sit next to a real policy.
            # Compile from this fresh directory so quoted includes stay local.
            local = work / source.name
            local.write_bytes(source.read_bytes())
            run(source.stem, [*compile_args, local, "-o", obj])
            dependencies = obj.with_suffix(".d").read_text(errors="replace").replace("\\", "/")
            require("UserProvisioning" not in dependencies, "unexpected local credentials")
            if not sketch:
                require((work / "LocalOtaPolicy.h").as_posix() in dependencies and
                        (library / "BlinkerV2/arduino/ota/SignedReceiver.h").as_posix() in dependencies,
                        "wrong receiver")
            if trial:
                require((work / "BlinkerEsp32OtaBoot.h").as_posix() in dependencies, "wrong opt-in")
            sketch.append(obj)
        elf, image = work / "app.elf", work / "app.bin"
        opts = ["-Wl,--Map=" + str(work / "app.map")] + ["-L" + str(ld / n) for n in ("lib","ld","dio_qspi")]
        opts += ["-Wl,--wrap=" + n for n in ("esp_panic_handler","esp_bt_mem_release",
                 "esp_bt_controller_mem_release","esp_partition_erase_range","protocomm_security1","protocomm_req_handle")]
        opts += ["@" + str(original / "ld_flags"), "@" + str(ld / "flags/ld_scripts"),
                 "-flto=1","-flto-partition=one","-fuse-linker-plugin","-Oz","-msave-restore",
                 "-ffunction-sections","-fdata-sections","-fstack-protector","-fexceptions",
                 "-fstrict-volatile-bitfields","-fno-jump-tables","-fno-tree-switch-conversion",
                 "-Werror=lto-type-mismatch","-Werror=odr"]
        run("link", [gcc, *opts, "-Wl,--start-group", *sketch, *objects[1:], *update,
                     "@" + str(ld / "flags/ld_libs"), "-Wl,--end-group", "-Wl,-EL", "-o", elf])
        run("image", [esptool, "--chip", "esp32c3", "elf2image", "--flash-mode", "dio", "--flash-freq",
                      "40m", "--flash-size", "4MB", "--elf-sha256-offset", "0xb0", "-o", image, elf])
        run("info", [esptool, "--chip", "esp32c3", "image-info", image])
        return verify(work, tool, previous, trial)

    with ThreadPoolExecutor(2) as pool:
        baseline, trial = pool.map(build, ["baseline", "trial"])
    summary = {"installable": False, "signed": False, "boardTested": False,
               "baseline": baseline, "trial": trial, "deltaBytes": trial["bytes"] - baseline["bytes"],
               "retainedApplicationBytes": previous["artifacts"]["bytes"], "inputs": units}
    (out / "comparison.json").write_text(json.dumps(summary, indent=2) + "\n")
    print(json.dumps(summary))


def verify(work, tool, previous, trial):
    image = (work / "app.bin").read_bytes()
    elf = work / "app.elf"
    require(image[0] == 0xe9 and image[2:4] == b"\x02\x20" and image[12:14] == b"\x05\x00" and
            image[-32:] == hashlib.sha256(image[:-32]).digest() and image[0xb0:0xd0].hex() == digest(elf)
            and image.count(b"LABC3B01") == 1 and b"BLKC3O02" not in image, "C3 test image")
    require(len(image) <= LIMIT and not (work / "link.log").read_bytes().strip(), "size or linker warning")
    symbols = capture(tool("nm"), "-C", "--defined-only", elf)
    for symbol in previous["symbols"]:
        require(symbol in symbols, symbol)
    hook = re.search(r"^([0-9a-f]+) ([TW]) verifyRollbackLater$", symbols, re.M)
    require(hook and hook[2] == ("T" if trial else "W") and " W verifyOta" in symbols, "hook binding")
    for name in ("initArduino", "verifyRollbackLater", "_Z5setupv", "_Z4loopv"):
        dis = capture(tool("objdump"), "-d", "--disassemble=" + name, elf)
        (work / (name + ".log")).write_text(dis)
        if name == "initArduino":
            branch = re.search(r"\bjal\s+0*" + hook[1].lstrip("0") +
                               r" <verifyRollbackLater>\n[0-9a-f]+:\s+\w+\s+bnez\s+a0,([0-9a-f]+)", dis)
            mark = re.search(r"^([0-9a-f]+):.*<esp_ota_mark_app_valid_cancel_rollback>", dis, re.M)
            require(branch and mark and branch.end() < mark.start() and int(branch[1], 16) > int(mark[1], 16)
                    and "<__wrap_esp_partition_erase_range>" in dis, "early confirmation bypass or NVS wrapper")
        elif name == "verifyRollbackLater":
            require(re.search(r"\bli\s+a0," + ("1" if trial else "0") + r"\b", dis), "hook verdict")
        elif name == "_Z5setupv":
            require(("inspectBoot" in dis) == trial, "sketch inspection")
        else:
            for call in ("confirmHealthyBoot", "selectRollback"):
                require(bool(re.search(r"\bjal\s+\w+ <[^>]*" + call, dis)) == trial, call)
    if trial:
        for required in ("blinker::ota::inspectBoot()", "blinker::ota::confirmHealthyBoot(",
                         "blinker::ota::selectRollback(", "esp_ota_mark_app_invalid_rollback",
                         "esp_ota_mark_app_valid_cancel_rollback", "esp_ota_check_rollback_is_possible"):
            require(required in symbols, required)
    return {"bytes":len(image), "gatewaySlack":LIMIT-len(image), "slotSlack":SLOT-len(image),
            "roundedGatewaySlack":LIMIT-((len(image)+4095)&~4095), "hook":hook[2], "hookAddress":hook[1],
            "imageSha256":hashlib.sha256(image).hexdigest(), "elfSha256":digest(elf)}


if __name__ == "__main__":
    main()
