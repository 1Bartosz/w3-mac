#!/usr/bin/env python3
"""Exceptions against Windows: tests/fixtures/eh recompiled and run under w3run.

eh.exe is built on Windows by MSVC with its static CRT (tests/fixtures/eh/build.cmd), so its
handlers, _CxxThrowException and the start of the CRT are the code the game has. The exe stays
outside the repository, in --exe; expected-<mode>.txt are its output on Windows. This surveys it
(tools/small_pe_survey.py), recompiles it with recomp/generate.py and the overrides of
recomp/overrides/<sha256>.toml (tools/overrides_from_map.py), and runs each mode:

  dispatch    stage 6.3: must print expected-dispatch.txt byte for byte and exit 0
  unhandled   must print expected-unhandled.txt, then stop with "[RED] ... unhandled exception"
              (Windows ends the process with the code; the runtime says so on purpose)
  unwind      stage 6.4: must print expected-unwind.txt byte for byte and exit 0
  regs        stage 6.5: values kept in rbx, rbp, rsi, rdi, r12-r15 and xmm6-15 across a call in a try
              range are intact after the catch: expected-regs.txt byte for byte, exit 0

Negative controls: the same with one fault at a time in a copy of runtime/except.c (vectored
handlers added "first" go last; RtlUnwindEx calls no unwind handler; the context reaches the landing
function without rbx..r15, or without xmm6-15); the outputs must then differ.

Usage: uv run tests/test_eh.py [--exe ~/w3-work/bin/eh-fixture/eh.exe] [--work ~/w3-work] [--no-control]
"""
from __future__ import annotations

import argparse
import hashlib
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
FIXTURE = ROOT / "tests/fixtures/eh"
SHA = "281aa6408c77b43ec6993f475086bcd3fb91f582deb95f9313af028a862fc60f"   # build.cmd at 2fef36c, cl 19.52.37029
FAULTS = {
    "the order of vectored handlers": ("    if (first || !vectored) { v->next = vectored; vectored = v; }",
                                       "    if (!vectored) { v->next = vectored; vectored = v; }"),
    "the unwind handlers (destructors)": ("            if (handler) {\n                memcpy(record + ER_FLAGS, &flags, 4);",
                                          "            if (0) {\n                memcpy(record + ER_FLAGS, &flags, 4);"),
    "the general registers after landing": ("    memcpy(&c->ax, k + W3_CONTEXT_GPR(0), 16 * 8);",
                                            "    memcpy(&c->ax, k + W3_CONTEXT_GPR(0), 3 * 8);"),
    "xmm6-15 after landing": ("    for (int i = 0; i < 16; i++) memcpy(&c->x[i], k + W3_CONTEXT_XMM(i), 16);",
                              "    for (int i = 0; i < 6; i++) memcpy(&c->x[i], k + W3_CONTEXT_XMM(i), 16);"),
}


def recompile(root: Path, exe: Path, work: Path) -> Path | None:
    survey = work / "survey/eh-fixture"
    subprocess.run(["uv", "run", str(root / "tools/small_pe_survey.py"), str(exe), "--survey", str(survey), "--name", "eh"],
                   check=True, capture_output=True)
    g = subprocess.run(["uv", "run", str(root / "recomp/generate.py"), str(exe), "--survey", str(survey), "--name", "eh",
                        "--work", str(work / "gen")], capture_output=True, text=True)
    if g.returncode:
        print(g.stdout + g.stderr)
        return None
    return Path(g.stdout.split("start it with: ")[1].split()[0])


def run(w3run: Path, exe: Path, mode: str) -> tuple[int, str, str]:
    with tempfile.TemporaryDirectory() as data:
        r = subprocess.run([str(w3run), "--timeout", "60", "--data-dir", data, str(exe), mode], capture_output=True, text=True,
                           timeout=120, stdin=subprocess.DEVNULL)
    return r.returncode, r.stdout, r.stderr


