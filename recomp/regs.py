"""Which x86 registers each function reads, may change and must hand back to its caller.

This is the protocol between functions when the registers live in local variables (Lifter.locals):

- R(f): registers whose value at entry f may use, its callees included. A caller writes them to
  the context before the call.
- W(f): registers f may change for its caller, its callees included. Nonvolatile registers that
  the function's unwind info saves are left out: its epilogue restores them.
- D(f): saved nonvolatiles that f (or a callee) changes: f writes their restored value back at
  its exit, because it may have put another value into the context before one of its calls.
- A(f): registers that some caller may read after f returns: what is live after each call site,
  what the function that tail-jumps to f must hand back, and the Win64 set (rax, xmm0, rsp and the
  nonvolatiles) because any function may also be entered through a pointer or by the host.

Exceptions (recomp/eh.py): a call inside a try range may end in its catch, and the continuation
then gets the nonvolatile registers from the unwinder, which takes each from the stack slot where a
callee saved it or, if none did, from the context at the throw. So before such a call the caller
also writes the nonvolatiles live at the continuations (Protocol.site, keyed by the return address),
and in the liveness they count as read there.

At a ret f writes (W∩A)∪D to the context; after a call the caller reads W(callee) back. The lifter
leaves out of every write the registers that the context already holds (Lifter.unchanged). MSVC gives
functions whose callers it all knows their own conventions (/GL), so R, W and A come from the code
itself; only calls through a pointer, to the host or to unknown places use the Win64 convention.

Masks: bits 0-15 the general registers in Ctx order, 16-31 xmm (X), 32-47 the upper ymm halves (Y).
"""
from __future__ import annotations

import bisect
import collections
import concurrent.futures as cf
import hashlib
import os
import re
import struct
import sys
from pathlib import Path

from eh import stub_target
from semantics import NONE, Unknown, operands

GPR = ("ax", "cx", "dx", "bx", "sp", "bp", "si", "di", "r8", "r9", "r10", "r11", "r12", "r13", "r14", "r15")
BIT = {r: 1 << i for i, r in enumerate(GPR)}
EVERY = (1 << 48) - 1


def bits(*names) -> int:
    m = 0
    for n in names:
        if n in BIT:
            m |= BIT[n]
        else:
            k, i = n[0], int(n[1:])
            m |= 1 << (16 + i if k == "x" else 32 + i)
    return m


NONVOLATILE = bits("bx", "bp", "si", "di", "r12", "r13", "r14", "r15", *(f"x{i}" for i in range(6, 16)))
A_ABI = bits("ax", "sp", "x0") | NONVOLATILE                      # what a Win64 caller may read after a call
R_ABI = bits("cx", "dx", "r8", "r9", "sp", "x0", "x1", "x2", "x3") | NONVOLATILE  # the callee may save nonvolatiles
W_ABI = bits("ax", "cx", "dx", "r8", "r9", "r10", "r11", "sp", *(f"x{i}" for i in range(6)), *(f"y{i}" for i in range(16)))

# With Lifter.args the functions take these as C arguments, in this order (W3_PARAMS of runtime/ctx.h),
# and give back rax and rsp. They are then in the context only where a callee leaves them for its
# caller (W∩A without rax and rsp). A nonvolatile that the callee saves is never handed back: the
# caller still has it in its own variable.
ARGS = ("ax", "cx", "dx", "r8", "r9", "sp", "bx", "bp", "si", "di", "r12", "r13", "r14", "r15")
ARG_MASK = bits(*ARGS)
RET_MASK = bits("ax", "sp")

TOKEN = re.compile(r"\b([GXY])\((\w+)\)(\s*(?:[-+*/|&^%]|<<|>>)?=(?!=)|--|\+\+)?")  # -- counts rcx in a rep loop
SPECIAL = {  # (reads, writes) of the things that do not show their registers in the C
    "REP_STOS": (bits("ax", "cx", "di"), bits("cx", "di")),
    "REP_MOVS": (bits("cx", "si", "di"), bits("cx", "si", "di")),
    "w3_cpuid(c)": (bits("ax", "cx"), bits("ax", "bx", "cx", "dx")),
    "w3_xgetbv(c)": (bits("cx"), bits("ax", "dx")),
}


