"""An x86-64 PE file as the tools and the recompiler read it, and what they read next to it.

pe_survey.py, which takes a whole image apart, builds on this module. The generator needs nothing else of
tools/, so the installer carries this file (tools/installer.py)."""
from __future__ import annotations

import collections
import hashlib
import re
import struct
import tomllib
from collections.abc import Iterator
from pathlib import Path

import pefile

IMAGE_SCN_MEM_EXECUTE = 0x20000000
IMAGE_REL_BASED_DIR64 = 10
RIP = re.compile(r"\[rip ([+-]) (0x[0-9a-f]+|\d+)\]")


def load_overrides(image: Path) -> dict:
    """recomp/overrides/<sha256 of the image>.toml, or nothing."""
    sha = hashlib.sha256(image.read_bytes()).hexdigest()
    p = Path(__file__).resolve().parent.parent / "recomp" / "overrides" / f"{sha}.toml"
    return tomllib.loads(p.read_text()) if p.exists() else {}


class Image:
    """Raw-bytes view of a PE file with fast RVA reads (pefile is too slow at 100 MB)."""

    def __init__(self, pe: pefile.PE, data: bytes):
        self.pe = pe
        self.data = data
        self.base = pe.OPTIONAL_HEADER.ImageBase
        self.sections = []
        for s in pe.sections:
            name = s.Name.rstrip(b"\0").decode("latin-1")
            self.sections.append({
                "name": name,
                "rva": s.VirtualAddress,
                "vsize": s.Misc_VirtualSize,
                "raw_off": s.PointerToRawData,
                "raw_size": s.SizeOfRawData,
                "flags": s.Characteristics,
            })

    @classmethod
    def open(cls, path: Path) -> "Image":
        data = path.read_bytes()
        return cls(pefile.PE(data=data, fast_load=True), data)

    def section_of(self, rva: int):
        for s in self.sections:
            if s["rva"] <= rva < s["rva"] + max(s["vsize"], s["raw_size"]):
                return s
        return None

    def is_exec(self, rva: int) -> bool:
        s = self.section_of(rva)
        return bool(s and s["flags"] & IMAGE_SCN_MEM_EXECUTE)

    def read(self, rva: int, n: int) -> bytes:
        s = self.section_of(rva)
        if s is None:
            return b""
        off = rva - s["rva"]
        if off >= s["raw_size"]:
            return b"\0" * n  # bss part of the section
        start = s["raw_off"] + off
        chunk = self.data[start:start + min(n, s["raw_size"] - off)]
        return chunk + b"\0" * (n - len(chunk))

    def u32(self, rva: int) -> int:
        return struct.unpack_from("<I", self.read(rva, 4))[0]

    def section_bytes(self, s) -> bytes:
        return self.data[s["raw_off"]:s["raw_off"] + min(s["raw_size"], s["vsize"] or s["raw_size"])]

    def dir_entry(self, index: int):
        d = self.pe.OPTIONAL_HEADER.DATA_DIRECTORY[index]
        return d.VirtualAddress, d.Size

    def runtime_functions(self) -> Iterator[tuple[int, int, int]]:
        """(begin, end, unwind info) of every entry of .pdata, chained fragments too."""
        rva, size = self.dir_entry(3)  # IMAGE_DIRECTORY_ENTRY_EXCEPTION
        if rva and size:
            yield from (x for x in struct.iter_unpack("<III", self.read(rva, size - size % 12)) if x[0])

    def relocations(self) -> Iterator[tuple[int, int]]:
        """(type, RVA) of every base relocation, the ABSOLUTE ones that only fill a block too."""
        rva, size = self.dir_entry(5)  # IMAGE_DIRECTORY_ENTRY_BASERELOC
        raw, at = self.read(rva, size) if rva and size else b"", 0
        while at + 8 <= len(raw):
            page, block = struct.unpack_from("<II", raw, at)
            if block < 8:
                break
            for (x,) in struct.iter_unpack("<H", raw[at + 8:at + block - block % 2]):
                yield x >> 12, page + (x & 0xFFF)
            at += block


def import_thunk_map(img: Image) -> dict[int, str]:
    """IAT slot RVA -> 'dll!name', used to name EH handlers that are imported."""
    if not hasattr(img.pe, "DIRECTORY_ENTRY_IMPORT"):
        img.pe.parse_data_directories(directories=[pefile.DIRECTORY_ENTRY["IMAGE_DIRECTORY_ENTRY_IMPORT"],
                                                   pefile.DIRECTORY_ENTRY["IMAGE_DIRECTORY_ENTRY_DELAY_IMPORT"]])
    m = {}
    for attr in ("DIRECTORY_ENTRY_IMPORT", "DIRECTORY_ENTRY_DELAY_IMPORT"):
        for e in getattr(img.pe, attr, None) or []:
            dll = e.dll.decode("latin-1")
            for imp in e.imports:
                name = imp.name.decode("latin-1") if imp.name else f"#{imp.ordinal}"
                if imp.address:
                    m[imp.address - img.base] = f"{dll}!{name}"
    return m


def rip_target(at: int, size: int, ops: str) -> int | None:
    """What the operand [rip +/- n] of the instruction at `at` addresses; None without such an operand."""
    k = RIP.search(ops)
    return at + size + int(k[2], 0) * (1 if k[1] == "+" else -1) if k else None


def read_bodies(path: Path) -> dict[int, list[tuple[int, int]]]:
    """Function -> its ranges, in the order of the file: <name>.bodies.tsv of jump_tables.py, or bodies.tsv of Ghidra."""
    out = collections.defaultdict(list)
    for line in path.read_text().splitlines()[1:]:
        fn, begin, end = (int(x, 16) for x in line.split("\t")[:3])
        out[fn].append((begin, end))
    return out
