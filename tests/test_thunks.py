#!/usr/bin/env python3
"""Checks recomp/thunks.py: generated Win64 -> AAPCS64 thunks against Win64 layouts counted by hand.

Each case below is a signature, a native implementation that records what it received, and the
context of a Win64 call written out by hand: which register or stack slot holds which argument
(rsp at the thunk's entry points at the return address, so argument 4 is at rsp+0x28), with decoys
in the registers the call must not read and garbage above narrow values. The thunks are generated,
compiled with the recompiler's flags and run; checks compare what the native got, rax/xmm0, rsp and
the stack against the hand-made expectations.

Then host/win32.sigs: it must parse and its thunks.c must compile without warnings.

With the exe in ~/w3-work/bin/w3-pc-5.02/bin/x64_dx12 (or --exe), also thunks_c with win32.sigs and the
exe's own host/sigs/<sha256>.sigs: every import of the exe and every "dynamic:" API gets a row, the
table compiles.

Usage: uv run tests/test_thunks.py [--keep DIR] [--exe witcher3.exe]
"""
# /// script
# requires-python = ">=3.11"
# dependencies = ["pefile>=2023.2.7"]
# ///
from __future__ import annotations

import argparse
import hashlib
import re
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / "recomp"))
from build import W3_CFLAGS  # noqa: E402
import thunks  # noqa: E402

RET = "IMG + 0x1234"  # the return address the "call" pushed
DECOY = "0xD0D0D0D0D0D0D0D0ull"

