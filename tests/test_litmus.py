#!/usr/bin/env python3
"""Litmus tests of x86 memory order for the recompiled code.

tests/litmus/litmus.S is assembled for x86-64, lifted by recomp/lifter.py (registers in locals, as in
the real build) and compiled with every way of ordered memory of runtime/ctx.h. tests/litmus/harness.c
runs each test many times on 2 or 4 threads, on P cores, E cores and both, and counts the outcomes.
The same functions built for x86_64 run under Rosetta: the reference, with the hardware's TSO.

A way of ordering passes when no outcome that x86 forbids ever comes and no update of the spinlock
is lost. Two checks keep the test honest:
- sb: the outcome 0 0, which x86 allows, must come under Rosetta and without order: the threads do
  overlap. Under the ways of x86 order it may stay away (x86 allows it, it does not demand it);
- mpn (both accesses of MP inside one function with weak order, Lifter.weak) and mpu (neither access listed in
  the volatile metadata) must show the outcome that x86 forbids, except under full, which orders them; mpo, mpi and mpw, with the border of such a function between them, and mpm, mpq, sbm and lockm, with the flag or the lock listed, must not;
- plain (no order) must show at least one forbidden outcome: the test can see a reordering.

Usage: uv run tests/test_litmus.py [--iterations 1000000] [--orders check,sigbus,...] [--qos p,e,mix]
"""
# /// script
# requires-python = ">=3.11"
# dependencies = ["capstone>=5"]
# ///
from __future__ import annotations

import argparse
import collections
import subprocess
import sys
import tempfile
from pathlib import Path

import capstone

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / "recomp"))
from build import ORDERS, RUNTIME, W3_CFLAGS, order_flags  # noqa: E402
from lifter import LOCALS, Lifter  # noqa: E402
from volatile_metadata import VolatileMetadata  # noqa: E402

L = ROOT / "tests" / "litmus"
LLVM = Path("/opt/homebrew/opt/llvm/bin")
BASE = 0x1000  # rva of .text in the made-up image
# outcome -> forbidden on x86, per test; outcomes are the values harness.c prints
FORBIDDEN = {
    "mp": {(1, 0)}, "mpo": {(1, 0)}, "mpi": {(1, 0)}, "mpw": {(1, 0)}, "mpn": {(1, 0)}, "mpm": {(1, 0)}, "mpu": {(1, 0)},
    "mpq": {(1, 0)}, "sbm": {(0, 0)}, "lb": {(1, 1)}, "sb": set(), "sbx": {(0, 0)}, "sbl": {(0, 0)}, "sbc": {(0, 0)},
    "w22": {(1, 1)}, "iriw": {(1, 0, 1, 0)},
}
LOCKS = "lock", "lockx", "lockm"
CONTROLS = {"mpn": "inside a function with weak order", "mpu": "between accesses that the metadata does not list"}


def lift(work: Path) -> list[str]:
    """litmus.S -> lifted.c and names.h; returns the function names."""
    obj, raw = work / "litmus.o", work / "litmus.bin"
    subprocess.run(["clang", "-target", "x86_64-linux-gnu", "-c", str(L / "litmus.S"), "-o", str(obj)], check=True)
    subprocess.run([str(LLVM / "llvm-objcopy"), "-O", "binary", "--only-section=.text", str(obj), str(raw)], check=True)
    code = raw.read_bytes()
    nm = subprocess.run([str(LLVM / "llvm-nm"), "--defined-only", str(obj)], capture_output=True, text=True, check=True).stdout
    syms = sorted((int(a, 16), n) for a, k, n in (x.split() for x in nm.splitlines()) if k == "T")
    listed = sorted(BASE + int(a, 16) for a, _, n in (x.split() for x in nm.splitlines()) if n.startswith("listed_"))
    cs = capstone.Cs(capstone.CS_ARCH_X86, capstone.CS_MODE_64)
    bodies = {}
    for i, (at, name) in enumerate(syms):
        end = syms[i + 1][0] if i + 1 < len(syms) else len(code)
        last = max(x.address + x.size for x in cs.disasm(code[at:end], at) if x.mnemonic == "ret")  # no padding
        bodies[name] = (BASE + at, BASE + last)
    read = lambda rva, n: code[rva - BASE:rva - BASE + n]
    lifter = Lifter(read, {s for s, _ in bodies.values()}, {})
    lifter.locals = True
    lifter.weak = frozenset(s for n, (s, _) in bodies.items() if n.startswith("weak_"))
    lifter.sem.metadata = VolatileMetadata(listed, [b for n, b in bodies.items() if n.startswith("meta_")])
    text = '#include "ctx.h"\n' + LOCALS + "".join(lifter.function(s, [(s, e)]) for s, e in bodies.values())
    if lifter.red:
        raise SystemExit(f"[RED] not lifted: {dict(lifter.red)}")
    (work / "lifted.c").write_text(text)
    (work / "names.h").write_text("".join(f"X({n}, f_{s:x})\n" for n, (s, _) in bodies.items()))
    return list(bodies)


