"""Reproduce the WebCrypto-to-Core-3.1.2 BearSSL test in an MSVC developer shell."""
import argparse
from pathlib import Path
import subprocess
import tempfile

here = Path(__file__).resolve().parent
repo = here.parents[2]

def window_defines(library: Path) -> list[str]:
    """Mirror the host core's build-wide layout flags in the sketch translation unit."""
    for folder in (library.parent, library.parent.parent):
        cache = folder / "CMakeCache.txt"
        if not cache.is_file():
            continue
        flags = {}
        for row in cache.read_text(encoding="utf-8").splitlines():
            entry, _, value = row.partition("=")
            flags[entry.partition(":")[0]] = value
        if "BLINKER_HOST_RESOURCE_PROFILE" not in flags:
            continue
        result = []
        for key in ("RESOURCE_PROFILE", "MAX_TRANSPORTS", "MAX_PEER_SESSIONS"):
            value = flags.get("BLINKER_HOST_" + key, "")
            if not value and key != "RESOURCE_PROFILE":
                continue
            if not value.isascii() or not value.isdecimal() or (
                key == "RESOURCE_PROFILE" and value not in ("1", "2", "3")
            ):
                raise ValueError(f"Invalid host {key} in {cache}")
            result.append(f"/DBLINKER_{key}={value}")
        return result
    # Standalone non-CMake libraries must use the Arduino defaults.
    return []


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("--core", required=True, type=Path)
    parser.add_argument("--app", required=True, type=Path)
    parser.add_argument("--window-core", type=Path, help="Only run the full first-network sketch with this portable host library")
    parser.add_argument("--starter", action="store_true", help="Use the separate board-bound first-network image")
    args = parser.parse_args()
    if args.starter and not args.window_core:
        parser.error("--starter requires --window-core")
    bear = args.core.resolve() / "tools/sdk/ssl/bearssl"
    modules = ("symcipher/aes_ct.c", "symcipher/aes_ct_enc.c", "symcipher/aes_ct_ctr.c",
               "hash/ghash_ctmul32.c", "aead/gcm.c", "codec/dec32be.c", "codec/enc32be.c",
               "codec/enc64be.c")
    with tempfile.TemporaryDirectory(prefix="blinker-8266-") as work:
        dest = Path(work)
        # Only host memory access differs. GCM, GHASH and AES are actual core sources.
        (dest / "alloca.h").write_text("#include <malloc.h>\n")
        (dest / "pgmspace.h").write_text("""#pragma once
#define PROGMEM
#define memcpy_P memcpy
#define pgm_read_byte(p) (*(const unsigned char *)(p))
#define pgm_read_word(p) (*(const unsigned short *)(p))
#define pgm_read_dword(p) (*(const unsigned int *)(p))
""")
        (dest / "bearssl").mkdir()
        (dest / "bearssl/bearssl.h").write_text("#include <bearssl.h>\n")
        cl = ["cl", "/nologo", "/I.", f"/I{bear / 'src'}", f"/I{bear / 'inc'}", f"/I{repo / 'src'}"]
        if args.window_core:
            cl.append("/MD")
        subprocess.run([*cl, "/c", *(str(bear / "src" / m) for m in modules)], cwd=dest, check=True)
        host = repo / "tests/host/esp8266_setup_exchange.cpp"
        link = []
        if args.window_core:
            host = repo / "tests/internal/esp8266_atomic_bank/setup_window.cpp"
            library = args.window_core.resolve(strict=True)
            link = [str(library)]
            cl.extend(window_defines(library))
            cl.append(f"/I{host.parent}")
            if args.starter:
                cl.append("/DBLINKER_ESP8266_BOOTSTRAP_WINDOW=1")
                for include in ("BoardCommissioning", "SetupAtomicLayout"):
                    (dest / (include + ".h")).write_text("#pragma once\n")
            # All sketch support is in the isolated host translation unit. No
            # private headers or local board configuration may enter this test.
            for include in ("ESP8266WiFi", "BlinkerWiFi", "BlinkerWiFiOTA", "OtaButton",
                            "LocalOtaPolicy", "user_interface", "HostLayout"):
                (dest / (include + ".h")).write_text("#pragma once\n")
            (dest / "Esp8266PrivateBoard.h").write_text(
                "static BoardSetup board{}; static bool configured() { return true; }\n")
        subprocess.run([*cl, "/EHsc", "/std:c++17", "/Fe:host.exe", str(host),
                        *(Path(m).stem + ".obj" for m in modules), *link], cwd=dest, check=True)
        run = ["node", str(here / "interop.cjs"), str(args.app.resolve()), str(dest / "host.exe")]
        if not args.window_core:
            subprocess.run(run, cwd=dest, check=True)
        else:
            gates = ("wrong-board", "tail", "partial", "timeout") if args.starter else ("button", "virgin", "timeout")
            for case in gates:
                subprocess.run([str(dest / "host.exe"), case], cwd=dest, check=True, timeout=5)
            cases = ("success", "short", "longer-ssid", "longer-credential",
                     "wrong-password", "no-ip", "ap-active", "ap-stop",
                     "changed-bank" if args.starter else "legacy",
                     "old-ssid", "old-credential", "config-unreadable", "bad-ip", "drop-at-read",
                     "sta-before", "sta-exact", "sta-after", "sta-final-read")
            if args.starter:
                cases += ("reconnect-before", "reconnect-exact")
            failures = []
            for case in cases:
                try:
                    subprocess.run([*run, case], cwd=dest, check=True, timeout=20)
                except subprocess.CalledProcessError:
                    failures.append(case)
            if failures:
                raise SystemExit("Failed setup cases: " + ", ".join(failures))
