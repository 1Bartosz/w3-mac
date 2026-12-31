#!/usr/bin/env python3
"""Recompile a whole executable: x86-64 image -> C -> arm64 library.

Everything goes to <work>/<sha256 of the image>/, never into the repository:
  c/NNNN.c, o/<hash>.o   generated code and its objects; an object is reused while its source, the
                         runtime headers, the flags and the compiler stay the same
  red.tsv                every place that stops with [RED]: function, address, kind, reason
  libw3game.dylib        all functions, the dispatch table, the host import table, the runtime and
                         the host functions of host/w3win
  libw3gfx.dylib         with --mullion: D3D12 and DXGI for the game (host/w3dx, recomp/com.py)
  gfx/<name>-<hash>.o    its objects; one is reused while the preprocessed source, the flags and the compiler stay the same
  w3run                  the program that starts the image with that library (runtime/main.c)
  regs-<key>.tsv         R, W, A, D of every function (recomp/regs.py)
By default registers live in local variables, calls pass the general ones as C arguments and calls
and exits write only what recomp/regs.py says (the protocol, c-proto/). --no-args (all registers
through the context), --locals and --ctx, for measurements, have their own c-<variant>/,
red-<variant>.tsv and library; --ctx uses c/.

Places that stop are of two kinds. "trap" is what the x86 code does itself: int3, __fastfail, a
division error, an index outside a jump table, the end of code after a call that never returns.
"open" is what the recompiler could not do; the run fails if there are any.

Usage: uv run recomp/generate.py <exe> --survey survey --name w3-pc-5.02 [--work ~/w3-work/gen] [--order check|sigbus|fence|mixed|plain] [--no-args | --locals | --ctx] [--mullion ~/w3-work/mullion-next] [--module x.dll=survey-name] [--no-compile]
A DLL of the game given with --module (its survey comes from tools/small_pe_survey.py) is lifted into the same library; w3run loads
it from the folder of the exe and binds the exe's imports from it to its exports.
"""
# /// script
# requires-python = ">=3.11"
# dependencies = ["capstone>=5", "pefile"]
# ///
from __future__ import annotations

import argparse
import collections
import concurrent.futures as cf
import dataclasses
import hashlib
import os
import re
import subprocess
import sys
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).parent))
from build import MACOS, ORDERS, OWN_CFLAGS, RUNTIME, W3_CFLAGS, frameworks, language, order_flags, table  # noqa: E402
from image import Program  # noqa: E402
from lifter import LOCALS  # noqa: E402
from regs import Protocol, protocol  # noqa: E402

PER_FILE = 300
PROCESS = ("teb.c", "enter.c", "modules.c", "except.c", "unwind.c", "fault.c")  # the runtime of a whole process; runtime/main.c is the program
HOST = RUNTIME.parent / "host"  # w3win and the other host libraries: every .c of these folders goes into the library
HOST_DIRS = ("w3win",)
TRAPS = ("int3", "__fastfail", "#DE in", "jump table", "end after")
THUNKS = 16 * 65536  # the thunk area, which runtime/image.c puts after the exe (W3_THUNKS of runtime/w3rt.h)


@dataclasses.dataclass(frozen=True)
class Settings:
    """What the command line decides, for every step and for the processes that lift."""
    exe: Path
    name: str                                    # of its survey
    survey: Path
    root: Path                                   # --work
    work: Path                                   # <root>/<sha256 of the exe>
    modules: list[tuple[Path, str, int, int, int]]  # places()
    variant: str                                 # -proto, -proto-noargs, -locals or nothing: each its own C, lists and library
    locals: bool                                 # as Lifter.locals, and the three after it
    args: bool
    proto: bool
    regs: Path | None                            # the protocol of the image that is lifted now
    order: str
    jobs: int
    runtime: Path
    clang: tuple[str, ...]                       # the compiler, and what the installer's own one needs beside the flags
    toolchain: Path | None
    mullion: Path | None
    sigs: list[Path]
    host: list[Path]
    compile: bool

    @property
    def c(self) -> Path:
        return self.work / ("c" + self.variant)

    @property
    def suffix(self) -> str:
        """Each order has its own library and program; the objects differ by their flags."""
        return ("" if self.order == ORDERS[0] else "-" + self.order) + self.variant

    def way(self, at: int) -> dict:
        """The attributes of a Lifter for an image at this place."""
        proto = Protocol.load(self.regs) if self.regs else None
        return {"locals": self.locals, "args": self.args, "proto": proto.move(at) if proto and at else proto}


