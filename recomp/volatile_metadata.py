"""Which memory accesses of the image need x86 order, as MSVC wrote it down (/volatileMetadata).

From VS 2019 16.10 to 14.50 the compiler did that by default for x64, for emulators on ARM64: the load config
points at a list of the instructions with a volatile, atomic or interlocked access and at the code ranges the
list covers. Inside a range an instruction that is not listed came from an ordinary variable, where C++ gives
no order between threads. Outside the ranges (assembly, libraries of older compilers) nothing is known and
every access keeps its order.

IMAGE_VOLATILE_METADATA: u32 size, u16 min version, u16 max version, then RVA and byte size of the list
(u32 RVAs) and of the ranges (u32 RVA, u32 size). Windows and FEX-Emu read the same table.
"""
from __future__ import annotations

import bisect
import itertools
import struct

POINTER = 0x100             # IMAGE_LOAD_CONFIG_DIRECTORY64.VolatileMetadataPointer
HEADER = struct.Struct("<IHHIIII")
VERSIONS = {0x8000, 0x8002, 0x8003}  # the ones seen in files; the layout is the same, 0x8000 came only with empty tables


class VolatileMetadata:
    def __init__(self, listed, ranges):
        self.sorted = list(listed)
        self.listed = frozenset(self.sorted)
        self.ranges = list(ranges)  # [start, end)
        if any(a >= b for a, b in itertools.pairwise(self.sorted)):
            raise ValueError("volatile metadata: the list is not in order")
        if any(a >= z for a, z in self.ranges) or any(x[1] > y[0] for x, y in itertools.pairwise(self.ranges)):
            raise ValueError("volatile metadata: the ranges are empty, overlap or are not in order")
        self._starts = [a for a, _ in self.ranges]
        if bad := next((a for a in self.sorted if not self.covers(a)), None):
            raise ValueError(f"volatile metadata: {bad:#x} is listed outside the ranges")

    def covers(self, at: int) -> bool:
        i = bisect.bisect_right(self._starts, at) - 1
        return i >= 0 and at < self.ranges[i][1]

    def free(self, at: int) -> bool:
        """The compiler knew this instruction and did not list it: its access needs no order."""
        return at not in self.listed and self.covers(at)

    def check(self, body, ins) -> None:
        """Every listed address in the code of a function must be an instruction with a memory operand. Anything
        else (an address inside an instruction, an npad that stands for a barrier) would be an order that
        the lifted code does not have."""
        found = {a for a, _, m, o in ins if a in self.listed and "[" in o and m != "nop"}
        for s, z in body:
            for a in self.sorted[bisect.bisect_left(self.sorted, s):bisect.bisect_left(self.sorted, z)]:
                if a not in found:
                    raise ValueError(f"volatile metadata: {a:#x} is listed, but is not an instruction with a memory access")


def read(img) -> VolatileMetadata | None:
    """The metadata of a pe.Image (tools/pe.py); None when the file has none. Raises when it does not hold together."""
    opt = img.pe.OPTIONAL_HEADER
    config = opt.DATA_DIRECTORY[10].VirtualAddress
    if not config or struct.unpack("<I", img.read(config, 4))[0] < POINTER + 8:
        return None
    at = struct.unpack("<Q", img.read(config + POINTER, 8))[0]
    if not at:
        return None

    def table(rva: int, size: int, form: str) -> list[tuple]:
        raw = img.read(rva, size) if size else b""
        if len(raw) != size or size % struct.calcsize(form):
            raise ValueError(f"volatile metadata: a table of {size} bytes at {rva:#x} is cut or uneven")
        return list(struct.iter_unpack(form, raw))

    head = img.read(at - opt.ImageBase, HEADER.size)
    if len(head) != HEADER.size:
        raise ValueError("volatile metadata: the header is outside the file")
    size, low, high, listed, listed_size, ranges, ranges_size = HEADER.unpack(head)
    if size != HEADER.size or not {low, high} <= VERSIONS:
        raise ValueError(f"volatile metadata: unknown format, size {size}, versions {low:#x} and {high:#x}")
    code = [(s.VirtualAddress, s.VirtualAddress + s.Misc_VirtualSize) for s in img.pe.sections if s.Characteristics & 0x20000000]
    spans = [(a, a + n) for a, n in table(ranges, ranges_size, "<II")]
    if bad := next((x for x in spans if not any(a <= x[0] and x[1] <= z for a, z in code)), None):
        raise ValueError(f"volatile metadata: the range {bad[0]:#x}-{bad[1]:#x} is not code")
    return VolatileMetadata((a for a, in table(listed, listed_size, "<I")), spans)
