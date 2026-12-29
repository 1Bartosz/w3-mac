"""Where exceptions come back into the program: try ranges and their continuations.

Every .pdata range whose unwind info names a handler from recomp/overrides is read:

- c_handlers (__C_specific_handler and kin): the SCOPE_TABLE after the handler RVA. A scope with a
  JumpTarget is a __try/__except: an exception raised in [Begin, End) continues at JumpTarget.
- fh4_handlers (__CxxFrameHandler4, __GSHandlerCheck_EH4): the first word of the handler data is
  the RVA of a compressed FuncInfo4. Its try blocks give the states each catch covers, its
  IP-to-state map the code of those states, and each catch lists its continuation addresses.
- fh3_handlers (__CxxFrameHandler3, __GSHandlerCheck_EH): the FuncInfo of the 0x1993052x format.
  A catch funclet returns its continuation in rax; it is read from the funclet's `lea rax, [rip+x]`.
  FH4 does the same for a catch whose data lists no continuation.

The result is a list of Try records: code ranges, all inside one .pdata function or funclet, and
the addresses execution may continue at when an exception raised there is caught. Only nonvolatile
registers survive into a continuation: the unwinder restores them, every other one is undefined.
"""
from __future__ import annotations

import re
import struct
from dataclasses import dataclass, field


@dataclass
class Try:
    begin: int                                  # the .pdata range the code is in
    ranges: list[tuple[int, int]]               # [start, end) of the guarded code
    targets: set[int] = field(default_factory=set)  # continuations
    kind: str = ""                              # "seh", "fh4", "fh3"
    filter: int = 0                             # SCOPE_TABLE filter RVA, or 0/1/-1 (SEH only)


def _handler(img, unwind: int):
    """(handler RVA, handler data RVA) of an unwind info with a handler, else None."""
    head = img.read(unwind, 4)
    if not (head[0] >> 3) & 3:
        return None
    h = unwind + 4 + 2 * (head[2] + (head[2] & 1))
    return img.u32(h), h + 4


class _Reader:
    """FH4 compressed encoding: the low bits of the first byte give the length."""

    def __init__(self, img, at: int):
        self.img, self.at = img, at

    def i(self) -> int:
        v = struct.unpack("<i", self.img.read(self.at, 4))[0]
        self.at += 4
        return v

    def byte(self) -> int:
        v = self.img.read(self.at, 1)[0]
        self.at += 1
        return v


def _length(b0: int) -> int:
    """Length of a compressed unsigned from its first byte: 0 -> 1, 01 -> 2, 011 -> 3, 0111 -> 4, 1111 -> 5."""
    for n in range(4):
        if not b0 >> n & 1:
            return n + 1
    return 5


def _u(r: _Reader) -> int:
    b = r.img.read(r.at, 5)
    n = _length(b[0])
    r.at += n
    return int.from_bytes(b[1:5], "little") if n == 5 else int.from_bytes(b[:n], "little") >> n


def _states(spans: list[tuple[int, int]], end: int) -> list[tuple[int, int, int]]:
    """IP-to-state entries (ip, state) -> [start, end, state) runs."""
    out = []
    for k, (ip, s) in enumerate(spans):
        z = spans[k + 1][0] if k + 1 < len(spans) else end
        if z > ip:
            out.append((ip, z, s))
    return out


def _fh4(img, begin: int, end: int, info: int, ends: dict[int, int], lost: list[int]) -> list[Try]:
    r = _Reader(img, info)
    flags = r.byte()
    is_catch, separated, bbt, unwind_map, try_map = flags & 1, flags & 2, flags & 4, flags & 8, flags & 16
    if bbt:
        _u(r)
    if unwind_map:
        r.i()
    if not try_map:
        return []
    d_try = r.i()
    d_ip = r.i()
    if separated:                               # one IP map per segment (the function and its funclets)
        s = _Reader(img, d_ip)
        d_ip = None
        for _ in range(_u(s)):
            start, disp = s.i(), s.i()
            if start == begin:
                d_ip = disp
        if d_ip is None:
            return []
    m = _Reader(img, d_ip)
    spans, ip = [], begin
    for _ in range(_u(m)):
        ip += _u(m)
        spans.append((ip, _u(m) - 1))
    runs = _states(spans, end)
    t = _Reader(img, d_try)
    out = []
    for _ in range(_u(t)):
        low, high, _catch_high, d_handlers = _u(t), _u(t), _u(t), t.i()
        h = _Reader(img, d_handlers)
        targets = set()
        for _ in range(_u(h)):
            hf = h.byte()
            if hf & 1:
                _u(h)
            if hf & 2:
                h.i()
            if hf & 4:
                _u(h)
            funclet = h.i()
            for _ in range(hf >> 4 & 3):
                targets.add(h.i() if hf & 8 else begin + _u(h))
            if not hf >> 4 & 3:                 # none in the data: the funclet returns it, as in FH3
                found, missing = returned(img, funclet, ends)
                targets |= found
                if missing:
                    lost.append(funclet)
        ranges = [(a, z) for a, z, s in runs if low <= s <= high]
        if ranges and targets:
            out.append(Try(begin, ranges, targets, "fh4"))
    return out


