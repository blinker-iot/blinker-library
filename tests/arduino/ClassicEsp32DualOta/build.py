"""Rebuild an offline classic ESP32 app from a trusted, retained IDF/Ninja stage."""
import argparse
from concurrent.futures import ThreadPoolExecutor
import hashlib
import json
from pathlib import Path
import subprocess
import sys

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[2]
sys.path.insert(0, str(ROOT / "tools"))
import arduino_release_profile as release
sys.path.insert(0, str(HERE))
from check import PARTITION_SHA, require, verify, verify_factory_build, verify_linked

PREFIX = "blinker_classic_nimble_reference"
CONFIG = "src/BlinkerV2/arduino/config/"
# Pin the actual reference. Comparing only the number of macro definitions
# accepts a different task capacity or a single provisioning bearer.
CLASSIC_FLAGS = frozenset("-DBLINKER_" + name for name in """
ENABLE_ADMIN_BLE_TASK_MANAGEMENT=1 ENABLE_ADMIN_BLE_TASKS=1
ENABLE_ADMIN_BLE_TASK_DEVICE_PROOF=1 ENABLE_ADMIN_BLE_TASK_TYPED_GRANTS=1
ENABLE_TASKS=1 ENABLE_TASK_LIST=1 PRODUCT_WIFI_BLE=1
OFFICIAL_CLOUD_SESSION_TLS=1 OFFICIAL_MQTT_TLS=1
INTERNAL_ESP32_PROVISIONED_TASKS=1 INTERNAL_ESP32_DUAL_PROVISIONED_TASKS=1
ESP32_PROVISIONING_DUAL=1 INTERNAL_PROVISION_MODE_MAINTENANCE=1
TASK_CAPACITY=4 TASK_WINDOW_MS=60000 TASK_WRITES=10 TASK_MIN_START_MS=30000
TASK_MAX_COMMIT_MS=100 RESOURCE_PROFILE=1 DEVICE_FRAME_SIZE=256 DEVICE_MAX_FIELDS=24
DEVICE_PATCH_SIZE=192 DEVICE_STATE_ARENA_SIZE=192 MAX_TRANSPORTS=2 MAX_PEER_SESSIONS=2
RELIABLE_RECEIVE_WINDOW=1 BLE_MAX_SESSIONS=1 BLE_MAX_TX_FRAMES=1 TELEMETRY_LEASE_SLOTS=2
""".split())
PUBLIC_INPUTS = {
    "Esp32ServerKeys.h": "eb7edbe971e9449cc537fde89a5074e11a710a6bfe787acb32aa7cbd959b91dc",
    "OfficialConfig.h": "1a855e27f85a87dfc6a3654e98114dbfafa91d1dea1dfc8b9db268259b8445ec",
    "PortableServerKeys.h": "b68d1038970cb6ebd03f073cdbd23d610584ec04f2e8470580b5b9c884c50bab",
}


def check_profile(opts):
    # The retained Ninja stage uses a single joined -D token per definition.
    definitions = [arg for arg in opts.split() if arg.startswith(("-DBLINKER_", "-UBLINKER_", "BLINKER_"))]
    require(len(definitions) == len(CLASSIC_FLAGS) and set(definitions) == CLASSIC_FLAGS,
            "not the classic dual Tasks4 profile")


def digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def factory_config(header):
    # The retained IDF target is 4 MiB. Change storage capacity only in a
    # private copy, shared by every source file in the new application.
    prefix = b"#define CONFIG_ESPTOOLPY_FLASHSIZE"
    lines = [line for line in header.splitlines() if line.startswith(prefix)]
    expected = [prefix + b"_4MB 1", prefix + b' "4MB"']
    require(lines == expected, "expected the pinned 4 MiB IDF configuration")
    for line in lines:
        header = header.replace(line, line.replace(b"4MB", b"2MB"))
    return header


def factory_flags(opts, target, out):
    old = "-I" + (target / "config").as_posix()
    require(opts.split().count(old) == 1 and opts.count(old) == 1 and
            not any(s in opts for s in ("sdkconfig.h", "CONFIG_ESPTOOLPY_FLASHSIZE")),
            "unexpected IDF config include")
    return opts.replace(old, "-I" + (out / "config").as_posix())


def stage_library(origin, dest):
    files = {"library.properties": (ROOT / "library.properties").read_bytes()}
    for p in sorted((ROOT / "src").rglob("*")):
        require(not p.is_symlink(), "unexpected symlink")
        if p.is_file():
            files[p.relative_to(ROOT).as_posix()] = p.read_bytes()
    for name, expected in PUBLIC_INPUTS.items():
        path = origin / CONFIG / name
        require(digest(path) == expected, name)
        files[CONFIG + name] = path.read_bytes()
    identity = release.LIBRARY_IDENTITY_HEADER
    files[identity] = release.render_library_identity(files).encode()
    for name, data in files.items():
        p = dest / name
        p.parent.mkdir(parents=True, exist_ok=True)
        with p.open("xb") as fp:
            fp.write(data)
    return digest(dest / identity)


