#!/usr/bin/env python3
"""Thunks between the game's calls of imports (Win64) and the host's native functions (AAPCS64).

Reads the signatures of host/win32.sigs (format in its header) and writes thunks.c: for every
import a function `void t_<name>(Ctx *c)` that the dispatcher runs when the game calls the import's
address. A call has pushed its return address, so at entry c->sp points at it, the first four
arguments are in rcx/rdx/r8/r9 or xmm0-3 by position, and argument k >= 4 is at [rsp+0x28+8(k-4)].
The thunk reads them, calls the native `w3_<name>(...)`, writes rax or xmm0 and pops the return
address (c->sp += 8) like the callee's ret would.

w3_<name> is a weak reference (weak_import), with no default definition: host/ or runtime/ implement
the imports they know. An import nothing implements has impl 0 in w3_imports[] (GetProcAddress gives
0 for it) and its thunk stops with "[RED] unimplemented import <name> (<dll>)". The library must be
linked with -undefined dynamic_lookup (or -U per symbol) so that missing ones resolve to 0. A variadic import gets its fixed arguments and then a
pointer to the variadic ones: the thunk first stores rcx/rdx/r8/r9 into the caller's home space,
which makes all arguments one array on the stack (Win64 passes a variadic float in both registers).

Natives use the classes as C types of ctx.h: i8 s8, u8, i16 s16, u16, i32 s32, u32, i64 u64, f32,
f64, ptr void *, sret void * (the native fills it and returns void). host/win.h has the Windows names.

w3_imports[] (runtime/w3rt.h) has one row per import of the exe (an import by ordinal as "#<n>" and
under its name) and per (dll, name) of the dynamic list, sorted by dll, then name, in strcmp order.

Use from recomp/generate.py:
    thunks.thunks_c(exe, Path("host/win32.sigs"), thunks.dynamic_apis(Path("host/win32.sigs")))
or  recomp/thunks.py host/win32.sigs --exe witcher3.exe -o thunks.c
"""
from __future__ import annotations

import argparse
import re
import sys
from dataclasses import dataclass
from pathlib import Path

INT = {"i8": "s8", "u8": "u8", "i16": "s16", "u16": "u16", "i32": "s32", "u32": "u32", "i64": "u64", "ptr": "void *",
       "sret": "void *"}
FLOAT = {"f32": "f32", "f64": "f64"}
GPR = ("cx", "dx", "r8", "r9")


@dataclass(frozen=True)
class Sig:
    dll: str            # lower case, with its extension: "kernel32.dll"
    name: str           # as in the import table, C++ names decorated
    ret: str            # a class, "void" or "sret"
    args: tuple         # classes; "sret" where the hidden pointer goes; "..." last when variadic
    ordinal: int | None  # imported by ordinal
    dynamic: bool = False  # not imported: the game gets it from GetProcAddress ("# dynamic:")
    host: str | None = None  # "-> name": the host function is w3_<name>, not w3_<the import's name>

    @property
    def cn(self) -> str:
        """The C name of the thunk t_<cn> and of the host function w3_<cn>."""
        return self.host or c_name(self.name)

    @property
    def fixed(self) -> tuple:
        return self.args[:-1] if self.variadic else self.args

    @property
    def variadic(self) -> bool:
        return bool(self.args) and self.args[-1] == "..."


LINE = re.compile(r"(\S+) (\S+)\(([^()]*)\)(?: @(\d+))?(?: -> ([A-Za-z_]\w*))?$")


def parse(text: str) -> list[Sig]:
    sigs, dll = [], None
    for n, line in enumerate(text.splitlines(), 1):
        dynamic = "# dynamic:" in line
        line = line.split("#", 1)[0].strip()  # no import name has a '#'
        if not line:
            continue
        if line.startswith("["):
            dll = line[1:-1].lower()
            continue
        m = LINE.match(line)
        if not m or dll is None:
            raise ValueError(f"line {n}: cannot read {line!r}")
        args = tuple(a.strip() for a in m[3].split(",") if a.strip())
        s = Sig(dll, m[2], m[1], args, int(m[4]) if m[4] else None, dynamic, m[5])
        check(s, n)
        sigs.append(s)
    return sigs


def check(s: Sig, n: int) -> None:
    def bad(why):
        raise ValueError(f"line {n}: {s.name}: {why}")
    if s.ret not in (*INT, *FLOAT, "void") or s.ret == "sret" and s.args.count("sret") != 1:
        bad(f"return {s.ret!r}")
    if s.ret != "sret" and "sret" in s.args:
        bad("an sret argument without an sret return")
    for i, a in enumerate(s.args):
        if a not in INT and a not in FLOAT and not (a == "..." and i == len(s.args) - 1):
            bad(f"argument {i} {a!r}")


