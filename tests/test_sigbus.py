#!/usr/bin/env python3
"""The fixer of unaligned accesses (runtime/unaligned.c) and the faults it must not take for its own (tests/runtime/bus.c):
accesses across 16 bytes, also across two pages, are done; those without the right to the page end in a report.

One process at a time: each ends by itself after a few seconds, should it be caught in a loop of signals.

Usage: uv run tests/test_sigbus.py [--runtime DIR]
"""
# /// script
# requires-python = ">=3.11"
# dependencies = ["capstone>=5", "pefile"]
# ///
from __future__ import annotations

import argparse
import re
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / "recomp"))
from build import OWN_CFLAGS, RUNTIME, order_flags  # noqa: E402


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--runtime", type=Path, default=RUNTIME, help="the runtime of another checkout")
    rt = ap.parse_args().runtime.resolve()
    with tempfile.TemporaryDirectory() as t:
        exe = Path(t) / "bus"
        subprocess.run(["clang", *OWN_CFLAGS, *order_flags("sigbus"), f"-I{rt}", str(ROOT / "tests/runtime/bus.c"), str(rt / "fault.c"),
                        str(rt / "unaligned.c"), "-o", str(exe)], check=True)
        r = subprocess.run([str(exe), "good"], capture_output=True, text=True, timeout=20)
        good = r.returncode == 0 and r.stdout.strip() == "ok"
        print(f"{'PASS' if good else 'FAIL'} accesses across 16 bytes, inside a page and across two" + ("" if good else f": {r.stdout.strip() or f'exit {r.returncode}'}"))
        bad = []
        cases = [f"{right} {place}" for right in ("read-only store", "none store", "none load") for place in ("aligned", "inside", "border")]
        cases += ["file store aligned", "file load inside"]
        for case in cases:
            r = subprocess.run([str(exe), case], capture_output=True, text=True, timeout=20)
            at = int(r.stdout.split()[0], 16) if r.stdout.startswith("0x") else 0
            said = re.search(r"^\[RED\] SIGBUS at (0x[0-9a-f]+),", r.stderr, re.M)
            if r.returncode != 4 or not said or not at <= int(said[1], 16) < at + 8:
                bad.append(f"{case}: " + (f"killed by signal {-r.returncode}" if r.returncode < 0 else f"exit {r.returncode}") + f" {r.stderr.strip()[:80]}")
    print(f"{'FAIL' if bad else 'PASS'} accesses without the right to the page are reported: {len(cases) - len(bad)} of {len(cases)}" + "".join(f"\n  {b}" for b in bad))
    return 1 if bad or not good else 0


if __name__ == "__main__":
    sys.exit(main())
