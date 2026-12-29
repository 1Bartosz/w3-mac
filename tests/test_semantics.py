#!/usr/bin/env python3
"""Checks recomp/semantics.py: every instruction form of W3 PC 4.04 and 5.01 against two x86 emulators.

tests/recomp/forms.txt lists the forms (no code of the game). Each is assembled, lifted to C on its
own and run natively on random and edge-case registers, flags and memory. The same vectors go
through the original machine code under Rosetta, and the forms without AVX also through Unicorn.
Compared: all registers, the flags the x86 manual defines, and memory. In some runs the memory
operand is the last thing on its page and the next page is closed: reading more than x86 does stops.

  --break N   negative control: damages the lifted C of N random forms, one operator each, and
              reports how many of them the vectors notice

Usage: uv run tests/test_semantics.py [--runs 96] [--seed 1] [--only TEXT] [--no-unicorn] [--break N]
Needs Xcode's clang and Rosetta.
"""
# /// script
# requires-python = ">=3.11"
# dependencies = ["capstone>=5", "numpy", "pyelftools", "unicorn"]
# ///
from __future__ import annotations

import argparse
import io
import random
import re
import struct
import subprocess
import sys
import tempfile
from pathlib import Path

import capstone
import numpy as np
from elftools.elf.elffile import ELFFile

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / "recomp"))
from build import W3_CFLAGS as CFLAGS  # noqa: E402
from lifter import Lifter  # noqa: E402
from semantics import operands  # noqa: E402

MEM, MEM_SIZE = 0x10080000000, 0x10000  # tests/recomp/case.h
GPR = "ax cx dx bx sp bp si di r8 r9 r10 r11 r12 r13 r14 r15".split()
CASE = np.dtype([("test", "<u4"), ("error", "<u4"), ("at", "<u4"), ("pad", "<u4"), ("gpr", "<u8", 16), ("x", "<u4", (16, 4)), ("y", "<u4", (16, 4)),
                 ("rip", "<u8"), ("teb", "<u8"), ("flags", "u1", 5), ("pad1", "u1", 3), ("mxcsr", "<u4"), ("pad2", "<u4"),
                 ("st", "<u8", 8), ("top", "<u4"), ("pad3", "u1", 12), ("mem", "u1", 512)])
FLAGS = "cpzso"  # the order in Ctx
# Newton-Raphson seeds: the manual allows 1.5 * 2^-12 of relative error, every CPU has its own bits
APPROXIMATE = re.compile(r"v?r(cp|sqrt)")


def undefined(m: str, o: str, case) -> str:
    """Flags the manual leaves undefined."""
    m = m.removeprefix("lock ")
    if m in ("mul", "imul"):
        return "zsp"
    if m in ("div", "idiv"):
        return "czsop"
    if m in ("bt", "bts", "btr", "btc"):
        return "osp"
    if m in ("bsf", "bsr"):
        return "cosp"
    if m == "andn":
        return "p"
    if m in ("tzcnt", "lzcnt"):
        return "osp"
    if m in ("shl", "shr", "sar", "rol", "ror"):
        ops = operands(o)
        n = (ops[1].value if ops[1].kind == "i" else int(case["gpr"][1])) & (63 if ops[0].w == 64 else 31)
        return "" if n <= 1 else "co" if n >= ops[0].w else "o"
    return ""


def wide_count(o: str, case) -> bool:
    """A count of vpsllvq or vpsrlvq (a register) with bits above 31 and a low dword under 64."""
    n = int(o.split(", ")[2].removeprefix("xmm"))
    q = case["x"][n].copy().view("<u8")
    return bool(((q >> 32 != 0) & (q & 0xFFFFFFFF < 64)).any())


