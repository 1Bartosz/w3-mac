"""What each x86-64 instruction does, as C for runtime/ctx.h.

Works on the text of capstone (mnemonic and operands in Intel syntax), which is quick to get and
caches well. Covers every instruction form of W3 PC 4.04 and 5.01, but the ones of 5.01 behind CPU checks that
the port answers with no; anything else raises Unknown, and the
lifter puts a [RED] trap there.

Flags: an instruction computes only the flags that something reads later (`live`). A condition right
after the instruction that set the flags is written from its operands (a < b), which clang turns into
one compare; otherwise it reads the flag variables.
"""
from __future__ import annotations

import collections
import functools
import re

OLD_BASE = 0x140000000
ALL = frozenset("czsop")
NONE = frozenset()
WIDTH = {"byte": 8, "word": 16, "dword": 32, "qword": 64, "xmmword": 128, "ymmword": 256}
REGS: dict[str, tuple[str, int, bool]] = {}  # text -> (64-bit register, width, high byte)
for _n in ("ax", "bx", "cx", "dx"):
    REGS |= {"r" + _n: (_n, 64, False), "e" + _n: (_n, 32, False), _n: (_n, 16, False),
             _n[0] + "l": (_n, 8, False), _n[0] + "h": (_n, 8, True)}
for _n in ("si", "di", "bp", "sp"):
    REGS |= {"r" + _n: (_n, 64, False), "e" + _n: (_n, 32, False), _n: (_n, 16, False), _n + "l": (_n, 8, False)}
for _i in range(8, 16):
    REGS |= {f"r{_i}{s}": (f"r{_i}", w, False) for s, w in (("", 64), ("d", 32), ("w", 16), ("b", 8))}

CONDITIONS = {"o": "o", "b": "c", "ae": "c", "e": "z", "ne": "z", "be": "cz", "a": "cz", "s": "s", "ns": "s",
              "p": "p", "np": "p", "l": "so", "ge": "so", "le": "zso", "g": "zso", "no": "o"}
NEGATED = {"no": "o", "ae": "b", "ne": "e", "a": "be", "ns": "s", "np": "p", "ge": "l", "g": "le"}


class Unknown(Exception):
    pass


class Op:
    """kind: r register, x xmm, y ymm, i immediate, m memory."""
    __slots__ = ("kind", "w", "reg", "high", "n", "value", "seg", "base", "index", "scale", "addr32")

    def __init__(self, kind: str, w: int = 0):
        self.kind, self.w = kind, w
        self.reg = self.seg = self.base = self.index = None
        self.high = self.addr32 = False
        self.n = self.value = 0
        self.scale = 1

    def same(self, o: "Op") -> bool:
        return self.kind == o.kind and (self.reg, self.w, self.high, self.n) == (o.reg, o.w, o.high, o.n)


@functools.lru_cache(1 << 18)
def operand(t: str) -> Op:
    if t in REGS:
        o = Op("r")
        o.reg, o.w, o.high = REGS[t]
        return o
    if m := re.fullmatch(r"([xy])mm(\d+)", t):
        o = Op(m[1], 128 if m[1] == "x" else 256)
        o.n = int(m[2])
        return o
    if re.fullmatch(r"-?(0x[0-9a-f]+|\d+)", t):
        o = Op("i")
        o.value = int(t, 0)
        return o
    if m := re.fullmatch(r"(?:(\w+) ptr )?(?:(\w\w):)?\[(.+)\]", t):
        if m[1] and m[1] not in WIDTH:
            raise Unknown(t)
        o = Op("m", WIDTH.get(m[1], 0))
        o.seg = m[2]
        for sign, term in re.findall(r"(?:^|([+-]) )([^ ]+)", m[3]):
            if k := re.fullmatch(r"(\w+)\*(\d)", term):
                o.index, o.scale = REGS[k[1]][0], int(k[2])
                o.addr32 |= REGS[k[1]][1] == 32
            elif term in REGS or term == "rip":
                r = "rip" if term == "rip" else REGS[term][0]
                o.addr32 |= term != "rip" and REGS[term][1] == 32
                if o.base is None:
                    o.base = r
                else:
                    o.index = r
            else:
                v = int(term, 0)
                o.value += -v if sign == "-" else v
        return o
    raise Unknown(t)


@functools.lru_cache(1 << 18)
def operands(text: str) -> tuple[Op, ...]:
    return tuple(operand(t) for t in text.split(", ")) if text else ()


def condition_of(m: str) -> tuple[str, str] | None:
    """(kind, condition) of jcc, setcc, cmovcc."""
    for p, k in (("cmov", "cmov"), ("set", "set"), ("j", "j")):
        if m.startswith(p) and m[len(p):] in CONDITIONS:
            return k, m[len(p):]
    return None


ARITH = {"add", "sub", "cmp", "neg", "and", "or", "xor", "test", "xadd", "cmpxchg", "adc", "sbb"}
COMPARES = {"comiss", "ucomiss", "comisd", "ucomisd", "vcomiss", "vucomiss", "vcomisd", "vucomisd"}


@functools.lru_cache(1 << 16)
def flags_of(m: str, o: str) -> tuple[frozenset, frozenset, frozenset]:
    """(read, possibly written, certainly overwritten)"""
    if k := condition_of(m):
        return frozenset(CONDITIONS[k[1]]), NONE, NONE
    m = m.removeprefix("lock ")
    if m in ARITH:
        return (frozenset("c") if m in ("adc", "sbb") else NONE), ALL, ALL
    if m in COMPARES or m in ("pcmpistri", "pcmpestri", "popcnt", "ptest", "vptest", "umwait"):
        return NONE, ALL, ALL
    if m in ("inc", "dec"):
        return NONE, ALL - {"c"}, ALL - {"c"}
    if m in ("shl", "shr", "sar", "rol", "ror", "rcr"):
        w = ALL if m[0] == "s" else frozenset("co")
        sure = w if o.split(", ")[-1][0] in "0123456789" else NONE
        return (frozenset("c") if m == "rcr" else NONE), w, sure
    if m in ("mul", "imul"):
        return NONE, frozenset("co"), ALL      # the others are undefined
    if m in ("bt", "bts", "btr", "btc"):
        return NONE, frozenset("c"), frozenset("c")
    if m in ("bsf", "bsr"):
        return NONE, frozenset("z"), frozenset("z")
    if m == "andn":
        return NONE, ALL, ALL  # pf is undefined
    if m in ("tzcnt", "lzcnt"):
        return NONE, frozenset("cz"), frozenset("cz")
    if m.startswith(("repe cmps", "repne scas")):
        return NONE, ALL, NONE
    return NONE, NONE, NONE