def imports_c(exe: Path, modules: list[Path], extra: list[Path], work: Path) -> str:
    """thunks.c: the host import table of recomp/thunks.py from host/win32.sigs, then host/sigs/<sha256 of
    the exe>.sigs and those of its modules when there are any (their lines win over win32.sigs for the same dll and name: middleware
    whose API changed between versions), then any extra signatures."""
    from thunks import dynamic_apis, thunks_c  # noqa: PLC0415
    sigs = HOST / "win32.sigs"
    own = [HOST / "sigs" / f"{hashlib.sha256(x.read_bytes()).hexdigest()}.sigs" for x in (exe, *modules)]
    extra = [p for p in own if p.exists()] + list(extra)
    if extra:  # one file, as recomp/thunks.py reads it
        sigs, text = work / "sigs.txt", sigs.read_text() + "".join("\n" + p.read_text() for p in extra)
        sigs.write_text(text)
    return thunks_c(exe, sigs, dynamic_apis(sigs), modules)


def load(exe: Path, survey: Path, name: str, at: int) -> Program:
    p = Program(exe, survey, name)
    if at:
        p.move(at)
    return p


def places(exe: Path, modules: list[tuple[Path, str]]) -> list[tuple[Path, str, int, int, int]]:
    """(dll, survey name, place, SizeOfImage, TimeDateStamp): each DLL at a multiple of 16 MB after what is before it."""
    import pefile  # noqa: PLC0415
    out, end = [], pefile.PE(str(exe), fast_load=True).OPTIONAL_HEADER.SizeOfImage + 0x10000 + THUNKS
    for dll, name in modules:
        pe = pefile.PE(str(dll), fast_load=True)
        at = (end + 0xFFFFFF) & ~0xFFFFFF
        out.append((dll, name, at, pe.OPTIONAL_HEADER.SizeOfImage, pe.FILE_HEADER.TimeDateStamp))
        end = at + pe.OPTIONAL_HEADER.SizeOfImage
    return out


WORKER: tuple[Program, dict]  # of a process that lifts: its image and Settings.way


def start_worker(s: Settings, *image) -> None:
    global WORKER
    p = load(*image)
    WORKER = p, s.way(p.at)


def lift(job) -> tuple:
    """One C file. Written only when it changed, so that timestamps mean something."""
    path, fs = job
    p, way = WORKER
    lifter = p.lifter()
    vars(lifter).update(way)
    out, red = ['#include "ctx.h"\n' + (LOCALS if lifter.locals else "")], []
    for f in fs:
        text = lifter.function(f, p.bodies[f])
        out.append(text)
        red += [(f, int(a, 16), w) for a, w in re.findall(r'RED\((0x[0-9a-f]+),"([^"]*)"\)', text)]
    body = "".join(out)
    if not path.exists() or path.read_text() != body:
        path.write_text(body)
    return hashlib.sha256(body.encode()).hexdigest(), len(body), red, lifter.notes


def compile_one(cmd: list[str], out: Path) -> str:
    """Runs cmd, which ends in the source, unless out is there, and gives what the compiler says of an error.
    out gets its name only when it is whole."""
    if out.exists():
        return ""
    tmp = out.with_suffix(".tmp")
    r = subprocess.run([*cmd, "-o", str(tmp)], capture_output=True, text=True)
    if r.returncode:
        return f"{Path(cmd[-1]).name}: {r.stderr or f'the compiler ended with {r.returncode}'}"
    if r.stderr:  # warnings, of our own code only
        print(r.stderr, end="")
    tmp.rename(out)
    return ""


def own_sources(runtime: Path = RUNTIME) -> list[Path]:
    """The runtime and the host's C: the part of the library that does not come from the exe."""
    return [runtime / x for x in ("image.c", "dispatch.c", "float.c", "unaligned.c", "cpu.c", *PROCESS)] \
        + sorted(c for d in HOST_DIRS for c in (*(HOST / d).glob("*.c"), *(HOST / d).glob("*.m")))  # .m: AppKit (w3win)


def link_lld(toolchain: Path, objects: Path, lib: Path, libraries, *more) -> None:
    """The library with the toolchain's linker. libraries: what it takes from macOS, as text stubs or -framework options."""
    macos = MACOS.split("=")[1]
    subprocess.run([str(toolchain / "bin/ld64.lld"), "-dylib", "-arch", "arm64", "-platform_version", "macos", macos, macos, "-filelist", str(objects),
                    "-undefined", "dynamic_lookup", "-install_name", f"@rpath/{lib.name}", "-o", str(lib), *map(str, libraries), *more], check=True)