def dispute(oracle: str, m: str, o: str, case, ours, other, why: str) -> str:
    """Places where the oracles disagree with each other, and why ours is kept."""
    if oracle == "Rosetta" and m == "lock cmpxchg" and re.match("[cpso]f", why):
        return "cmpxchg: Rosetta sets CF, PF, SF and OF as for memory - rax; the manual and Unicorn say rax - memory"
    if oracle == "Rosetta" and re.match(r"v?(min|max)[sp]", m) and int(case["mxcsr"]) & 0x40:
        return "min and max with DAZ: Rosetta returns a denormal operand as zero, Unicorn and ours unchanged; a real x86 must decide"
    if oracle == "Rosetta" and m in ("ptest", "vptest") and re.match("[pso]f", why):
        return "ptest: Rosetta leaves PF, SF and OF as they were; the manual and Unicorn clear them"
    if oracle == "Rosetta" and m in ("vpsllvq", "vpsrlvq") and wide_count(o, case):
        return "vpsllvq and vpsrlvq: Rosetta takes only the low 32 bits of each count, so 1<<32 shifts by 0; the manual: a count past 63 gives 0"
    if oracle == "Unicorn" and m == "pcmpestri" and int(o.split(", ")[2], 0) & 0xC == 0xC and re.match("[cz]f|rcx", why):
        return "pcmpestri, equal ordered: a needle that runs past the end of the haystack matches there (the manual, Rosetta, ours); Unicorn misses it"
    if oracle == "Unicorn" and int(case["mxcsr"]) & 0x8000:
        return "FTZ: Unicorn keeps some denormal results, Rosetta and ours do not"
    if oracle == "Unicorn" and m == "cvtps2pd" and why == "stopped: ours 0, oracle 1006":
        return "cvtps2pd at the end of a page: Unicorn reads 16 bytes; the manual says 8, as Rosetta and ours"
    if oracle == "Unicorn" and APPROXIMATE.match(m):
        return "rcpps and rsqrtps of denormals: the manual says they count as zero; Rosetta and ours do that, Unicorn does not"
    if oracle == "Unicorn" and m in ("bsf", "bsr") and ours["flags"][2]:
        return "bsf and bsr of zero: the target is undefined; Unicorn clears bits 63-32, Rosetta and ours leave it"
    return ""


def assemble(lines: list[str]) -> list[bytes]:
    lines = [x.replace("xmmword", "qword") if x.startswith("comisd") else x for x in lines]  # capstone's slip
    src = ".intel_syntax noprefix\n.text\n" + "".join(f".p2align 5\n{x}\n" for x in lines) + ".p2align 5\n"
    with tempfile.NamedTemporaryFile(suffix=".o") as f:
        subprocess.run(["clang", "-target", "x86_64-linux-gnu", "-c", "-x", "assembler", "-", "-o", f.name], input=src, text=True, check=True)
        code = ELFFile(io.BytesIO(Path(f.name).read_bytes())).get_section_by_name(".text").data()
    cs = capstone.Cs(capstone.CS_ARCH_X86, capstone.CS_MODE_64)
    out = []
    for i in range(len(lines)):
        _, n, _, _ = next(cs.disasm_lite(code[32 * i:32 * i + 16], 0))
        out.append(code[32 * i:32 * i + n])
    return out