def main():
    parser = argparse.ArgumentParser(description=__doc__, allow_abbrev=False)
    parser.add_argument("--sdk", type=Path, required=True)
    parser.add_argument("--reference", type=Path, required=True)
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--mode", choices=["stock", "app", "full"], default="app")
    parser.add_argument("--factory-csv", type=Path, help="2 MiB single factory, full IDF app rebuild only")
    args = parser.parse_args()
    factory = args.factory_csv is not None
    if factory:
        require(args.mode == "full", "factory requires --mode full")
        require(digest(args.factory_csv) == PARTITION_SHA, "expected the reference 2 MiB factory CSV")
    flash_size = "2MB" if factory else "4MB"
    sdk, ref, out = (p.resolve() for p in (args.sdk, args.reference, args.output))
    require(not any(c.isspace() for path in (sdk, ref, out) for c in str(path)),
            "use short paths without spaces")
    target = sdk / "build/target-short"
    origin = sdk / "build/library"
    project = sdk / "build/project"
    link = target / "CMakeFiles" / (PREFIX + ".elf.rsp")
    compiler = sdk / "gcc/bin"
    cxx = compiler / "xtensa-esp32-elf-g++.exe"
    cc = compiler / "xtensa-esp32-elf-gcc.exe"
    ar = compiler / "xtensa-esp32-elf-gcc-ar.exe"
    py = ref / "tools-idf555/python_env/idf5.5_py3.12_env/Scripts/python.exe"
    components = ref / "deps/esp-idf/components"
    pins = {
        target / "config/sdkconfig.h": "c65c6e949d7227fea957ff88a281abbb938984faf504a915cd025baeeec6a3cf",
        project / "profile_guard.h": "b782c817bfd89d61b12e14a0c110a6e13e0b5f0cb6f28b92a6fec0c44691be3d",
        project / "main/NvsPreservation.cpp": "0ec2e719361c86b5ce84e55a251bafa4b204b66f69eb900d071d05f40f8857b8",
        target / (PREFIX + ".bin"): "2f3b6efc6415d48a292d9b3f623c58a3f6e9a992bf8bee9d220fb975a4d7ab43",
    }
    for p, expected in pins.items():
        require(digest(p) == expected, p.name)
    out.mkdir(parents=True, exist_ok=False)
    partition_csv = HERE / "partitions.csv"
    if factory:
        partition_csv = out / "partitions.csv"
        partition_csv.write_bytes(args.factory_csv.read_bytes())
        require(digest(partition_csv) == PARTITION_SHA, "changed factory input")
        (out / "config").mkdir()
        header = out / "config/sdkconfig.h"
        header.write_bytes(factory_config((target / "config/sdkconfig.h").read_bytes()))
    policy = sys.stdin.buffer.read()
    require(b"otaPolicy" in policy and len(policy) < 4096, "use run.cjs")
    (out / "LocalOtaPolicy.h").write_bytes(policy)
    stage = out / "lib"
    identity = stage_library(origin, stage)
    source = out / "main.cpp"
    source.write_bytes((HERE / "main.cpp").read_bytes())
    ninja = (target / "build.ninja").read_text().splitlines()
    jobs = json.loads((target / "compile_commands.json").read_text())
    archives = {}
    for line in ninja:
        if line.startswith("build ") and ".a: " in line and "STATIC_LIBRARY_LINKER" in line:
            fields = line.split(" |")[0].split()
            archives[fields[1][:-1]] = fields[3:]
    members = {item for names in archives.values() for item in names}
    require(len(archives) == 123 and len(members) == 1724, "unexpected Ninja profile")
    inputs = [target / p for p in archives] + [link, target / (PREFIX + ".map"),
              target / (PREFIX + ".elf"), target / "bootloader/bootloader.bin", *pins]
    original = {p: digest(p) for p in inputs}
    check_profile((target / (jobs[1]["output"] + ".rsp")).read_text())

    def run(cmd, log):
        with log.open("wb") as f:
            result = subprocess.run(cmd, cwd=target, stdout=f, stderr=subprocess.STDOUT,
                                    creationflags=subprocess.CREATE_NO_WINDOW |
                                    subprocess.BELOW_NORMAL_PRIORITY_CLASS)
        require(result.returncode == 0, "see " + str(log))

    def build(item):
        key, file, obj, app = item
        opts = (target / (key + ".rsp")).read_text()
        check_profile(opts)
        require(" -Og " in opts, key)
        require(not any(w in opts for w in (" -o ", "-MF ", "-fplugin", "save-temps")), key)
        old = "-I" + (origin / "src").as_posix()
        if app:
            require(opts.count(old) == 1, "missing library include")
        opts = opts.replace(old, "-I" + (stage / "src").as_posix())
        if factory:
            opts = factory_flags(opts, target, out)
        rsp = obj.parent / "flags.rsp"
        rsp.write_text(opts)
        cmd = [cxx if file.suffix == ".cpp" else cc, "@" + rsp.as_posix()]
        if file == source:
            cmd.append("-DBLINKER_OTA_OFFLINE_REFERENCE=1")
        if args.mode != "stock" and file.suffix != ".S":
            cmd.append("-Oz")
        run([*cmd, "-c", file, "-o", obj], obj.parent / "compile.log")

    items = []
    compiled = {}
    for i, job in enumerate(jobs):
        file, key = Path(job["file"]), Path(job["output"]).as_posix()
        if key not in members:
            require(file.name == "project_elf_src_esp32.c" and file.stat().st_size == 0, key)
            continue
        app = file.is_relative_to(origin) or file == project / "main/main.cpp"
        if file.is_relative_to(origin):
            file = stage / file.relative_to(origin)
        elif file == project / "main/main.cpp":
            file = source
        if app or args.mode == "full":
            obj = out / str(i) / Path(key).name
            obj.parent.mkdir()
            items.append((key, file, obj, app))
            compiled[key] = obj
    require(sum(item[3] for item in items) == 18, "expect 17 library files plus main")
    require(args.mode != "full" or compiled.keys() == members, "missing component")
    with ThreadPoolExecutor(max_workers=2) as workers:
        for i, _ in enumerate(workers.map(build, items), 1):
            if i % 100 == 0 or i == len(items):
                print(f"compiled {i}/{len(items)}", flush=True)

    response = link.read_text()
    for i, (name, names) in enumerate(archives.items()):
        if not any(key in compiled for key in names):
            continue
        # Ninja's member order matters. Quick append preserves duplicate basenames.
        lib = out / f"arc{i}.a"
        lst = out / f"arc{i}.rsp"
        lst.write_text("\n".join(compiled.get(key, target / key).as_posix() for key in names))
        run([ar, "qcs", lib, "@" + lst.as_posix()], out / f"arc{i}.log")
        actual = subprocess.check_output([ar, "t", lib], encoding="utf8").splitlines()
        require(actual == [Path(key).name for key in names], "archive order " + name)
        require(name in response, name)
        response = response.replace(name, lib.as_posix())
    local = out / "local.rsp"
    local.write_text(response)
    idx = next(i for i, line in enumerate(ninja) if line.startswith("build " + PREFIX + ".elf:"))
    flags = ninja[idx + 2].split("LINK_FLAGS = ")[1].replace('"', "")
    flags = flags.replace((target / (PREFIX + ".map")).as_posix(), (out / "ota.map").as_posix())
    require((out / "ota.map").as_posix() in flags and flags.count("-Map") == 1, "map")
    name = "factory" if factory else "ota"
    image, elf = out / (name + ".bin"), out / (name + ".elf")
    run([cxx, "@" + (target / "toolchain/cxxflags").as_posix(), *flags.split(),
         "@" + local.as_posix(), "-o", elf], out / "link.log")
    run([py, "-B", components / "esptool_py/esptool/esptool.py", "--chip", "esp32", "elf2image",
         "--flash_mode", "dio", "--flash_freq", "40m", "--flash_size", flash_size,
         "--elf-sha256-offset", "0xb0", "--min-rev-full", "0", "--max-rev-full", "399",
         "-o", image, elf], out / "image.log")
    partition = components / "partition_table"
    table = out / "partitions.bin"
    run([py, "-B", partition / "gen_esp32part.py", "--offset", "0x8000", "--flash-size",
         flash_size, partition_csv, table], out / "partition.log")
    run([py, "-B", partition / "check_sizes.py", "--offset", "0x8000", "partition",
         "--type", "app", table, image], out / "sizes.log")
    require(original == {p: digest(p) for p in inputs}, "retained input changed")
    if factory:
        audit = verify_factory_build(out)
        audit.update(linkedSymbols=verify_linked(compiler, elf), bootloaderBuilt=False)
    else:
        audit = verify(target, compiler, out)
    receipt = {"mode": args.mode, "compiled": len(items), "libraryIdentitySha256": identity,
               "retainedInputsUnchanged": True, "sourceSha256": digest(source), **audit}
    (out / "profile.json").write_text(json.dumps(receipt, indent=2) + "\n")
    print(json.dumps(receipt))


if __name__ == "__main__":
    main()