def effect(text: str) -> tuple[int, int, int]:
    """(reads, definite writes, all writes) of one instruction's C."""
    reads = writes = 0
    for k, r, assign in TOKEN.findall(text):
        b = BIT[r] if k == "G" else 1 << ((16 if k == "X" else 32) + int(r))
        if not assign or assign.strip() != "=":
            reads |= b
        if assign:
            writes |= b
    for key, (r, w) in SPECIAL.items():
        if key in text:
            reads, writes = reads | r, writes | w
    kills = writes & ~reads if "if(" not in text else 0
    return reads, kills, writes


def restored(img, bodies: dict[int, list[tuple[int, int]]]) -> dict[int, int]:
    """Nonvolatile registers that the unwind info of each function says it saves. MSVC often saves some
    only around the part of the function that needs them: that part has an entry of its own in .pdata,
    chained to the first one, and its registers are restored where it ends."""
    out = collections.defaultdict(int)
    spans = sorted((a, z, f) for f, ranges in bodies.items() for a, z in ranges)
    starts = [a for a, _, _ in spans]

    def owner_of(rva: int) -> int | None:
        i = bisect.bisect_right(starts, rva) - 1
        return spans[i][2] if i >= 0 and rva < spans[i][1] else None

    for begin, _, unwind in img.runtime_functions():
        owner = owner_of(begin)
        if unwind & 1 or owner is None:
            continue
        if begin != owner:  # a part counts only when it is chained to an entry of the same function
            head = img.read(unwind, 4)
            if not head[0] >> 3 & 4 or owner_of(struct.unpack("<I", img.read(unwind + 4 + ((head[2] + 1) & ~1) * 2, 4))[0]) != owner:
                continue
        m, seen = 0, 0
        while unwind and seen < 8:
            seen += 1
            head = img.read(unwind, 4)
            count, flags = head[2], head[0] >> 3
            codes = struct.unpack(f"<{count}H", img.read(unwind + 4, 2 * count)) if count else ()
            i = 0
            while i < len(codes):
                op, info = codes[i] >> 8 & 15, codes[i] >> 12
                if op == 0:                    # UWOP_PUSH_NONVOL
                    m |= 1 << info
                elif op in (4, 5):             # UWOP_SAVE_NONVOL(_FAR)
                    m |= 1 << info
                elif op in (8, 9):             # UWOP_SAVE_XMM128(_FAR)
                    m |= 1 << (16 + info)
                i += {1: 2 if info == 0 else 3, 4: 2, 5: 3, 6: 2, 8: 2, 9: 3}.get(op, 1)
            if not flags & 4:                  # UNW_FLAG_CHAININFO: the parent's codes count too
                break
            unwind = struct.unpack("<III", img.read(unwind + 4 + ((count + 1) & ~1) * 2, 12))[2]
        out[owner] |= m & NONVOLATILE
    return dict(out)


CAUGHT = NONVOLATILE  # what a continuation can get from the unwinder; rsp it computes itself




class Node:
    """A run of instructions up to a call, a jump or a ret."""
    __slots__ = ("gen", "kill", "writes", "succ", "tails", "call", "after", "ret", "site", "throws", "throws_ext")

    def __init__(self):
        self.gen = self.kill = self.writes = 0
        self.succ: list[int] = []      # nodes of the function
        self.tails: list = []          # functions jumped to; "i" for an unknown one
        self.call = None               # a function, "i", or None
        self.after = None              # the node after the call
        self.ret = False
        self.site = 0                  # the return address of the call
        self.throws: list[int] = []    # nodes an exception raised in the call may continue at
        self.throws_ext = 0            # nonvolatiles needed by a continuation we could not place