def first_difference(ours: str, theirs: str) -> str:
    a, b = ours.splitlines(), theirs.splitlines()
    for i, (x, y) in enumerate(zip(a, b)):
        if x != y:
            return f"line {i + 1}: ours {x!r}, Windows {y!r}"
    return f"ours has {len(a)} lines, Windows {len(b)}"


def check(w3run: Path, exe: Path, quiet: bool = False) -> int:
    say = (lambda *_: None) if quiet else print
    failed = 0
    code, out, err = run(w3run, exe, "dispatch")
    want = (FIXTURE / "expected-dispatch.txt").read_text()
    if out == want and code == 0 and "[RED]" not in err:
        say(f"PASS dispatch: {len(want.splitlines())} lines as on Windows")
    else:
        failed += 1
        say(f"FAIL dispatch: exit {code}, {first_difference(out, want)}\n{err[-2000:]}")
    code, out, err = run(w3run, exe, "unhandled")
    want = (FIXTURE / "expected-unhandled.txt").read_text()
    if out == want and code != 0 and "[RED]" in err and "unhandled exception 0xe0000020" in err:
        say("PASS unhandled: the game's top-level filter as on Windows, then [RED]")
    else:
        failed += 1
        say(f"FAIL unhandled: exit {code}, {first_difference(out, want)}\n{err[-2000:]}")
    code, out, err = run(w3run, exe, "unwind")
    want = (FIXTURE / "expected-unwind.txt").read_text()
    red = next((x for x in err.splitlines() if x.startswith("[RED]")), "no [RED] line")
    if out == want and code == 0 and "[RED]" not in err:
        say(f"PASS unwind: {len(want.splitlines())} lines as on Windows")
    else:
        failed += 1
        say(f"FAIL unwind: exit {code}, {first_difference(out, want)}; {red}")
    code, out, err = run(w3run, exe, "regs")
    want = (FIXTURE / "expected-regs.txt").read_text()
    red = next((x for x in err.splitlines() if x.startswith("[RED]")), "no [RED] line")
    if out == want and code == 0 and "[RED]" not in err:
        say(f"PASS regs: {len(want.splitlines())} lines as on Windows")
    else:
        failed += 1
        say(f"FAIL regs: exit {code}, {first_difference(out, want)}; {red}")
    return failed


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--exe", type=Path, default=Path("~/w3-work/bin/eh-fixture/eh.exe"))
    ap.add_argument("--work", type=Path, default=Path("~/w3-work"))
    ap.add_argument("--no-control", action="store_true")
    a = ap.parse_args()
    exe, work = a.exe.expanduser(), a.work.expanduser()
    if not exe.exists():
        print(f"[RED] no {exe}: build it on Windows with tests/fixtures/eh/build.cmd")
        return 1
    sha = hashlib.sha256(exe.read_bytes()).hexdigest()
    if sha != SHA:
        print(f"[RED] {exe} is {sha}, the expected outputs are of {SHA}")
        return 1
    w3run = recompile(ROOT, exe, work)
    if not w3run:
        return 1
    failed = check(w3run, exe)
    for what, fault in ({} if a.no_control else FAULTS).items():
        with tempfile.TemporaryDirectory() as tmp:
            copy = Path(tmp)
            for d in ("recomp", "runtime", "host", "tools"):
                shutil.copytree(ROOT / d, copy / d, ignore=shutil.ignore_patterns("__pycache__", ".venv"))
            src = copy / "runtime/except.c"
            text = src.read_text()
            assert text.count(fault[0]) == 1, f"the line of the fault in {what} is gone from runtime/except.c"
            src.write_text(text.replace(*fault))
            bad = recompile(copy, exe, copy / "work")
            caught = bad is None or check(bad, exe, quiet=True) > 0
            print(f"{'PASS' if caught else 'FAIL'} negative control: a fault in {what} is "
                  f"{'noticed' if caught else 'not noticed'}")
            failed += not caught
    print("ALL PASS" if not failed else f"{failed} FAILED")
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