def graphics_commands(src: Path, o: Path, runtime: Path = RUNTIME) -> list[list[str]]:
    """How the objects of host/w3dx are made in o, with the headers of the Mullion in src. com_gen.inc is there first."""
    import com  # noqa: PLC0415
    d3d = [src / d for d in ("include/native/windows", "include/native/mingw14", "include/native/directx", "src/d3d12")]
    com.write(o / "com_gen.inc", [f"-I{d}" for d in d3d])
    # MetalFX for FidelityFX: Mullion's command list extension (src/d3d12/d3d12_interfaces.hpp, its IID from src/util)
    more = {"upscale": [src / "src/util"], "framegen": [src / "src/util", src / "src/winemetal"]}
    flags = [f for f in OWN_CFLAGS if f != "-fno-math-errno"]
    # -isystem: warnings are for our code, not for Mullion's headers
    out = [["clang++", "-std=c++20", *flags, *(y for d in (*d3d, *more.get(n, ())) for y in ("-isystem", str(d))), f"-I{o}", f"-I{runtime}",
            "-c", str(HOST / f"w3dx/{n}.cpp"), "-o", str(o / f"{n}.o")] for n in ("com", "objects", "structures", "constants", "queues", "upscale", "framegen", "prepare", "shaders")]
    return [*out, ["clang", *flags, f"-I{runtime}", "-c", str(HOST / "w3dx/handles.c"), "-o", str(o / "handles.o")]]


def graphics_objects(src: Path, o: Path, runtime: Path, jobs: int) -> list[Path]:
    """The objects of host/w3dx. The name of each has the hash of all it depends on: the compiler, the flags and the text after the
    preprocessor, with every header, ours, Mullion's or the SDK's, as the compiler finds them now. Ends the build at an error."""
    t = time.time()

    def one(cmd: list[str]) -> tuple[Path, bool, str]:
        *cc, _, source, _, named = cmd
        text = subprocess.run([*cc, "-E", source], capture_output=True)
        if text.returncode:
            return Path(named), False, f"{Path(source).name}: {text.stderr.decode(errors='replace')}"
        version = subprocess.run([cc[0], "--version"], capture_output=True, check=True).stdout
        key = hashlib.sha256(b"\0".join([version, *map(str.encode, cmd), text.stdout])).hexdigest()[:24]
        out = o / f"{Path(named).stem}-{key}.o"
        fresh = not out.exists()
        return out, fresh, compile_one([*cc, "-c", source], out)
    with cf.ThreadPoolExecutor(jobs) as pool:
        done = list(pool.map(one, graphics_commands(src, o, runtime)))
    if errors := [e for _, _, e in done if e]:
        sys.exit("\n".join(f"[RED] {e}" for e in errors))
    print(f"graphics: {sum(fresh for _, fresh, _ in done)} of {len(done)} files compiled in {time.time() - t:.1f} s")
    return [out for out, _, _ in done]


def graphics(s: Settings, game: Path) -> Path:
    """libw3gfx.dylib: the D3D12 and DXGI entry points of the game (host/w3dx) on the native Mullion in
    <mullion>/src, built in <mullion>/build (docs/building.md)."""
    built, o = s.mullion / "build/src", s.work / "gfx"
    o.mkdir(exist_ok=True)
    objects = graphics_objects(s.mullion / "src", o, s.runtime, s.jobs)
    libs = [built / x for x in ("d3d12/d3d12core.dylib", "dxgi/dxgi.dylib", "nativemetal/winemetal.dylib", "win32/w3win32.dylib")]
    out = s.work / f"libw3gfx{game.stem.removeprefix('libw3game')}.dylib"
    # w3_red is the program's, as for the game's library
    subprocess.run(["clang++", MACOS, "-dynamiclib", *map(str, objects), str(game), *map(str, libs), "-Wl,-U,_w3_red",
                    *(f"-Wl,-rpath,{x.parent}" for x in libs), "-install_name", f"@rpath/{out.name}", "-o", str(out)], check=True)
    return out