# name: (signature line, native C, setup statements, checks as (what, actual, expected))
# The native writes what it got into got[] (floats as their bits); setup fills Ctx c and the stack
# from S = c.sp (the slot with the return address).
CASES = {
    "int": (
        "i32 IntArgs(i32, u32, i64, u16)",
        "s32 w3_IntArgs(s32 a, u32 b, s64 c, u16 d) { PUT(a); PUT(b); PUT(c); PUT(d); return a * 3; }",
        # rcx, rdx, r8, r9 by position; garbage above the 32 and 16 bits
        "c.cx = 0x12345678FFFFFFFEull; c.dx = 0xDEADBEEF00000005ull; c.r8 = 1ull << 40; c.r9 = 0xFFFFFFFFFFFFABCDull;",
        [("a", "got[0]", "(u64)-2"), ("b", "got[1]", "5"), ("c", "got[2]", "1ull << 40"), ("d", "got[3]", "0xABCD"),
         ("rax zero-extended", "c.ax", "0xFFFFFFFAull"), ("n", "ngot", "4")]),
    "narrow": (
        "u8 Narrow(i8, u16)",
        "u8 w3_Narrow(s8 a, u16 b) { PUT(a); PUT(b); return (u8)(a + b); }",
        "c.cx = 0xFFFFFFFFFFFFFF80ull; c.dx = 0x0000FFFF00010002ull; c.ax = " + DECOY + ";",
        [("a", "got[0]", "(u64)-128"), ("b", "got[1]", "2"), ("rax", "c.ax", "0x82")]),
    "float": (
        "f32 FloatArgs(f32, i32, f64, f32)",
        "f32 w3_FloatArgs(f32 a, s32 b, f64 c, f32 d) { PUT(bits32(a)); PUT(b); PUT(bits64(c)); PUT(bits32(d)); return a + b + (f32)c + d; }",
        # position 0 is xmm0 (not rcx), 1 is rdx, 2 is xmm2, 3 is xmm3; the others hold decoys
        "c.cx = " + DECOY + "; c.ax = " + DECOY + "; c.r8 = " + DECOY + "; c.r9 = " + DECOY + ";"
        " c.x[0] = (V){0x3FC00000, 1, 2, 3}; c.dx = 0xFFFFFFFF00000007ull; c.x[1] = (V){0x40490FDB, 0, 0, 0};"
        " c.x[2] = (V){0x00000000, 0x40020000, 9, 9}; c.x[3] = (V){0xBF000000, 5, 5, 5};",
        [("a 1.5", "got[0]", "0x3FC00000"), ("b 7", "got[1]", "7"), ("c 2.25", "got[2]", "0x4002000000000000ull"),
         ("d -0.5", "got[3]", "0xBF000000"), ("xmm0 10.25", "c.x[0][0]", "0x41240000"),
         ("xmm0 upper", "c.x[0][1] | c.x[0][2] | c.x[0][3]", "0"), ("rax kept", "c.ax", DECOY)]),
    "double": (
        "f64 Half(f64)",
        "f64 w3_Half(f64 a) { PUT(bits64(a)); return a / 2; }",
        "c.x[0] = (V){0, 0x40080000, 7, 7};",
        [("a 3.0", "got[0]", "0x4008000000000000ull"), ("xmm0 1.5", "Q2(c.x[0])[0]", "0x3FF8000000000000ull")]),
    "more than 4": (
        "i64 ManyArgs(i32, f64, ptr, f32, i64, f32, f64, u8, ptr)",
        "u64 w3_ManyArgs(s32 a, f64 b, void *c, f32 d, u64 e, f32 f, f64 g, u8 h, void *i) {"
        " PUT(a); PUT(bits64(b)); PUT(c); PUT(bits32(d)); PUT(e); PUT(bits32(f)); PUT(bits64(g)); PUT(h); PUT(i);"
        " return 0x1122334455667788; }",
        # 0 rcx, 1 xmm1, 2 r8, 3 xmm3, then 4..8 at rsp+0x28, 0x30, 0x38, 0x40, 0x48;
        # a float on the stack is the low half of its slot
        "c.cx = 0xAAAAAAAA00000010ull; c.dx = " + DECOY + "; c.r9 = " + DECOY + "; c.x[0] = (V){1, 1, 1, 1}; c.x[2] = (V){2, 2, 2, 2};"
        " c.x[1] = (V){0, 0xC0000000, 0, 0}; c.r8 = 0x10040001000ull; c.x[3] = (V){0x40400000, 0, 0, 0};"
        " Q64(S + 0x08, " + DECOY + "); Q64(S + 0x10, " + DECOY + "); Q64(S + 0x18, " + DECOY + "); Q64(S + 0x20, " + DECOY + ");"
        " Q64(S + 0x28, 0x8000000000000001ull); Q64(S + 0x30, 0xEEEEEEEE3F800000ull); Q64(S + 0x38, 0x400C000000000000ull);"
        " Q64(S + 0x40, 0xFFFFFFFFFFFFFF07ull); Q64(S + 0x48, 0x10040002000ull); Q64(S + 0x50, " + DECOY + ");",
        [("a", "got[0]", "0x10"), ("b -2.0", "got[1]", "0xC000000000000000ull"), ("c", "got[2]", "0x10040001000ull"),
         ("d 3.0", "got[3]", "0x40400000"), ("e", "got[4]", "0x8000000000000001ull"), ("f 1.0", "got[5]", "0x3F800000"),
         ("g 3.5", "got[6]", "0x400C000000000000ull"), ("h", "got[7]", "7"), ("i", "got[8]", "0x10040002000ull"),
         ("rax", "c.ax", "0x1122334455667788ull"), ("n", "ngot", "9")]),
    "variadic": (
        "i32 VarArgs(ptr, i32, ...)",
        "s32 w3_VarArgs(void *fmt, s32 n, const u64 *va) { PUT(fmt); PUT(n); for (int k = 0; k < n; k++) PUT(va[k]); return n; }",
        # printf-like: the variadic double 2.5 is in r9 and xmm3 alike; the home space gets r8 and r9
        "c.cx = 0x5000; c.dx = 3; c.r8 = 0x11; c.r9 = 0x4004000000000000ull; c.x[3] = (V){0, 0x40040000, 0, 0};"
        " for (int k = 1; k <= 4; k++) Q64(S + 8 * k, " + DECOY + "); Q64(S + 0x28, 0x33);",
        [("fmt", "got[0]", "0x5000"), ("n", "got[1]", "3"), ("va[0]", "got[2]", "0x11"),
         ("va[1] 2.5", "got[3]", "0x4004000000000000ull"), ("va[2]", "got[4]", "0x33"),
         ("home rcx untouched", "P64(S + 8)", DECOY), ("home rdx untouched", "P64(S + 0x10)", DECOY),
         ("home r8", "P64(S + 0x18)", "0x11"), ("home r9", "P64(S + 0x20)", "0x4004000000000000ull"), ("rax", "c.ax", "3")]),
    "variadic after 5": (
        "void VarMany(ptr, i32, ptr, i32, ptr, ...)",
        "void w3_VarMany(void *a, s32 b, void *c, s32 d, void *e, const u64 *va) { PUT(a); PUT(b); PUT(c); PUT(d); PUT(e); PUT(va[0]); PUT(va[1]); }",
        "c.cx = 1; c.dx = 2; c.r8 = 3; c.r9 = 4; for (int k = 1; k <= 4; k++) Q64(S + 8 * k, " + DECOY + ");"
        " Q64(S + 0x28, 5); Q64(S + 0x30, 0x66); Q64(S + 0x38, 0x77); c.ax = " + DECOY + ";",
        [("a..e", "got[0] + got[1] * 10 + got[2] * 100 + got[3] * 1000 + got[4] * 10000", "54321"),
         ("va[0]", "got[5]", "0x66"), ("va[1]", "got[6]", "0x77"), ("home untouched", "P64(S + 0x20)", DECOY)]),
    "sret": (
        "sret Bounds(sret, ptr, f32)",
        "void w3_Bounds(void *out, void *p, f32 f) { PUT(out); PUT(p); PUT(bits32(f)); for (int k = 0; k < 6; k++) ((f32 *)out)[k] = f * k; }",
        # a 24-byte struct: the caller's buffer in rcx, so p is rdx and f is xmm2
        "c.cx = (u64)buf; c.dx = 0x7000; c.x[2] = (V){0x40800000, 0, 0, 0}; c.ax = " + DECOY + ";",
        [("out", "got[0]", "(u64)buf"), ("p", "got[1]", "0x7000"), ("f 4.0", "got[2]", "0x40800000"),
         ("filled", "P32((u64)buf + 20)", "0x41A00000"), ("rax = buffer", "c.ax", "(u64)buf")]),
    "sret method": (
        "sret Method(ptr, sret, u32)",
        "void w3_Method(void *self, void *out, u32 i) { PUT(self); PUT(out); PUT(i); Q32((u64)out, i * 2); }",
        # a C++ method: this in rcx, the buffer in rdx
        "c.cx = 0x8000; c.dx = (u64)buf; c.r8 = 0xFFFFFFFF00000009ull;",
        [("this", "got[0]", "0x8000"), ("out", "got[1]", "(u64)buf"), ("i", "got[2]", "9"),
         ("filled", "P32((u64)buf)", "18"), ("rax = buffer", "c.ax", "(u64)buf")]),
    "ordinal": (
        "u16 Ord(u16) @7",
        "u16 w3_Ord(u16 a) { PUT(a); return a + 1; }",
        "c.cx = 0x1FFFF;",
        [("a", "got[0]", "0xFFFF"), ("rax wraps", "c.ax", "0"),
         ("table by number", "find(\"test.dll\", \"#7\") == find(\"test.dll\", \"Ord\") ? 0 : find(\"test.dll\", \"#7\")->thunk == find(\"test.dll\", \"Ord\")->thunk", "1")]),
    "unimplemented": (
        "u32 Missing(u32)",
        None,
        "c.cx = 1;",
        [("red", "strcmp(red, \"unimplemented import Missing (test)\")", "0"), ("red rva", "red_rva", "0"),
         ("impl 0", "(u64)find(\"test.dll\", \"Missing\")->impl", "0"), ("rsp not popped", "c.sp - S", "0"),
         ("native not called", "ngot", "0")]),
}