LEA_RAX = re.compile(rb"\x48\x8d\x05(....)", re.S)


def returned(img, funclet: int, ends: dict[int, int]) -> tuple[set[int], bool]:
    """Continuations a catch funclet returns in rax (`lea rax, [rip+x]` shortly before a ret), and
    whether it returns without one we can read. A funclet that never returns (it rethrows:
    _CxxThrowException(0, 0)) has none and is fine. The funclet is decoded: a 0xc3 byte inside an
    instruction (the ModRM of `add rax, rbx`) is no ret."""
    from capstone import CS_ARCH_X86, CS_MODE_64, Cs  # noqa: PLC0415
    code = img.read(funclet, ends.get(funclet, funclet) - funclet)
    ins = list(Cs(CS_ARCH_X86, CS_MODE_64).disasm_lite(code, 0))
    rets = [a for a, _, m, _ in ins if m == "ret"]
    found = {funclet + a + n + struct.unpack_from("<i", code, a + 3)[0] for a, n, _, _ in ins
             if n == 7 and LEA_RAX.fullmatch(code[a:a + n]) and any(a + n <= r < a + n + 16 for r in rets)}
    return found, not found and bool(rets)


def _fh3(img, begin: int, end: int, info: int, ends: dict[int, int], lost: list[int]) -> list[Try]:
    magic, _max_state, _unwind, n_try, d_try, n_ip, d_ip = struct.unpack("<7I", img.read(info, 28))
    if (magic & ~3) != 0x19930520:
        return []
    spans = [struct.unpack("<Ii", img.read(d_ip + 8 * k, 8)) for k in range(n_ip)]
    runs = _states([(ip, s) for ip, s in spans if begin <= ip < end], end)
    out = []
    for k in range(n_try):
        low, high, _catch_high, n_catch, d_catch = struct.unpack("<iiiiI", img.read(d_try + 20 * k, 20))
        targets = set()
        for c in range(n_catch):
            found, missing = returned(img, img.u32(d_catch + 20 * c + 12), ends)
            targets |= found
            if missing:
                lost.append(img.u32(d_catch + 20 * c + 12))
        ranges = [(a, z) for a, z, s in runs if low <= s <= high]
        if ranges and targets:
            out.append(Try(begin, ranges, targets, "fh3"))
    return out


def tries(img, overrides: dict) -> tuple[list[Try], list[str]]:
    """All try records of the image, and [RED] notes about what could not be read."""
    c = set(overrides.get("c_handlers", []))
    f4 = set(overrides.get("fh4_handlers", []))
    f3 = set(overrides.get("fh3_handlers", []))
    out, notes = [], []
    ends = {b: e for b, e, _ in img.runtime_functions()}
    if not (c and f4 and f3):
        notes.append("[RED] recomp/overrides lacks c_handlers, fh4_handlers or fh3_handlers: try ranges are incomplete")
    for b, e, u in img.runtime_functions():
        h = _handler(img, u)
        if h is None:
            continue
        handler, data = h
        if handler in c:
            for k in range(img.u32(data)):
                start, stop, filt, target = struct.unpack("<IIII", img.read(data + 4 + 16 * k, 16))
                if target:
                    out.append(Try(b, [(start, stop)], {target}, "seh", filt))
        elif handler in f4 | f3:
            lost = []
            out += (_fh4 if handler in f4 else _fh3)(img, b, e, img.u32(data), ends, lost)
            notes += [f"[RED] catch funclet {x:#x} (function {b:#x}) returns, but not after a lea rax: continuation unknown" for x in lost]
    return out, notes


