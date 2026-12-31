"""Compiler flags and the steps from lifted functions to a library."""
from __future__ import annotations

import subprocess
from pathlib import Path

RUNTIME = Path(__file__).resolve().parent.parent / "runtime"
# No contraction to fused operations, no errno from sqrt, signed overflow wraps, x86 memory has no types.
# The oldest macOS is the one of the native Mullion. apple-m4 is only for the order of instructions: tools/app.py checks
# that nothing in them needs more than an M1.
MACOS = "-mmacosx-version-min=15.0"
# What the applications ask for. The game wants Direct3D 12 with feature level 12_0, and Mullion has that only with Metal's
# placement sparse resources, which came with macOS 26.4: on an older one the code loads, and the game says that the GPU is too weak.
NEEDS = "26.4"
W3_CFLAGS = [MACOS, "-O2", "-mcpu=apple-m4", "-ffp-contract=off", "-fno-math-errno", "-fno-strict-aliasing", "-fwrapv", "-fno-stack-protector",
             "-flax-vector-conversions=all", "-w"]
# The code we write by hand (runtime/, host/), with warnings; -w is for what is generated. tests/test_warnings.py lets none through.
OWN_CFLAGS = [*(f for f in W3_CFLAGS if f != "-w"), "-Wall", "-Wextra", "-Wshadow", "-Wno-unused-parameter"]
FRAMEWORKS = ("AppKit", "AudioToolbox", "Carbon", "GameController", "CoreHaptics", "IOKit", "QuartzCore")  # what host/w3win takes from macOS


def frameworks(*more: str) -> list[str]:
    """The linker's options for a library or a program with the host in it."""
    return [y for x in (*FRAMEWORKS, *more) for y in ("-framework", x)]


def language(src: Path, *more: str) -> list[str]:
    """What the .m files need beside the flags above; more: only for them."""
    return ["-fobjc-arc", *more, "-x", "objective-c"] if src.suffix == ".m" else []


def table(functions, try_scopes=(), modules=()) -> str:
    """Dispatch table, the __try/__except ranges and the DLLs whose code is in the library too.
    try_scopes: (begin, end, filter) sorted by begin; modules: (file name, place, SizeOfImage, TimeDateStamp)."""
    fs = sorted(functions)
    scopes = sorted(try_scopes)
    out = '#include "w3rt.h"\n' + "".join(f"void f_{f:x}(Ctx*);" for f in fs) + "\nconst W3Function w3_functions[]={" \
        + ",".join(f"{{{f:#x},f_{f:x}}}" for f in fs) + f"}};\nconst u32 w3_function_count={len(fs)};\n"
    if scopes:
        out += "const W3TryScope w3_try_scopes[]={" + ",".join(f"{{{a:#x},{b:#x},{f:#x}}}" for a, b, f in scopes) + "};\n"
    else:
        out += "const W3TryScope w3_try_scopes[1]={{0,0,0}};\n"
    out += f"const u32 w3_try_scope_count={len(scopes)};\n"
    if modules:  # without any, runtime/image.c has an empty table
        out += "const W3Module w3_modules[]={" + ",".join(f'{{"{n}",{a:#x},{size:#x},{stamp:#x}}}' for n, a, size, stamp in modules) + "};\n"
        out += f"const u32 w3_module_count={len(modules)};\n"
    return out


def library(out: Path, sources: list[Path], *flags: str) -> Path:
    subprocess.run(["clang", *W3_CFLAGS, *flags, f"-I{RUNTIME}", "-dynamiclib", *map(str, sources),
                    *(str(RUNTIME / x) for x in ("image.c", "dispatch.c", "float.c", "unaligned.c", "cpu.c", "fault.c")),
                    "-o", str(out)], check=True)
    return out


# How ordered loads and stores are done (runtime/ctx.h, W3_ORDER); the first is the default.
# full: check, but for every access, also those that the volatile metadata or [[weak_order]] free: when the game
# misbehaves and full does not, an access lost an order it needs.
ORDERS = ("check", "sigbus", "fence", "mixed", "full", "plain")


def order_flags(order: str, args: bool = False) -> list[str]:
    """args: registers as C arguments (Lifter.args), the way of the game's library."""
    flags = ["-DW3_ORDER=W3_ORDER_CHECK", "-DW3_FULL_ORDER"] if order == "full" else [f"-DW3_ORDER=W3_ORDER_{order.upper()}"]
    return [*flags, "-DW3_ARGS"] if args else flags
