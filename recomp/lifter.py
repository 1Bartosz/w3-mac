"""Turns functions (or single blocks) of an x86-64 image into C for runtime/ctx.h.

One x86 function becomes `void f_<rva>(Ctx *)`. The x86 stack is a separate memory block: a call
pushes the real x86 return address there and the callee's ret takes it off, so the unwinder can read
the stack with the original .xdata. Jumps inside the function are gotos, jump tables a switch, jumps
to other functions tail calls.
"""
from __future__ import annotations

import bisect
import collections
import functools
import re

import capstone

from eh import stub_target
from regs import ARG_MASK, ARGS, BIT, EVERY, RET_MASK, SPECIAL, TOKEN, effect
from semantics import ALL, NONE, Semantics, Unknown, condition_of, flags_of, operands

# After ctx.h in a file of functions lifted with Lifter.locals.
LOCALS = "#undef G\n#undef X\n#undef Y\n#define G(r) R_##r\n#define X(n) X_##n\n#define Y(n) Y_##n\n"
PROLOGUE = "u64 fa=0,fb=0;f32 fa32=0,fb32=0;f64 fa64=0,fb64=0;"
IMPLICIT = {"cpuid": ("ax", "bx", "cx", "dx"), "cdqe": ("ax",), "cwde": ("ax",), "cdq": ("dx",), "cqo": ("dx",),
            "xgetbv": ("ax", "dx")}


def writes(m: str, ops) -> tuple[str, ...]:
    """General registers the instruction may change; enough to follow copies of rsp."""
    if m.startswith("rep"):
        return "si", "di", "cx"
    if m in IMPLICIT:
        return IMPLICIT[m]
    if m in ("mul", "div", "idiv") or m == "imul" and len(ops) == 1:
        return "ax", "dx"
    if m.startswith(("cmp", "test", "push", "bt ", "nop", "ucomis", "comis")) or not ops:
        return ()
    out = [o.reg for o in ops[:1] if o.kind == "r"]
    if m in ("xchg", "lock xadd") and ops[1].kind == "r":
        out.append(ops[1].reg)
    if m == "lock cmpxchg":
        out.append("ax")
    return tuple(out)


