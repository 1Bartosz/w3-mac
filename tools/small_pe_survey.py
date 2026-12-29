#!/usr/bin/env python3
# /// script
# requires-python = ">=3.11"
# dependencies = ["pefile>=2023.2.7", "capstone>=5,<6"]
# ///
"""The survey recomp/generate.py reads, for a small test PE, without Ghidra.

recomp/generate.py takes <survey>/<name>.{entries,bodies,jump-tables}.tsv. For the game these come
from Ghidra, tools/f2_compare.py and tools/jump_tables.py. A test image (tests/fixtures/rt) has no
Ghidra project, so the entry list is put together here from what the file itself says:
  pdata, reloc, reloc-nopad   tools/pe_seeds.py: .pdata functions, relocated pointers into code
  entry                       AddressOfEntryPoint
  export                      the export table (forwarders skipped)
  tls                         TLS callbacks
  lea:code                    `lea reg, [rip + x]` in a walked function, x in code and outside
                              every .pdata range: a leaf function passed by pointer (Ghidra's
                              lea_targets.tsv for the game)
  direct                      call/jmp targets, as `jump_tables.py --close` adds them
then tools/jump_tables.py runs with --entries against an empty stand-in for the Ghidra export
(it compares with Ghidra's bodies only for its report).

Usage: uv run tools/small_pe_survey.py <image> --survey ~/w3-work/survey/<name> --name <name>
"""
from __future__ import annotations

import argparse
import bisect
import struct
import subprocess
import sys
from pathlib import Path

import capstone
from capstone import x86

sys.path.insert(0, str(Path(__file__).resolve().parent))
from jump_tables import Walker, build_extents, close_entries, except_roots  # noqa: E402
from pe import Image, load_overrides  # noqa: E402
from pe_survey import survey_pdata, survey_relocs  # noqa: E402

PADDING = {0xCC, 0x90, 0xC3}


def file_entries(img: Image) -> dict[int, set[str]]:
    _, primary, ranges = survey_pdata(img)
    _, relocs = survey_relocs(img)
    starts = sorted(b for b, _ in ranges)
    ends = dict(ranges)

    def inside(r: int) -> bool:
        i = bisect.bisect_right(starts, r) - 1
        return i >= 0 and starts[i] <= r < ends[starts[i]]

    out: dict[int, set[str]] = {}
    add = lambda r, s: out.setdefault(r, set()).add(s)
    for b, _ in primary:
        add(b, "pdata")
    for t in relocs:  # as tools/pe_seeds.py
        if img.is_exec(t) and t not in ends and not inside(t):
            add(t, "reloc" if (img.read(t - 1, 1) or b"\xCC")[0] in PADDING else "reloc-nopad")
    pe = img.pe
    if pe.OPTIONAL_HEADER.AddressOfEntryPoint:
        add(pe.OPTIONAL_HEADER.AddressOfEntryPoint, "entry")
    erva, esize = img.dir_entry(0)
    if erva:
        n, table = img.u32(erva + 20), img.u32(erva + 28)
        for i in range(n):
            r = img.u32(table + 4 * i)
            if r and not erva <= r < erva + esize and img.is_exec(r):  # not a forwarder string
                add(r, "export")
    trva, _ = img.dir_entry(9)
    if trva:
        base = pe.OPTIONAL_HEADER.ImageBase
        at = struct.unpack_from("<Q", img.read(trva + 24, 8))[0] - base
        while at > 0 and (va := struct.unpack_from("<Q", img.read(at, 8))[0]):
            add(va - base, "tls")
            at += 8
    return out


def write(path: Path, entries: dict[int, set[str]]) -> None:
    path.write_text("rva\tsources\n" + "".join(f"{r:#x}\t{','.join(sorted(entries[r]))}\n" for r in sorted(entries)))


def read(path: Path) -> dict[int, set[str]]:
    rows = (x.split("\t") for x in path.read_text().splitlines()[1:])
    return {int(r, 16): set(s.split(",")) for r, s in rows}


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("image", type=Path)
    ap.add_argument("--survey", type=Path, required=True)
    ap.add_argument("--name", required=True)
    a = ap.parse_args()
    survey = a.survey.expanduser()
    ghidra = survey / f"{a.name}.no-ghidra"  # empty stand-in: jump_tables.py reads bodies.tsv from it
    ghidra.mkdir(parents=True, exist_ok=True)
    (ghidra / "bodies.tsv").write_text("entry_rva\tstart_rva\tend_rva\tswitches\n")
    path = survey / f"{a.name}.entries.tsv"

    img = Image.open(a.image)
    _, _, ranges = survey_pdata(img)
    rs = sorted(ranges)
    rst = [b for b, _ in rs]
    entries = file_entries(img)
    overrides = load_overrides(a.image)
    roots = except_roots(img, overrides)
    cs = capstone.Cs(capstone.CS_ARCH_X86, capstone.CS_MODE_64)
    cs.detail = True
    while True:
        write(path, entries)
        close_entries(img, ghidra, path, roots, overrides)  # adds `eh` and `direct`
        entries = read(path)
        extents, *_ = build_extents(img, ghidra, path)
        w, new = Walker(img, extents), set()
        for fn in extents:
            code, *_ = w.walk(fn, tuple(roots.get(fn, ())))
            for pc, n in code.items():
                ins = next(cs.disasm(img.read(pc, n), pc, 1))
                for op in ins.operands if ins.mnemonic == "lea" else ():
                    if op.type == x86.X86_OP_MEM and op.mem.base == x86.X86_REG_RIP:
                        t = pc + n + op.mem.disp
                        i = bisect.bisect_right(rst, t) - 1
                        if img.is_exec(t) and not (i >= 0 and rs[i][0] <= t < rs[i][1]) and t not in entries:
                            new.add(t)
        if not new:
            break
        for t in new:
            entries[t] = {"lea:code"}
    write(path, entries)
    r = subprocess.run([sys.executable, str(Path(__file__).parent / "jump_tables.py"), str(a.image), str(ghidra),
                        "--entries", str(path), "--tsv", str(survey / f"{a.name}.jump-tables.tsv"),
                        "--bodies", str(survey / f"{a.name}.bodies.tsv")], capture_output=True, text=True)
    if r.returncode:
        print(r.stdout, r.stderr, file=sys.stderr)
        return r.returncode
    problems = [x for x in r.stdout.splitlines() if x.startswith("Problemy")]
    print(f"{len(entries)} entries: " + ", ".join(f"{s} {sum(s in v for v in entries.values())}" for s in
          sorted({s for v in entries.values() for s in v})) + "; " + "; ".join(problems))
    return 0


if __name__ == "__main__":
    sys.exit(main())
