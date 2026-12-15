"""Reproduce the WebCrypto-to-Core-3.1.2 BearSSL test in an MSVC developer shell."""
import argparse
from pathlib import Path
import subprocess
import tempfile

here = Path(__file__).resolve().parent
repo = here.parents[2]

if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("--core", required=True, type=Path)
    parser.add_argument("--app", required=True, type=Path)
    args = parser.parse_args()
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
        subprocess.run([*cl, "/c", *(str(bear / "src" / m) for m in modules)], cwd=dest, check=True)
        subprocess.run([*cl, "/EHsc", "/std:c++17", "/Fe:host.exe",
                        str(repo / "tests/host/esp8266_setup_exchange.cpp"),
                        *(Path(m).stem + ".obj" for m in modules)], cwd=dest, check=True)
        subprocess.run(["node", str(here / "interop.cjs"), str(args.app.resolve()),
                        str(dest / "host.exe")], cwd=dest, check=True)
