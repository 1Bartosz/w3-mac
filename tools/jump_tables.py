#!/usr/bin/env python3
# /// script
# requires-python = ">=3.11"
# dependencies = ["pefile>=2023.2.7", "capstone>=5,<6"]
# ///
"""Recover every jump table of an MSVC x86-64 PE without Ghidra, and check Ghidra's function
bodies against the result.

Each function is walked by recursive descent from its entry (branches followed, calls not), so data
embedded in .text is never decoded as code. MSVC's only table form is image-relative:

    lea   base, [rip - ...]                    ; the image base
    movzx i, byte ptr [base + i + bytes]       ; optional second-level byte table
    mov   r, dword ptr [base + i*4 + table]
    add   r, base
    jmp   r

A table ends where an entry leaves the function or where code or another table starts. The
`cmp i, N / ja default` before the site (or the byte table's maximum) only cross-checks the length:
`guard_ok`, `guard_differs` (the nearest cmp tests something else) or `no_guard` (the compiler
proved the range).

__except blocks are entered only by the unwinder, so they are extra roots of the walk. Every byte of
every .pdata range is then accounted for: code, table, padding, or unreachable.

Usage:
  uv run tools/jump_tables.py <image> <ghidra export dir> --tsv out.tsv \
      [--entries entries.tsv [--close]] [--bodies bodies.tsv] [--md report.md]
"""
from __future__ import annotations

import argparse
import bisect
import collections
import csv
import re
import sys
from pathlib import Path

import capstone
from capstone import x86

sys.path.insert(0, str(Path(__file__).resolve().parent))
from pe import Image, load_overrides  # noqa: E402
from pe_survey import survey_pdata  # noqa: E402

sys.path.insert(0, str(Path(__file__).resolve().parent.parent / "recomp"))
import eh  # noqa: E402

NOPS = re.compile(rb"(?:[\xcc\x90\x00]|\x66*\x90|\x66*\x2e?\x0f\x1f(?:\x00|\x40.|\x44..|\x80.{4}|\x84.{5}))+", re.S)
REG64 = {}
for _a, _b in (("rax", "eax ax al"), ("rbx", "ebx bx bl"), ("rcx", "ecx cx cl"), ("rdx", "edx dx dl"),
               ("rsi", "esi si sil"), ("rdi", "edi di dil"), ("rbp", "ebp bp bpl"), ("rsp", "esp sp spl")):
    for _r in [_a, *_b.split()]:
        REG64[_r] = _a
for _i in range(8, 16):
    for _s in ("", "d", "w", "b"):
        REG64[f"r{_i}{_s}"] = f"r{_i}"