HARNESS = r"""
#include "w3rt.h"
#include <setjmp.h>
#include <stdio.h>
#include <string.h>
static u64 got[16]; static int ngot;
#define PUT(v) (got[ngot++] = (u64)(v))
static jmp_buf back; static char red[256]; static u64 red_rva;
void w3_red(Ctx *c, u64 rva, const char *what) { snprintf(red, sizeof red, "%s", what); red_rva = rva; longjmp(back, 1); }
static u8 buf[64] __attribute__((aligned(16)));
static u64 stack_[512];
static int fails;
static const W3Import *find(const char *dll, const char *name) {
    for (u32 i = 0; i < w3_import_count; i++) if (!strcmp(w3_imports[i].dll, dll) && !strcmp(w3_imports[i].name, name)) return &w3_imports[i];
    return 0;
}
static void chk(const char *cs, const char *what, u64 got_, u64 want) {
    if (got_ != want) { printf("FAIL %s: %s: %#llx, expected %#llx\n", cs, what, got_, want); fails++; }
}
"""


def harness(cases: dict) -> str:
    out = [HARNESS]
    out += [native + "\n" for _, native, _, _ in cases.values() if native]
    out.append("int main(void) {\n")
    out.append("    for (u32 i = 1; i < w3_import_count; i++) if (strcmp(w3_imports[i - 1].dll, w3_imports[i].dll) > 0 || "
               "(!strcmp(w3_imports[i - 1].dll, w3_imports[i].dll) && strcmp(w3_imports[i - 1].name, w3_imports[i].name) >= 0)) "
               "{ printf(\"FAIL table order at %u\\n\", i); fails++; }\n")
    for cs, (sig, native, setup, checks) in cases.items():
        name = thunks.LINE.match(sig)[2]
        out.append(f"    {{  // {cs}\n        Ctx c; memset(&c, 0, sizeof c); memset(stack_, 0x5A, sizeof stack_); memset(buf, 0, sizeof buf);\n"
                   f"        ngot = 0; red[0] = 0; red_rva = 0;\n"
                   f"        u64 S = (u64)&stack_[256]; c.sp = S; Q64(S, {RET});\n        {setup}\n"
                   f"        const W3Import *e = find(\"test.dll\", \"{name}\");\n"
                   f"        if (!e) {{ printf(\"FAIL {cs}: not in the table\\n\"); fails++; }}\n"
                   f"        else if (!setjmp(back)) e->thunk(&c);\n")
        if native:
            out.append(f"        chk(\"{cs}\", \"rsp popped\", c.sp - S, 8);\n        chk(\"{cs}\", \"no red\", red[0], 0);\n")
        out += [f"        chk(\"{cs}\", \"{w}\", (u64)({a}), (u64)({e}));\n" for w, a, e in checks]
        out.append("    }\n")
    out.append(f"    printf(\"%d failed of {len(cases)} cases\\n\", fails);\n    return fails != 0;\n}}\n")
    return "".join(out)


