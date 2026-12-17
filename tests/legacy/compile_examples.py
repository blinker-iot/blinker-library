"""Build unmodified 0.4.2 Wi-Fi sketches against this checkout without uploading.

python tests/legacy/compile_examples.py --legacy /path/to/blinker-library-0.4.2 \
    --data /path/to/Arduino15 --cli /path/to/arduino-cli --pubsub /path/to/PubSubClient

Requires an installed ESP32 Arduino core. Use --objects-only for a quick
sketch compilation check or name individual cases after the options.
All build files, manifests and sketchbook libraries stay in a temporary tree.
"""

import argparse
import hashlib
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import time


ROOT = Path(__file__).resolve().parents[2]
CASES = ("Hello", "Button", "TEXT", "Number", "Print", "Slider", "Switch")


def digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def sketch_path(legacy, name):
    folder = legacy / "examples"
    if name == "Hello":
        folder /= "Blinker_Hello"
    else:
        folder = folder / "Blinker_Widgets" / ("Blinker_" + name)
    return folder / (name + "_WiFi") / (name + "_WiFi.ino")


def run(command, cwd, env):
    result = subprocess.run(command, cwd=cwd, env=env, stdout=subprocess.PIPE,
                            stderr=subprocess.STDOUT, encoding="utf-8", errors="replace")
    if result.returncode:
        raise RuntimeError(f"{Path(command[0]).name} exited {result.returncode}\n"
                           + result.stdout[-3600:])


def compile_object(build, src, env):
    # Use the exact Arduino-generated source, include paths, defines and flags.
    db = json.loads((build / "compile_commands.json").read_text(encoding="utf-8"))
    entries = [item for item in db if Path(item["file"]).name == src.name + ".cpp"]
    if len(entries) != 1 or not entries[0].get("arguments"):
        raise RuntimeError("No unique sketch command in Arduino compilation database")
    entry = entries[0]
    run(entry["arguments"], entry["directory"], env)


def check_build(build, src, header, objects_only):
    obj = build / "sketch" / (src.name + ".cpp.o")
    deps = obj.with_suffix(".d").read_text(encoding="utf-8").replace("\\ ", " ")
    deps = os.path.normcase(deps.replace("\\", "/"))
    for dependency in (header, ROOT / "src/Blinker.h", ROOT / "src/BlinkerLegacy.h"):
        if os.path.normcase(str(dependency)) not in deps:
            raise RuntimeError(f"missing compiler dependency {dependency}")
    outputs = [obj]
    if not objects_only:
        outputs.extend(build / (src.name + suffix) for suffix in (".elf", ".bin"))
    if any(not path.stat().st_size for path in outputs):
        raise RuntimeError("empty compilation output")
    return " ".join(f"{p.suffix[1:]}={p.stat().st_size}" for p in outputs)


def build_cases(args, workspace):
    build = workspace / "build"
    config = workspace / "arduino-cli.yaml"
    config.write_text(json.dumps({
        "directories": {"data": str(args.data.resolve()), "user": str(workspace / "user"),
                        "downloads": str(workspace / "downloads")},
        "build_cache": {"path": str(workspace / "cache")},
        "updater": {"enable_notification": False},
    }), encoding="utf-8")
    env = {k: v for k, v in os.environ.items() if not k.startswith("ARDUINO_")}
    env.update(TEMP=str(workspace), TMP=str(workspace), TMPDIR=str(workspace))
    command = [args.cli, "compile", "--config-file", str(config),
               "--fqbn", "esp32:esp32:esp32s3", "--jobs", str(args.jobs),
               "--build-path", str(build), "--library", str(ROOT),
               "--library", str(args.pubsub.resolve())]
    if args.objects_only:
        command.append("--only-compilation-database")

    cases = args.cases or CASES
    mode = "object" if args.objects_only else "link"
    failures = []
    for case in cases:
        src = sketch_path(args.legacy.resolve(), case)
        header = workspace / (case + ".h")
        start = time.monotonic()
        print(f"BUILD {case} mode={mode}", flush=True)
        try:
            before = digest(src)
            run([sys.executable, "-B", str(ROOT / "tools/legacy_manifest.py"),
                 str(src), "--output", str(header)], workspace, env)
            flags = f'compiler.cpp.extra_flags=-include "{header.as_posix()}"'
            run(command + ["--build-property", flags, str(src.parent)], workspace, env)
            if args.objects_only:
                compile_object(build, src, env)
            outputs = check_build(build, src, header, args.objects_only)
            if before != digest(src):
                raise RuntimeError("source changed during build")
            print(f"PASS {case} mode={mode} {outputs} source_sha256={before} "
                  f"elapsed={time.monotonic() - start:.1f}s", flush=True)
        except (OSError, RuntimeError, ValueError, KeyError) as exc:
            failures.append(case)
            print(f"FAIL {case}: {exc}", file=sys.stderr, flush=True)
            if args.fail_fast:
                break
    print(f"mode={mode} failures={','.join(failures) or 'none'}", flush=True)
    return int(bool(failures))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--legacy", required=True, type=Path, help="Blinker 0.4.2 library directory")
    parser.add_argument("--data", required=True, type=Path, help="Arduino data directory")
    parser.add_argument("--pubsub", required=True, type=Path, help="PubSubClient 2.8 library directory")
    parser.add_argument("--cli", default="arduino-cli")
    parser.add_argument("--jobs", type=int, default=4)
    parser.add_argument("--objects-only", action="store_true")
    parser.add_argument("--fail-fast", action="store_true")
    parser.add_argument("cases", nargs="*", help="subset of " + ", ".join(CASES))
    args = parser.parse_args()
    if args.jobs < 1 or any(name not in CASES for name in args.cases):
        parser.error("expected positive --jobs and valid example names")
    if not (ROOT / "src/BlinkerLegacy.h").is_file():
        parser.error("missing src/BlinkerLegacy.h in this checkout")
    if not (args.data / "packages/esp32/hardware/esp32").is_dir():
        parser.error("missing installed ESP32 Arduino core in --data")
    with tempfile.TemporaryDirectory(prefix="blinker-legacy-") as path:
        return build_cases(args, Path(path))


if __name__ == "__main__":
    sys.exit(main())