def vectors(forms, runs: int, seed: int) -> np.ndarray:
    r = np.random.default_rng(seed)
    n = len(forms) * runs
    c = np.zeros(n, CASE)
    c["test"] = np.repeat(np.arange(len(forms)), runs)
    edge = np.array([0, 1, 2, 3, 7, 31, 32, 63, 64, 0x7F, 0x80, 0xFF, 0x7FFF, 0x8000, 0xFFFF, 0x7FFFFFFF, 0x80000000, 0xFFFFFFFF,
                     1 << 32, (1 << 63) - 1, 1 << 63, (1 << 64) - 1, (1 << 64) - 2], np.uint64)

    def ints(shape):
        v = r.integers(0, 1 << 64, shape, np.uint64, endpoint=False)
        v = np.where(r.random(shape) < .3, v >> r.integers(0, 64, shape, np.uint64), v)
        return np.where(r.random(shape) < .3, r.choice(edge, shape), v)

    special = np.array([0.0, -0.0, 1.0, -1.0, .5, 1.5, 2.5, -2.5, np.inf, -np.inf, np.nan, 1e-40, -1e-40, 3e38, 2147483648.0, -2147483648.0,
                        2147483520.0, 4294967296.0, 9.3e18, 1.17549435e-38], np.float64)

    def lanes(shape):  # shape of 128-bit values, as four dwords
        out = ints((*shape, 2)).view("<u4")
        with np.errstate(all="ignore"):
            f = np.where(r.random((*shape, 4)) < .25, r.choice(special, (*shape, 4)), r.normal(0, 1, (*shape, 4)) * 10.0 ** r.integers(-3, 6, (*shape, 4)))
            g = f[..., :2].astype("<f8").view("<u4")
            f = f.astype("<f4").view("<u4")
        kind = r.random((*shape, 1))
        return np.where(kind < .25, out, np.where(kind < .7, f, g))

    c["gpr"], c["x"], c["y"] = ints((n, 16)), lanes((n, 16)), lanes((n, 16))
    c["mem"] = lanes((n, 32)).reshape(n, -1).copy().view("u1")
    c["gpr"][:, 4], c["gpr"][:, 14], c["gpr"][:, 15] = MEM + 0x180, MEM + 0x80, r.integers(0, 4, n) * 16
    c["flags"] = r.integers(0, 2, (n, 5))
    c["mxcsr"] = r.choice(np.array([0x1F80] * 10 + [0x9FC0, 0x9F80, 0x1FC0, 0x3F80, 0x5F80, 0x7F80], np.uint32), n)
    same = r.random((n, 16, 4)) < .3  # equal elements, for comparisons
    c["x"], c["y"] = (np.where(same & (r.random((n, 16, 1)) < .5), c[v][:, r.permutation(16)], c[v]) for v in "xy")
    equal = np.arange(n) % 8 == 7  # in every eighth run all vectors and memory hold one value, so comparisons see equality
    c["x"][equal] = c["x"][equal][:, :1]
    c["mem"][equal] = np.tile(c["x"][equal][:, 0].copy().view("u1"), 32)
    for i, (m, o) in enumerate(forms):
        s = slice(i * runs, (i + 1) * runs)
        g = c["gpr"][s]
        if k := re.search(r"r15\*([248])", o):  # the index keeps the address inside the 512 bytes of memory: 0-48 bytes
            g[:, 15] = g[:, 15] // int(k[1])
        if "lock" not in m and m != "xchg" and "mxcsr" not in m and not (re.search("[xy]mmword", o) and not re.search("mov[du][uq]|mov[ud]p|^v[^m]|ntdq$", m)) \
                and "[rsi" not in o and "ntdq" not in m and not re.match("vmov[ad]", m) and not m.startswith(("div", "idiv", "pcmpeq", "vpcmpeq", "cmp")):
            g[: runs // 4, 14] += r.integers(1, 16, runs // 4, np.uint64)  # operands across a 16-byte boundary
        if m.startswith("rep"):
            g[:, 1], g[:, 6], g[:, 7] = r.integers(0, 9, runs), MEM + 0x40, MEM + r.choice([0x48, 0x41, 0xA0], runs)
            if m.startswith("rep movs"):  # overlaps, including dest above source, which a forward copy replicates
                es = {"rep movsb": 1, "rep movsw": 2, "rep movsd": 4, "rep movsq": 8}[m]
                layouts = ((0x80, 0x80 + es, 8), (0x80, 0x81, 6), (0x80 + es, 0x80, 8), (0x80, 0x80, 4),
                           (0x40, 0xC0, 8), (0xC0, 0x40, 8), (0x80, 0x90, 0), (0x80, 0x80 + 4 * es, 4),
                           (0x80, 0x81, 12), (0xA0, 0xA0 + 2 * es, 10), (0x80, 0x80 + es, 1), (0x60, 0x60 + es, 16))
                for k, (src, dst, count) in enumerate(layouts[:runs]):
                    g[k, 1], g[k, 6], g[k, 7] = count, MEM + src, MEM + dst
                    c["mem"][s][k] = np.arange(512, dtype=np.uint8)
            elif m.startswith("rep stos"):
                for k, count in enumerate((1, 2, 7, 16, 24, 0)[:runs]):
                    g[k, 1], g[k, 7] = count, MEM + 0x80
            if m[:4] == "repe" and "cmps" in m:  # equal strings with one difference somewhere
                c["mem"][s][:, 0xA0:0x140] = c["mem"][s][:, 0x40:0xE0]
                c["mem"][s][np.arange(runs), 0xA0 + r.integers(0, 16, runs)] ^= r.choice(np.array([1, 0x80], np.uint8), runs)
                g[:, 7] = MEM + 0xA0
            elif "scas" in m:
                g[:, 0] = np.where(r.random(runs) < .7, 0, g[:, 0])
                c["mem"][s][:, 0x40:0x100] *= r.integers(0, 2, (runs, 0xC0), np.uint8)
        elif m == "lea":
            g[:, 15] = ints((runs,))
        elif m in ("bt", "bts", "btr", "btc") and operands(o)[0].kind == "m" and operands(o)[1].kind == "r":
            src = operands(o)[1]   # a bit string: the index, signed, within the 512 bytes of memory
            k = r.integers(-0x300, 0x500, runs)
            k = np.where(r.random(runs) < .3, r.integers(-40, 72, runs), k)
            high = g[:, GPR.index(src.reg)] & ~np.uint64((1 << src.w) - 1) if src.w < 32 else np.uint64(0)
            g[:, GPR.index(src.reg)] = high | (k.astype(np.int64).view(np.uint64) & np.uint64((1 << src.w) - 1))
        elif m.endswith("ldmxcsr"):
            c["mem"][s][:, 0xA0:0x100] = np.frombuffer(r.choice(c["mxcsr"], (runs, 24)).astype("<u4").tobytes(), "u1").reshape(runs, -1)
        elif m in ("cmp", "sub", "sbb", "add", "adc") and operands(o)[1].kind == "i":
            d, v = operands(o)
            top = 1 << d.w - 1
            for k in range(0, runs, 3):  # around the immediate and where the sign overflows
                x = (int(r.choice([1, -1])) * v.value + [0, 0, 1, -1, top, top - 1][k // 3 % 6]) & 2 * top - 1
                if d.kind == "m":
                    q = 0x80 + 0x20 + int(g[k, 14]) - MEM - 0x80 + int(g[k, 15])
                    c["mem"][s][k, q:q + d.w // 8] = np.frombuffer(x.to_bytes(d.w // 8, "little"), "u1")
                else:
                    g[k, GPR.index(d.reg)] = np.uint64(x << 8 if d.high else x)
        elif m.startswith(("pcmpeq", "vpcmpeq", "cmpeq")) and "ptr" in o:  # memory like a register in places
            reg = int(re.findall(r"[xy]mm(\d+)", o)[-1])
            for part, at in (("x", 0xA0), ("y", 0xB0)):
                for k in range(0, runs, 2):
                    e = int(r.integers(0, 2)) * 8
                    q = at + int(g[k, 15])
                    c["mem"][s][k, q + e:q + e + 8] = np.frombuffer(c[part][s][k, reg].tobytes(), "u1")[e:e + 8]
        elif "[rsi" in o:
            g[:, 6] = MEM + 0x80
        elif m in ("div", "idiv"):
            d = operands(o)[0]
            if d.kind == "m":
                v = c["mem"][s].reshape(runs, -1)
                at = (0xA0 + g[:, 15]).astype(int)
                for k in range(runs):  # any divisor that is not zero
                    v[k, at[k]] |= 1
                div = np.array([int.from_bytes(v[k, at[k]:at[k] + d.w // 8].tobytes(), "little") for k in range(runs)], object)
            else:
                g[:, GPR.index(d.reg)] |= np.uint64(1)
                div = np.array([int(x) & (1 << d.w) - 1 for x in g[:, GPR.index(d.reg)]], object)
            for k in range(runs):
                if d.reg == "dx":
                    continue
                if m == "div":
                    g[k, 2] = random.Random(int(g[k, 2])).randrange(div[k])
                else:
                    g[k, 2] = np.uint64((1 << 64) - 1 if int(g[k, 0]) >> (d.w - 1) & 1 else 0)
        elif m == "lock cmpxchg" and len(g):
            w = operands(o)[0].w
            for k in range(0, runs, 2):  # every other time the comparison succeeds
                at = 0xA0 + int(g[k, 15])
                g[k, 0] = int.from_bytes(c["mem"][s][k, at:at + w // 8].tobytes(), "little")
        if m != "lea" and not m.startswith("bt") and (k := re.search(r"\[r14 \+ r15(?:\*(\d))? \+ (0x[0-9a-f]+)\]", o)):
            w = next(x.w for x in operands(o) if x.kind == "m") // 8
            for j in range(9, min(runs, 60), 24):  # the operand ends with the memory
                c["at"][s][j] = MEM_SIZE - (int(g[j, 14]) - MEM + int(g[j, 15]) * int(k[1] or 1) + int(k[2], 0) + w)
                g[j, 14] += np.uint64(c["at"][s][j])
    return c


def unicorn_run(code: list[bytes], cases: np.ndarray) -> np.ndarray:
    from unicorn import UC_ARCH_X86, UC_MODE_64, Uc, UcError
    from unicorn import x86_const as X
    uc = Uc(UC_ARCH_X86, UC_MODE_64)
    uc.mem_map(MEM, MEM_SIZE)
    uc.mem_map(0x400000, (len(code) * 64 + 0xFFF) & -0x1000)
    for i, b in enumerate(code):
        uc.mem_write(0x400000 + 64 * i, b)
    regs = [getattr(X, "UC_X86_REG_R" + g.upper().lstrip("R")) for g in GPR]
    xs = [X.UC_X86_REG_XMM0 + i for i in range(16)]
    out = cases.copy()
    for k in range(len(cases)):
        c, i = out[k], int(cases["test"][k])
        at, used = MEM + int(c["at"]), min(512, MEM_SIZE - int(c["at"]))
        uc.mem_write(at, c["mem"][:used].tobytes())
        for a, v in zip(regs, c["gpr"]):
            uc.reg_write(a, int(v))
        for a, v in zip(xs, c["x"]):
            uc.reg_write(a, int.from_bytes(v.tobytes(), "little"))
        f = c["flags"]
        uc.reg_write(X.UC_X86_REG_EFLAGS, 2 | int(f[0]) | int(f[1]) << 2 | int(f[2]) << 6 | int(f[3]) << 7 | int(f[4]) << 11)
        uc.reg_write(X.UC_X86_REG_MXCSR, int(c["mxcsr"]))
        start = 0x400000 + 64 * i
        try:
            uc.emu_start(start, start + len(code[i]), count=100)
        except UcError as e:
            c["error"] = 1000 + e.errno
            continue
        c["gpr"] = [uc.reg_read(a) for a in regs]
        for a in range(16):
            c["x"][a] = np.frombuffer(uc.reg_read(xs[a]).to_bytes(16, "little"), "<u4")
        c["mxcsr"] = uc.reg_read(X.UC_X86_REG_MXCSR)
        e = uc.reg_read(X.UC_X86_REG_EFLAGS)
        c["flags"] = [e & 1, e >> 2 & 1, e >> 6 & 1, e >> 7 & 1, e >> 11 & 1]
        c["mem"][:used] = np.frombuffer(bytes(uc.mem_read(at, used)), "u1")
    return out


def nan(v: np.ndarray, w: int) -> np.ndarray:
    return np.isnan(v.view(f"<f{w // 8}"))


def compare(form, ours, other) -> tuple[str, bool]:
    """("" or what differs, do NaNs differ in sign or payload)"""
    m, o = form
    if m in ("div", "idiv") and ours["error"] == 99 and other["error"] in (8, 1021):
        return "", False  # both raise a divide error
    if ours["error"] or other["error"]:
        return f"stopped: ours {ours['error']}, oracle {other['error']}", False
    skip = undefined(m, o, other)
    for i, f in enumerate(FLAGS):
        if f not in skip and ours["flags"][i] != other["flags"][i]:
            return f"{f}f {ours['flags'][i]}, oracle {other['flags'][i]}", False
    if (ours["gpr"] != other["gpr"]).any():
        i = int(np.argmax(ours["gpr"] != other["gpr"]))
        return f"r{GPR[i]} {int(ours['gpr'][i]):#x}, oracle {int(other['gpr'][i]):#x}", False
    if (int(ours["mxcsr"]) ^ int(other["mxcsr"])) & 0xFFC0:
        return f"mxcsr {int(ours['mxcsr']):#x}, oracle {int(other['mxcsr']):#x}", False
    odd = False
    for part in ("x", "y", "mem"):
        a, b = (np.ascontiguousarray(v[part]).reshape(-1).copy() for v in (ours, other))
        if (a == b).all():
            continue
        w = 64 if re.search(r"pd$|sd$|2sd|2pd|sd2", m) and m not in ("cvtsd2ss", "cvtpd2ps", "vcvtsd2ss") else 32
        a, b = a.view(f"<u{w // 8}"), b.view(f"<u{w // 8}")
        diff = a != b
        both = nan(a, w) & nan(b, w)
        odd |= bool((diff & both).any())
        diff &= ~both
        if diff.any() and APPROXIMATE.match(m):
            x, y = a.view("<f4")[diff].astype(float), b.view("<f4")[diff].astype(float)
            with np.errstate(all="ignore"):
                if (np.abs(x - y) <= 1.5 * 2 ** -12 * np.abs(y) * 1.001).all():
                    continue
        if diff.any():
            i = int(np.argmax(diff))
            return f"{part}[{i}] {int(a[i]):#x}, oracle {int(b[i]):#x}", odd
    return "", odd


def build(tmp: Path, name: str, bodies: list[str], header: Path | None = None) -> Path:
    src = tmp / f"{name}.c"
    src.write_text(f'#include "{header or ROOT / "runtime/ctx.h"}"\n' + "".join(bodies)
                   + "Fn*const w3_tests[]={" + ",".join(f"t{i}" for i in range(len(bodies))) + "};\n")
    exe = tmp / name
    subprocess.run(["clang", *CFLAGS, str(src), str(ROOT / "tests/recomp/run_arm.c"), str(ROOT / "runtime/float.c"),
                    str(ROOT / "runtime/unaligned.c"), "-o", str(exe)], check=True)
    return exe


def always_memmove(tmp: Path) -> Path:
    """Negative control: a copy of ctx.h whose REP_MOVS always uses memmove, including upward overlaps."""
    text = (ROOT / "runtime/ctx.h").read_text()
    start, end = text.index("#define REP_MOVS(w)"), text.index("// ---- scalar and packed floating point")
    repl = (
        "#define REP_MOVS(w) { \\\n"
        "    u64 n_ = G(cx), b_ = n_ * ((w) / 8); \\\n"
        "    FENCE(); \\\n"
        "    if (n_) memmove((void *)G(di), (const void *)G(si), (size_t)b_); \\\n"
        "    G(si) += b_; G(di) += b_; G(cx) = 0; \\\n"
        "    FENCE(); \\\n"
        "}\n\n"
    )
    path = tmp / "ctx_always.h"
    path.write_text(text[:start] + repl + text[end:])
    return path


def run(tmp: Path, cmd: list, cases: np.ndarray) -> np.ndarray:
    (tmp / "in").write_bytes(struct.pack("<I", len(cases)) + cases.tobytes())
    subprocess.run([*map(str, cmd), str(tmp / "in"), str(tmp / "out")], check=True)
    return np.fromfile(tmp / "out", CASE)


def machine_code(tmp: Path, body: str) -> str | None:
    """Assembly of one lifted form, None if it does not compile."""
    p = tmp / "one.c"
    p.write_text(f'#include "{ROOT}/runtime/ctx.h"\n{body}')
    x = subprocess.run(["clang", *CFLAGS, "-S", str(p), "-o", "-"], capture_output=True, text=True)
    return None if x.returncode else x.stdout


def damage(c: str, r: random.Random) -> str | None:
    """One operator of the generated C replaced by another."""
    head, body = c.split("\n", 1)
    swaps = [("+", "-"), ("-", "+"), ("&", "|"), ("|", "&"), (">>", "<<"), ("<<", ">>"), ("==", "!="), ("<", "<="), ("*", "+"), ("32", "16"), ("[0]", "[1]")]
    spots = [(m.start(), a, b) for a, b in swaps for m in re.finditer(r"(?<![<>=&|+\-])" + re.escape(a) + r"(?![<>=&|+\-])", body)
             if "c->rip" not in body[body.rfind(";", 0, m.start()) + 1:m.start()]]
    if not spots:
        return None
    at, a, b = r.choice(spots)
    return head + "\n" + body[:at] + b + body[at + len(a):]


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--runs", type=int, default=96)
    ap.add_argument("--seed", type=int, default=1)
    ap.add_argument("--only", default="")
    ap.add_argument("--no-unicorn", action="store_true")
    ap.add_argument("--break", dest="damage", type=int, default=0)
    a = ap.parse_args()
    lines = [x for x in (ROOT / "tests/recomp/forms.txt").read_text().splitlines() if x[0] != "#" and a.only in x]
    code = assemble(lines)
    cs = capstone.Cs(capstone.CS_ARCH_X86, capstone.CS_MODE_64)
    forms, bodies = [], []
    lifter = Lifter(None, set(), {})
    for i, b in enumerate(code):
        ins = list(cs.disasm_lite(b, 0x1000))
        forms.append((ins[0][2], ins[0][3]))
        bodies.append(lifter.block(f"t{i}", ins))
    for what, n in lifter.red.items():
        print(f"[RED] not lifted: {what} ({n})")
    cases = vectors(forms, a.runs, a.seed)
    with tempfile.TemporaryDirectory() as t:
        tmp = Path(t)
        x86 = tmp / "run_x86"
        subprocess.run(["clang", "-arch", "x86_64", "-O1", "-w", str(ROOT / "tests/recomp/run_x86.c"), "-o", str(x86)], check=True)
        (tmp / "code").write_bytes(struct.pack("<I", len(code)) + b"".join(struct.pack("<I", len(b)) + b for b in code))
        rosetta = run(tmp, [x86, tmp / "code"], cases)
        if a.damage:
            r = random.Random(a.seed)
            picked = [i for i in r.sample(range(len(forms)), len(forms)) if not APPROXIMATE.match(forms[i][0])]
            changed = {}
            for i in picked:
                if len(changed) == a.damage:
                    break
                if d := damage(bodies[i], r):
                    changed[i] = d
            seen, missed = 0, []
            # drop what does not compile, and what compiles to the same code: that is no damage
            good, same = {}, 0
            for i, d in changed.items():
                if (code_now := machine_code(tmp, d)) is None:
                    continue
                if code_now == machine_code(tmp, bodies[i]):
                    same += 1
                else:
                    good[i] = d
            ours = run(tmp, [build(tmp, "broken", [good.get(i, b) for i, b in enumerate(bodies)])], cases)
            for i in good:
                s = range(i * a.runs, (i + 1) * a.runs)
                hit = any(compare(forms[i], ours[k], rosetta[k])[0] for k in s)
                seen += hit
                if not hit:
                    missed.append((lines[i], next(x for x, y in zip(good[i].split("\n"), bodies[i].split("\n")) if x != y)[:200]))
            print(f"{seen} of {len(good)} damaged forms noticed; {same} more changes left the machine code as it was")
            for x in missed:
                print("  missed:", *x, sep="  ")
            return 0
        ours = run(tmp, [build(tmp, "ours", bodies)], cases)
        wrong_overlap = 0
        movs = [i for i, f in enumerate(forms) if f[0].startswith("rep movs")]
        if movs:
            wrong = run(tmp, [build(tmp, "wrong", bodies, always_memmove(tmp))], cases)
            for i in movs:
                for k in range(i * a.runs, (i + 1) * a.runs):
                    if compare(forms[i], wrong[k], rosetta[k])[0]:
                        wrong_overlap += 1
    bad, nans = 0, 0
    plain = [i for i, f in enumerate(forms) if f[0][0] != "v" and f[0] != "pause"]
    oracles = [("Rosetta", rosetta, range(len(cases)))]
    if not a.no_unicorn:
        few = [k for i in plain for k in range(i * a.runs, i * a.runs + min(a.runs, 24))]
        got = np.zeros(len(cases), CASE)
        got[few] = unicorn_run(code, cases[few])
        oracles.append(("Unicorn", got, few))
    for name, other, which in oracles:
        failed: dict[int, list] = {}
        odd, disputed = set(), {}
        for k in which:
            i = k // a.runs
            if ours[k].tobytes() == other[k].tobytes():
                continue
            why, o = compare(forms[i], ours[k], other[k])
            if o:
                odd.add(i)
            if why and (known := dispute(name, *forms[i], cases[k], ours[k], other[k], why)):
                disputed[known] = disputed.get(known, 0) + 1
            elif why:
                failed.setdefault(i, []).append((k, why))
        tested = len({k // a.runs for k in which})
        for i, f in failed.items():
            print(f"[RED] {name}: {lines[i]}: {len(f)} runs differ, first (mxcsr {cases[f[0][0]]['mxcsr']:#x}): {f[0][1]}")
        print(f"{'PASS' if not failed else 'FAIL'} {name}: {tested - len(failed)} of {tested} forms, {len(which):,} runs; "
              f"{len(odd)} forms where only the sign or payload of a NaN differs")
        for d, n in disputed.items():
            print(f"     {n} runs not counted: {d}")
        bad += name == "Rosetta" and len(failed)
    if movs:
        print(f"{'PASS' if wrong_overlap else 'FAIL'} wrong memmove for upward overlaps: {wrong_overlap} runs differ from Rosetta")
        bad += not wrong_overlap
    return 1 if bad or lifter.red else 0


if __name__ == "__main__":
    sys.exit(main())
