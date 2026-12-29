#!/usr/bin/env python3
# /// script
# requires-python = ">=3.11"
# dependencies = ["pefile>=2023.2.7"]
# ///
"""Function starts of an x86-64 PE to create in Ghidra before auto-analysis.

Sources:
  pdata  primary .pdata entries (functions that touch the stack)
  reloc  DIR64 relocation targets in executable sections that are not inside a .pdata range:
         leaf functions that have no .pdata entry, reached only through pointers (vtable slots,
         callback tables). `reloc-nopad` marks the ones with no int3/nop/ret padding before them
         (they follow the previous function's final jmp). MSVC folds identical bodies, so a few of
         them (`ret 0`, `return false`) end up in tens of thousands of vtables.

Why: Ghidra's OperandReferenceAnalyzer.shouldBeValidFunction walks every reference to a target
that is code but not yet a function. In a large game that can be 77k vtable slots pointing at
one `ret 0`, walked once per slot, and the analysis runs out of heap. With a function already
there, the check returns at once.

With --pointers it also lists every DIR64 relocation site outside code. staged_analysis.py makes
those pointers, which replaces Ghidra's "Create Address Tables" heuristic: on such an exe
that analyzer reschedules itself with a copy of the remaining, highly fragmented address set after
every table it finds and runs out of heap. The relocation table is the exact list of pointers.

Usage: uv run tools/pe_seeds.py <image> --out seeds.tsv [--pointers pointers.tsv]
"""
from __future__ import annotations

import argparse
import bisect
import collections
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
from pe import IMAGE_REL_BASED_DIR64, Image  # noqa: E402
from pe_survey import survey_pdata, survey_relocs  # noqa: E402

PADDING = {0xCC, 0x90, 0xC3}


def dir64_sites(img: Image) -> list[int]:
    """RVAs of every DIR64 relocation outside executable sections: the exact list of the image's
    absolute pointers (vtables, function and data pointer tables)."""
    return sorted(at for kind, at in img.relocations() if kind == IMAGE_REL_BASED_DIR64 and not img.is_exec(at))


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("image", type=Path)
    ap.add_argument("--out", type=Path, required=True)
    ap.add_argument("--pointers", type=Path, help="also write the DIR64 relocation sites outside code")
    args = ap.parse_args()

    img = Image.open(args.image)
    _, primary, ranges = survey_pdata(img)
    _, reloc_targets = survey_relocs(img)

    starts = sorted(b for b, _ in ranges)
    ends = {b: e for b, e in ranges}

    def inside_range(rva: int) -> bool:
        i = bisect.bisect_right(starts, rva) - 1
        return i >= 0 and starts[i] < rva < ends[starts[i]]

    seeds: dict[int, str] = {b: "pdata" for b, _ in primary}
    skipped = collections.Counter()
    for t in reloc_targets:
        if t in seeds:
            continue
        if t in ends:  # start of a chained fragment: part of another function
            skipped["fragment_start"] += 1
        elif inside_range(t):
            skipped["inside_pdata_range"] += 1
        elif (img.read(t - 1, 1) or b"\xCC")[0] in PADDING:
            seeds[t] = "reloc"
        else:
            # Right after the previous function's last jmp (direct or through a register), with no
            # padding: atexit stubs, adjustor thunks. Still a pointer to code outside every .pdata
            # range, so still a leaf function.
            seeds[t] = "reloc-nopad"

    with args.out.open("w") as f:
        f.write("rva\tsource\n")
        for r in sorted(seeds):
            f.write(f"{r:#x}\t{seeds[r]}\n")
    if args.pointers:
        sites = dir64_sites(img)
        with args.pointers.open("w") as f:
            f.write("rva\n")
            for s in sites:
                f.write(f"{s:#x}\n")
        print(f"pointer sites (DIR64 relocations outside code): {len(sites)}", file=sys.stderr)
    by_src = collections.Counter(seeds.values())
    print(f"seeds {len(seeds)}: {dict(by_src)}; reloc targets skipped: {dict(skipped)}", file=sys.stderr)
    return 0


if __name__ == "__main__":
    sys.exit(main())