def c_name(name: str) -> str:
    """A C identifier for an import name: itself when it is one, else an escaped decorated name."""
    if re.fullmatch(r"[A-Za-z_]\w*", name):
        return name
    return "x_" + "".join(ch if ch.isalnum() else f"_{ord(ch):02x}" for ch in name)


def arg(k: int, cls: str) -> str:
    """The C expression for argument k of class cls, read from the context at the thunk's entry."""
    if cls in FLOAT:
        if k < 4:
            return f"F4(X({k}))[0]" if cls == "f32" else f"D2(X({k}))[0]"
        slot = f"P64(c->sp + {0x28 + 8 * (k - 4):#x})"
        return f"f32_((u32){slot})" if cls == "f32" else f"f64_({slot})"
    raw = f"G({GPR[k]})" if k < 4 else f"P64(c->sp + {0x28 + 8 * (k - 4):#x})"
    return f"({INT[cls]}){raw}"


def thunk(s: Sig) -> str:
    cn = s.cn
    params = [INT.get(a) or FLOAT[a] for a in s.fixed] + (["const u64 *"] if s.variadic else [])
    ret_t = "void" if s.ret in ("void", "sret") else INT.get(s.ret) or FLOAT[s.ret]
    decl = f"extern {ret_t} w3_{cn}({', '.join(params) or 'void'}) __attribute__((weak_import));\n"
    body = [f"    if (!w3_{cn}) unimplemented(c, \"{s.name}\", \"{s.dll.rsplit('.', 1)[0]}\");\n"]
    vals = [arg(k, a) for k, a in enumerate(s.fixed)]
    if s.variadic:
        body += [f"    Q64(c->sp + {8 + 8 * k:#x}, G({GPR[k]}));\n" for k in range(len(s.fixed), 4)]
        vals.append(f"(const u64 *)(c->sp + {8 + 8 * len(s.fixed):#x})")
    call = f"w3_{cn}({', '.join(vals)})"
    if s.ret == "sret":
        k = s.args.index("sret")
        body += [f"    u64 r = {'G(' + GPR[k] + ')' if k < 4 else f'P64(c->sp + {0x28 + 8 * (k - 4):#x})'};\n",
                 f"    {call};\n", "    G(ax) = r;\n"]
    elif s.ret == "void":
        body.append(f"    {call};\n")
    elif s.ret == "f32":
        body += [f"    f32 r = {call};\n", "    X(0) = setf32(VZERO, r);\n"]
    elif s.ret == "f64":
        body += [f"    f64 r = {call};\n", "    X(0) = setf64(VZERO, r);\n"]
    elif s.ret == "ptr":
        body += [f"    G(ax) = (u64){call};\n"]
    else:  # narrower integers come back zero-extended, as a mov into eax leaves them
        body += [f"    G(ax) = (u64)({INT[s.ret].replace('s', 'u')}){call};\n"]
    body.append("    c->sp += 8;\n")
    return decl + f"static void t_{cn}(Ctx *c) {{\n" + "".join(body) + "}\n"


HEADER = """\
// Generated by recomp/thunks.py from {src}: {n} imports. Do not edit.
#include "w3rt.h"
#include <stdio.h>

static void unimplemented(Ctx *c, const char *name, const char *dll) __attribute__((noreturn, cold));
static void unimplemented(Ctx *c, const char *name, const char *dll) {{
    static __thread char what[512];
    snprintf(what, sizeof what, "unimplemented import %s (%s)", name, dll);
    w3_red(c, 0, what);
}}

"""


def all_rows(sigs: list[Sig]) -> list[tuple[str, str, Sig]]:
    """A row per signature, and one more as "#<ordinal>" for an import by ordinal."""
    rows = [(s.dll, s.name, s) for s in sigs]
    return rows + [(s.dll, f"#{s.ordinal}", s) for s in sigs if s.ordinal is not None]


