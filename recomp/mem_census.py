#!/usr/bin/env python3
"""How many memory accesses of the lifted code need x86 order, by where they point.

Lifts every function as recomp/generate.py does, without writing C, and counts each load, store and
atomic that recomp/semantics.py emits by its class (Semantics.kind): teb, stack, ro (sections
without write access), rw (other image data), abs (constant address), ptr (through a register), weak ([[weak_order]] of the overrides), free (the compiler's
volatile metadata covers the instruction and does not list it).
Pushes, pops and string instructions are not counted: they never go through the classes.

Usage: uv run recomp/mem_census.py <exe> --survey survey --name w3-pc-5.02 [--md out.md]
"""
# /// script
# requires-python = ">=3.11"
# dependencies = ["capstone>=5", "pefile"]
# ///
from __future__ import annotations

import argparse
import collections
import concurrent.futures as cf
import os
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).parent))
from image import Program  # noqa: E402
from semantics import PLAIN_LOAD, PLAIN_STORE  # noqa: E402

P: Program
CLASSES = ("stack", "teb", "ro", "rw", "abs", "ptr", "weak", "free")
UNORDERED = ("weak", "free")


def load(exe: Path, survey: Path, name: str) -> None:
    global P
    P = Program(exe, survey, name)


def count(fs: list[int]) -> collections.Counter:
    lifter = P.lifter()
    lifter.sem.census = collections.Counter()
    for f in fs:
        lifter.function(f, P.bodies[f])
    return lifter.sem.census


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("exe", type=Path)
    ap.add_argument("--survey", type=Path, required=True)
    ap.add_argument("--name", required=True)
    ap.add_argument("--md", type=Path, help="write the tables as Markdown here too")
    ap.add_argument("--jobs", type=int, default=os.cpu_count())
    a = ap.parse_args()
    args = a.exe, a.survey.expanduser(), a.name
    load(*args)
    fs = sorted(P.bodies)
    with cf.ProcessPoolExecutor(a.jobs, initializer=load, initargs=args) as pool:
        total = sum(pool.map(count, [fs[i:i + 2000] for i in range(0, len(fs), 2000)]), collections.Counter())

    def n(**k) -> int:
        return sum(v for (c, acc, w), v in total.items()
                   if all({"c": c, "acc": acc, "w": w}[x] in (y if isinstance(y, tuple) else (y,)) for x, y in k.items()))

    every = n(acc=("load", "store"))
    out = [f"{len(fs):,} functions, {every:,} loads and stores, {n(acc='atomic'):,} atomics", "",
           "| Class | Loads | Stores | Atomics | Share of loads and stores | Order |", "|---|---:|---:|---:|---:|---|"]
    for c in CLASSES:
        order = "only towards other functions" if c == "weak" else "none, by the metadata" if c == "free" else "none" if c in PLAIN_STORE else "loads plain" if c in PLAIN_LOAD else "x86"
        out.append(f"| {c} | {n(c=c, acc='load'):,} | {n(c=c, acc='store'):,} | {n(c=c, acc='atomic'):,} | "
                   f"{n(c=c, acc=('load', 'store')) / every:.1%} | {order} |")
    plain = n(c=tuple(PLAIN_LOAD), acc="load") + n(c=tuple(PLAIN_STORE), acc="store") + n(c=UNORDERED, acc=("load", "store"))
    out += ["", f"Plain: {plain:,} ({plain / every:.1%}); ordered: {every - plain:,} ({1 - plain / every:.1%})", "",
            "| Width | Ordered loads | Ordered stores |", "|---:|---:|---:|"]
    for w in (8, 16, 32, 64, 128):
        lo = n(w=w, acc="load") - n(w=w, acc="load", c=(*PLAIN_LOAD, *UNORDERED))
        st = n(w=w, acc="store") - n(w=w, acc="store", c=(*PLAIN_STORE, *UNORDERED))
        out.append(f"| {w} | {lo:,} | {st:,} |")
    text = "\n".join(out) + "\n"
    print(text, end="")
    if a.md:
        a.md.write_text(text)
    return 0


if __name__ == "__main__":
    sys.exit(main())