class Walker:
    def __init__(self, img: Image, extents: dict[int, list[tuple[int, int]]]):
        self.img = img
        self.extents = extents
        self.cs = capstone.Cs(capstone.CS_ARCH_X86, capstone.CS_MODE_64)
        self.cs.detail = True

    def inside(self, fn: int, rva: int) -> bool:
        return any(b <= rva < e for b, e in self.extents[fn])

    def reg(self, r: int) -> str:
        return REG64.get(self.cs.reg_name(r), "") if r else ""

    def match_table(self, trail: list, jmp_reg: str):
        """Walk back from `jmp reg` along the decoded path. Returns a dict or None."""
        table = scale_reg = byte_table = None
        count = None
        want = {jmp_reg}
        for ins in reversed(trail[-60:]):
            ops = ins.operands
            if table is None:
                if ins.mnemonic in ("mov", "movsxd") and len(ops) == 2 and ops[1].type == x86.X86_OP_MEM \
                        and self.reg(ops[0].reg) in want and ops[1].mem.scale == 4 and ops[1].mem.index \
                        and ops[1].mem.base and ops[1].size == 4:
                    table, scale_reg = ops[1].mem.disp, self.reg(ops[1].mem.index)
                elif ins.mnemonic == "add" and len(ops) == 2 and ops[1].type == x86.X86_OP_REG \
                        and self.reg(ops[0].reg) in want:
                    want.add(self.reg(ops[1].reg))
                elif ops and ops[0].type == x86.X86_OP_REG and self.reg(ops[0].reg) == jmp_reg \
                        and ins.mnemonic not in ("cmp", "test"):
                    return None
                continue
            if byte_table is None and ins.mnemonic == "movzx" and ops[1].type == x86.X86_OP_MEM \
                    and self.reg(ops[0].reg) == scale_reg and ops[1].size == 1 and ops[1].mem.index \
                    and ops[1].mem.base and abs(ops[1].mem.disp - table) < 0x4000:
                byte_table = ops[1].mem.disp
                continue
            if ins.mnemonic == "cmp" and len(ops) == 2 and ops[1].type == x86.X86_OP_IMM and 0 < ops[1].imm < 0x2000:
                count = ops[1].imm + 1
                nxt = trail[trail.index(ins) + 1] if trail.index(ins) + 1 < len(trail) else None
                if nxt is not None and nxt.mnemonic == "ja":
                    break
                count = None
        # The hand-written memcpy/memset keep their tables in _RDATA, the compiler's are in .text.
        if table is None or table < 0x1000 or self.img.section_of(table) is None:
            return None
        return {"table": table, "byte_table": byte_table, "guard": count}

    def read_table(self, fn: int, t: dict, stops: set[int]) -> list[int]:
        """Entries until one leaves the function, or the table runs into code or another table."""
        out = []
        for i in range(4096):
            at = t["table"] + 4 * i
            v = self.img.u32(at)
            if (i and any(at + k in stops for k in range(4))) or not self.inside(fn, v):
                break
            out.append(v)
        return out

    def walk(self, fn: int, roots: tuple[int, ...] = ()):
        """Returns ({rva: size}, [sites], [tail jumps], problems)."""
        code: dict[int, int] = {}
        sites: dict[int, dict] = {}
        tails, problems = [], []
        self.out: set[int] = set()  # direct call/jump targets outside this function
        pending_tables: list[tuple[int, dict]] = []
        work = [(x, []) for x in (*roots, fn)]
        while work or pending_tables:
            if not work:
                at, t = pending_tables.pop(0)
                stops = set(code) | {p[1]["table"] for p in pending_tables}
                for x in sites.values():
                    stops |= {x["table"], x["byte_table"] or x["table"]}
                targets = self.read_table(fn, t, stops | ({t["byte_table"]} if t["byte_table"] else set()))
                sites[at] = {**t, "targets": targets}
                if not targets:
                    problems.append((at, "empty_table"))
                work += [(x, t["trail"]) for x in set(targets) if x not in code]
                continue
            pc, trail = work.pop()
            trail = list(trail)
            while pc not in code:
                if not self.inside(fn, pc):
                    last = trail[-1] if trail else None
                    if last is not None and (last.mnemonic == "nop" or self.img.read(pc, 1) == b"\xcc"):
                        break  # unreachable tail after a noreturn call that ends the function
                    problems.append((pc, "left_function"))
                    break
                ins = next(self.cs.disasm(self.img.read(pc, 16), pc, 1), None)
                if ins is None:
                    problems.append((pc, "undecodable"))
                    break
                code[pc] = ins.size
                trail.append(ins)
                m = ins.mnemonic.split()[-1]
                op = ins.operands[0] if ins.operands else None
                nxt = pc + ins.size
                if m == "jmp":
                    if op.type == x86.X86_OP_IMM:
                        if self.inside(fn, op.imm):
                            pc = op.imm
                            continue
                        tails.append((ins.address, "direct"))
                        self.out.add(op.imm)
                    elif op.type == x86.X86_OP_REG:
                        t = self.match_table(trail[:-1], self.reg(op.reg))
                        if t:
                            t["trail"] = trail[-60:]
                            pending_tables.append((pc, t))
                        else:
                            tails.append((pc, "reg"))
                    else:
                        tails.append((pc, "mem"))
                    break
                if m in ("ret", "retf", "int3", "ud2", "iretq") or (m == "int" and op.imm == 0x29):
                    break
                if m.startswith("j") and op is not None and op.type == x86.X86_OP_IMM:
                    if self.inside(fn, op.imm):
                        if op.imm not in code:
                            work.append((op.imm, trail[-60:]))
                    else:
                        tails.append((pc, "cond"))
                        self.out.add(op.imm)
                if m == "call" and op.type == x86.X86_OP_IMM and not self.inside(fn, op.imm):
                    self.out.add(op.imm)
                if m == "call" and not self.inside(fn, nxt):
                    break  # noreturn call at the end of the function
                pc = nxt
        # Tables found later cut earlier ones that ran into them.
        starts = {x["table"] for x in sites.values()} | {x["byte_table"] for x in sites.values() if x["byte_table"]}
        for x in sites.values():
            n = next((i for i in range(1, len(x["targets"])) if x["table"] + 4 * i in starts), len(x["targets"]))
            x["targets"] = x["targets"][:n]
            guard = x["guard"]
            if guard and x["byte_table"]:
                guard = max(self.img.read(x["byte_table"], guard)) + 1
            x["kind"] = "no_guard" if not guard else "guard_ok" if guard == n else "guard_differs"
        return code, sites, tails, problems