def never_returns(p: Program, roots) -> dict[int, bool]:
    """Can the function reach a ret? Calls count as coming back unless the callee is known not to."""
    lifter = p.lifter()
    code, todo = {}, list(roots)
    while todo:
        f = todo.pop()
        if f in code or f not in p.bodies:
            continue
        code[f] = {x[0]: x for x in lifter.decode(p.bodies[f])}
        todo += [int(o, 16) for _, _, m, o in code[f].values() if m in ("call", "jmp") and o.startswith("0x") and int(o, 16) not in code[f]]
    dead = dict.fromkeys(code, True)  # greatest set: start from "nobody returns", take back what is reached

    def returns(f: int) -> bool:
        seen, stack = set(), [f]
        while stack:
            a = stack.pop()
            if a in seen:
                continue
            if a not in code[f]:
                if not dead.get(a, False):
                    return True  # goes on in another function that returns
                continue
            seen.add(a)
            x = code[f][a]
            k = lifter.flow(x[2])
            if k == "ret" or k == "jmp" and not x[3].startswith("0x") and a not in p.tables:
                return True
            if k == "call" and x[3].startswith("0x") and dead.get(int(x[3], 16), False):
                continue
            if k in ("jmp", "jcc") and x[3].startswith("0x"):
                stack.append(int(x[3], 16))
            inside, falls = lifter.targets(x, code[f])
            stack += inside
            if falls and a + x[1] in code[f]:
                stack.append(a + x[1])
        return False
    known = p.no_return
    changed = True
    while changed:
        changed = False
        for f in code:
            if dead[f] and f not in known and returns(f):
                dead[f], changed = False, True
    return dead


class Part:
    """What lifting one image gives to the library."""

    def __init__(self, **k):
        self.__dict__.update(k)


def lift_image(s: Settings, prefix: str, image: Path, name: str, at: int) -> Part:
    """The C files of one image, and a report of what stops (RED) in them."""
    t = time.time()
    if s.proto:
        own = s.root / hashlib.sha256(image.read_bytes()).hexdigest()  # the registers in the image's own addresses
        s = dataclasses.replace(s, regs=protocol(image, s.survey, name, own, s.jobs).path)
    p = load(image, s.survey, name, at)
    fs = sorted(p.bodies)
    jobs = [(s.c / f"{prefix}{i // PER_FILE:04}.c", fs[i:i + PER_FILE]) for i in range(0, len(fs), PER_FILE)]
    with cf.ProcessPoolExecutor(s.jobs, initializer=start_worker, initargs=(s, image, s.survey, name, at)) as pool:
        done = list(pool.map(lift, jobs))
    red = [x for d in done for x in d[2]]
    notes = [x for d in done for x in d[3]]
    print(f"{len(fs):,} functions, {sum(d[1] for d in done) / 1e6:.0f} MB of C in {len(jobs)} files, {time.time() - t:.0f} s; "
          f"sha256 {hashlib.sha256(''.join(d[0] for d in done).encode()).hexdigest()[:16]}")

    # where the code of a function ends after a call: the callee must be one that never returns
    lifter, rows, callee = p.lifter(), [], {}
    for f, stop, why in red:
        if why == "code ends here":
            ins = [x for x in lifter.decode(p.bodies[f]) if x[0] < stop and x[2] == "call"]
            callee[f, stop] = int(ins[-1][3], 16) if ins and ins[-1][3].startswith("0x") else 0
    dead = never_returns(p, set(callee.values()))
    for f, stop, why in red:
        if (f, stop) in callee:
            t0 = callee[f, stop]
            why = f"end after a call of {t0:#x}" + ("" if dead.get(t0) else ", which may return")
        kind = "trap" if why.startswith(TRAPS) and "may return" not in why else "open"
        rows.append((f, stop, kind, why))
    kinds = collections.Counter((k, re.sub("0x[0-9a-f]+", "...", w)) for _, _, k, w in rows)
    for (k, w), n in sorted(kinds.items()):
        print(f"{'[RED] open' if k == 'open' else 'trap'}: {n:,} {w}")
    for x, text in notes:
        print(f"note: {x:#x} {text}")
    return Part(jobs=jobs, functions=fs, scopes=p.try_scopes, host=p.host, rows=rows)


def lift_all(s: Settings) -> list[Part]:
    """All images: their C, without files that an older run left, and the list of the places that stop."""
    s.work.mkdir(parents=True, exist_ok=True)  # a new image has no directory yet; protocol() writes into it
    for d in (s.c, s.work / "o"):
        d.mkdir(parents=True, exist_ok=True)
    parts = [lift_image(s, "", s.exe, s.name, 0)]
    parts += [lift_image(s, f"m{k}-", dll, name, at) for k, (dll, name, at, *_) in enumerate(s.modules, 1)]
    made = {j[0] for p in parts for j in p.jobs}
    for old in (*s.c.glob("[0-9]*.c"), *s.c.glob("m[0-9]*.c")):
        if old not in made:
            old.unlink()
    (s.work / f"red{s.variant}.tsv").write_text("function\taddress\tkind\treason\n"
                                                + "".join(f"{f:#x}\t{at:#x}\t{k}\t{w}\n" for p in parts for f, at, k, w in p.rows))
    return parts


