#!/usr/bin/env python3
"""The reader of MSVC's volatile metadata (recomp/volatile_metadata.py) and what the lifter makes of it.

On a made-up image: a good table, and tables that are damaged, of an unknown version or at odds with the code,
which must stop the build. With --exe also the real one: every function holds its listed instructions.

Usage: uv run tests/test_volatile_metadata.py [--exe witcher3.exe --survey survey --name w3-pc-5.02]
"""
# /// script
# requires-python = ">=3.11"
# dependencies = ["capstone>=5", "pefile"]
# ///
from __future__ import annotations

import argparse
import re
import struct
import sys
from pathlib import Path
from types import SimpleNamespace

sys.path.insert(0, str(Path(__file__).resolve().parent.parent / "recomp"))
import volatile_metadata as vm  # noqa: E402
from lifter import Lifter  # noqa: E402

BASE, CODE, CONFIG = 0x140000000, 0x1000, 0x2000
# 1000 mov eax,[rcx]; 1002 mov [rdx],eax; 1004 lock inc dword ptr [rcx]; 1007 nop dword ptr [rax]; 100a ret
TEXT = bytes.fromhex("8b01 8902 f0ff01 0f1f00 c3")


def image(listed=(0x1000, 0x1004), ranges=((CODE, 0x20),), version=0x8003, size=24, config=0x140, pointer=True, code=TEXT):
    data = bytearray(0x1000)
    struct.pack_into("<I", data, 0, config)
    struct.pack_into("<Q", data, vm.POINTER, BASE + CONFIG + 0x200 if pointer else 0)
    vm.HEADER.pack_into(data, 0x200, size, version, version, CONFIG + 0x300, 4 * len(listed), CONFIG + 0x800, 8 * len(ranges))
    struct.pack_into(f"<{len(listed)}I", data, 0x300, *listed)
    for i, r in enumerate(ranges):
        struct.pack_into("<II", data, 0x800 + 8 * i, *r)
    memory = {CODE: code.ljust(0x100, b"\xcc"), CONFIG: bytes(data)}

    def read(rva, n):
        return next((b[rva - a:rva - a + n] for a, b in memory.items() if a <= rva < a + len(b)), b"")
    opt = SimpleNamespace(ImageBase=BASE, DATA_DIRECTORY=[SimpleNamespace(VirtualAddress=CONFIG)] * 11)
    sections = [SimpleNamespace(VirtualAddress=CODE, Misc_VirtualSize=0x100, Characteristics=0x60000020)]
    return SimpleNamespace(read=read, pe=SimpleNamespace(OPTIONAL_HEADER=opt, sections=sections))


def lifted(img, metadata) -> str:
    lifter = Lifter(img.read, {CODE}, {})
    lifter.sem.metadata = metadata
    return lifter.function(CODE, [(CODE, CODE + len(TEXT))])


def orders(text: str) -> list[str]:
    return re.findall(r"\b(W?[LS])32\(", text)


def refuses(why: str, make) -> None:
    try:
        make()
    except ValueError as e:
        assert why in str(e), f"{e} instead of {why}"
        return
    raise AssertionError(f"accepted, but: {why}")


def real(exe: Path, survey: Path, name: str) -> None:
    from image import Program
    p = Program(exe, survey, name)
    m, lift = p.metadata, p.lifter()
    assert m, "no volatile metadata"
    starts, inside = set(), 0
    for f, body in p.bodies.items():
        ins = lift.decode(body)
        m.check(body, ins)
        starts |= {x[0] for x in ins if x[0] in m.listed}
        inside += m.covers(f)
        # a locked instruction that the compiler covered but did not list would speak against the list
        bad = [hex(a) for a, _, i, o in ins if m.free(a) and ("lock" in i or i == "xchg" and "[" in o)]
        assert not bad, f"atomics that are not listed: {bad[:5]}"
    print(f"PASS {exe.name}: {len(m.sorted):,} listed, {len(starts):,} in known functions, {len(m.sorted) - len(starts):,} in code that nothing "
          f"refers to; the {len(m.ranges)} ranges hold {inside:,} of {len(p.bodies):,} functions; every atomic in them is listed")


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--exe", type=Path)
    ap.add_argument("--survey", type=Path, default=Path(__file__).resolve().parent.parent / "survey")
    ap.add_argument("--name", default="w3-pc-5.02")
    a = ap.parse_args()
    img = image()
    m = vm.read(img)
    assert m.free(0x1002) and not m.free(0x1000) and not m.free(0x1020) and m.covers(0x101F)
    assert orders(lifted(img, None)) == ["L", "S"]
    assert orders(lifted(img, m)) == ["L", "WS"]
    assert orders(lifted(img, vm.read(image(listed=(0x1004,))))) == ["WL", "WS"]
    assert orders(lifted(img, vm.read(image(listed=(), ranges=((0x1010, 8),))))) == ["L", "S"]
    print("PASS listed and uncovered accesses keep x86 order, the others lose it")
    assert vm.read(image(pointer=False)) is None and vm.read(image(config=0x100)) is None
    empty = vm.read(image(listed=(), ranges=(), version=0x8000))
    assert orders(lifted(img, empty)) == ["L", "S"]
    print("PASS a file without the metadata has none, and empty tables free nothing")
    refuses("not in order", lambda: vm.read(image(listed=(0x1004, 0x1000))))
    refuses("not in order", lambda: vm.read(image(listed=(0x1000, 0x1000))))
    refuses("outside the ranges", lambda: vm.read(image(listed=(0x1000, 0x1030))))
    refuses("overlap", lambda: vm.read(image(ranges=((CODE, 0x20), (0x1010, 0x20)))))
    refuses("not code", lambda: vm.read(image(ranges=((CODE, 0x20), (CONFIG, 0x20)))))
    refuses("unknown format", lambda: vm.read(image(version=0x8004)))
    refuses("unknown format", lambda: vm.read(image(size=32)))
    refuses("not an instruction", lambda: lifted(img, vm.read(image(listed=(0x1001,)))))
    refuses("not an instruction", lambda: lifted(img, vm.read(image(listed=(0x1007,)))))
    print("PASS damaged, unknown and contradicting tables stop the build")
    if a.exe:
        real(a.exe, a.survey.expanduser(), a.name)
    return 0


if __name__ == "__main__":
    sys.exit(main())