def build(work: Path, orders: list[str]) -> dict[str, Path]:
    exes = {}
    for o in orders:
        exe = work / f"litmus-{o}"
        subprocess.run(["clang", *W3_CFLAGS, *order_flags(o), f"-I{RUNTIME}", f"-I{work}", str(L / "harness.c"), str(work / "lifted.c"),
                        "-o", str(exe)], check=True)
        exes[o] = exe
    exe = work / "litmus-rosetta"
    subprocess.run(["clang", "-arch", "x86_64", "-O2", "-DNATIVE", f"-I{work}", str(L / "harness.c"), str(L / "litmus.S"), "-o", str(exe)],
                   check=True)
    exes["rosetta"] = exe
    return exes


def run(exe: Path, test: str, n: int, qos: str) -> tuple[collections.Counter, float]:
    r = subprocess.run([str(exe), test, str(n), qos], capture_output=True, text=True, timeout=900)
    if r.returncode:
        raise SystemExit(f"[RED] {exe.name} {test} {qos}: exit {r.returncode} {r.stderr.strip()[:200]}")
    out, secs = collections.Counter(), 0.0
    for line in r.stdout.splitlines():
        w = line.split()
        if w[0] == "outcome":
            key = ("lost",) if w[1] == "lost" else tuple(int(x) for x in w[1:-1])
            out[key] += int(w[-1])
        elif w[0] == "done":
            secs = float(w[1])
    return out, secs


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--iterations", type=int, default=1_000_000)
    ap.add_argument("--orders", default=",".join(ORDERS))
    ap.add_argument("--qos", default="p,e,mix")
    ap.add_argument("--tests", default=",".join([*FORBIDDEN, *LOCKS]))
    a = ap.parse_args()
    orders = a.orders.split(",")
    with tempfile.TemporaryDirectory() as d:
        work = Path(d)
        names = lift(work)
        print(f"{len(names)} functions lifted")
        exes = build(work, orders)
        rows, bad, seen_plain, seen, sb_missing = [], 0, 0, collections.Counter(), []
        for test in a.tests.split(","):
            for qos in a.qos.split(","):
                for side, exe in exes.items():
                    n = a.iterations if test != "iriw" else a.iterations // 2
                    out, secs = run(exe, test, n, qos)
                    if test in LOCKS:
                        wrong = out[("lost",)]
                        shown = f"lost {wrong:,} of {4 * (n // 20) * 20:,} updates"
                    else:
                        wrong = sum(v for k, v in out.items() if k in FORBIDDEN[test])
                        shown = ", ".join(f"{' '.join(map(str, k))}: {v:,}" for k, v in sorted(out.items()))
                    control = test in CONTROLS and side not in ("rosetta", "full", "plain")
                    if side == "plain":
                        seen_plain += wrong if test not in CONTROLS else 0
                    elif control:
                        seen[test] += wrong
                    elif wrong:
                        bad += 1
                    if test == "sb" and side in ("rosetta", "plain") and not out[(0, 0)]:
                        sb_missing.append(f"{side}/{qos}")
                    mark = "" if not wrong else "allowed only without order: " if side == "plain" or control else "[RED] "
                    rows.append(f"{mark}{test:5} {qos:4} {side:8} forbidden {wrong:>9,}  ({shown}) {secs:.1f} s")
                    print(rows[-1], flush=True)
    ok = not bad and (seen_plain > 0 or "plain" not in orders) and not sb_missing
    for test, where in CONTROLS.items():
        if test in a.tests.split(",") and {*orders} - {"full", "plain"}:
            ok &= seen[test] > 0
            print(f"{'PASS' if seen[test] else '[RED] FAIL'} negative control {test}: {seen[test]:,} forbidden outcomes {where}")
    if sb_missing:
        print(f"[RED] sb never gave 0 0 in {', '.join(sb_missing)}: the threads may not overlap enough")
    if "plain" in orders:
        print(f"{'PASS' if seen_plain else '[RED] FAIL'} negative control: {seen_plain:,} forbidden outcomes without order")
    print(f"{'PASS' if ok else 'FAIL'} litmus: {bad} test runs with a forbidden outcome under x86 order")
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
