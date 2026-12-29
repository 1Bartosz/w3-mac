#!/usr/bin/env python3
"""List every instruction form an image uses, as one assembler line each: the input of tests/test_semantics.py.

A form is the mnemonic with the kind and width of its operands, whether two register operands are the
same, and for instructions whose immediate selects the operation, its value. Memory operands are
rewritten to one address, so the list holds no code of the image.

Usage: uv run recomp/forms.py <exe> --bodies <bodies.tsv> --out tests/recomp/forms.txt
The tool writes the forms of one exe; the list in the repository joins those of 4.04 and 5.01, so add to it, do not replace it.
"""
# /// script
# requires-python = ">=3.11"
# dependencies = ["capstone>=5", "pefile"]
# ///
from __future__ import annotations

import argparse
import collections
import re
import sys
from pathlib import Path

import capstone

sys.path[:0] = [str(Path(__file__).parent), str(Path(__file__).parent.parent / "tools")]
from pe import Image  # noqa: E402
from semantics import Unknown, condition_of, operands  # noqa: E402

SELECTS = re.compile(r"v?(p?shuf|pshufb|perm|pblend|insert|extract|pinsr|pextr|round|pcmpistri|psr|psl|psra|psll)|s[ha][lr]$|ro[lr]$|rcr|bt")
FLOW = {"call", "ret", "repz ret", "int3", "int", "cpuid", "xgetbv", "rdsspq", "fnclex", "fldcw"}
X87 = {"fld", "fstp", "fprem", "fnstsw", "fnstcw"}


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("image", type=Path)
    ap.add_argument("--bodies", type=Path, required=True)
    ap.add_argument("--out", type=Path, required=True)
    a = ap.parse_args()
    img = Image.open(a.image)
    cs = capstone.Cs(capstone.CS_ARCH_X86, capstone.CS_MODE_64)
    text = collections.Counter()
    for line in a.bodies.read_text().splitlines()[1:]:
        _, s, e = (int(x, 16) for x in line.split("\t")[:3])
        for _, _, m, o in cs.disasm_lite(img.read(s, e - s), s):
            if m[0] != "j" and m not in FLOW and m not in X87:
                text[m, o] += 1
    forms: dict[tuple, collections.Counter] = collections.defaultdict(collections.Counter)
    for (m, o), n in text.items():
        if m.startswith("rep"):
            forms[m, o][o] += n
            continue
        ops = operands(o)
        key, out = [m], []
        for p, t in zip(ops, o.split(", ") if o else []):
            if p.kind == "m":
                if p.seg or m == "movabs":
                    break
                shape = (bool(p.base), bool(p.index), p.scale, p.addr32) if m == "lea" else ()
                key.append(("m", p.w, shape))
                regs = ("e", "d") if p.addr32 else ("r", "")
                at = f"r14{regs[1]}" + (f" + r15{regs[1]}*{p.scale}" if not shape or shape[1] else "") + " + 0x20"
                if any(x.high for x in ops):  # ah and the like cannot be encoded together with r8-r15
                    at = "rsi + 0x20"
                out.append((t.split("[")[0] + "[" + at + "]") if not shape or shape[0] else f"[r15{regs[1]}*{p.scale} + 0x20]")
            elif p.kind == "i":
                key.append(("i", p.value if SELECTS.match(m) else p.value < 0 or p.value > 1 << (p.w or 31)))
                out.append(t)
            else:
                key.append((p.kind, p.w, p.high, p.reg == "cx" and m[:2] in ("sh", "sa", "ro")))
                out.append(t)
        else:
            regs = [p for p in ops if p.kind != "m" and p.kind != "i"]
            if any(p.reg in ("r14", "r15", "sp") for p in regs):
                forms[tuple(key)]  # only if nothing better turns up
                continue
            key.append(tuple(i for i in range(1, len(regs)) if regs[i].same(regs[0])))
            forms[tuple(key)][", ".join(out)] += n
    lines = sorted({f"{k[0]} {c.most_common(1)[0][0]}".strip() for k, c in forms.items() if c})
    a.out.write_text(f"# Instruction forms of {a.image.name}, made by recomp/forms.py\n" + "\n".join(lines) + "\n")
    missing = [k for k, c in forms.items() if not c and not any(x[:len(k)] == k and forms[x] for x in forms if len(x) > len(k))]
    print(f"{len(text):,} different instructions, {len(lines):,} forms, {len(missing)} without an example: {missing[:10]}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
