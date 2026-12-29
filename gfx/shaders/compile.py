#!/usr/bin/env python3
"""Compiles our compute shaders: each <name>.hlsl to <name>.inc beside it, the DXIL container as 32-bit words for C.

Both go into the repository, so building the port needs no compiler. This does: Homebrew's mingw-w64, CrossOver, and
Microsoft's dxcompiler.dll and dxil.dll (it signs the container), which the game brings in bin/x64_dx12.
The first line of an .inc names the SHA-256 of its source: tests/test_com.py notices one that is out of date.
A line `#include "<name>.hlsl"` puts that file of the same folder in its place, for the SHA-256 too.

Usage: gfx/shaders/compile.py [--dlls DIR] [--bottle NAME] [shader.hlsl]...     without a name: every one in the repository
"""
import argparse
import hashlib
import os
import re
import shutil
import struct
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
WINE = "/Applications/CrossOver.app/Contents/SharedSupport/CrossOver/bin/wine"
ARGUMENTS = ["main", "cs_6_6", "-O3", "-enable-16bit-types", "-Qstrip_debug", "-Qstrip_reflect"]


def sources() -> list[Path]:
    return sorted([*(ROOT / "host/w3dx/shaders").glob("*.hlsl"), ROOT / "tests/fixtures/d3d/copy.hlsl"])


def text(source: Path) -> bytes:
    return re.sub(rb'(?m)^#include "([^"/]+)"\n', lambda m: text(source.parent / m[1].decode()), source.read_bytes())


def head(source: Path) -> str:
    return f"// Written by gfx/shaders/compile.py from {source.name}, SHA-256 {hashlib.sha256(text(source)).hexdigest()}. Do not edit."


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--dlls", type=Path, default=Path("~/w3-work/bin/w3-pc-5.02/bin/x64_dx12"))
    ap.add_argument("--bottle", default="w3")
    ap.add_argument("shader", type=Path, nargs="*")
    a = ap.parse_args()
    with tempfile.TemporaryDirectory() as tmp:
        t = Path(tmp)
        for dll in ("dxcompiler.dll", "dxil.dll"):
            shutil.copy(a.dlls.expanduser() / dll, t)
        subprocess.run(["x86_64-w64-mingw32-gcc", "-municode", "-O2", "-Wall", str(ROOT / "gfx/shaders/dxc.c"), "-o", str(t / "dxc.exe")], check=True)
        for source in a.shader or sources():
            (t / "in.hlsl").write_bytes(text(source))  # under this name: no path of this computer gets into the container
            out = t / "out.dxil"
            out.unlink(missing_ok=True)
            r = subprocess.run([WINE, "--bottle", a.bottle, "--workdir", str(t), str(t / "dxc.exe"), "in.hlsl", "out.dxil", *ARGUMENTS],
                               cwd=t, env={**os.environ, "WINEDEBUG": "-all"}, capture_output=True, text=True)
            code = out.read_bytes() if out.exists() else b""
            if r.returncode or code[:4] != b"DXBC" or not any(code[4:20]):  # no digest: dxil.dll did not sign it
                print(f"[RED] {source}: not compiled\n{r.stdout}{r.stderr}")
                return 1
            words = struct.unpack(f"<{len(code) // 4}I", code)
            rows = [" ".join(f"{w:#x}," for w in words[i:i + 12]) for i in range(0, len(words), 12)]
            source.with_suffix(".inc").write_text("\n".join([head(source), *rows]) + "\n")
            print(f"{source.name}: {len(code)} bytes, digest {code[4:20].hex()}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
