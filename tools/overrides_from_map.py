#!/usr/bin/env python3
"""recomp/overrides for a small MSVC-built test PE, from its linker map (/MAP).

The game's overrides name the CRT's exception handlers and a few functions that never return, found
by hand. A fixture built by MSVC with its static CRT (tests/fixtures/eh) has the same CRT functions,
and its map gives their addresses: this writes recomp/overrides/<sha256>.toml with them.

Usage: python3 tools/overrides_from_map.py <exe> <map> [--out recomp/overrides]
"""
from __future__ import annotations

import argparse
import hashlib
import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
GROUPS = {
    "c_handlers": ("__C_specific_handler", "__C_specific_handler_noexcept", "__GSHandlerCheck_SEH"),
    "fh4_handlers": ("__CxxFrameHandler4", "__GSHandlerCheck_EH4"),
    "fh3_handlers": ("__CxxFrameHandler3", "__GSHandlerCheck_EH"),
    "gs_handlers": ("__GSHandlerCheck",),
}
NO_RETURN = {
    "_CxxThrowException": "ends in RaiseException(0xe06d7363)",
    "_exit": "ends the process",
    "abort": "ends the process",
    "__std_terminate": "calls terminate, which ends the process",
}
LINE = re.compile(r"^\s*[0-9a-f]{4}:[0-9a-f]{8}\s+(\S+)\s+([0-9a-f]{16})\s+f\s", re.I)


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("exe", type=Path)
    ap.add_argument("map", type=Path)
    ap.add_argument("--out", type=Path, default=ROOT / "recomp/overrides")
    a = ap.parse_args()
    text = a.map.read_text(errors="replace")
    base = int(re.search(r"Preferred load address is ([0-9a-f]+)", text, re.I)[1], 16)
    rva = {}
    for line in text.splitlines():
        m = LINE.match(line)
        if m:
            rva.setdefault(m[1], int(m[2], 16) - base)
    sha = hashlib.sha256(a.exe.read_bytes()).hexdigest()
    out = [f"# {a.exe.name}: from its linker map by tools/overrides_from_map.py. RVAs of this exact file.\n"]
    for key, names in GROUPS.items():
        have = [n for n in names if n in rva]
        out.append(f"{key} = [\n" + "".join(f"    {rva[n]:#x},   # {n}\n" for n in have) + "]\n")
    chk = rva.get("__chkstk")
    if chk is not None:
        out.append(f"\n# __chkstk: takes the size in rax and keeps every register.\nchkstk = {chk:#x}\n")
    for n, why in NO_RETURN.items():
        if n in rva:
            out.append(f'\n[[no_return]]\nrva = {rva[n]:#x}\nname = "{n}"\nreason = "{why}"\n')
    path = a.out / f"{sha}.toml"
    path.write_text("".join(out))
    print(path)
    return 0


if __name__ == "__main__":
    sys.exit(main())