class Lifter:
    def __init__(self, read, entries: set[int], tables: dict[int, list[int]], relocs=frozenset(), host: dict[int, str] | None = None,
                 readonly=()):
        """read(rva, n) -> bytes; tables: address of an indirect jmp -> its targets in order;
        readonly: (start, end) RVAs of sections without write access."""
        self.read, self.entries, self.tables, self.host = read, entries, tables, host or {}
        self.cs = capstone.Cs(capstone.CS_ARCH_X86, capstone.CS_MODE_64)
        self.sem = Semantics(relocs, readonly)
        self.red: collections.Counter = collections.Counter()   # reason -> places
        self.notes: list[tuple[int, str]] = []                  # things to look at
        # For tests/test_code.py: calls go to a recorder, every label can be entered from outside
        # (c->rip), every block reports that it ran. Nothing else differs from the real code.
        self.hooked = False
        # Registers in local variables of each function (G(r) is R_r) instead of the context:
        # written back at calls and exits (@S) unless the context already holds them (unchanged), read
        # again after calls (@L). The file needs LOCALS.
        self.locals = False
        self.proto = None                                       # regs.Protocol: what to write and read at calls and exits
        self.args = False                                       # with proto: registers as C arguments (regs.ARGS)
        # Functions whose loads and stores need no x86 order among themselves (overrides, [[weak_order]];
        # the file's comments say how that is known). Towards everything outside they keep it: W3_WEAK_IN
        # and W3_WEAK_OUT at the entry, the exits and around calls.
        self.weak: frozenset[int] = frozenset()
        self.seh_ranges: list[tuple[int, int]] = []             # [start, end) of __try/__except for x86_pc stamps
        self.enter_all = False                                  # every block is a label, not only jump targets
        self.stubs: dict[int, int] = {}                         # address of a stub -> function
        self.blocks: list[int] = []                             # start of each block, its number is the index
        self.labels: list[int] = []                             # labels of the last function
        # Try ranges as disjoint sorted (start, end, continuations), Program.guarded: a call there gets a landing point, where
        # RtlUnwindEx (runtime/except.c) brings an exception caught by its catch or __except back.
        self.guarded: list[tuple[int, int, frozenset[int]]] = []

    def in_seh(self, a: int) -> bool:
        return any(lo <= a < hi for lo, hi in self.seh_ranges)

    def caught_at(self, a: int) -> set[int]:
        """Continuations of the try ranges that hold the instruction at a."""
        i = bisect.bisect_right(self.guarded, (a, 1 << 64)) - 1
        return set(self.guarded[i][2]) if i >= 0 and a < self.guarded[i][1] else set()

    def decode(self, ranges) -> list[tuple[int, int, str, str]]:
        out = []
        for s, e in sorted(ranges):
            at = s
            for x in self.cs.disasm_lite(self.read(s, e - s), s):
                out.append(x)
                at = x[0] + x[1]
            if at < e:
                out.append((at, e - at, "(bad)", ""))
        return out

    @staticmethod
    def flow(m: str) -> str:
        if m in ("ret", "repz ret", "bnd ret"):
            return "ret"
        if m in ("jmp", "call"):
            return m
        if m[0] == "j" and condition_of(m):
            return "jcc"
        return "stop" if m in ("int3", "int", "(bad)") else ""

    def targets(self, x, here) -> tuple[list[int], bool]:
        """Jump targets inside the function; does control also go on to the next instruction?"""
        a, _, m, o = x
        k = self.flow(m)
        if k == "jcc":
            t = int(o, 16)
            return ([t] if t in here else []), True
        if k == "jmp":
            if o.startswith("0x"):
                t = int(o, 16)
                return ([t] if t in here else []), False
            return list(dict.fromkeys(self.tables.get(a, []))), False
        return [], k in ("", "call")

    def liveness(self, ins, here, exit_live) -> list[frozenset]:
        """Flags read later, after every instruction."""
        n = len(ins)
        after = [NONE] * n
        before: dict[int, frozenset] = {x[0]: NONE for x in ins}
        eff = [flags_of(m, o) if self.flow(m) in ("", "jcc") and m != "(bad)" else (NONE, NONE, NONE) for _, _, m, o in ins]
        changed = True
        while changed:
            changed = False
            for i in range(n - 1, -1, -1):
                a, z, m, o = ins[i]
                k = self.flow(m)
                inside, falls = self.targets(ins[i], here)
                live = NONE
                for t in inside:
                    live |= before[t]
                if falls:
                    live |= before.get(a + z, exit_live)
                if k in ("ret",) or k in ("jmp", "jcc") and not inside:
                    live |= exit_live
                after[i] = live
                new = eff[i][0] | (live - eff[i][2])
                if k == "call":
                    if live:
                        self.note(a, "flags read after a call")
                    new = NONE
                if new != before[a]:
                    before[a] = new
                    changed = True
        self.entry_live = before[ins[0][0]] if ins else NONE
        return after

    def note(self, a: int, text: str) -> None:
        if (a, text) not in self.notes:
            self.notes.append((a, text))

    def frame_pointer(self, ins) -> bool:
        """Is rbp, wherever the function writes it, an address in its own stack frame?"""
        alias, sets = {"sp"}, False
        for _, _, m, o in ins:
            if m == "(bad)":
                continue
            try:
                ops = operands(o) if not m.startswith("rep") and self.flow(m) == "" else ()
            except Unknown:
                return False
            on_stack = m == "mov" and ops[1].kind == "r" and ops[1].w == 64 and ops[1].reg in alias or \
                m == "lea" and ops[1].base in alias and not ops[1].index
            for r in writes(m, ops):
                if r == "sp":
                    continue
                if r == "bp" and m != "pop":
                    if not on_stack:
                        return False
                    sets = True
                (alias.add if on_stack and ops[0].w == 64 else alias.discard)(r)
            if self.flow(m):
                alias &= {"sp"}
        return sets

    def one(self, x, live) -> str:
        a, z, m, o = x
        try:
            if m == "(bad)":
                raise Unknown("bytes that are not an instruction")
            return self.sem.emit(a, z, m, o, live)
        except Unknown as e:
            self.red[f"{m}: {e}"] += 1
            self.sem.state = None
            return f'RED({a:#x},"not lifted: {m} {o}");'

    def signature(self, fn: int) -> str:
        return f"W3_PN W3Ret f_{fn:x}(W3_PARAMS)" if self.args else f"void f_{fn:x}(Ctx*c)"

    def function(self, fn: int, ranges) -> str:
        if self.args and self.proto is None:
            raise ValueError("registers as arguments need the protocol")
        if fn in self.host and self.args:
            return f"void {self.host[fn]}(Ctx*);\n{self.signature(fn)}{{W3_SPILL {self.host[fn]}(c);return (W3Ret){{c->ax,c->sp}};}}\n"
        if fn in self.host:
            return f"void {self.host[fn]}(Ctx*);\nvoid f_{fn:x}(Ctx*c){{TAIL return {self.host[fn]}(c);}}\n"
        f = Body(self, fn, ranges)
        f.lift()
        body = "\n".join(x for x in f.out if x)
        for t in sorted(set(re.findall(r"goto L([0-9a-f]+);", body)) - set(re.findall(r"^L([0-9a-f]+):", body, re.M))):
            raise ValueError(f"f_{fn:x}: no label {t}")
        self.labels = sorted(f.labels & f.here)
        flags = "u8 cf=0,zf=0,sf=0,of=0,pf=0;"
        if self.hooked:
            flags = "u8 cf=c->cf,zf=c->zf,sf=c->sf,of=c->of,pf=c->pf;"
            body = "switch(c->rip-IMG){" + "".join(f"case {t:#x}:goto L{t:x};" for t in self.labels if t != fn) + "}\n" + body
        protos = "".join(self.signature(t) + ";" for t in sorted(f.calls - {fn}))
        body, regs = self.storage(body)
        if self.args:
            flags += "W3Ret ret;"
        return f"{protos}\n{self.signature(fn)}{{{flags}{PROLOGUE}{regs}\n{body}\n}}\n"

    # helpers that take c but touch no register; every other w3_*(c ...) needs @S before it
    QUIET = ("w3_div128(c", "w3_idiv128(c", "w3_set_mxcsr(c", "w3_get_mxcsr(c", "w3_red(c")

    def storage(self, body: str, local: bool | None = None) -> tuple[str, str]:
        """Fills in @S and @L; with self.locals also the local copies of the registers."""
        every = f"{EVERY:x}"
        for name in ("w3_cpuid(c);", "w3_xgetbv(c);"):
            r, w = SPECIAL[name[:-1]]
            around = f"@S{r:x} {name}@L{w:x}~" if self.args else f"@S{every} {name}@L{every}~"
            body = body.replace(f"@S {name}", around)
        if not (self.locals if local is None else local):
            return re.sub(r"@S[0-9a-f]+ |@L[0-9a-f]+~", "", body), ""
        for m in re.finditer(r"(@S[0-9a-f]+ (?:TAIL return |ret=)?)?\b(w3_\w+\(c\b)", body):
            if not m[1] and not m[2].startswith(self.QUIET):
                raise ValueError(f"{m[2]}: a helper that may touch registers, without @S before it")
        # macros that expand G() themselves keep their registers local
        macro = 0
        for key, (r, w) in SPECIAL.items():
            if key.startswith("REP_") and key in body:
                macro |= r | w
        # a register that is only ever assigned (vzeroupper, a result nobody here reads) stays in the context
        reads, plain = 0, 0
        for k, r, assign in TOKEN.findall(body):
            b = BIT[r] if k == "G" else 1 << ((16 if k == "X" else 32) + int(r))
            if not assign or assign.strip() != "=":
                reads |= b
            else:
                plain |= b
        params = ARG_MASK if self.args else 0   # already in variables: the C arguments
        direct = plain & ~reads & ~macro & ~params
        name = lambda k, r: f"(c->{r})" if k == "G" else f"(c->{'x' if k == 'X' else 'y'}[{r}])"
        bit = lambda k, r: BIT[r] if k == "G" else 1 << ((16 if k == "X" else 32) + int(r))
        body = re.sub(r"\b([GXY])\((\w+)\)", lambda m: name(m[1], m[2]) if direct & bit(m[1], m[2]) else m[0], body)
        g = {r for r in re.findall(r"\bG\((\w+)\)", body)} | {r for r in BIT if (macro | params) & BIT[r]}
        x, y = (sorted(set(map(int, re.findall(rf"\b{k}\((\d+)\)", body)))) for k in "XY")
        pairs = [(f"R_{r}", f"c->{r}", BIT[r]) for r in sorted(g)] + [(f"X_{n}", f"c->x[{n}]", 1 << 16 + n) for n in x] + \
            [(f"Y_{n}", f"c->y[{n}]", 1 << 32 + n) for n in y]
        save = lambda m: "".join(f"{b}={a};" for a, b, k in pairs if int(m[1], 16) & k)
        load = lambda m: "".join(f"{a}={b};" for a, b, k in pairs if int(m[1], 16) & k)
        loaded = sorted(r for r in g if not params & BIT[r])
        decl = ("u64 " + ",".join(f"R_{r}=c->{r}" for r in loaded) + ";" if loaded else "") + \
            ("V " + ",".join(f"{a}={b}" for a, b, _ in pairs if a[0] != "R") + ";" if x or y else "")
        return re.sub(r"@L([0-9a-f]+)~", load, re.sub(r"@S([0-9a-f]+) ", save, self.unchanged(body, params))), decl

    @staticmethod
    def unchanged(body: str, arguments: int = 0) -> str:
        """Takes the registers that the context already holds out of every @S.

        A local copy equals the context at the entry (it was just loaded) and after an @L that names
        it; a write makes it differ. After a call only the registers read back are taken as equal.
        stale[i] is what may differ before line i on some path (a fixpoint over the jumps), so a
        register leaves an @S only when it is equal on all of them: the context never changes by this.
        arguments: registers that come as C arguments, so that the context may hold anything for them."""
        lines = body.split("\n")
        at = {m[1]: i for i, x in enumerate(lines) if (m := re.match(r"L([0-9a-f]+):;", x))}
        plan = []   # (lines that may come next, registers written, after a call: registers read back)
        for i, x in enumerate(lines):
            # the landing of a try range: everything is read from the context, so it makes nothing stale
            x = re.sub(r"W3_TRY\(.*?no continuation of this try at the landing\"\);\}", "", x)
            if "W3_TRY(" in x:
                raise ValueError(f"a try landing of an unknown form: {x[:200]}")
            after = [at[t] for t in re.findall(r"\bgoto L([0-9a-f]+);", x)]
            if i + 1 < len(lines) and (x.startswith("if(") or not re.search(r"^switch\(|\breturn\b[^;]*;\}*$|\bgoto L[0-9a-f]+;$", x)):
                after.append(i + 1)
            back = re.search(r"@S[0-9a-f]+ (?:ret=)?\w+\(c\b[^;]*;@L([0-9a-f]+)~", x)
            if "@L" in x and not back:
                raise ValueError(f"registers read back, but not after a call: {x[:200]}")
            plan.append((after, effect(x)[2], int(back[1], 16) if back else None))
        stale = [0] * len(lines)
        stale[0] = arguments
        todo = list(range(len(lines)))
        while todo:
            i = todo.pop()
            after, written, back = plan[i]
            out = stale[i] | written if back is None else EVERY & ~back
            for j in after:
                if out & ~stale[j]:
                    stale[j] |= out
                    todo.append(j)
        keep = lambda m, differs: f"@S{int(m[1], 16) & differs:x} "
        for i, x in enumerate(lines):
            if "@S" in x:
                lines[i] = re.sub(r"@S([0-9a-f]+) ", functools.partial(keep, differs=stale[i] | plan[i][1]), x)
        return "\n".join(lines)

    def block(self, name: str, ins) -> str:
        """Straight code with all flags visible. The exit address goes to c->rip."""
        sem = self.sem
        sem.frame, sem.state, sem.weak = {"sp"}, None, False
        after = self.liveness(ins, set(), ALL)
        save = "c->cf=cf;c->zf=zf;c->sf=sf;c->of=of;c->pf=pf;"
        out = []
        for i, x in enumerate(ins):
            a, z, m, o = x
            k = self.flow(m)
            sem.at, sem.next = a, a + z
            go = lambda v: f"{{c->rip={v};{save}return;}}"
            if k == "ret":
                out.append(f"c->rip=P64(G(sp));G(sp)+={8 + int(o or '0', 0)};{save}return;")
            elif k == "jcc":
                out.append(f"if({sem.condition(m[1:])}){go(f'IMG+{int(o, 16):#x}')}{go(f'IMG+{a + z:#x}')}")
            elif k in ("jmp", "call"):
                t = f"IMG+{int(o, 16):#x}" if o.startswith("0x") else sem.get(operands(o)[0], 64)
                push = f"G(sp)-=8;Q64(G(sp),IMG+{a + z:#x});" if k == "call" else ""
                out.append(f"{{u64 t={t};{push}{go('t')}}}")
            else:
                out.append(self.one(x, after[i]))
        a, z, m, _ = ins[-1]
        if not self.flow(m):
            out.append(f"c->rip=IMG+{a + z:#x};{save}")
        body = "\n".join(x for x in out if x)
        body = self.storage(body, local=False)[0]  # blocks always work on the context
        return f"void {name}(Ctx*c){{u8 cf=c->cf,zf=c->zf,sf=c->sf,of=c->of,pf=c->pf;{PROLOGUE}\n{body}\n}}\n"