def merge(code: dict[int, int]) -> list[tuple[int, int]]:
    out: list[list[int]] = []
    for a in sorted(code):
        if out and a <= out[-1][1]:
            out[-1][1] = max(out[-1][1], a + code[a])
        else:
            out.append([a, a + code[a]])
    return [tuple(x) for x in out]


def shared_tails(overrides: dict | None) -> dict[int, list[tuple[int, int]]]:
    """recomp/overrides [[shared_tail]]: code of another function that a function jumps into the
    middle of (hand-written CRT assembly: strcat finds the end of its string, then goes on in
    strcpy after its first instruction). The range becomes part of the function too, so the jump
    stays inside it and its body holds a copy of the code."""
    out = collections.defaultdict(list)
    for o in (overrides or {}).get("shared_tail", []):
        out[o["function"]].append((o["start"], o["end"]))
    return dict(out)


def build_extents(img: Image, ghidra_dir: Path, entries: Path | None = None, overrides: dict | None = None):
    """Function extents: .pdata primaries with their chained fragments; functions without unwind
    info run to the next known start; then any shared tails (shared_tails)."""
    _, primary, ranges = survey_pdata(img)
    starts = {b for b, _ in primary}
    extents = collections.defaultdict(list)
    parent = chained_parents(img)
    for b, e in ranges:
        extents[parent.get(b, b)].append((b, e))
    with (entries or ghidra_dir / "functions.tsv").open() as f:
        leaf = {int(r["rva" if entries else "entry_rva"], 16) for r in csv.DictReader(f, delimiter="\t")} - starts
    bounds = sorted({b for b, _ in ranges} | leaf)
    rs = sorted(ranges)
    rst = [b for b, _ in rs]
    leaf_ok = []
    for r in leaf:
        i = bisect.bisect_right(rst, r) - 1
        if i >= 0 and rs[i][0] <= r < rs[i][1]:
            continue  # inside an unwind range: reported by the caller
        j = bisect.bisect_right(bounds, r)
        s = img.section_of(r)
        end = bounds[j] if j < len(bounds) else s["rva"] + s["vsize"]
        extents[r] = [(r, min(end, r + 0x20000))]
        leaf_ok.append(r)
    for f, rs_ in shared_tails(overrides).items():
        extents[f] = extents[f] + rs_
    return dict(extents), starts, set(leaf_ok), ranges


def except_roots(img: Image, overrides: dict) -> dict[int, list[int]]:
    """Code only the unwinder enters, keyed by the primary function: __except blocks and catch
    continuations (recomp/eh.py). A continuation FH4 puts after the .pdata range as a lone jmp
    back into the function counts as the place it jumps to."""
    parent = chained_parents(img)
    own = collections.defaultdict(list)
    for b, e, _ in img.runtime_functions():
        own[parent.get(b, b)].append((b, e))
    inside = lambda f, x: any(b <= x < e for b, e in own[f])
    roots = collections.defaultdict(set)
    ts, notes = eh.tries(img, overrides)
    for x in notes:
        print(x, file=sys.stderr)
    for t in ts:
        f = parent.get(t.begin, t.begin)
        for x in t.targets:
            if not inside(f, x):
                x = eh.stub_target(img.read, x)
            if x is not None and inside(f, x):
                roots[f].add(x)
            else:
                print(f"[RED] continuation of {f:#x} outside the function", file=sys.stderr)
    return {f: sorted(v) for f, v in roots.items()}