def nodes_of(lifter, fn: int, ranges, host: set[int], guarded=()) -> tuple[list[Node], int]:
    """The function as nodes, and the index of its entry (-1 if it has none). guarded: (start, end,
    continuations) of the try ranges in it."""
    ins = lifter.decode(ranges)
    here = {x[0] for x in ins}
    live = lifter.liveness(ins, here, NONE)
    starts = {fn} | {t for x in ins for t in lifter.targets(x, here)[0]}
    for i, (a, z, m, o) in enumerate(ins):
        if i + 1 < len(ins) and (lifter.flow(m) or ins[i + 1][0] != a + z):
            starts.add(ins[i + 1][0])
    resolve = lambda t: t if t in here else stub_target(lifter.read, t)
    starts |= {resolve(t) for _, _, ts in guarded for t in ts} & here  # continuations start nodes
    groups = []
    for i, x in enumerate(ins):
        if not groups or x[0] in starts:
            groups.append([])
        groups[-1].append(i)
    index = {ins[g[0]][0]: n for n, g in enumerate(groups)}

    def outside(t):
        if t in host:
            return "i"
        return t if t in lifter.entries else None  # not a function: the code stops there

    sem, out = lifter.sem, []
    sem.frame = {"sp"}
    for g in groups:
        n = Node()
        for i in g:
            a, z, m, o = x = ins[i]
            k = lifter.flow(m)
            sem.at, sem.next, sem.state = a, a + z, None
            text = ""
            try:
                if k == "":
                    text = lifter.one(x, live[i])
                elif k in ("jmp", "call") and not o.startswith("0x"):
                    text = sem.get(operands(o)[0], 64)
            except Unknown:
                pass
            text += {"ret": "G(sp)+=8;", "call": "G(sp)-=8;"}.get(k, "")
            r, kl, w = effect(text)
            n.gen |= r & ~n.kill
            n.kill |= kl
            n.writes |= w
        a, z, m, o = x = ins[g[-1]]
        k = lifter.flow(m)
        inside, falls = lifter.targets(x, here)
        n.succ = [index[t] for t in inside]
        if k == "ret":
            n.ret = True
        elif k == "jcc" and int(o, 16) not in here:
            n.tails.append(outside(int(o, 16)))
        elif k == "jmp" and not inside:
            n.tails.append(outside(int(o, 16)) if o.startswith("0x") else "i")
        elif k == "call":
            t = int(o, 16) if o.startswith("0x") else None
            n.call = "i" if t is None else outside(t) or "i"
            n.after = index.get(a + z)
            n.site = a + z
            for start, end, targets in guarded:
                if start <= a < end:
                    for t in targets:
                        c = index.get(resolve(t))
                        if c is None:
                            n.throws_ext = CAUGHT
                        else:
                            n.throws.append(c)
            falls = False
        if falls:
            if a + z in index:
                n.succ.append(index[a + z])
            elif a + z in lifter.entries:
                n.tails.append(a + z)
        n.tails = [t for t in n.tails if t is not None]
        out.append(n)
    return out, index.get(fn, -1)