def called(img, overrides: dict) -> dict[int, str]:
    """Code the language handlers call from their data, not from code: FH4 and FH3 unwind actions
    (destructors called with the object, unwind funclets), catch funclets, __except filters,
    __finally handlers, and from _ThrowInfo records the destructors of thrown objects and copy
    constructors of their types. Address -> what it is. A leaf destructor reached only this way has no other
    reference in the image, so the function lists must get it from here."""
    c = set(overrides.get("c_handlers", []))
    f4 = set(overrides.get("fh4_handlers", []))
    f3 = set(overrides.get("fh3_handlers", []))
    out: dict[int, str] = {}
    for b, e, u in img.runtime_functions():
        h = _handler(img, u)
        if h is None:
            continue
        handler, data = h
        if handler in c:
            for k in range(img.u32(data)):
                _start, _stop, filt, target = struct.unpack("<IIII", img.read(data + 4 + 16 * k, 16))
                if filt > 1:                                   # 0 and 1 are constants, not code
                    out.setdefault(filt, "__except filter" if target else "__finally handler")
        elif handler in f4:
            r = _Reader(img, img.u32(data))
            flags = r.byte()
            if flags & 4:
                _u(r)
            if flags & 8:
                m = _Reader(img, r.i())
                for _ in range(_u(m)):
                    kind = _u(m) & 3                           # NoUW, DtorWithObj, DtorWithPtrToObj, RVA
                    if kind:
                        out.setdefault(m.i(), "unwind funclet" if kind == 3 else "destructor (FH4 unwind map)")
                    if kind in (1, 2):
                        _u(m)
            if flags & 16:
                t = _Reader(img, r.i())
                for _ in range(_u(t)):
                    _u(t), _u(t), _u(t)
                    hr = _Reader(img, t.i())
                    for _ in range(_u(hr)):
                        hf = hr.byte()
                        if hf & 1:
                            _u(hr)
                        if hf & 2:
                            hr.i()
                        if hf & 4:
                            _u(hr)
                        out.setdefault(hr.i(), "catch funclet")
                        for _ in range(hf >> 4 & 3):
                            hr.i() if hf & 8 else _u(hr)
        elif handler in f3:
            info = img.u32(data)
            magic, n_unwind, d_unwind, n_try, d_try = struct.unpack("<5I", img.read(info, 20))   # maxState = unwind entries
            if (magic & ~3) != 0x19930520:
                continue
            for k in range(n_unwind):
                _to, action = struct.unpack("<iI", img.read(d_unwind + 8 * k, 8))
                if action:
                    out.setdefault(action, "unwind funclet")
            for k in range(n_try):
                _l, _h, _ch, n_catch, d_catch = struct.unpack("<iiiiI", img.read(d_try + 20 * k, 20))
                for q in range(n_catch):
                    out.setdefault(img.u32(d_catch + 20 * q + 12), "catch funclet")
    for calls in throw_infos(img).values():
        for t, what in calls.items():
            out.setdefault(t, what)
    return out


LEA_RDX = re.compile(rb"\x48\x8d\x15(....)", re.S)


def throw_infos(img) -> dict[int, dict[int, str]]:
    """_ThrowInfo records, found where code loads one for _CxxThrowException (`lea rdx, [rip+x]`),
    each with the code the handlers call from it: the destructor of the thrown object (pmfnUnwind)
    and the copy constructors of its catchable types. All are RVAs without relocations. A record is
    taken only if its whole shape holds: flags, a type array of 1-64 types, each a TypeDescriptor
    named .?A or .?AV and so on."""
    def code(r):
        return r == 0 or img.is_exec(r)

    out = {}
    for sec in img.pe.sections:
        if not sec.Characteristics & 0x20000000:
            continue
        base, raw = sec.VirtualAddress, img.read(sec.VirtualAddress, sec.Misc_VirtualSize)
        for m in LEA_RDX.finditer(raw):
            ti = base + m.end() + struct.unpack("<i", m.group(1))[0]
            if ti in out:
                continue
            try:
                attrs, unwind, forward, types = struct.unpack("<IIII", img.read(ti, 16))
                if attrs > 0x1F or not code(unwind) or not code(forward) or not types or img.is_exec(types):
                    continue
                n = img.u32(types)
                if not 1 <= n <= 64:
                    continue
                calls = {unwind: "destructor of a thrown object"} if unwind else {}
                for k in range(n):
                    ct = img.u32(types + 4 + 4 * k)
                    _props, td, _m, _p, _v, _size, copy = struct.unpack("<IIiiiII", img.read(ct, 28))
                    if not img.read(td + 16, 3).startswith(b".?A") or not code(copy):
                        raise ValueError
                    if copy:
                        calls[copy] = "copy constructor of a catchable type"
            except (ValueError, struct.error):
                continue
            out[ti] = calls
    return out


def stub_target(read, t: int) -> int | None:
    """FH4 puts some continuations after the function's .pdata range as a lone jmp back into it."""
    b = read(t, 5)
    if b[:1] == b"\xe9":
        return t + 5 + struct.unpack("<i", b[1:5])[0]
    if b[:1] == b"\xeb":
        return t + 2 + struct.unpack("<b", b[1:2])[0]
    return None