def close_entries(img: Image, ghidra_dir: Path, path: Path, roots: dict[int, list[int]], overrides: dict | None = None) -> int:
    """Add direct call/jump targets missing from the entry list (source `direct`) until none is.
    With overrides, first the code the language handlers call from their data (source `eh`,
    recomp/eh.py `called`): unwind funclets and destructors that nothing else references."""
    with path.open() as f:
        entries = {int(r["rva"], 16): r["sources"] for r in csv.DictReader(f, delimiter="\t")}
    added, seen = 0, {}
    if overrides:
        for t in sorted(set(eh.called(img, overrides)) - entries.keys()):
            entries[t] = "eh"
            added += 1
        if added:
            with path.open("w") as f:
                f.write("rva\tsources\n" + "".join(f"{r:#x}\t{entries[r]}\n" for r in sorted(entries)))
    while True:
        extents, starts, _, ranges = build_extents(img, ghidra_dir, path, overrides)
        w = Walker(img, extents)
        new = set()
        for fn, ext in extents.items():
            if seen.get(fn) != ext:  # a new start may have cut this one
                w.walk(fn, tuple(roots.get(fn, ())))
                seen[fn] = ext
                new |= w.out
        new -= entries.keys()
        rs = sorted(ranges)
        rst = [b for b, _ in rs]
        for t in sorted(new):
            i = bisect.bisect_right(rst, t) - 1
            if not img.is_exec(t) or (i >= 0 and rs[i][0] <= t < rs[i][1]):
                print(f"[RED] direct target {t:#x} is not a function start", file=sys.stderr)
                continue
            entries[t] = "direct"
            added += 1
        if not any(entries.get(t) == "direct" for t in new):
            return added
        with path.open("w") as f:
            f.write("rva\tsources\n" + "".join(f"{r:#x}\t{entries[r]}\n" for r in sorted(entries)))


def chained_parents(img: Image) -> dict[int, int]:
    """Fragment start -> primary function start, following UNW_FLAG_CHAININFO."""
    raw = {b: u for b, _, u in img.runtime_functions()}
    def up(b: int) -> int:
        for _ in range(64):
            u = raw[b]
            head = img.read(u, 4)
            if not (head[0] >> 3) & 4:
                return b
            n = head[2] + (head[2] & 1)
            b = img.u32(u + 4 + 2 * n)
        return b
    return {b: up(b) for b in raw}