class Protocol:
    """R, W and A of every function, for Lifter.locals."""

    def __init__(self, R: dict, W: dict, A: dict, D: dict, catch: dict | None = None):
        self.R, self.W, self.A, self.D = R, W, A, D
        self.catch = catch or {}               # return address of a call in a try range -> nonvolatiles to write
        self.path: Path | None = None          # the file it was read from or saved to

    def move(self, at: int) -> "Protocol":
        """The same for the image at the RVA at (Program.move); the file keeps the image's own addresses."""
        moved = [{f + at: m for f, m in d.items()} for d in (self.R, self.W, self.A, self.D, self.catch)]
        return Protocol(*moved)

    def call(self, t) -> tuple[int, int]:
        """What to write before a call of t and read after it."""
        if t in self.R:
            return self.R[t], self.W[t]
        # Through a pointer the callee is unknown and may read more than the ABI says: its exit
        # hands back the registers it changes on only some paths from what it read at entry.
        return EVERY, W_ABI

    def site(self, back: int) -> int:
        """What else to write before the call that returns to back: its continuations' registers."""
        return self.catch.get(back, 0)

    def leave(self, fn: int) -> int:
        return self.W.get(fn, EVERY) & self.A.get(fn, EVERY) | self.D.get(fn, 0)

    def leave_args(self, fn: int) -> int:
        """leave() with Lifter.args: what goes to the context at a ret."""
        return (self.W.get(fn, EVERY) & self.A.get(fn, EVERY) | self.D.get(fn, 0) & ~ARG_MASK) & ~RET_MASK

    def lost(self, fn: int, t) -> int:
        """With Lifter.args: nonvolatiles that fn changes for its caller and that t, reached by a jump
        at the end of fn, does not hand back. t may put other values of them into the context on the
        way (a call to the host writes all arguments there), so fn writes them after t is done."""
        return self.W.get(fn, EVERY) & self.A.get(fn, EVERY) & NONVOLATILE & ARG_MASK & ~self.call(t)[1]

    def tail(self, fn: int, t) -> int:
        return self.call(t)[0] | self.leave(fn)

    def save(self, path) -> None:
        path.write_text("function\tR\tW\tA\tD\n" + "".join(f"{f:#x}\t{self.R[f]:#x}\t{self.W[f]:#x}\t{self.A[f]:#x}\t{self.D[f]:#x}\n" for f in sorted(self.R))
                        + "return\tcaught\n" + "".join(f"{b:#x}\t{m:#x}\n" for b, m in sorted(self.catch.items())))

    @classmethod
    def load(cls, path) -> "Protocol":
        R, W, A, D, catch = {}, {}, {}, {}, {}
        lines = path.read_text().splitlines()
        if "return\tcaught" not in lines:
            raise ValueError(f"{path}: no 'return\tcaught' section, written before recomp/eh.py; delete it to compute it again")
        k = lines.index("return\tcaught")
        for line in lines[1:k]:
            f, r, w, a, d = (int(x, 16) for x in line.split("\t"))
            R[f], W[f], A[f], D[f] = r, w, a, d
        for line in lines[k + 1:]:
            b, m = (int(x, 16) for x in line.split("\t"))
            catch[b] = m
        return cls(R, W, A, D, catch)


def caught(n: Node, live: list[int]) -> int:
    m = n.throws_ext
    for c in n.throws:
        m |= live[c]
    return m & CAUGHT


def solve(graphs: dict[int, tuple[list[Node], int]], saved: dict[int, int]) -> Protocol:
    """The smallest R, W, A that agree with every function and call site (a fixpoint)."""
    R = {f: 0 for f in graphs}
    W = {f: 0 for f in graphs}
    A = {f: A_ABI for f in graphs}
    D = {f: 0 for f in graphs}
    catch = {}
    users = collections.defaultdict(set)
    for f, (ns, _) in graphs.items():
        for n in ns:
            for t in [n.call, *n.tails]:
                if t in graphs:
                    users[t].add(f)
    get_r = lambda t: R[t] if t in graphs else R_ABI
    get_w = lambda t: W[t] if t in graphs else W_ABI
    todo, queued = collections.deque(graphs), set(graphs)
    while todo:
        f = todo.popleft()
        queued.discard(f)
        ns, entry = graphs[f]
        w = 0
        for n in ns:
            w |= n.writes | (get_w(n.call) if n.call is not None else 0)
        D[f] |= w & saved.get(f, 0)
        w &= ~saved.get(f, 0)
        for n in ns:
            for t in n.tails:
                w |= get_w(t)
        w |= W[f]
        leave = w & A[f] | D[f]
        live = [0] * len(ns)
        changed = True
        while changed:
            changed = False
            for i in range(len(ns) - 1, -1, -1):
                n = ns[i]
                x = leave if n.ret else 0
                for s in n.succ:
                    x |= live[s]
                for t in n.tails:
                    x |= get_r(t) | leave
                if n.call is not None:
                    after = live[n.after] if n.after is not None else 0
                    x |= (after & ~get_w(n.call)) | get_r(n.call) | caught(n, live)
                x = n.gen | (x & ~n.kill)
                if x != live[i]:
                    live[i], changed = x, True
        for n in ns:  # the last pass over f saw the final R and W of its callees
            if n.throws or n.throws_ext:
                catch[n.site] = caught(n, live)
        r = (live[entry] if entry >= 0 else EVERY) | R[f]
        wake = set()
        for n in ns:
            if n.call in graphs and n.after is not None and live[n.after] & ~A[n.call]:
                A[n.call] |= live[n.after]
                wake.add(n.call)
            for t in n.tails:
                if t in graphs and A[f] & ~A[t]:
                    A[t] |= A[f]
                    wake.add(t)
        if r != R[f] or w != W[f]:
            R[f], W[f] = r, w
            wake |= users[f]
        for t in wake:
            if t not in queued:
                queued.add(t)
                todo.append(t)
    return Protocol(R, W, A, D, catch)