def generate(sigs: list[Sig], rows: list[tuple[str, str, Sig]] | None = None, src: str = "host/win32.sigs") -> str:
    """thunks.c: a thunk for every signature some row uses, and w3_imports[] with the rows."""
    rows = all_rows(sigs) if rows is None else rows
    used = list({id(r[2]): r[2] for r in rows}.values())
    names = {}
    for s in used:
        cn = s.cn
        old = names.setdefault(cn, s)
        if old is not s and (old.ret, old.args) != (s.ret, s.args):
            raise ValueError(f"two imports give the C name {cn}: {old} and {s}")
    table = sorted({(d, n): s for d, n, s in rows}.items(), key=lambda r: (r[0][0].encode(), r[0][1].encode()))
    out = [HEADER.format(src=src, n=len(table))]
    out += [thunk(s) for s in names.values()]  # one for a function that two DLLs have (ntdll, kernel32)
    # runtime/modules.c: w3_import searches it by dll (without case), then name (strcmp)
    out.append("\nconst W3Import w3_imports[] = {\n")
    out += [f'    {{"{d}", "{n}", t_{s.cn}, (const void *)w3_{s.cn}}},\n' for (d, n), s in table]
    out.append(f"}};\nconst u32 w3_import_count = {len(table)};\n")
    return "".join(out)


def exe_imports(exe: Path) -> list[tuple[str, str | int]]:
    """(dll in lower case, name or ordinal) of every import and delay import of a PE."""
    import pefile
    pe = pefile.PE(str(exe), fast_load=True)
    pe.parse_data_directories(directories=[pefile.DIRECTORY_ENTRY["IMAGE_DIRECTORY_ENTRY_IMPORT"],
                                           pefile.DIRECTORY_ENTRY["IMAGE_DIRECTORY_ENTRY_DELAY_IMPORT"]])
    out = []
    for attr in ("DIRECTORY_ENTRY_IMPORT", "DIRECTORY_ENTRY_DELAY_IMPORT"):
        for e in getattr(pe, attr, []):
            for i in e.imports:  # pefile names some ordinals itself: the table holds only the number
                out.append((e.dll.decode().lower(), i.ordinal if i.import_by_ordinal else i.name.decode()))
    return out


def dynamic_apis(sigs: Path) -> list[tuple[str, str]]:
    """(dll, name) of the signatures marked "dynamic:": what the game gets from GetProcAddress."""
    return [(s.dll, s.name) for s in parse(sigs.read_text()) if s.dynamic]


def thunks_c(exe: Path, sigs: Path, dynamic: list[tuple[str, str]], modules: list[Path] = ()) -> str:
    """thunks.c for an exe and the DLLs recompiled with it (modules): a row per import of them, except what one
    of these DLLs exports, which needs no thunk, and per (dll, name) of dynamic. Every one needs a
    signature in sigs: by dll and name (or ordinal), or for a dynamic one whose dll has none, the only
    signature with that name (api-ms-win-core-synch-l1-2-0.dll!SleepConditionVariableCS, xinput1_4.dll)."""
    all_sigs = parse(sigs.read_text())
    by_name = {(s.dll, s.name): s for s in all_sigs}
    by_ord = {(s.dll, s.ordinal): s for s in all_sigs if s.ordinal is not None}
    rows, missing = [], []
    inside = {m.name.lower() for m in modules}
    for dll, name in (i for image in (exe, *modules) for i in exe_imports(image) if i[0] not in inside):
        s = by_ord.get((dll, name)) if isinstance(name, int) else by_name.get((dll, name))
        if s is None:
            missing.append(f"{dll}!{name}")
        elif isinstance(name, int):
            rows += [(dll, f"#{name}", s), (dll, s.name, s)]
        else:
            rows.append((dll, name, s))
    for dll, name in dynamic:
        dll = dll.lower()
        s = by_name.get((dll, name))
        if s is None:
            same = [t for t in all_sigs if t.name == name]
            s = same[0] if len(same) == 1 else None
        if s is None:
            missing.append(f"{dll}!{name} (dynamic)")
        else:
            rows.append((dll, name, s))
    if missing:
        raise ValueError(f"{len(missing)} imports without a signature in {sigs}: " + ", ".join(missing))
    return generate(all_sigs, rows, sigs.name)


def write(sigs_path: Path, out: Path, exe: Path | None = None) -> int:
    """Writes thunks.c (for an exe and the dynamic list, or every signature without one); returns its
    rows. Keeps the file, and so its object in the cache, when nothing changed."""
    text = thunks_c(exe, sigs_path, dynamic_apis(sigs_path)) if exe else generate(parse(sigs_path.read_text()), src=sigs_path.name)
    if not out.exists() or out.read_text() != text:
        out.write_text(text)
    return int(re.search(r"w3_import_count = (\d+)", text)[1])


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("sigs", type=Path)
    ap.add_argument("--exe", type=Path, help="only the imports of this PE and the dynamic ones")
    ap.add_argument("-o", "--out", type=Path, required=True)
    a = ap.parse_args()
    print(f"{write(a.sigs, a.out, a.exe)} rows -> {a.out}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
