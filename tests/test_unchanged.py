#!/usr/bin/env python3
"""Lifter.unchanged on small bodies: which registers a write to the context (@S) keeps.

tests/test_code.py checks the same on all code of the exe, but without the landings of try ranges. And which accesses the
lifter takes for the function's own stack: those need no order with other threads, and a wrong one no other test would see.

Usage: uv run tests/test_unchanged.py
"""
# /// script
# requires-python = ">=3.11"
# dependencies = ["capstone>=5", "pefile"]
# ///
import collections
import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / "recomp"))
from lifter import Lifter  # noqa: E402
from regs import EVERY, bits  # noqa: E402
from semantics import Semantics  # noqa: E402

ALL = f"@S{EVERY:x} "
RET = f"{ALL}return;"
LAND = f"W3_TRY(l_1,G(sp)+8){{@L{EVERY:x}~switch(c->rip-IMG){{case 0x9:goto L9;}}w3_red(c,0x1,\"no continuation of this try at the landing\");}}"


def call(back: int, land: str = "") -> str:
    return f"{land}{ALL}f_5(c);@L{back:x}~"


ax, bx, cx, x1 = bits("ax"), bits("bx"), bits("cx"), bits("x1")
CASES = [  # name, body, what each @S keeps, in order
    ("nothing written", RET, [0]),
    ("one register", f"G(bx)=G(ax);\n{RET}", [bx]),
    ("part of a vector", f"X(1)=setu32(X(1),0,(u32)G(ax));\n{RET}", [x1]),
    ("written on one path", f"if(zf)goto L2;\nG(bx)=0;\nL2:;\n{RET}", [bx]),
    ("written on the other exit only", f"if(zf)goto L2;\nG(bx)=0;\n{RET}\nL2:;\n{RET}", [bx, 0]),
    ("written later in a loop", f"L1:;\nif(zf){{{ALL}TAIL return f_5(c);}}\nG(bx)+=1;\ngoto L1;", [bx]),
    ("after a call only what it read back is known", f"{call(ax | cx)}\n{RET}", [0, EVERY & ~(ax | cx)]),
    ("read back, then written", f"{call(EVERY)}\nG(cx)=1;\n{RET}", [0, cx]),
    ("rep movs", f"REP_MOVS(8);\n{RET}", [bits("cx", "si", "di")]),
    ("cpuid", f"{ALL}w3_cpuid(c);@L{EVERY:x}~\n{RET}", [bits("ax", "bx", "cx", "dx"), 0]),  # its results count as written before it: harmless
    ("landing of a try range", f"G(bx)=1;\n{call(EVERY, LAND)}\n{RET}\nL9:;\n{RET}", [bx, 0, 0]),
    ("landing, then written", f"{call(EVERY, LAND)}\n{RET}\nL9:;\nG(bx)=1;\n{RET}", [0, 0, bx]),
    ("landing, also reached by a jump", f"G(bx)=1;\nif(zf)goto L9;\n{call(EVERY, LAND)}\n{RET}\nL9:;\n{RET}", [bx, 0, bx]),
]


OWN_STACK = [  # name, code, loads from the own stack and through any other pointer
    ("a copy of rsp is the own stack", "4889e1 488b01 c3", 1, 0),                                 # mov rcx, rsp; mov rax, [rcx]
    ("until it is overwritten", "4889e1 488b4908 488b01 c3", 1, 1),                               # mov rcx, [rcx+8] before the load
    ("not where paths meet", "4889e1 85c0 7403 4889d1 488b01 c3", 0, 1),                          # one path has mov rcx, rdx
]


def loads(code: bytes) -> tuple[int, int]:
    lifter = Lifter(lambda a, n: code[a - 0x2000:a - 0x2000 + n], {0x2000}, {})
    lifter.sem.census = collections.Counter()
    lifter.function(0x2000, [(0x2000, 0x2000 + len(code))])
    return lifter.sem.census["stack", "load", 64], lifter.sem.census["ptr", "load", 64]


def main() -> int:
    bad = 0
    sem = Semantics(frozenset(), ())
    sem.frame, sem.at, sem.next, sem.state = {"sp"}, 0x1000, 0x1002, None
    rep = sem.emit(0x1000, 2, "repe cmpsb", "byte ptr [rsi], byte ptr [rdi]", frozenset("z"))
    for name, body, want in [*CASES, ("repe cmpsb counts rcx", f"{rep}\n{RET}", [bits("cx", "si", "di")])]:
        got = [int(m, 16) for m in re.findall(r"@S([0-9a-f]+) ", Lifter.unchanged(body))]
        ok = got == want
        bad += not ok
        print(f"{'PASS' if ok else '[RED] FAIL'} {name}" + ("" if ok else f": keeps {[hex(x) for x in got]}, expected {[hex(x) for x in want]}"))
    # with registers as arguments the context does not hold them at the entry
    body = f"G(dx)=G(cx);\n{RET}"
    got = int(re.search(r"@S([0-9a-f]+) ", Lifter.unchanged(body, bits("cx", "bx")))[1], 16)
    ok = got == bits("bx", "cx", "dx")
    bad += not ok
    print(f"{'PASS' if ok else '[RED] FAIL'} arguments are not in the context at the entry")
    for name, code, *want in OWN_STACK:
        got = loads(bytes.fromhex(code))
        ok = got == tuple(want)
        bad += not ok
        print(f"{'PASS' if ok else '[RED] FAIL'} {name}" + ("" if ok else f": {got}, expected {tuple(want)}"))
    return bad > 0


if __name__ == "__main__":
    sys.exit(main())