def report(name: str, functions: int, roots: int, stat, tail, acct, probs, short, missed) -> list[str]:
    total = sum(acct.values())
    both = [m for m in missed if m[2]]
    return [
        f"# Jump tables and code coverage: `{name}`",
        "",
        "Written by `tools/jump_tables.py`: a recursive walk of each function, independent of how Ghidra finds `switch`.",
        "",
        "## Jump tables",
        "",
        "| | Count |",
        "|---|---|",
        f"| Functions checked | {functions:,} |",
        f"| Jumps through a table | {stat['sites']:,} |",
        f"| Labels in the tables | {stat['entries']:,} |",
        f"| Length agrees with the guard `cmp`/`ja` | {stat['guard_ok']:,} |",
        f"| No guard (the compiler proved the range), length from the table's extent | {stat['no_guard']:,} |",
        f"| The nearest `cmp` is about something else, length from the table's extent | {stat['guard_differs']:,} |",
        f"| Tables empty or not read | {sum(1 for p in probs if p[2] == 'empty_table'):,} |",
        f"| **Missed by Ghidra** (labels outside the function's body) | {len(missed):,} in {len({m[0] for m in missed}):,} functions |",
        f"| … in functions where Ghidra found another `switch` | {len(both):,} |",
        "",
        f"Jumps out of a function: {tail['direct']:,} direct, {tail['cond']:,} conditional, {tail['mem']:,} through memory, {tail['reg']:,} through a register (tail calls through a pointer, to the dispatcher).",
        "",
        "## The bytes of `.pdata`",
        "",
        "| | Bytes | % |",
        "|---|---|---|",
        *(f"| {n} | {acct[k]:,} | {100 * acct[k] / total:.3f}% |" for k, n in (
            ("code", "Reachable code"), ("table", "Jump tables"), ("pad", "Padding `nop`/`int3`/zeros"), ("dead", "Unreachable"))),
        "",
        f"`__except` blocks and `catch` continuations (entries inside functions, only for the unwinder): {roots:,}.",
        f"Code that the function bodies of Ghidra lack: {sum(m for _, m in short):,} bytes in {len(short):,} functions.",
        f"Problems of the walk: {len(probs)}" + (": " + ", ".join(f"`{f:#x}` {k} at `{x:#x}`" for f, x, k in probs[:20]) if probs else "") + ".",
        "",
        "Missed by Ghidra (function → jump): " + ", ".join(f"`{f:#x}`→`{x:#x}`" for f, x, _ in missed) + ".",
        "",
    ]


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("image", type=Path)
    ap.add_argument("ghidra_dir", type=Path)
    ap.add_argument("--tsv", type=Path, required=True)
    ap.add_argument("--bodies", type=Path, help="our function bodies (entry, start, end)")
    ap.add_argument("--md", type=Path)
    ap.add_argument("--entries", type=Path, help="f2_compare's entry list: walk all of it, not only Ghidra's functions")
    ap.add_argument("--close", action="store_true", help="first add missing direct call/jump targets to --entries")
    a = ap.parse_args()
    img = Image.open(a.image)
    overrides = load_overrides(a.image)
    roots = except_roots(img, overrides)
    if a.close:
        print("added to the entry list:", close_entries(img, a.ghidra_dir, a.entries, roots, overrides))
    extents, pdata_starts, leaf, ranges = build_extents(img, a.ghidra_dir, a.entries, overrides)
    borrowed = shared_tails(overrides)

    gh = collections.defaultdict(list)
    gsw = {}
    with (a.ghidra_dir / "bodies.tsv").open() as f:
        for r in csv.DictReader(f, delimiter="\t"):
            e = int(r["entry_rva"], 16)
            gh[e].append((int(r["start_rva"], 16), int(r["end_rva"], 16)))
            gsw[e] = int(r["switches"])

    w = Walker(img, extents)
    stat, tail, acct = collections.Counter(), collections.Counter(), collections.Counter()
    probs, short, missed, dead = [], [], [], []
    with a.tsv.open("w") as ft, (a.bodies.open("w") if a.bodies else open("/dev/null", "w")) as fb:
        ft.write("function_rva\tjmp_rva\ttable_rva\tbyte_table_rva\tkind\tentries\tghidra_covers\ttargets\n")
        fb.write("entry_rva\tstart_rva\tend_rva\n")
        for fn in sorted(extents):
            code, sites, tails, problems = w.walk(fn, tuple(roots.get(fn, ())))
            for b, e in merge(code):
                fb.write(f"{fn:#x}\t{b:#x}\t{e:#x}\n")
            g = gh.get(fn, [])

            def covered(x: int) -> bool:
                return any(b <= x < e for b, e in g)

            lost = sum(n for x, n in code.items() if not covered(x))
            if g and lost:
                short.append((fn, lost))
            for at, t in sorted(sites.items()):
                cov = all(covered(x) for x in t["targets"])
                stat[t["kind"]] += 1
                stat["entries"] += len(t["targets"])
                if not cov:
                    missed.append((fn, at, gsw.get(fn, 0)))
                ft.write(f"{fn:#x}\t{at:#x}\t{t['table']:#x}\t{t['byte_table'] or 0:#x}\t{t['kind']}\t"
                         f"{len(t['targets'])}\t{int(cov)}\t{','.join(f'{x:#x}' for x in t['targets'])}\n")
            stat["sites"] += len(sites)
            for _, k in tails:
                tail[k] += 1
            probs += [(fn, *p) for p in problems]
            if fn in pdata_starts:
                own = [r for r in extents[fn] if r not in borrowed.get(fn, [])]  # a shared tail is counted once, in its owner
                account(img, fn, own, code, sites, acct, dead)

    lines = report(a.image.name, len(extents), sum(len(v) for v in roots.values()), stat, tail, acct, probs, short, missed)
    if a.md:
        a.md.write_text("\n".join(lines))
    print("\n".join(lines))
    print("largest unreachable gaps:", [(hex(f), hex(x), n) for f, x, n in sorted(dead, key=lambda d: -d[2])[:10]])
    return 0


def account(img: Image, fn: int, ranges, code, sites, acct, dead) -> None:
    for b, e in ranges:
        mark = bytearray(e - b)

        def fill(x: int, y: int, v: int) -> None:
            for q in range(max(x, b), min(y, e)):
                mark[q - b] = mark[q - b] or v

        for x, n in code.items():
            if b <= x < e:
                fill(x, x + n, 1)
        for t in sites.values():
            fill(t["table"], t["table"] + 4 * len(t["targets"]), 2)
            if t["byte_table"] and t["guard"]:
                fill(t["byte_table"], t["byte_table"] + t["guard"], 2)
        acct["code"] += mark.count(1)
        acct["table"] += mark.count(2)
        i = 0
        while (i := mark.find(0, i)) >= 0:
            j = i
            while j < len(mark) and not mark[j]:
                j += 1
            raw = img.read(b + i, j - i)
            while raw:  # strip padding: int3, zeros and the multi-byte nops
                m = NOPS.match(raw)
                if not m:
                    break
                acct["pad"] += m.end()
                raw = raw[m.end():]
            if raw:
                acct["dead"] += len(raw)
                dead.append((fn, b + j - len(raw), len(raw)))
            i = j


if __name__ == "__main__":
    sys.exit(main())