_P = None
_G: dict = {}   # function -> its try ranges as (start, end, continuations)


def _load(*args) -> list[str]:
    """The image for _graphs, in this process; gives the notes about its try ranges."""
    global _P
    import eh
    from image import Program
    _P = Program(*args)
    ts, notes = eh.tries(_P.img, _P.overrides)
    rs = sorted((a, z, f) for f, rr in _P.bodies.items() for a, z in rr)
    at = [r[0] for r in rs]
    _G.clear()
    for t in ts:
        for a, z in t.ranges:  # a range may cross into a body cut off at an entry
            i = bisect.bisect_right(at, a - 1)
            for b, e, f in rs[max(0, i - 1):]:
                if b >= z:
                    break
                if e > a:
                    _G.setdefault(f, []).append((max(a, b), min(z, e), t.targets))
    return notes


def _graphs(fs) -> dict:
    lifter = _P.lifter()
    return {f: nodes_of(lifter, f, _P.bodies[f], set(_P.host), _G.get(f, ())) for f in fs if f not in _P.host}


PART = 500  # functions that a process of protocol() takes at a time


def protocol(exe: Path, survey: Path, name: str, work: Path, jobs: int | None = None) -> Protocol:
    """R, W, A and D for the whole program; kept in work/regs-<key>.tsv, which Protocol.path names.
    The key covers everything they come from: the exe, the survey's bodies, entries and jump tables,
    the overrides and the code of the lifter. jobs: processes at most, by default one for each processor."""
    here = Path(__file__).parent
    inputs = [exe, *(survey / f"{name}.{k}.tsv" for k in ("bodies", "entries", "jump-tables")),
              *(here / x for x in ("lifter.py", "semantics.py", "regs.py", "image.py", "eh.py")), *sorted((here / "overrides").glob("*.toml"))]
    h = hashlib.sha256()
    for x in inputs:
        h.update(x.read_bytes())
    path = work / f"regs-{h.hexdigest()[:16]}.tsv"
    if path.exists():
        p = Protocol.load(path)
        p.path = path
        return p
    work.mkdir(parents=True, exist_ok=True)
    for x in _load(exe, survey, name):
        print(x, file=sys.stderr)
    fs = sorted(_P.bodies)
    parts = [fs[i:i + PART] for i in range(0, len(fs), PART)]
    jobs = min(jobs or os.cpu_count() or 1, len(parts))
    if jobs > 1:  # each function on its own; only solve() needs all of them
        graphs = {}
        with cf.ProcessPoolExecutor(jobs, initializer=_load, initargs=(exe, survey, name)) as pool:
            for part in pool.map(_graphs, parts):
                graphs.update(part)
    else:
        graphs = _graphs(fs)
    p = solve(graphs, restored(_P.img, {f: _P.bodies[f] for f in graphs}))
    for old in work.glob("regs-*.tsv"):
        old.unlink()
    p.save(path)
    p.path = path
    return p