# Packed operations on one 128-bit lane. {a} and {b} are the two sources.
F4OPS = {"addps": "+", "subps": "-", "mulps": "*", "divps": "/"}
PACKED = {
    **{k: f"(V)(F4({{a}}){v}F4({{b}}))" for k, v in F4OPS.items()},
    **{k.replace("ps", "pd"): f"(V)(D2({{a}}){v}D2({{b}}))" for k, v in F4OPS.items()},
    "minps": "minps({a},{b})", "maxps": "maxps({a},{b})", "haddps": "(V)vpaddq_f32(F4({a}),F4({b}))",
    "addsubps": "addsub({a},{b},0x80000000u,0)",
    **{k: "({a}&{b})" for k in ("andps", "andpd", "pand")}, **{k: "(~{a}&{b})" for k in ("andnps", "andnpd", "pandn")},
    **{k: "({a}|{b})" for k in ("orps", "orpd", "por")}, **{k: "({a}^{b})" for k in ("xorps", "xorpd", "pxor")},
    "unpcklps": "vzip1q_u32({a},{b})", "unpckhps": "vzip2q_u32({a},{b})", "punpckldq": "vzip1q_u32({a},{b})",
    **{k: "(V)vzip1q_u64(Q2({a}),Q2({b}))" for k in ("unpcklpd", "punpcklqdq", "movlhps")},
    **{k: "(V)vzip2q_u64(Q2({a}),Q2({b}))" for k in ("unpckhpd", "punpckhqdq")},
    "movhlps": "(V)vzip2q_u64(Q2({b}),Q2({a}))",
    "punpcklwd": "(V)vzip1q_u16(H8({a}),H8({b}))", "punpckhwd": "(V)vzip2q_u16(H8({a}),H8({b}))",
    "punpcklbw": "(V)vzip1q_u8(B16({a}),B16({b}))",
    "paddb": "(V)(B16({a})+B16({b}))", "paddw": "(V)(H8({a})+H8({b}))", "paddd": "({a}+{b})", "paddq": "(V)(Q2({a})+Q2({b}))",
    "psubb": "(V)(B16({a})-B16({b}))", "psubd": "({a}-{b})", "psubq": "(V)(Q2({a})-Q2({b}))",
    "paddsw": "(V)vqaddq_s16(SH8({a}),SH8({b}))", "psubsw": "(V)vqsubq_s16(SH8({a}),SH8({b}))",
    "pavgb": "(V)vrhaddq_u8(B16({a}),B16({b}))", "pmulld": "({a}*{b})", "pmullw": "(V)(H8({a})*H8({b}))",
    "pmulhw": "pmulhw({a},{b})", "pmaddwd": "pmaddwd({a},{b})",
    "pmuludq": "(V)vmull_u32(vmovn_u64(Q2({a})),vmovn_u64(Q2({b})))",
    "pmaxsw": "(V)vmaxq_s16(SH8({a}),SH8({b}))", "pmaxud": "vmaxq_u32({a},{b})",
    "pmaxsd": "(V)vmaxq_s32(SW4({a}),SW4({b}))", "pminsd": "(V)vminq_s32(SW4({a}),SW4({b}))",
    "psubw": "(V)(H8({a})-H8({b}))", "pcmpgtq": "(V)vcgtq_s64((int64x2_t)({a}),(int64x2_t)({b}))",
    "phaddd": "vpaddq_u32({a},{b})",
    "packsswb": "(V)vcombine_s8(vqmovn_s16(SH8({a})),vqmovn_s16(SH8({b})))",
    "psllvd": "sllvd({a},{b})", "psrlvd": "srlvd({a},{b})", "psravd": "sravd({a},{b})",
    "psllvq": "sllvq({a},{b})", "psrlvq": "srlvq({a},{b})",
    "packuswb": "(V)vcombine_u8(vqmovun_s16(SH8({a})),vqmovun_s16(SH8({b})))",
    "packssdw": "(V)vcombine_s16(vqmovn_s32(SW4({a})),vqmovn_s32(SW4({b})))",
    "pcmpeqb": "(V)vceqq_u8(B16({a}),B16({b}))", "pcmpeqw": "(V)vceqq_u16(H8({a}),H8({b}))",
    "pcmpeqd": "vceqq_u32({a},{b})", "pcmpeqq": "(V)vceqq_u64(Q2({a}),Q2({b}))",
    "pcmpgtw": "(V)vcgtq_s16(SH8({a}),SH8({b}))", "pcmpgtd": "vcgtq_s32(SW4({a}),SW4({b}))", "pshufb": "pshufb({a},{b})",
}
# {b} is the only source
UNARY = {
    "cvtdq2ps": "(V)vcvtq_f32_s32(SW4({b}))", "cvttps2dq": "cvtps(vrndq_f32(F4({b})))", "cvtps2dq": "cvtps(vrndiq_f32(F4({b})))",
    "sqrtps": "(V)vsqrtq_f32(F4({b}))", "sqrtpd": "(V)vsqrtq_f64(D2({b}))",
    "rcpps": "rcpps({b})", "rsqrtps": "rsqrtps({b})",
    "cvtdq2pd": "dq2pd({b})", "cvtps2pd": "(V)vcvt_f64_f32(vget_low_f32(F4({b})))", "cvtpd2ps": "pd2ps(D2({b}))",
    "cvtpd2dq": "cvtpd(vrndiq_f64(D2({b})))", "cvttpd2dq": "cvtpd(vrndq_f64(D2({b})))",
    "pmovsxwd": "(V)vmovl_s16(vget_low_s16(SH8({b})))", "pmovzxwd": "vmovl_u16(vget_low_u16(H8({b})))",
    "pmovsxdq": "(V)vmovl_s32(vget_low_s32(SW4({b})))",
    "pmovzxbd": "vmovl_u16(vget_low_u16(vmovl_u8(vget_low_u8(B16({b})))))",
    **{k: "{b}" for k in ("movaps", "movups", "movapd", "movupd", "movdqa", "movdqu", "movntdq")},
}
SCALAR = {"add": "{a}+{b}", "sub": "{a}-{b}", "mul": "{a}*{b}", "div": "{a}/{b}", "min": "minf{w}({a},{b})", "max": "maxf{w}({a},{b})"}
COMPARE = {"eq": "{a}=={b}", "lt": "{a}<{b}", "le": "{a}<={b}", "neq": "!({a}=={b})", "nlt": "!({a}<{b})", "nle": "!({a}<={b})",
           "gt_oq": "{a}>{b}", "gt": "{a}>{b}", "eq_os": "{a}=={b}", "lt_oq": "{a}<{b}", "le_oq": "{a}<={b}", "nle_uq": "!({a}<={b})"}
SHIFTS = {"psllq": "shlq", "psrlq": "shrq", "pslld": "shld", "psrld": "shrd", "psrad": "sard", "psraw": "sarw"}
PLAIN_LOAD = frozenset({"teb", "stack", "ro"})
PLAIN_STORE = frozenset({"teb", "stack"})
IGNORED = {"nop", "prefetchw", "prefetcht0", "prefetcht1", "prefetchnta", "fnclex", "fldcw", "rdsspq"}