class Body:
    """The body of one function on its way to C. Lifter.function makes it and puts the function around it; each instruction adds
    its lines to out, with @S and @L (registers to write and to read again) for Lifter.storage to fill in."""

    def __init__(self, lifter: Lifter, fn: int, ranges):
        self.lifter, self.sem, self.fn = lifter, lifter.sem, fn
        self.args, self.proto, self.hooked = lifter.args, lifter.proto, lifter.hooked
        self.ins = lifter.decode(ranges)
        if self.sem.metadata:
            self.sem.metadata.check(ranges, self.ins)
        self.here = {x[0] for x in self.ins}
        self.after = lifter.liveness(self.ins, self.here, NONE)
        if lifter.entry_live:
            lifter.note(fn, "flags read before they are set: " + "".join(sorted(lifter.entry_live)))
        self.out: list[str] = []
        self.calls: set[int] = set()                            # functions that need a prototype
        self.labels = {t for x in self.ins for t in lifter.targets(x, self.here)[0]}
        self.landing = self.landings()
        self.labels |= {r for to in self.landing.values() for r in to.values() if r in self.here}
        self.steady = self.frame()
        self.sem.frame = set(self.steady)
        self.sem.state, self.sem.weak = None, fn in lifter.weak
        self.enters, self.exits = ("W3_WEAK_IN ", "W3_WEAK_OUT ") if self.sem.weak else ("", "")
        if self.sem.weak and self.landing:
            raise ValueError(f"f_{fn:x}: weak order with a call in a try range")
        # what fn hands back (args); tests/test_code.py also looks at the nonvolatiles that fn restored, which no caller reads
        self.kept = self.proto.leave_args(fn) | (self.proto.D.get(fn, 0) if self.hooked else 0) if self.args else 0

    def landings(self) -> dict[int, dict[int, int]]:
        """Address of a call in a try range -> {continuation as RtlUnwindEx gives it: label}."""
        f, out = self.lifter, {}
        if not self.hooked and f.guarded:
            for a, _, m, _ in self.ins:
                if f.flow(m) == "call" and (ts := f.caught_at(a)):
                    out[a] = {t: t if t in self.here else stub_target(f.read, t) for t in sorted(ts)}
        return out

    def frame(self) -> set[str]:
        """Registers that hold an address in the function's own stack frame at the entry, at every label and after every call."""
        return {"sp"} | ({"bp"} if self.lifter.frame_pointer(self.ins) else set())

    # ---- registers at the ends of the function and around calls, as masks; t: the other function, or "i" for one through a pointer
    def tail(self, t) -> str:
        """To write where fn ends in t."""
        p = self.proto
        if self.args:
            return f"{p.call(t)[0] & ~ARG_MASK | p.leave_args(self.fn):x}"
        return f"{EVERY if p is None else p.tail(self.fn, t):x}"

    def before(self, t, back: int) -> str:
        """To write before a call of t that comes back to back."""
        p = self.proto
        return f"{EVERY if p is None else (p.call(t)[0] | p.site(back)) & ~(ARG_MASK if self.args else 0):x}"

    def reread(self, t) -> str:
        """To read again after a call of t."""
        p = self.proto
        return f"{EVERY if p is None else p.call(t)[1] & ~(RET_MASK if self.args else 0):x}"

    @staticmethod
    def given(m: int, to: str) -> str:
        """The C arguments (args) of a function that reads the registers in m."""
        return ",".join(["c", *(f"R_{r}" if m & BIT[r] else "W3_ANY" for r in ARGS), to or "W3_ANY"])

    # ---- the ways out; name: the C function, to: the x86 address for one of the runtime, which has a form for args
    def jump(self, t, name: str, to: str = "") -> str:
        """The end of fn in another function. With args, what fn hands back goes along even when t does not
        read it: t gives back its rax and rsp, and may write its arguments to the context."""
        save = f"{self.exits}@S{self.tail(t)}"
        if not self.args:
            return f"{save} {name}(c,{to});return;" if to else f"{save} TAIL return {name}(c);"
        p = self.proto
        lost = p.lost(self.fn, t)
        go = f"{name}{'_args' if to else ''}({self.given(p.call(t)[0] | RET_MASK | self.kept, to)});"
        if not lost:
            return f"{save} TAIL return {go}"
        return f"{save} ret={go}" + "".join(f"c->{r}=R_{r};" for r in ARGS if lost & BIT[r]) + "return ret;"

    def enter(self, t, name: str, to: str, back: int) -> str:
        """A call. With args, what a catch continuation reads goes along even when t does not need it."""
        save, load = f"@S{self.before(t, back)}", f"@L{self.reread(t)}~"
        if not self.args:
            return f"{save} {name}(c{',' + to if to else ''});{load}"
        p = self.proto
        got = "R_ax=ret.ax;" if p.call(t)[1] & BIT["ax"] else ""
        return f"{save} ret={name}{'_args' if to else ''}({self.given(p.call(t)[0] | p.site(back), to)});{load}{got}R_sp=ret.sp;"

    def leave(self, t: int) -> str:
        """On to the address t: a label here, or another function."""
        f = self.lifter
        if t in self.here:
            return f"goto L{t:x};"
        if t in f.stubs:
            return f"{{{self.jump(f.stubs[t], 'w3_hook', f'IMG+{t:#x}')}}}"
        if t not in f.entries:
            f.red["jump to an address that is not a function"] += 1
            return f'RED({t:#x},"not a function");'
        self.calls.add(t)
        return f"{{{self.jump(t, f'f_{t:x}')}}}"

    # ---- instructions: (address, length, mnemonic, operands)
    def lift(self) -> None:
        f, sem, ins, out = self.lifter, self.sem, self.ins, self.out
        out.append(self.enters)
        if ins and ins[0][0] != self.fn:
            out.append(self.leave(self.fn))
            self.labels.add(self.fn)
        starts = {self.fn} | self.labels | {x[0] + x[1] for x in ins if f.flow(x[2]) == "jcc"} if self.hooked else ()
        if f.enter_all:
            self.labels |= starts & self.here
        kinds = {"ret": self.ret, "jcc": self.jcc, "jmp": self.jmp, "call": self.call}
        for i, x in enumerate(ins):
            a = x[0]
            if a in self.labels:
                out.append(f"L{a:x}:;")
                sem.state, sem.frame = None, set(self.steady)
            if a in starts:
                out.append(f"COV({len(f.blocks)});")
                f.blocks.append(a)
            sem.at, sem.next = a, a + x[1]
            sem.track_pc = f.in_seh(a)
            if step := kinds.get(f.flow(x[2])):
                step(x)
            else:
                self.plain(x, self.after[i])
            self.go_on(x, ins[i + 1][0] if i + 1 < len(ins) else None)

    def ret(self, x) -> None:
        a, _, _, o = x
        if self.lifter.in_seh(a):
            self.out.append("c->x86_pc=0;")
        if self.args:
            end = f"@S{self.kept:x} return (W3Ret){{R_ax,R_sp}};"
        else:
            end = f"@S{EVERY if self.proto is None else self.proto.leave(self.fn):x} return;"
        self.out.append(f"{self.exits}G(sp)+={8 + int(o or '0', 0)};{end}")

    def jcc(self, x) -> None:
        a, _, m, o = x
        dest = int(o, 16)
        stmt = self.leave(dest)
        if self.lifter.in_seh(a) and not self.lifter.in_seh(dest):
            stmt = f"{{c->x86_pc=0;{stmt}}}"
        self.out.append(f"if({self.sem.condition(m[1:])}){stmt}")

    def jmp(self, x) -> None:
        f, (a, _, _, o) = self.lifter, x
        if o.startswith("0x"):
            dest = int(o, 16)
            stmt = self.leave(dest)
            if f.in_seh(a) and dest not in f.entries and not f.in_seh(dest):
                stmt = "c->x86_pc=0;" + stmt
            self.out.append(stmt)
            return
        t = self.sem.get(operands(o)[0], 64)
        if a in f.tables:
            cases = "".join(
                f"case {t:#x}:" + ("c->x86_pc=0;" if f.in_seh(a) and not f.in_seh(t) else "") + f"goto L{t:x};"
                for t in dict.fromkeys(f.tables[a]))
            self.out.append(f"switch({t}-IMG){{{cases}default:RED({a:#x},\"jump table\");}}")
        elif self.args or self.hooked:
            self.out.append(f"{{u64 t={t};{self.jump('i', 'w3_hook' if self.hooked else 'w3_call', 't')}}}")
        else:
            self.out.append(f"c->rip={t};{self.jump('i', 'w3_jump')}")

    def call(self, x) -> None:
        f, sem, (a, z, _, o) = self.lifter, self.sem, x
        back = a + z
        push = f"{self.exits}G(sp)-=8;Q64(G(sp),IMG+{back:#x});"
        untry = ""
        if a in self.landing:
            push += self.catch(a)
            untry = f"W3_UNTRY(l_{a:x})"   # off the list after the call, in the scope of W3_TRY
        if not o.startswith("0x"):
            t = sem.get(operands(o)[0], 64)
            self.out.append(f"{{u64 t={t};{push}{self.enter('i', 'w3_hook' if self.hooked else 'w3_call', 't', back)}{untry}}}")
        elif (t := int(o, 16)) in f.stubs:
            self.out.append(f"{push}{self.enter(f.stubs[t], 'w3_hook', f'IMG+{t:#x}', back)}{untry}")
        elif t in f.entries:
            self.calls.add(t)
            self.out.append(f"{push}{self.enter(t, f'f_{t:x}', '', back)}{untry}")
        else:
            f.red["call to an address that is not a function"] += 1
            self.out.append(f'RED({t:#x},"not a function");')
        self.out.append(self.enters)
        if f.in_seh(a):
            self.out.append(f"c->x86_pc={a:#x};")
            if not f.in_seh(back):
                self.out.append("c->x86_pc=0;")
        sem.state, sem.frame = None, set(self.steady)

    def catch(self, a: int) -> str:
        """The landing of the call at a. The frame's rsp names it; after the longjmp every register is in c."""
        cases = "".join(
            (f"case {t:#x}:" + ("c->x86_pc=0;" if not self.lifter.in_seh(r) else "") + f"goto L{r:x};" if r in self.here
             else f'case {t:#x}:w3_red(c,{t:#x},"continuation outside the function");')
            for t, r in self.landing[a].items())
        return (f"W3_TRY(l_{a:x},G(sp)+8){{@L{EVERY:x}~switch(c->rip-IMG){{{cases}}}"
                f'w3_red(c,{a:#x},"no continuation of this try at the landing");}}')

    def plain(self, x, live) -> None:
        """An instruction after which control goes on, or stops for good; it may move an address of the stack frame."""
        sem, (_, _, m, o) = self.sem, x
        ops = ()
        try:
            ops = operands(o) if not m.startswith("rep") and m != "(bad)" else ()
        except Unknown:
            pass
        self.out.append(self.lifter.one(x, live))
        stack = m == "mov" and ops[1].kind == "r" and ops[1].w == 64 and ops[1].reg in sem.frame or \
            m == "lea" and ops[1].base in sem.frame and not ops[1].index
        for r in writes(m, ops):
            if r not in self.steady:
                (sem.frame.add if stack and ops[0].w == 64 else sem.frame.discard)(r)

    def go_on(self, x, following: int | None) -> None:
        """From x to the address after it; following: the next instruction of the function's code, which may be elsewhere."""
        f, (a, z, m, _) = self.lifter, x
        falls, t = f.targets(x, self.here)[1], a + z
        if not falls:
            return
        if f.in_seh(a) and f.flow(m) != "call" and not f.in_seh(t):
            self.out.append("c->x86_pc=0;")
        if following == t:
            return
        if f.in_seh(a) and t not in f.entries and not f.in_seh(t):
            self.out.append("c->x86_pc=0;")
        if t in self.here or t in f.entries:
            self.out.append(self.leave(t))
            if t in self.here and t not in self.labels:
                self.labels.add(t)
                f.note(t, "label found late")
        else:
            self.out.append(f'RED({t:#x},"code ends here");')  # after a call that does not return
