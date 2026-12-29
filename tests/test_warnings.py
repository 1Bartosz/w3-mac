#!/usr/bin/env python3
# /// script
# requires-python = ">=3.11"
# dependencies = ["capstone>=5", "pefile"]
# ///
"""Our own C, C++ and Objective-C (runtime/, host/w3win, host/w3dx) compiles without a warning.

The flags are recomp/build.py's OWN_CFLAGS, here with -Werror. runtime/ and host/w3win are checked with every way of ordered
memory and with registers as arguments and without, since runtime/ctx.h differs. host/w3dx needs the headers of
the native Mullion (docs/building.md).

The negative control: a source with a shadowed variable must fail.

Usage: uv run tests/test_warnings.py runtime|w3dx [--mullion ~/w3-work/mullion-next] [--clang clang]
"""
from __future__ import annotations

import argparse
import concurrent.futures as cf
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / "recomp"))
from build import ORDERS, OWN_CFLAGS, RUNTIME, order_flags  # noqa: E402
from generate import graphics_commands, own_sources  # noqa: E402


def check(cmd: list[str]) -> str:
    """What the compiler says, and that it failed even when it says nothing."""
    r = subprocess.run([*cmd, "-Werror"], capture_output=True, text=True, timeout=300)
    return r.stderr or (f"{cmd[0]}: exit {r.returncode}\n" if r.returncode else "")


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("part", choices=("runtime", "w3dx"))
    ap.add_argument("--mullion", type=Path, default=Path("~/w3-work/mullion-next"))
    ap.add_argument("--clang", default="clang", help="another compiler for runtime/ and host/w3win, such as the installer's")
    ap.add_argument("--jobs", type=int, default=4)
    a = ap.parse_args()
    with tempfile.TemporaryDirectory() as d:
        bad = Path(d) / "shadow.c"
        bad.write_text("int f(int x) { { int x = 1; if (x) return x; } return x; }\n")
        caught = "-Wshadow" in check([a.clang, *OWN_CFLAGS, "-fsyntax-only", str(bad)])
        if a.part == "w3dx":
            commands = graphics_commands(a.mullion.expanduser().resolve() / "src", Path(d))
        else:
            ways = [[*order_flags(o), *args] for o in ORDERS for args in ([], ["-DW3_ARGS"])]
            commands = [[a.clang, *OWN_CFLAGS, *way, f"-I{RUNTIME}", *(("-fobjc-arc",) if s.suffix == ".m" else ()), "-fsyntax-only", str(s)]
                        for s in (*own_sources(), RUNTIME / "main.c") for way in ways]
        with cf.ThreadPoolExecutor(a.jobs) as pool:
            said = [x for x in pool.map(check, commands) if x]
    print(f"{'FAIL' if said else 'PASS'} {len(commands)} compilations of {a.part}, {len(said)} with warnings or errors")
    print("".join(dict.fromkeys(said))[:20000], end="")  # the same one comes with every way
    print(f"{'PASS' if caught else 'FAIL'} negative control: a shadowed variable is {'noticed' if caught else 'not noticed'}")
    return 0 if caught and not said else 1


if __name__ == "__main__":
    sys.exit(main())