def write_tables(s: Settings, parts: list[Part]) -> list[Path]:
    """The C of the library that is not lifted code: the dispatch table, the host's functions in the image and the imports."""
    texts = {"table.c": table([f for p in parts for f in p.functions], [x for p in parts for x in p.scopes], [(d.name, *x) for d, _, *x in s.modules]),
             "host.c": '#include "ctx.h"\n' + "".join(f'void {n}(Ctx*c){{RED({f:#x},"{n}");}}\n' for p in parts for f, n in p.host.items()),
             "thunks.c": imports_c(s.exe, [m[0] for m in s.modules], s.sigs, s.work)}
    for name, text in texts.items():
        (s.c / name).write_text(text)
    return [s.c / name for name in texts]


def compile_all(s: Settings, generated: list[Path]) -> list[Path] | None:
    """The objects of the library: of the C from the game, and of ours when no toolchain brings it. None after an error."""
    t = time.time()
    way = order_flags(s.order, s.args)
    ours = [*([] if s.toolchain else own_sources(s.runtime)), *(h.resolve() for h in s.host)]
    sources = [*generated, *ours]
    flags_of = [[*W3_CFLAGS, *way]] * len(generated) + [[*OWN_CFLAGS, *way]] * len(ours)
    version = subprocess.run([s.clang[0], "--version"], capture_output=True, text=True, check=True).stdout
    headers = [(s.runtime / h).read_text() for h in ("ctx.h", "w3rt.h")]
    host_h = "".join(h.read_text() for h in sorted(HOST.rglob("*.h")))  # only host code includes them
    objects = [s.work / "o" / (hashlib.sha256(("\0".join([version, *fl, *headers]) + src.read_text() + (host_h if HOST in src.parents else "")).encode()).hexdigest()[:24] + ".o")
               for src, fl in zip(sources, flags_of)]
    fresh = sum(not o.exists() for o in objects)
    commands = [[*s.clang, *fl, f"-I{s.runtime}", *language(src), "-c", str(src)] for src, fl in zip(sources, flags_of)]
    errors = []
    with cf.ThreadPoolExecutor(s.jobs) as pool:
        for i, e in enumerate(pool.map(compile_one, commands, objects), 1):
            errors += [e] if e else []
            if s.toolchain:
                print(f"compiled {i} of {len(sources)}", flush=True)  # the installer's window shows it
    print(f"{fresh} of {len(objects)} files compiled in {time.time() - t:.0f} s, {len(errors)} failed")
    for e in errors[:20]:
        print("[RED]", "\n".join(e.splitlines()[:6]))
    return None if errors else objects


def link_library(s: Settings, objects: list[Path]) -> Path:
    t = time.time()
    lib, listed = s.work / f"libw3game{s.suffix}.dylib", s.work / f"objects{s.suffix}.txt"
    if s.toolchain:
        objects = [*objects, *sorted((s.toolchain / "host").glob("*.o"))]
    listed.write_text("\n".join(map(str, objects)))
    if s.toolchain:
        link_lld(s.toolchain, listed, lib, sorted((s.toolchain / "stubs").glob("*.tbd")))
        print(f"linked in {time.time() - t:.0f} s: {lib}")
        return lib
    # w3_red is the program's: a test stops and reports, the game writes a log
    subprocess.run(["clang", MACOS, "-dynamiclib", "-filelist", str(listed), "-Wl,-undefined,dynamic_lookup",
                    *frameworks(), "-install_name", f"@rpath/{lib.name}", "-o", str(lib)], check=True)
    size = subprocess.run(["size", "-m", str(lib)], capture_output=True, text=True).stdout
    text = int(re.search(r"Section __text: (\d+)", size)[1])
    print(f"linked in {time.time() - t:.0f} s: {lib} ({text / 1e6:.0f} MB of code, {lib.stat().st_size / 1e6:.0f} MB file)")
    return lib


