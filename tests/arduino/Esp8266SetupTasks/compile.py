"""Compile the ESP8266 lab reference with no credentials, upload or serial access."""
import argparse
from pathlib import Path
import subprocess
import re

here = Path(__file__).resolve().parent
repo = here.parents[2]
def verify_link(directory):
    linked = (Path(directory) / "Esp8266SetupTasks.ino.map").read_text(errors="replace")
    for name, at in (("_FS_start", 0x40400000), ("_FS_end", 0x405F8000),
                     ("_SPIFFS_end", 0x405F8000), ("_blinker_task_slot0", 0x405F8000),
                     ("_blinker_task_slot1", 0x405F9000), ("_EEPROM_start", 0x405FB000)):
        matches = re.findall(r"(?mi)^\s*0x([0-9a-f]+)\s+(?:PROVIDE \()?" + name + r"\s*=", linked)
        if not matches or any(int(value, 16) != at for value in matches):
            raise RuntimeError(f"Unexpected layout for {name}")
    for name in ("esp8266_setup11SetupWindow3run", "esp8266_setup8Exchange5crypt", "TaskSnapshotBlobStore"):
        if not re.search(r"(?mi)^\s*0x[0-9a-f]+\s+_Z\S*" + name, linked):
            raise RuntimeError(f"Missing linked code for {name}")
    print("ESP8266 setup + task composition and map verified. Compile only; not flashable.")


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("--cli", default="arduino-cli")
    parser.add_argument("--config-file")
    parser.add_argument("--build-path", required=True)
    args = parser.parse_args()
    config = ["--config-file", args.config_file] if args.config_file else []
    # Core 3.1.2. Reserve two sectors *instead of* the last FS block.
    symbols = ["_FS_end=0x405F8000", "_SPIFFS_end=0x405F8000",
               "_blinker_task_slot0=0x405F8000", "_blinker_task_slot1=0x405F9000"]
    subprocess.run([args.cli, "compile", *config, "--jobs", "1", "--library", str(repo),
                    "--fqbn", "esp8266:esp8266:nodemcuv2:eesz=4M2M",
                    "--build-path", args.build_path,
                    "--build-property", f'compiler.cpp.extra_flags=-I{here.as_posix()} -include {here.as_posix()}/CompileOnly.h',
                    "--build-property", "compiler.c.elf.extra_flags=-Wl," +
                    ",".join("--defsym," + value for value in symbols),
                    str(here)], check=True)
    verify_link(args.build_path)