def cc(*args) -> subprocess.CompletedProcess:
    return subprocess.run(["clang", *(f for f in W3_CFLAGS if f != "-w"), "-Wall", "-Werror", "-Wno-unused-function", f"-I{ROOT / 'runtime'}", *map(str, args)],
                          capture_output=True, text=True)


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--keep", type=Path, help="write the generated files here")
    ap.add_argument("--exe", type=Path, default=Path.home() / "w3-work/bin/w3-pc-5.02/bin/x64_dx12/witcher3.exe")
    a = ap.parse_args()
    fails = 0
    with tempfile.TemporaryDirectory() as t:
        tmp = a.keep or Path(t)
        tmp.mkdir(parents=True, exist_ok=True)

        # 1. the hand-counted cases
        sigs = thunks.parse("[test.dll]\n" + "".join(s + "\n" for s, *_ in CASES.values()))
        (tmp / "thunks.c").write_text(thunks.generate(sigs, src="test"))
        (tmp / "harness.c").write_text(harness(CASES))
        r = cc(tmp / "thunks.c", tmp / "harness.c", "-Wl,-U,_w3_Missing", "-o", tmp / "harness")
        if r.returncode:
            print("[RED] the test thunks do not compile:\n" + r.stderr[:4000])
            return 1
        r = subprocess.run([tmp / "harness"], capture_output=True, text=True)
        print(r.stdout, end="")
        fails += r.returncode != 0

        # 2. host/win32.sigs
        real = thunks.parse((ROOT / "host/win32.sigs").read_text())
        dynamic = sum(s.dynamic for s in real)
        print(f"host/win32.sigs: {len(real) - dynamic} imports and {dynamic} dynamic")
        thunks.write(ROOT / "host/win32.sigs", tmp / "win32_thunks.c")
        r = cc("-c", tmp / "win32_thunks.c", "-o", tmp / "win32_thunks.o")
        if r.returncode:
            print("[RED] thunks.c of host/win32.sigs does not compile:\n" + r.stderr[:4000])
            fails += 1
        else:
            print("thunks.c of host/win32.sigs compiles")

        # 3. thunks_c for the exe: all its imports, ordinals as "#n", the dynamic list, a dll found by name
        if a.exe.exists():
            # as recomp/generate.py: win32.sigs, then host/sigs/<sha256 of the exe>.sigs when there is one
            sigs, own = ROOT / "host/win32.sigs", ROOT / "host/sigs" / f"{hashlib.sha256(a.exe.read_bytes()).hexdigest()}.sigs"
            if own.exists():
                sigs = tmp / "sigs.txt"
                sigs.write_text((ROOT / "host/win32.sigs").read_text() + "\n" + own.read_text())
            dyn = thunks.dynamic_apis(sigs) + [("api-ms-win-core-synch-l1-2-0.dll", "SleepConditionVariableCS")]
            try:
                text = thunks.thunks_c(a.exe, sigs, dyn)
            except ValueError as e:
                print("[RED]", e)
                return 1
            rows = re.findall(r'^    \{"([^"]+)", "([^"]+)"', text, re.M)
            n_exe, n_ord = len(thunks.exe_imports(a.exe)), sum(isinstance(n, int) for _, n in thunks.exe_imports(a.exe))
            both = len(set(dyn) & set(thunks.exe_imports(a.exe)))  # an API that is an import too has one row (XInputGetCapabilities in 5.02)
            want = n_exe + n_ord + len(dyn) - both
            print(f"thunks_c: {len(rows)} rows for {n_exe} imports ({n_ord} by ordinal) and {len(dyn)} dynamic ({both} of them imports), expected {want}")
            fails += len(rows) != want or ("ws2_32.dll", "#9") not in rows or ("api-ms-win-core-synch-l1-2-0.dll", "SleepConditionVariableCS") not in rows
            # the survey writes dlls without ".dll" and the Galaxy imports as redgalaxy::api::<name>
            imports = thunks.exe_imports(a.exe)
            names = {(s.dll, s.ordinal): s.name for s in thunks.parse(sigs.read_text()) if s.ordinal is not None}
            have = {(d.removesuffix(".dll"), re.sub(r"^\?(\w+)@api@redgalaxy@@.*", r"redgalaxy::api::\1", names.get((d, n), str(n))))
                    for d, n in imports if d != "physx3common_x64.dll"}
            (tmp / "exe_thunks.c").write_text(text)
            r = cc("-c", tmp / "exe_thunks.c", "-o", tmp / "exe_thunks.o")
            print("thunks_c output compiles" if not r.returncode else "[RED] thunks_c output does not compile:\n" + r.stderr[:4000])
            fails += r.returncode != 0
            # with the DLL recompiled too: its own imports get rows, what the exe imports from it none
            if (dll := a.exe.parent / "PhysX3Common_x64.dll").exists():
                both = tmp / "both.txt"
                own = ROOT / "host/sigs" / f"{hashlib.sha256(dll.read_bytes()).hexdigest()}.sigs"
                both.write_text(sigs.read_text() + "\n" + own.read_text())
                rows = set(re.findall(r'^    \{"([^"]+)", "([^"]+)"', thunks.thunks_c(a.exe, both, dyn, [dll]), re.M))
                good = not any(d == "physx3common_x64.dll" for d, _ in rows) and {("kernel32.dll", "IsThreadAFiber"), ("ws2_32.dll", "#52")} <= rows
                print(f"{'' if good else '[RED] '}thunks_c with PhysX3Common_x64.dll: {len(rows)} rows, none for its exports")
                fails += not good
        else:
            print(f"[RED] skipped thunks_c: no {a.exe}")
    print("ok" if not fails else "[RED] failed")
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main())