def link_program(s: Settings, lib: Path) -> None:
    """The graphics, when asked for, and the program that starts the image (runtime/main.c)."""
    gfx = [f"-Wl,-needed_library,{graphics(s, lib)}"] if s.mullion else []
    run = s.work / f"w3run{s.suffix}"
    subprocess.run(["clang", *OWN_CFLAGS, f"-I{s.runtime}", str(s.runtime / "main.c"), str(lib), "-Wl,-rpath,@executable_path",
                    *gfx, *frameworks(), "-o", str(run)], check=True)
    print(f"start it with: {run} [--names functions.tsv] [--trace-imports] {s.exe}")


def settings() -> Settings:
    """The command line."""
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("exe", type=Path)
    ap.add_argument("--survey", type=Path, required=True)
    ap.add_argument("--name", required=True)
    ap.add_argument("--work", type=Path, default=Path("~/w3-work/gen"))
    ap.add_argument("--order", choices=ORDERS, default=ORDERS[0], help="how ordered memory is done (runtime/ctx.h); plain only for measurements")
    ap.add_argument("--plain", dest="order", action="store_const", const="plain", help="the same as --order plain")
    ap.add_argument("--mullion", type=Path, help="folder with src/ and build/ of the native Mullion: graphics for the game (host/w3dx)")
    ap.add_argument("--locals", action="store_true", help="registers in locals, but every used one written and read at calls (no recomp/regs.py)")
    ap.add_argument("--ctx", action="store_true", help="registers in the context structure, for measurements")
    ap.add_argument("--no-args", action="store_true", help="registers go through the context at every call, not as C arguments")
    ap.add_argument("--module", action="append", default=[], metavar="DLL=SURVEY", help="a DLL of the game to recompile with it")
    ap.add_argument("--no-compile", action="store_true")
    ap.add_argument("--sigs", type=Path, action="append", default=[], help="more import signatures (tests: a DLL of their own)")
    ap.add_argument("--host", type=Path, action="append", default=[], help="more host C in the library (tests: their imports)")
    ap.add_argument("--jobs", type=int, default=os.cpu_count())
    ap.add_argument("--toolchain", type=Path, help="folder of tools/installer.py: its clang and lld, headers, the compiled runtime and "
                    "host; makes only the library, and needs nothing of Xcode")
    ap.add_argument("--runtime", type=Path, help="runtime sources and headers; default is runtime/")
    a = ap.parse_args()
    if a.locals and a.ctx:
        ap.error("--locals and --ctx exclude each other")
    runtime, clang, toolchain = a.runtime.expanduser().resolve() if a.runtime else RUNTIME, ("clang",), None
    if a.toolchain:
        toolchain = a.toolchain.expanduser().resolve()
        clang = (str(toolchain / "bin/clang"), "--no-default-config", "-target", f"arm64-apple-macos{MACOS.split('=')[1]}",
                 "-nostdlibinc", "-isystem", str(toolchain / "include"))
        if a.mullion or a.host or a.runtime or a.locals or a.ctx or a.no_args or a.order != ORDERS[0]:
            ap.error("--toolchain has its own runtime and host, made for the default way")
    proto = not (a.locals or a.ctx)
    args = proto and not a.no_args
    modules = places(a.exe, [(Path(d).expanduser(), n) for d, n in (m.rsplit("=", 1) for m in a.module)])
    root = a.work.expanduser()
    regs = os.environ.get("W3_REGS")  # by hand, with --locals or --ctx: a protocol from elsewhere; and W3_LOCALS=1 with --ctx
    return Settings(
        exe=a.exe, name=a.name, survey=a.survey.expanduser(), root=root, work=root / hashlib.sha256(a.exe.read_bytes()).hexdigest(), modules=modules,
        variant="-proto" if args else "-proto-noargs" if proto else "-locals" if a.locals else "",
        locals=a.locals or proto or os.environ.get("W3_LOCALS") == "1", args=args, proto=proto, regs=Path(regs) if regs else None,
        order=a.order, jobs=a.jobs, runtime=runtime, clang=clang, toolchain=toolchain, mullion=a.mullion.expanduser().resolve() if a.mullion else None,
        sigs=a.sigs, host=a.host, compile=not a.no_compile)


def main() -> int:
    s = settings()
    parts = lift_all(s)
    if not s.compile:
        return 0
    objects = compile_all(s, [*(j[0] for p in parts for j in p.jobs), *write_tables(s, parts)])
    if objects is None:
        return 1
    lib = link_library(s, objects)
    if s.toolchain:
        return 0
    link_program(s, lib)
    return 1 if any(kind == "open" for p in parts for _, _, kind, _ in p.rows) else 0


if __name__ == "__main__":
    sys.exit(main())
