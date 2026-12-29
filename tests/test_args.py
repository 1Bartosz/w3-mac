#!/usr/bin/env python3
"""Registers as C arguments (Lifter.args), end to end on three small functions and a host call.

  outer  saves rbx, calls inner, returns the rbx that inner left
  inner  puts 7 into rbx without saving it and ends with a jump to last
  last   saves rbx, puts 9 into it, calls the host through a pointer, restores rbx

The call to the host writes 9 into the context for rbx, and last does not hand rbx back: inner has to
write its 7 again after last is done (Protocol.lost). The negative control leaves that out and must
return 9. Also checked: what the host sees, and that w3_call leaves the host's nonvolatiles alone.
tests/test_code.py cannot see this case: there a jump out of a function ends in its recorder.

Usage: uv run tests/test_args.py
"""
# /// script
# requires-python = ">=3.11"
# dependencies = ["capstone>=5", "pefile"]
# ///
import re
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / "recomp"))
from build import RUNTIME, W3_CFLAGS, table  # noqa: E402
from lifter import LOCALS, Lifter  # noqa: E402
from regs import ARG_MASK, ARGS, Protocol, bits, nodes_of, solve  # noqa: E402

INNER, LAST, OUTER = 0x1000, 0x1100, 0x1200
CODE = {
    INNER: "48c7c307000000 e9f4000000",                     # mov rbx, 7; jmp last
    LAST: "53 48c7c309000000 4883ec20 ffd1 4883c420 5b c3",  # push rbx; mov rbx, 9; sub rsp, 32; call rcx; add rsp, 32; pop rbx; ret
    OUTER: "53 e8fafdffff 4889d8 5b c3",                     # push rbx; call inner; mov rax, rbx; pop rbx; ret
}
MAIN = r"""
#include "w3rt.h"
#include <stdio.h>
#include <stdlib.h>
void w3_red(Ctx *c, u64 rva, const char *what) { printf("[RED] %#llx %s\n", rva, what); exit(3); }
static u64 seen_bx, seen_di;
static void host(Ctx *c) { seen_bx = c->bx; seen_di = c->di; c->ax = 1; c->cx = c->dx = c->r8 = c->r9 = c->r10 = c->r11 = 0xBAD; c->sp += 8; }
int main(void) {
    static Ctx c;
    static u64 stack[256], area[64];
    w3_thunk_base = (u64)area;
    c.sp = (u64)&stack[200], c.bx = 0x55, c.di = 0x66, c.cx = w3_thunk_new(host, "host");
    w3_call(&c, IMG + 0x1200);
    printf("rax %llu, host saw rbx %llu rdi %#llx, after rbx %#llx rdi %#llx rsp %+lld\n",
           c.ax, seen_bx, seen_di, c.bx, c.di, (long long)(c.sp - (u64)&stack[200]));
}
"""
WANT = "rax {}, host saw rbx 9 rdi 0x66, after rbx 0x55 rdi 0x66 rsp +8\n"


def run(work: Path, proto: Protocol, lifter: Lifter, bodies) -> str:
    lifter.locals, lifter.args, lifter.proto = True, True, proto
    (work / "code.c").write_text('#include "ctx.h"\n' + LOCALS + "".join(lifter.function(f, r) for f, r in bodies.items()))
    (work / "table.c").write_text(table(bodies))
    (work / "main.c").write_text(MAIN)
    subprocess.run(["clang", *W3_CFLAGS, "-DW3_ARGS", f"-I{RUNTIME}", *(str(work / x) for x in ("code.c", "table.c", "main.c")),
                    str(RUNTIME / "dispatch.c"), "-o", str(work / "t")], check=True)
    r = subprocess.run([str(work / "t")], capture_output=True, text=True, timeout=60)
    return r.stdout + r.stderr


def main() -> int:
    code = {a: bytes.fromhex(x) for a, x in CODE.items()}
    image = bytearray(0x2000)
    for a, b in code.items():
        image[a:a + len(b)] = b
    bodies = {a: [(a, a + len(b))] for a, b in code.items()}
    lifter = Lifter(lambda rva, n: bytes(image[rva:rva + n]), set(code), {})
    graphs = {f: nodes_of(lifter, f, r, set()) for f, r in bodies.items()}
    proto = solve(graphs, {LAST: bits("bx"), OUTER: bits("bx")})
    bad = 0
    header = (RUNTIME / "ctx.h").read_text().replace("\\\n", " ")  # it repeats ARGS by hand
    for name, pattern in (("W3_PARAMS", r"u64 R_(\w+)"), ("W3_SPILL", r"c->(\w+) = R_\1;"), ("W3_FROM_CTX", r"W3_ONE\((\w+)\)")):
        got = tuple(re.findall(pattern, re.search(rf"#define {name} (.*)", header)[1]))
        if got != ARGS:
            bad += 1
            print(f"[RED] FAIL {name} of runtime/ctx.h: {got}, expected regs.ARGS")
    if int(re.search(r"#define W3_ARG_MASK (\w+)", header)[1], 16) != ARG_MASK:
        bad += 1
        print("[RED] FAIL W3_ARG_MASK of runtime/ctx.h is not regs.ARG_MASK")
    print("PASS runtime/ctx.h passes the registers of regs.ARGS in that order" if not bad else "")
    if proto.lost(INNER, LAST) != bits("bx"):
        bad += 1
        print(f"[RED] FAIL Protocol.lost: {proto.lost(INNER, LAST):#x}, expected rbx")
    with tempfile.TemporaryDirectory() as d:
        got = run(Path(d), proto, lifter, bodies)
        ok = got == WANT.format(7)
        bad += not ok
        print("PASS a nonvolatile changed before a tail jump" if ok else f"[RED] FAIL {got}")
        proto.lost = lambda fn, t: 0
        got = run(Path(d), proto, lifter, bodies)
        ok = got == WANT.format(9)
        bad += not ok
        print("PASS negative control: without Protocol.lost the 7 is gone" if ok else f"[RED] FAIL negative control: {got}")
    return bad > 0


if __name__ == "__main__":
    sys.exit(main())