class Semantics:
    """Writes one instruction at a time. Addresses are RVAs."""

    def __init__(self, relocs: frozenset[int] | set[int] = frozenset(), readonly=()):
        self.relocs = relocs
        self.readonly = tuple(readonly)              # (start, end) RVAs that nothing writes after loading
        self.census: collections.Counter | None = None  # (class, access, width) -> accesses, when set
        self.frame = {"sp"}                          # registers that hold a stack address for sure
        self.state: tuple | None = None              # how the current flags were made
        self.at = self.next = 0
        self.live = ALL
        self.weak = False                            # this function's memory needs no order (Lifter.weak)
        self.metadata = None                         # volatile_metadata.VolatileMetadata: what the compiler says needs order
        self.track_pc = False                        # stamp c->x86_pc before memory ops (inside __try)

    # ---- operands
    def address(self, o: Op, plus: int = 0) -> str:
        if o.seg not in (None, "gs", "ds", "ss", "cs", "es"):
            raise Unknown("segment " + o.seg)
        v = o.value + plus
        if o.base == "rip":
            return f"(IMG+{self.next + v:#x}ull)"
        parts = ["c->teb"] if o.seg == "gs" else []
        if o.base:
            parts.append(f"G({o.base})")
        if o.index:
            parts.append(f"G({o.index})" + (f"*{o.scale}" if o.scale > 1 else ""))
        if not parts:
            return self.number(v & (1 << 64) - 1, 64)
        t = "+".join(parts) + (f"{'-' if v < 0 else '+'}{abs(v):#x}" if v else "")
        return f"(u64)(u32)({t})" if o.addr32 else f"({t})"

    def number(self, v: int, w: int) -> str:
        if any(a in self.relocs for a in range(self.at + 1, self.next)):
            return f"(IMG+{(v & (1 << 64) - 1) - OLD_BASE:#x}ull)"
        return f"(u{w}){v & (1 << w) - 1:#x}ull"

    def kind(self, o: Op) -> str:
        """Where a memory operand points: teb, stack (the function's own frame), ro (image data that
        nothing writes after loading), rw (other image data), abs (a constant address) or ptr (anything else)."""
        if o.seg == "gs":
            return "teb"
        if o.base in self.frame:
            return "stack"
        if o.base == "rip":
            a = self.next + o.value
            return "ro" if any(s <= a < e for s, e in self.readonly) else "rw"
        return "abs" if o.base is None and o.index is None else "ptr"

    def plain(self, o: Op, store: bool = False) -> bool:
        """No order with other threads needed: the thread's own stack or TEB, and loads of data that
        never changes. A store there stays ordered: the runtime maps those pages read-only anyway."""
        return self.kind(o) in (PLAIN_STORE if store else PLAIN_LOAD)

    def _order(self, o: Op, w: int, store: bool) -> str:
        plain = self.plain(o, store)
        free = not plain and self.metadata is not None and self.metadata.free(self.at)
        if self.census is not None:
            kind = self.kind(o) if plain else "free" if free else "weak" if self.weak else self.kind(o)
            self.census[kind, "store" if store else "load", w] += 1
        if plain:
            return "Q" if store else "P"
        return ("WS" if store else "WL") if free or self.weak else "S" if store else "L"

    def _pc(self) -> str:
        """Side effect that records the x86 RVA before a memory access inside a __try scope."""
        return f"c->x86_pc={self.at:#x}," if self.track_pc else ""

    def load(self, o: Op, w: int, plus: int = 0) -> str:
        return f"({self._pc()}{self._order(o, w, False)}{w}({self.address(o, plus)}))"

    def store(self, o: Op, w: int, v: str, plus: int = 0) -> str:
        return f"{self._pc()}{self._order(o, w, True)}{w}({self.address(o, plus)},{v});"

    def get(self, o: Op, w: int = 0) -> str:
        """An integer operand as an unsigned value of its width."""
        w = w or o.w
        if o.kind == "r":
            return f"(u8)(G({o.reg})>>8)" if o.high else f"G({o.reg})" if o.w == 64 else f"(u{o.w})G({o.reg})"
        if o.kind == "i":
            return self.number(o.value, w)
        if o.kind == "m" and w <= 64:
            return self.load(o, w)
        raise Unknown("operand")

    def put(self, o: Op, v: str) -> str:
        if o.kind == "r":
            r = f"G({o.reg})"
            if o.high:
                return f"{r}=({r}&~0xff00ull)|(u64)(u8)({v})<<8;"
            return {64: f"{r}={v};", 32: f"{r}=(u32)({v});", 16: f"{r}=({r}&~0xffffull)|(u16)({v});",
                    8: f"{r}=({r}&~0xffull)|(u8)({v});"}[o.w]
        if o.kind == "m" and o.w <= 64:
            return self.store(o, o.w, v)
        raise Unknown("destination")

    def vec(self, o: Op, lane: int = 0) -> str:
        if o.kind in "xy":
            return f"{'XY'[lane]}({o.n})"
        if o.kind == "m" and o.w in (32, 64) and not lane:  # cvtps2pd, pmovsxwd: x86 reads no more, and more may not be there
            return f"setu{o.w}(VZERO,0,{self.load(o, o.w)})"
        if o.kind == "m":
            return self.load(o, 128, 16 * lane)
        raise Unknown("vector operand")

    def fp(self, o: Op, w: int) -> str:
        """A scalar float operand."""
        if o.kind == "x":
            return f"{'F4' if w == 32 else 'D2'}(X({o.n}))[0]"
        if o.kind == "m":
            return f"f{w}_({self.load(o, w)})"
        raise Unknown("float operand")

    def putv(self, o: Op, v: str, vex: bool) -> str:
        return f"X({o.n})={v};" + (f"Y({o.n})=VZERO;" if vex else "")

    # ---- flags
    def flags(self, **f: str) -> str:
        return "".join(f"{k}f={v};" for k, v in f.items() if k in self.live)

    def result(self, w: int) -> dict[str, str]:
        return {"z": "r==0", "s": f"(u8)(r>>{w - 1})", "p": "PAR(r)"}

    def sub_flags(self, w: int, a: str = "a", b: str = "b") -> str:
        """Flags of a - b; the operands stay in fa and fb for the next condition."""
        if not self.live:
            self.state = None
            return ""
        self.state = ("sub", w)
        return f"fa={a};fb={b};{{u{w} r=(u{w})({a}-{b});(void)r;" \
            + self.flags(c=f"{a}<{b}", o=f"(u8)(((u{w})(({a}^{b})&({a}^r)))>>{w - 1})", **self.result(w)) + "}"

    def result_flags(self, w: int, kind: str, **f: str) -> str:
        """Flags of a result r."""
        if not self.live:
            self.state = None
            return ""
        self.state = (kind, w)
        return "fa=r;" + self.flags(**f, **self.result(w))

    def condition(self, cc: str) -> str:
        if cc in NEGATED:
            return f"!({self.condition(NEGATED[cc])})"
        kind, w = self.state or ("", 0)
        if kind == "sub":
            a, b, s = f"(u{w})fa", f"(u{w})fb", f"(s{w})"
            t = {"e": f"{a}=={b}", "b": f"{a}<{b}", "be": f"{a}<={b}", "l": f"{s}fa<{s}fb", "le": f"{s}fa<={s}fb",
                 "s": f"{s}(fa-fb)<0"}.get(cc)
        elif kind in ("logic", "result"):
            t = {"e": f"(u{w})fa==0", "s": f"(s{w})fa<0"}.get(cc)
            if kind == "logic":
                t = t or {"l": f"(s{w})fa<0", "le": f"(s{w})fa<=0", "b": "0", "be": f"(u{w})fa==0", "o": "0"}.get(cc)
        elif kind == "float":
            a, b = f"fa{w}", f"fb{w}"
            t = {"b": f"!({a}>={b})", "be": f"!({a}>{b})", "e": f"!({a}<{b}||{a}>{b})", "p": f"({a}!={a}||{b}!={b})"}.get(cc)
        else:
            t = None
        return t or {"o": "of", "b": "cf", "e": "zf", "be": "(cf|zf)", "s": "sf", "p": "pf", "l": "(sf!=of)",
                     "le": "(zf|(sf!=of))"}[cc]

    # ---- instructions
    def emit(self, at: int, size: int, m: str, text: str, live: frozenset) -> str:
        """C for one instruction that does not change the flow."""
        self.at, self.next, self.live = at, at + size, live & flags_of(m, text)[1]
        ops = operands(text) if not m.startswith("rep") else ()
        if m.startswith("lock ") or m == "xchg" and "m" in (ops[0].kind, ops[1].kind):
            return self.atomic(m.removeprefix("lock "), ops)
        if k := condition_of(m):
            t = self.condition(k[1])
            if k[0] == "set":
                return self.put(ops[0], f"{t}?1:0")
            if k[0] == "cmov":  # the source is read and a 32-bit target is cleared above bit 31 in any case
                w = ops[0].w
                return f"{{u{w} v={self.get(ops[1], w)};{self.put(ops[0], f'{t}?v:{self.get(ops[0])}')}}}"
        f = getattr(self, "i_" + m.replace(" ", "_"), None)
        if f:
            return f(*ops)
        if m in IGNORED:
            return ""
        return self.vector(m, ops)

    def _binary(self, d: Op, s: Op, op: str, flags, write: bool = True) -> str:
        w = d.w
        if op == "^" and d.kind == "r" and d.same(s):
            return f"{{u{w} r=0;{self.put(d, 'r')}{flags(w)}}}"
        if d.kind == "m":
            return f"{{u64 m={self.address(d)};u{w} a={self._at(d, w)},b={self.get(s, w)},r=(u{w})(a{op}b);(void)r;" \
                   + (self._to(d, w, "r") if write else "") + flags(w) + "}"
        return f"{{u{w} a={self.get(d)},b={self.get(s, w)},r=(u{w})(a{op}b);(void)r;" + (self.put(d, "r") if write else "") + flags(w) + "}"

    def _at(self, o: Op, w: int) -> str:
        return f"{self._order(o, w, False)}{w}(m)"

    def _to(self, o: Op, w: int, v: str) -> str:
        return f"{self._order(o, w, True)}{w}(m,{v});"

    def _change(self, d: Op, make: str, flags: str) -> str:
        """d = r, where `make` declares r from a."""
        w = d.w
        if d.kind == "m":
            return f"{{u64 m={self.address(d)};u{w} a={self._at(d, w)};{make}{self._to(d, w, 'r')}{flags}}}"
        return f"{{u{w} a={self.get(d)};{make}{self.put(d, 'r')}{flags}}}"

    def add_flags(self, w: int) -> str:
        return self.result_flags(w, "result", c="r<a", o=f"(u8)(((u{w})((a^r)&(b^r)))>>{w - 1})")

    def logic_flags(self, w: int) -> str:
        return self.result_flags(w, "logic", c="0", o="0")

    def i_add(self, d, s): return self._binary(d, s, "+", self.add_flags)
    def i_sub(self, d, s): return self._binary(d, s, "-", self.sub_flags)
    def i_cmp(self, d, s): return self._binary(d, s, "-", self.sub_flags, False)
    def i_and(self, d, s): return self._binary(d, s, "&", self.logic_flags)
    def i_or(self, d, s): return self._binary(d, s, "|", self.logic_flags)
    def i_xor(self, d, s): return self._binary(d, s, "^", self.logic_flags)
    def i_test(self, d, s): return self._binary(d, s, "&", self.logic_flags, False)

    def _carry(self, d: Op, s: Op, sign: str) -> str:
        w = d.w
        wide = "u128" if w == 64 else "u64"
        over = "(a^r)&(b^r)" if sign == "+" else "(a^b)&(a^r)"
        t = self._change(d, f"u{w} b={self.get(s, w)};{wide} t=({wide})a{sign}b{sign}cf;u{w} r=(u{w})t;",
                         self.flags(c=f"(u8)(t>>{w}&1)", o=f"(u8)(((u{w})({over}))>>{w - 1})", **self.result(w)))
        self.state = None
        return t

    def i_adc(self, d, s): return self._carry(d, s, "+")
    def i_sbb(self, d, s): return self._carry(d, s, "-")

    def i_inc(self, d):
        return self._change(d, f"u{d.w} r=(u{d.w})(a+1);", self.result_flags(d.w, "result", o=f"r==(u{d.w})(1ull<<{d.w - 1})"))

    def i_dec(self, d):
        return self._change(d, f"u{d.w} r=(u{d.w})(a-1);", self.result_flags(d.w, "result", o=f"a==(u{d.w})(1ull<<{d.w - 1})"))

    def i_neg(self, d): return self._change(d, f"u{d.w} z=0;u{d.w} r=(u{d.w})-a;", self.sub_flags(d.w, "z", "a"))
    def i_not(self, d): return self._change(d, f"u{d.w} r=(u{d.w})~a;", "")

    def _shift(self, d: Op, s: Op, kind: str) -> str:
        w, top = d.w, 63 if d.w == 64 else 31
        n = str(s.value & top) if s.kind == "i" else f"((u8)G(cx)&{top})"
        if n == "0":
            return self.put(d, self.get(d)) if w == 32 else ""
        if kind == "shl":
            make, carry = f"u{w} r=(u{w})((u64)a<<n);", f"(u8)((u64)a>>({w}-n)&1)" if w == 64 else f"(u8)((u64)a<<n>>{w}&1)"
            over = f"(u8)(r>>{w - 1})^cy"
        elif kind == "shr":
            make, carry, over = f"u{w} r=(u{w})((u64)a>>n);", "(u8)((u64)a>>(n-1)&1)", f"(u8)(a>>{w - 1})"
        else:
            make, carry, over = f"u{w} r=(u{w})((s64)(s{w})a>>n);", f"(u8)((s64)(s{w})a>>(n-1)&1)", "0"
        if s.kind == "i":
            f = f"u8 cy={carry};(void)cy;" + self.result_flags(w, "result", c="cy", o=over) if self.live else ""
            self.state = self.state if self.live else None
        else:  # a count of zero leaves the flags alone
            f = f"if(n){{u8 cy={carry};(void)cy;" + self.flags(c="cy", o=over, **self.result(w)) + "}" if self.live else ""
            self.state = None
        return self._change(d, f"u32 n={n};{make}", f)

    def i_shl(self, d, s): return self._shift(d, s, "shl")
    def i_shr(self, d, s): return self._shift(d, s, "shr")
    def i_sar(self, d, s): return self._shift(d, s, "sar")

    def _rotate(self, d: Op, s: Op, left: bool) -> str:
        w = d.w
        n = f"{s.value & 0xFF}u" if s.kind == "i" else "(u8)G(cx)"
        k = "n" if left else f"({w}-n)"
        f = self.flags(c="(u8)(r&1)", o=f"(u8)((r>>{w - 1}^r)&1)") if left else \
            self.flags(c=f"(u8)(r>>{w - 1})", o=f"(u8)((r>>{w - 1}^r>>{w - 2})&1)")
        self.state = None
        return self._change(d, f"u32 k={n}&{63 if w == 64 else 31},n=k&{w - 1};u{w} r=n?(u{w})((u64)a<<{k}|(u64)a>>({w}-{k})):a;",
                            f"if(k){{{f}}}" if f else "")

    def i_rol(self, d, s): return self._rotate(d, s, True)
    def i_ror(self, d, s): return self._rotate(d, s, False)

    def i_rcr(self, d, s):
        if s.kind != "i" or s.value != 1:
            raise Unknown("rcr count")
        w = d.w
        t = self._change(d, f"u{w} r=(u{w})(a>>1|(u{w})cf<<{w - 1});",
                         self.flags(o=f"(u8)((r>>{w - 1}^r>>{w - 2})&1)", c="(u8)(a&1)"))
        self.state = None
        return t

    def _bit(self, d: Op, s: Op, change: str) -> str:
        w = d.w
        if d.kind == "m" and s.kind != "i":
            # a bit string: the signed index in the register reaches past the operand, w bits at a time
            k = f"(s64)(s{s.w}){self.get(s)}"
            f = self.flags(c="(u8)(a>>n&1)")
            self.state = None
            head = f"u64 m={self.address(d)}+(u64)(({k}>>{w.bit_length() - 1})*{w // 8});u32 n=(u32){k}&{w - 1};u{w} a={self._at(d, w)};"
            if not change:
                return f"{{{head}(void)a;{f}}}"
            return f"{{{head}u{w} r=(u{w})(a{change.format(f'(u{w})(1ull<<n)')});{self._to(d, w, 'r')}{f}}}"
        n = f"({self.get(s, 8) if s.kind == 'i' else self.get(s)}&{w - 1})"
        f = self.flags(c="(u8)(a>>n&1)")
        self.state = None
        if not change:
            return f"{{u{w} a={self.get(d)};u32 n={n};(void)a;(void)n;{f}}}"
        return self._change(d, f"u32 n={n};u{w} r=(u{w})(a{change.format(f'(u{w})(1ull<<n)')});", f)

    def i_bt(self, d, s): return self._bit(d, s, "")
    def i_bts(self, d, s): return self._bit(d, s, "|{}")
    def i_btr(self, d, s): return self._bit(d, s, "&~{}")
    def i_btc(self, d, s): return self._bit(d, s, "^{}")

    def _scan(self, d: Op, s: Op, low: bool) -> str:
        w, l = d.w, "ll" if d.w == 64 else ""
        f = self.flags(z="a==0")
        self.state = None
        v = f"__builtin_ctz{l}(a)" if low else f"{w - 1}-__builtin_clz{l}(a)"
        return f"{{u{w} a={self.get(s, w)};if(a){{{self.put(d, f'(u{w})({v})')}}}{f}}}"  # zero leaves the target alone

    def i_bsf(self, d, s): return self._scan(d, s, True)
    def i_bsr(self, d, s): return self._scan(d, s, False)

    def i_tzcnt(self, d, s):
        w, l = d.w, "ll" if d.w == 64 else ""
        self.state = None
        return f"{{u{w} a={self.get(s, w)},r=a?(u{w})__builtin_ctz{l}(a):{w};{self.put(d, 'r')}{self.flags(c='a==0', z='r==0')}}}"

    def i_lzcnt(self, d, s):
        w, l = d.w, "ll" if d.w == 64 else ""
        self.state = None
        n = f"__builtin_clz{l}(a)" if w >= 32 else f"(__builtin_clz(a)-{32 - w})"   # clz of a u16 counts the promoted u32
        return f"{{u{w} a={self.get(s, w)},r=a?(u{w}){n}:{w};{self.put(d, 'r')}{self.flags(c='a==0', z='r==0')}}}"

    def i_andn(self, d, a, b):
        self.state = None
        f = self.flags(c="0", z="r==0", s=f"r>>{d.w - 1}", o="0")
        return f"{{u{d.w} r=~{self.get(a)}&{self.get(b)};{self.put(d, 'r')}{f}}}"

    def i_shlx(self, d, a, n): return self.put(d, f"{self.get(a)}<<({self.get(n)}&{d.w - 1})")
    def i_shrx(self, d, a, n): return self.put(d, f"{self.get(a)}>>({self.get(n)}&{d.w - 1})")

    def i_crc32(self, d, s):
        """CRC-32C, the polynomial of arm64's crc32c*; a 64-bit target gets the 32-bit result."""
        f = {8: "b", 16: "h", 32: "w", 64: "d"}[s.w]
        return self.put(d, f"__builtin_arm_crc32c{f}((u32)G({d.reg}),{self.get(s)})")

    # AVX-512: runtime/cpu.c does not report it, and in W3 PC 5.01 every path to these runs only when
    # the CRT's __isa_available is 6, so a correct program does not get here
    def i_vpmullq(self, *ops): return f'RED({self.at:#x},"vpmullq (AVX-512) without AVX-512 in cpuid");'
    def i_vpsraq(self, *ops): return f'RED({self.at:#x},"vpsraq (AVX-512) without AVX-512 in cpuid");'

    def i_rdtsc(self): return "{u64 t=rdtsc_();G(ax)=(u32)t;G(dx)=t>>32;}"
    # WAITPKG: runtime/cpu.c does not report it, so a correct program does not get here
    def i_umonitor(self, a): return f'RED({self.at:#x},"umonitor without WAITPKG in cpuid");'
    def i_umwait(self, a): return f'RED({self.at:#x},"umwait without WAITPKG in cpuid");'

    def i_popcnt(self, d, s):
        self.state = None
        return f"{{u64 a={self.get(s, d.w)};{self.flags(z='a==0', c='0', s='0', o='0', p='0')}{self.put(d, '__builtin_popcountll(a)')}}}"

    def i_mov(self, d, s): return self.put(d, self.get(s, d.w))
    i_movabs = i_mov
    def i_movzx(self, d, s): return self.put(d, self.get(s))
    def i_movsx(self, d, s): return self.put(d, f"(u64)(s64)(s{s.w})({self.get(s)})")
    i_movsxd = i_movsx
    def i_lea(self, d, s): return self.put(d, self.address(s))
    def i_bswap(self, d): return self.put(d, f"__builtin_bswap{d.w}({self.get(d)})")
    def i_push(self, s): return f"{{u64 v={self.get(s, 64)};G(sp)-=8;Q64(G(sp),v);}}"
    def i_pop(self, d): return f"{{u64 v=P64(G(sp));G(sp)+=8;{self.put(d, 'v')}}}"
    def i_cdqe(self): return "G(ax)=(u64)(s64)(s32)G(ax);"
    def i_cwde(self): return "G(ax)=(u32)(s32)(s16)G(ax);"
    def i_cdq(self): return "G(dx)=(u32)((s32)G(ax)>>31);"
    def i_cqo(self): return "G(dx)=(u64)((s64)G(ax)>>63);"
    def i_pause(self): return "__builtin_arm_yield();"
    def i_sfence(self): return "FENCE();"
    i_lfence = i_sfence
    def i_cpuid(self): return "@S w3_cpuid(c);"
    def i_xgetbv(self): return "@S w3_xgetbv(c);"
    def i_int3(self): return f'RED({self.at:#x},"int3");'

    def i_int(self, n):
        if n.value != 0x29:
            raise Unknown("int")
        return f'RED({self.at:#x},"__fastfail");'

    def i_mul(self, s):
        w = s.w
        f = self.flags(c="h!=0", o="h!=0")
        self.state = None
        wide = {32: "u64", 64: "u128"}[w]
        return f"{{{wide} t=({wide})(u{w})G(ax)*{self.get(s)};u{w} h=(u{w})(t>>{w});G(ax)=(u{w})t;G(dx)=h;{f}}}"

    def i_imul(self, d, a=None, b=None):
        if a is None:
            w, wide = d.w, {32: "s64", 64: "s128"}[d.w]
            f = self.flags(c=f"t!=(s{w})t", o=f"t!=(s{w})t")
            self.state = None
            return f"{{{wide} t=({wide})(s{w})G(ax)*(s{w}){self.get(d)};G(ax)=(u{w})t;G(dx)=(u{w})(t>>{w});{f}}}"
        a, b = (d, a) if b is None else (a, b)
        w, wide = d.w, {16: "s32", 32: "s64", 64: "s128"}[d.w]
        f = self.flags(c=f"t!=(s{w})t", o=f"t!=(s{w})t")
        self.state = None
        return f"{{{wide} t=({wide})(s{w})({self.get(a, w)})*(s{w})({self.get(b, w)});{self.put(d, f'(u{w})t')}{f}}}"

    def i_div(self, s):
        self.state = None
        if s.w == 32:
            return f'{{u64 n=G(dx)<<32|(u32)G(ax);u64 d={self.get(s)};if(!d||n/d>>32)RED({self.at:#x},"#DE in div");G(ax)=n/d;G(dx)=n%d;}}'
        return f"{{u64 d={self.get(s)},m;G(ax)=w3_div128(c,{self.at:#x},G(dx),G(ax),d,&m);G(dx)=m;}}"

    def i_idiv(self, s):
        self.state = None
        if s.w == 32:
            return f"{{s64 n=(s64)(G(dx)<<32|(u32)G(ax)),d=(s32){self.get(s)};if(!d||(d==-1&&n==INT64_MIN)||n/d!=(s32)(n/d))" \
                   f'RED({self.at:#x},"#DE in idiv");G(ax)=(u32)(n/d);G(dx)=(u32)(n%d);}}'
        return f"{{s64 d=(s64){self.get(s)},m;G(ax)=(u64)w3_idiv128(c,{self.at:#x},G(dx),G(ax),d,&m);G(dx)=(u64)m;}}"

    def i_rep_stosb(self): return "REP_STOS(8)"
    def i_rep_stosw(self): return "REP_STOS(16)"
    def i_rep_stosd(self): return "REP_STOS(32)"
    def i_rep_stosq(self): return "REP_STOS(64)"
    def i_rep_movsb(self): return "REP_MOVS(8)"
    def i_rep_movsw(self): return "REP_MOVS(16)"
    def i_rep_movsd(self): return "REP_MOVS(32)"
    def i_rep_movsq(self): return "REP_MOVS(64)"

    def _compare_string(self, w: int, scan: bool) -> str:
        load = f"a=(u{w})G(ax),b=P{w}(G(di));" if scan else f"a=P{w}(G(si)),b=P{w}(G(di));G(si)+={w // 8};"
        f = self.sub_flags(w)
        self.state = None
        return f"while(G(cx)){{u{w} {load}G(di)+={w // 8};G(cx)--;{f}if(a{'==' if scan else '!='}b)break;}}"

    def i_repne_scasb(self): return self._compare_string(8, True)
    def i_repne_scasw(self): return self._compare_string(16, True)
    def i_repe_cmpsb(self): return self._compare_string(8, False)
    def i_repe_cmpsw(self): return self._compare_string(16, False)

    def atomic(self, m: str, ops: tuple[Op, ...]) -> str:
        d, w = ops[0], ops[0].w
        if d.kind != "m":
            raise Unknown("lock on a register")
        p = self.address(d)
        if self.census is not None:
            self.census[self.kind(d), "atomic", w] += 1
        stamp = f"c->x86_pc={self.at:#x};" if self.track_pc else ""
        v = self.get(ops[1], w) if len(ops) > 1 else "1"
        if m == "xchg":
            # Memory xchg goes through W3_XCHG. Yield on an unchanged swap stays off unless
            # W3_SPIN_YIELD is set; the spinlock measurement does not show a gain.
            return f"{{{stamp}u{w} v=W3_XCHG({w},{p},{v});{self.put(ops[1], 'v')}}}"
        if m in ("add", "xadd", "inc"):
            f = {"inc": lambda: self.result_flags(w, "result", o=f"r==(u{w})(1ull<<{w - 1})")}.get(m, lambda: self.add_flags(w))()
            back = self.put(ops[1], "a") if m == "xadd" else ""
            return f"{{{stamp}u{w} b={v},a=RMW({w},fetch_add,{p},b),r=(u{w})(a+b);(void)r;{back}{f}}}"
        if m == "dec":
            return f"{{{stamp}u{w} a=RMW({w},fetch_sub,{p},1),r=(u{w})(a-1);(void)r;" \
                   + self.result_flags(w, "result", o=f"a==(u{w})(1ull<<{w - 1})") + "}"
        if m in ("and", "or"):
            return f"{{{stamp}u{w} b={v},a=RMW({w},fetch_{m},{p},b),r=(u{w})(a{'&' if m == 'and' else '|'}b);(void)r;{self.logic_flags(w)}}}"
        if m == "cmpxchg":
            return f"{{{stamp}u{w} a=(u{w})G(ax),b=a;if(!CAS({w},{p},&b,{v})){self._acc(w)}{self.sub_flags(w)}}}"
        raise Unknown("lock " + m)

    def _acc(self, w: int) -> str:
        acc = Op("r", w)
        acc.reg = "ax"
        return "{" + self.put(acc, "b") + "}"

    # ---- x87: only the CRT's fmod
    def i_fld(self, s): return f"c->top=(c->top-1)&7;c->st[c->top]=f64_({self.get(s)});"
    def i_fstp(self, d): return self.put(d, "bits64(c->st[c->top])") + "c->top=(c->top+1)&7;"
    def i_fprem(self): return "c->st[c->top]=fmod(c->st[c->top],c->st[(c->top+1)&7]);"
    def i_fnstsw(self, d): return self.put(d, "c->top<<11")
    def i_fnstcw(self, d): return self.put(d, "0x27f")

    def i_ldmxcsr(self, s): return f"w3_set_mxcsr(c,{self.get(s)});"
    def i_stmxcsr(self, d): return self.put(d, "w3_get_mxcsr(c)")
    i_vldmxcsr, i_vstmxcsr = i_ldmxcsr, i_stmxcsr
    def i_vzeroupper(self): return "".join(f"Y({i})=VZERO;" for i in range(16))

    def i_pcmpistri(self, a, b, imm):
        self.state = None
        return f"{{Pcmpistri t=pcmpistri({self.vec(a)},{self.vec(b)},{imm.value:#x});G(cx)=t.cx;" \
               + self.flags(c="t.cf", z="t.zf", s="t.sf", o="t.of", p="0") + "}"

    def i_pcmpestri(self, a, b, imm):
        self.state = None
        return f"{{Pcmpistri t=pcmpxstri({self.vec(a)},{self.vec(b)},{imm.value:#x},1,(s64)(s32)G(ax),(s64)(s32)G(dx));G(cx)=t.cx;" \
               + self.flags(c="t.cf", z="t.zf", s="t.sf", o="t.of", p="0") + "}"
    i_vpcmpestri = i_pcmpestri

    def i_ptest(self, a, b):
        self.state = None
        hi = f"|({self.vec(a, 1)}&{self.vec(b, 1)})" if a.kind == "y" else ""
        hn = f"|(~{self.vec(a, 1)}&{self.vec(b, 1)})" if a.kind == "y" else ""
        return f"{{V z=({self.vec(a)}&{self.vec(b)}){hi},n=(~{self.vec(a)}&{self.vec(b)}){hn};" \
               + self.flags(z="vmaxvq_u32(z)==0", c="vmaxvq_u32(n)==0", s="0", o="0", p="0") + "}"
    i_vptest = i_ptest

    # ---- SSE and AVX
    def vector(self, m: str, ops: tuple[Op, ...]) -> str:
        vex = m[0] == "v"
        n = m[1:] if vex else m
        if n in ("comiss", "ucomiss", "comisd", "ucomisd"):
            w = 32 if n[-1] == "s" else 64
            self.state = ("float", w) if self.live else None
            a, b = f"fa{w}", f"fb{w}"
            return f"{a}={self.fp(ops[0], w)};{b}={self.fp(ops[1], w)};" + self.flags(
                z=f"!({a}<{b}||{a}>{b})", p=f"({a}!={a}||{b}!={b})", c=f"!({a}>={b})", o="0", s="0") if self.live else ""
        f = getattr(self, "v_" + n, None)
        if f:
            return f(vex, *ops)
        d = ops[0] if ops else None
        if d is None:
            raise Unknown(m)
        lanes = (0, 1) if any(o.kind == "y" for o in ops) else (0,)
        if n in UNARY and len(ops) == 2:
            if len(lanes) == 2 and n in ("cvtdq2pd", "cvtps2pd", "cvtpd2ps", "cvtpd2dq", "cvttpd2dq", "pmovsxdq", "pmovzxbd", "pmovzxwd"):
                raise Unknown(m + " on ymm")
            if n == "pmovsxwd" and len(lanes) == 2:
                return f"{{V b={self.vec(ops[1])};X({d.n})=(V)vmovl_s16(vget_low_s16(SH8(b)));Y({d.n})=(V)vmovl_high_s16(SH8(b));}}"
            return self.lanes(d, lanes, lambda i: UNARY[n].format(b=self.vec(ops[1], i)), vex)
        if n in PACKED and len(ops) in (2, 3):
            a, b = (ops[0], ops[1]) if len(ops) == 2 else (ops[1], ops[2])
            if a.kind == "x" and a.same(b) and PACKED[n] == "({a}^{b})":
                return self.lanes(d, lanes, lambda i: "VZERO", vex)
            return self.lanes(d, lanes, lambda i: self._two(PACKED[n], a, b, i), vex)
        if k := re.fullmatch(r"(add|sub|mul|div|min|max|sqrt|rcp)s([sd])", n):
            w = 32 if k[2] == "s" else 64
            a, b = (ops[0], ops[1]) if len(ops) == 2 else (ops[1], ops[2])
            x = self.fp(b, w)
            e = f"sqrt{'f' if w == 32 else ''}({x})" if k[1] == "sqrt" else f"RCP({x})" if k[1] == "rcp" else \
                SCALAR[k[1]].format(a=self.fp(a, w), b=x, w=w)
            return self.putv(d, f"setf{w}({self.vec(a)},{e})", vex)
        if k := re.fullmatch(r"cmp(\w+?)(ss|sd|ps|pd)", n):
            if k[1] not in COMPARE:
                raise Unknown(m)
            a, b = (ops[0], ops[1]) if len(ops) == 2 else (ops[1], ops[2])
            if k[2][0] == "s":
                w = 32 if k[2] == "ss" else 64
                t = COMPARE[k[1]].format(a=self.fp(a, w), b=self.fp(b, w))
                return self.putv(d, f"setu{w}({self.vec(a)},0,{t}?~0u{'ll' if w == 64 else ''}:0)", vex)
            if k[2] != "ps":
                raise Unknown(m)
            t = {"eq": "vceqq_f32({a},{b})", "neq": "~vceqq_f32({a},{b})", "lt": "vcltq_f32({a},{b})", "nlt": "~vcltq_f32({a},{b})",
                 "le": "vcleq_f32({a},{b})", "nle": "~vcleq_f32({a},{b})", "gt_oq": "vcgtq_f32({a},{b})", "gt": "vcgtq_f32({a},{b})",
                 "eq_os": "vceqq_f32({a},{b})", "lt_oq": "vcltq_f32({a},{b})", "le_oq": "vcleq_f32({a},{b})",
                 "nle_uq": "~vcleq_f32({a},{b})"}[k[1]]
            return self.lanes(d, lanes, lambda i: t.format(a=f"F4({self.vec(a, i)})", b=f"F4({self.vec(b, i)})"), vex)
        if n in SHIFTS:
            a, s = (ops[0], ops[1]) if len(ops) == 2 else (ops[1], ops[2])
            c = f"{s.value & 0xFF}" if s.kind == "i" else "n"
            return (f"{{u64 n=Q2({self.vec(s)})[0];" if s.kind != "i" else "{") \
                + self.lanes(d, lanes, lambda i: f"{SHIFTS[n]}({self.vec(a, i)},{c})", vex) + "}"
        if k := re.fullmatch(r"f(n?)m(add|sub|addsub|subadd)(132|213|231)(ss|sd|ps)", n):
            a, b, c = ops
            x, y, z = {"132": (a, c, b), "213": (b, a, c), "231": (b, c, a)}[k[3]]
            if k[4] != "ps":
                w = 32 if k[4] == "ss" else 64
                e = f"__builtin_fma{'f' if w == 32 else ''}({'-' if k[1] else ''}{self.fp(x, w)},{self.fp(y, w)}," \
                    f"{'-' if k[2] == 'sub' else ''}{self.fp(z, w)})"
                return self.putv(d, f"setf{w}(X({d.n}),{e})", vex)
            sign = {"add": "{}", "sub": "({}^vdupq_n_u32(0x80000000u))", "addsub": "({}^(V){{0x80000000u,0,0x80000000u,0}})",
                    "subadd": "({}^(V){{0,0x80000000u,0,0x80000000u}})"}[k[2]]
            neg = "-" if k[1] else ""
            return self.lanes(d, lanes, lambda i: f"fma4({neg}F4({self.vec(x, i)}),F4({self.vec(y, i)}),F4({sign.format(self.vec(z, i))}))", vex)
        raise Unknown(m)

    def _two(self, t: str, a: Op, b: Op, lane: int) -> str:
        return t.format(a=self.vec(a, lane), b=self.vec(b, lane))

    def lanes(self, d: Op, lanes, make, vex: bool) -> str:
        """Both lanes are computed before either is written."""
        if d.kind == "m":
            return "".join(self.store(d, 128, make(i), 16 * i) for i in lanes)
        if d.kind not in "xy":
            raise Unknown("vector destination")
        if len(lanes) == 1:
            return self.putv(d, make(0), vex)
        return f"{{V lo={make(0)},hi={make(1)};X({d.n})=lo;Y({d.n})=hi;}}"

    def _move_scalar(self, vex, w, d, s, t=None):
        if t is not None:
            return self.putv(d, f"setf{w}({self.vec(s)},{self.fp(t, w)})", vex)
        if d.kind == "m":
            return self.store(d, w, f"{'W4' if w == 32 else 'Q2'}(X({s.n}))[0]")
        if s.kind == "m":
            return self.putv(d, f"setu{w}(VZERO,0,{self.load(s, w)})", vex)
        return self.putv(d, f"setu{w}(X({d.n}),0,{'W4' if w == 32 else 'Q2'}(X({s.n}))[0])", vex)

    def v_movss(self, vex, *o): return self._move_scalar(vex, 32, *o)
    def v_movsd(self, vex, *o): return self._move_scalar(vex, 64, *o)

    def _move_int(self, vex, w, d, s):
        take = f"{'W4' if w == 32 else 'Q2'}(X({s.n}))[0]" if s.kind == "x" else self.get(s, w)
        return self.putv(d, f"setu{w}(VZERO,0,{take})", vex) if d.kind == "x" else self.put(d, take)

    def v_movd(self, vex, d, s): return self._move_int(vex, 32, d, s)
    def v_movq(self, vex, d, s): return self._move_int(vex, 64, d, s)

    def v_movlps(self, vex, d, s): return f"X({d.n})=setu64(X({d.n}),0,{self.get(s, 64)});"
    def v_movhps(self, vex, d, a, b=None):
        if d.kind == "m":   # the high half of a to memory
            return self.store(d, 64, f"Q2(X({a.n}))[1]")
        if b is None:       # SSE: the low half of d stays
            return f"X({d.n})=setu64(X({d.n}),1,{self.get(a, 64)});"
        return self.putv(d, f"setu64({self.vec(a)},1,{self.get(b, 64)})", vex)
    v_movhpd = v_movhps

    def _mask(self, d, s, f):
        n = {"movmskps": 4, "movmskpd": 2, "movmskb": 16}[f]   # the high lane's bits follow the low lane's
        return self.put(d, f"{f}({self.vec(s)})" + (f"|(u32){f}({self.vec(s, 1)})<<{n}" if s.kind == "y" else ""))

    def v_movmskps(self, vex, d, s): return self._mask(d, s, "movmskps")
    def v_movmskpd(self, vex, d, s): return self._mask(d, s, "movmskpd")
    def v_pmovmskb(self, vex, d, s): return self._mask(d, s, "movmskb")

    def _from_int(self, vex, w, d, a, b=None):
        a, b = (d, a) if b is None else (a, b)
        return self.putv(d, f"setf{w}({self.vec(a)},(f{w})(s{b.w}){self.get(b)})", vex)

    def v_cvtsi2ss(self, vex, *o): return self._from_int(vex, 32, *o)
    def v_cvtsi2sd(self, vex, *o): return self._from_int(vex, 64, *o)

    def _to_int(self, d, s, w, rounded):
        x = self.fp(s, w)
        return self.put(d, f"cvt{d.w}({f'rint(' if rounded else 'trunc('}(f64){x}))")

    def v_cvttss2si(self, vex, d, s): return self._to_int(d, s, 32, False)
    def v_cvttsd2si(self, vex, d, s): return self._to_int(d, s, 64, False)
    def v_cvtss2si(self, vex, d, s): return self._to_int(d, s, 32, True)
    def v_cvtsd2si(self, vex, d, s): return self._to_int(d, s, 64, True)

    def v_cvtss2sd(self, vex, d, a, b=None):
        a, b = (d, a) if b is None else (a, b)
        return self.putv(d, f"setf64({self.vec(a)},(f64){self.fp(b, 32)})", vex)

    def v_cvtsd2ss(self, vex, d, a, b=None):
        a, b = (d, a) if b is None else (a, b)
        return self.putv(d, f"setf32({self.vec(a)},(f32){self.fp(b, 64)})", vex)

    def _pick(self, vex, d, a, b, imm, make):
        lanes = (0, 1) if d.kind == "y" else (0,)
        return self.lanes(d, lanes, lambda i: make(self.vec(a, i), self.vec(b, i), imm.value, i), vex)

    def v_shufps(self, vex, d, a, b, imm=None):
        a, b, imm = (d, a, b) if imm is None else (a, b, imm)
        return self._pick(vex, d, a, b, imm, lambda x, y, v, i: f"__builtin_shufflevector({x},{y},{v & 3},{v >> 2 & 3},{4 + (v >> 4 & 3)},{4 + (v >> 6 & 3)})")

    def _dwords(self, vex, d, s, imm):
        return self._pick(vex, d, s, s, imm, lambda x, y, v, i: f"__builtin_shufflevector({x},VZERO,{v & 3},{v >> 2 & 3},{v >> 4 & 3},{v >> 6 & 3})")

    v_pshufd = _dwords

    def v_permilps(self, vex, d, s, c):
        if c.kind == "i":
            return self._dwords(vex, d, s, c)
        lanes = (0, 1) if d.kind == "y" else (0,)
        return self.lanes(d, lanes, lambda i: "({V a=%s,b=%s&vdupq_n_u32(3);(V){a[b[0]],a[b[1]],a[b[2]],a[b[3]]};})" % (self.vec(s, i), self.vec(c, i)), vex)

    def _words(self, vex, d, s, imm, high):
        v = imm.value
        p = [(v >> 2 * i & 3) + 4 * high for i in range(4)]
        p = ([0, 1, 2, 3] + p) if high else (p + [4, 5, 6, 7])
        return self.putv(d, f"(V)__builtin_shufflevector(H8({self.vec(s)}),H8(VZERO),{','.join(map(str, p))})", vex)

    def v_pshuflw(self, vex, d, s, imm): return self._words(vex, d, s, imm, 0)
    def v_pshufhw(self, vex, d, s, imm): return self._words(vex, d, s, imm, 1)

    def v_pblendw(self, vex, d, a, b, imm):
        p = ",".join(str(i + 8 * (imm.value >> i & 1)) for i in range(8))
        return self._pick(vex, d, a, b, imm, lambda x, y, v, i: f"(V)__builtin_shufflevector(H8({x}),H8({y}),{p})")

    def _bytes(self, vex, d, a, imm, left):
        a, imm = (d, a) if imm is None else (a, imm)
        n = min(imm.value, 16)
        p = ",".join(str(16 + i - n if left else i + n) for i in range(16))
        x, y = ("B16(VZERO)", f"B16({self.vec(a)})") if left else (f"B16({self.vec(a)})", "B16(VZERO)")
        return self.putv(d, f"(V)__builtin_shufflevector({x},{y},{p})", vex)

    def v_pslldq(self, vex, d, a, imm=None): return self._bytes(vex, d, a, imm, True)
    def v_psrldq(self, vex, d, a, imm=None): return self._bytes(vex, d, a, imm, False)

    def v_pextrw(self, vex, d, s, imm): return self.put(d, f"H8(X({s.n}))[{imm.value & 7}]")
    def v_pextrd(self, vex, d, s, imm): return self.put(d, f"X({s.n})[{imm.value & 3}]")

    def _insert(self, vex, w, d, a, b, imm):
        a, b, imm = (d, a, b) if imm is None else (a, b, imm)
        return self.putv(d, f"setu{w}({self.vec(a)},{imm.value & (128 // w - 1)},(u{w}){self.get(b, w)})", vex)

    def v_pinsrb(self, vex, d, a, b, imm=None): return self._insert(vex, 8, d, a, b, imm)
    def v_pinsrw(self, vex, d, a, b, imm=None): return self._insert(vex, 16, d, a, b, imm)
    def v_pinsrd(self, vex, d, a, b, imm=None): return self._insert(vex, 32, d, a, b, imm)
    def v_pinsrq(self, vex, d, a, b, imm=None): return self._insert(vex, 64, d, a, b, imm)

    def v_insertps(self, vex, d, a, b, imm=None):
        a, b, imm = (d, a, b) if imm is None else (a, b, imm)
        if b.kind == "m":   # from memory the source is the dword itself: count_s does not apply
            return self.putv(d, f"insertps({self.vec(a)},vdupq_n_u32({self.load(b, 32)}),{imm.value & 0x3f:#x})", vex)
        return self.putv(d, f"insertps({self.vec(a)},{self.vec(b)},{imm.value:#x})", vex)

    def v_blendvps(self, vex, d, a, b, mask=None):
        a, b, mask = (d, a, b) if mask is None else (a, b, mask)
        lanes = (0, 1) if d.kind == "y" else (0,)
        return self.lanes(d, lanes, lambda i: f"vbslq_u32((V)vshrq_n_s32(SW4({self.vec(mask, i)}),31),{self.vec(b, i)},{self.vec(a, i)})", vex)

    def v_insertf128(self, vex, d, a, b, imm):
        new, old = self.vec(b), self.vec(a, 1 - (imm.value & 1))
        lo, hi = (old, new) if imm.value & 1 else (new, old)
        return f"{{V lo={lo},hi={hi};X({d.n})=lo;Y({d.n})=hi;}}"

    def v_extractf128(self, vex, d, s, imm):
        v = self.vec(s, imm.value & 1)
        return self.store(d, 128, v) if d.kind == "m" else self.putv(d, v, vex)

    v_extracti128 = v_extractf128

    def v_broadcastf128(self, vex, d, s): return f"{{V v={self.vec(s)};X({d.n})=v;Y({d.n})=v;}}"

    def v_broadcastss(self, vex, d, s):
        v = f"X({s.n})[0]" if s.kind == "x" else self.load(s, 32)
        return f"{{V v=vdupq_n_u32({v});X({d.n})=v;Y({d.n})={'v' if d.kind == 'y' else 'VZERO'};}}"

    v_pbroadcastd = v_broadcastss

    def v_permpd(self, vex, d, s, imm):
        p = [imm.value >> 2 * i & 3 for i in range(4)]
        return f"{{uint64x2_t s[2]={{Q2({self.vec(s)}),Q2({self.vec(s, 1)})}};uint64x2_t lo={{s[{p[0] >> 1}][{p[0] & 1}],s[{p[1] >> 1}][{p[1] & 1}]}}," \
               f"hi={{s[{p[2] >> 1}][{p[2] & 1}],s[{p[3] >> 1}][{p[3] & 1}]}};X({d.n})=(V)lo;Y({d.n})=(V)hi;}}"

    v_permq = v_permpd

    ROUND = {0: "n", 1: "m", 2: "p", 3: "", 4: "i"}

    def v_roundps(self, vex, d, s, imm):
        f = f"vrnd{self.ROUND[imm.value & 7 if imm.value & 4 == 0 else 4]}q_f32"
        return self.lanes(d, (0, 1) if d.kind == "y" else (0,), lambda i: f"(V){f}(F4({self.vec(s, i)}))", vex)

    def v_roundss(self, vex, d, a, b, imm=None):
        if imm is None:   # SSE: roundss d, s, imm keeps the rest of d
            a, b, imm = d, a, b
        f = {0: "__builtin_roundevenf", 1: "floorf", 2: "ceilf", 3: "truncf"}.get(imm.value & 7, "rintf")
        return self.putv(d, f"setf32({self.vec(a)},{f}({self.fp(b, 32)}))", vex)

    def _dup(self, vex, d, s, odd):
        p = "1,1,3,3" if odd else "0,0,2,2"
        lanes = (0, 1) if d.kind == "y" else (0,)
        return self.lanes(d, lanes, lambda i: f"__builtin_shufflevector({self.vec(s, i)},VZERO,{p})", vex)

    def v_movshdup(self, vex, d, s): return self._dup(vex, d, s, True)
    def v_movsldup(self, vex, d, s): return self._dup(vex, d, s, False)

    def v_movddup(self, vex, d, s):
        if d.kind == "y":
            raise Unknown("movddup on ymm")
        v = f"Q2(X({s.n}))[0]" if s.kind == "x" else self.load(s, 64)
        return self.putv(d, f"(V)vdupq_n_u64({v})", vex)

    def _zxq(self, vex, d, s, f, x="zxq"):
        """pmovzx (pmovsx: x="sxq") to qwords from elements of f bits."""
        if s.kind == "m":
            w = (2 if d.kind == "x" else 4) * f
            v = f"setu{w}(VZERO,0,{self.load(s, w)})" if w <= 64 else self.load(s, w)
        else:
            v = f"X({s.n})"
        if d.kind == "y":
            return f"{{V v={v},lo={x}(v,{f},0),hi={x}(v,{f},1);X({d.n})=lo;Y({d.n})=hi;}}"
        return f"{{V v={v};{self.putv(d, f'{x}(v,{f},0)', vex)}}}"

    def v_pmovzxbq(self, vex, d, s): return self._zxq(vex, d, s, 8)
    def v_pmovzxwq(self, vex, d, s): return self._zxq(vex, d, s, 16)
    def v_pmovzxdq(self, vex, d, s): return self._zxq(vex, d, s, 32)
    def v_pmovsxbq(self, vex, d, s): return self._zxq(vex, d, s, 8, "sxq")
    def v_pmovsxwq(self, vex, d, s): return self._zxq(vex, d, s, 16, "sxq")

    def v_pextrb(self, vex, d, s, imm): return self.put(d, f"B16(X({s.n}))[{imm.value & 15}]")
    def v_pextrq(self, vex, d, s, imm): return self.put(d, f"Q2(X({s.n}))[{imm.value & 1}]")
    def v_extractps(self, vex, d, s, imm): return self.put(d, f"X({s.n})[{imm.value & 3}]")

    def v_blendps(self, vex, d, a, b, imm):
        return self._pick(vex, d, a, b, imm, lambda x, y, v, i: "__builtin_shufflevector(%s,%s,%s)" % (
            x, y, ",".join(str(j + 4 * (v >> (4 * i + j) & 1)) for j in range(4))))

    def v_blendvpd(self, vex, d, a, b, mask):
        lanes = (0, 1) if d.kind == "y" else (0,)
        return self.lanes(d, lanes, lambda i: f"(V)vbslq_u64((uint64x2_t)vshrq_n_s64((int64x2_t){self.vec(mask, i)},63),Q2({self.vec(b, i)}),Q2({self.vec(a, i)}))", vex)

    def _broadcast64(self, d, s):
        v = f"Q2(X({s.n}))[0]" if s.kind == "x" else self.load(s, 64)
        return f"{{V v=(V)vdupq_n_u64({v});X({d.n})=v;Y({d.n})={'v' if d.kind == 'y' else 'VZERO'};}}"

    def v_broadcastsd(self, vex, d, s): return self._broadcast64(d, s)
    def v_pbroadcastq(self, vex, d, s): return self._broadcast64(d, s)

    def v_pbroadcastw(self, vex, d, s):
        v = f"H8(X({s.n}))[0]" if s.kind == "x" else self.load(s, 16)
        return f"{{V v=(V)vdupq_n_u16({v});X({d.n})=v;Y({d.n})={'v' if d.kind == 'y' else 'VZERO'};}}"

    def v_cvtph2ps(self, vex, d, s):
        if d.kind == "y":
            return f"{{float16x8_t h=(float16x8_t){self.vec(s)};V lo=(V)vcvt_f32_f16(vget_low_f16(h)),hi=(V)vcvt_high_f32_f16(h);X({d.n})=lo;Y({d.n})=hi;}}"
        v = f"X({s.n})" if s.kind == "x" else f"setu64(VZERO,0,{self.load(s, 64)})"
        return self.putv(d, f"(V)vcvt_f32_f16(vget_low_f16((float16x8_t){v}))", vex)

    def v_cvtps2ph(self, vex, d, s, imm):
        hi = f"Y({s.n})" if s.kind == "y" else "VZERO"
        v = f"cvtps2ph(X({s.n}),{hi},{imm.value & 7})"
        if d.kind == "m":
            return self.store(d, 128, v) if s.kind == "y" else self.store(d, 64, f"Q2({v})[0]")
        return self.putv(d, v, vex) if s.kind == "y" else self.putv(d, f"setu64({v},1,0)", vex)

    def v_dpps(self, vex, d, a, b, imm=None):
        a, b, imm = (d, a, b) if imm is None else (a, b, imm)
        lanes = (0, 1) if d.kind == "y" else (0,)
        return self.lanes(d, lanes, lambda i: f"dpps({self.vec(a, i)},{self.vec(b, i)},{imm.value:#x})", vex)

    def v_perm2f128(self, vex, d, a, b, imm):
        v = imm.value
        s = f"{self.vec(a)},{self.vec(a, 1)},{self.vec(b)},{self.vec(b, 1)}"
        return f"{{V lo=perm2f128({s},{v & 15}),hi=perm2f128({s},{v >> 4});X({d.n})=lo;Y({d.n})=hi;}}"

    def v_pmaskmovd(self, vex, d, mask, s):
        if s.kind != "m":
            raise Unknown("vpmaskmovd to memory")   # only the load form so far
        lanes = (0, 1) if d.kind == "y" else (0,)
        e = lambda i, j: f"(s32){self.vec(mask, i)}[{j}]<0?{self.load(s, 32, 16 * i + 4 * j)}:0"
        parts = ",".join(f"{'lo' if i == 0 else 'hi'}=(V){{{','.join(e(i, j) for j in range(4))}}}" for i in lanes)
        return f"{{V {parts};X({d.n})=lo;Y({d.n})={'hi' if d.kind == 'y' else 'VZERO'};}}"

    def v_roundsd(self, vex, d, a, b, imm=None):
        if imm is None:   # SSE: roundsd d, s, imm keeps the upper half of d
            a, b, imm = d, a, b
        f = {0: "__builtin_roundeven", 1: "floor", 2: "ceil", 3: "trunc"}.get(imm.value & 7, "rint")
        return self.putv(d, f"setf64({self.vec(a)},{f}({self.fp(b, 64)}))", vex)
