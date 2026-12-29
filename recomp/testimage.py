"""The image both sides of tests/test_code.py run: the game's bytes with every way out of a function
redirected to a stub that records the call.

Patched in place, so the recompiler reads the same changed code as the x86 side:
  call/jmp/jcc rel32 to another function, lea of a function's address   -> its stub
  rcpps, rsqrtps (their bits differ between processors)                  -> sqrtps
  cpuid, xgetbv                                                          -> int3
  mov reg, gs:[n]                                                        -> mov reg, [rip + fake TEB]
In the mapped copy also every relocated pointer to a function and every import slot.
"""
from __future__ import annotations

import re
import struct
from pathlib import Path

import pefile

from image import Program

APPROXIMATE = re.compile(r"v?r(cp|sqrt)[ps]s")
BASE = 0x10040000000
STUBS, STUB, HOST, TEB, SIZE = 0x8000000, 16, 0x9F00000, 0xA000000, 0x9F04000  # RVAs; everything below SIZE is one file


class TestImage:
    def __init__(self, p: Program):
        self.p = p
        pe = p.img.pe
        mem = bytearray(SIZE)
        for s in pe.sections:
            raw = p.img.read(s.VirtualAddress, min(s.Misc_VirtualSize, s.SizeOfRawData))
            mem[s.VirtualAddress:s.VirtualAddress + len(raw)] = raw
        self.mem = mem
        pe.parse_data_directories([pefile.DIRECTORY_ENTRY["IMAGE_DIRECTORY_ENTRY_IMPORT"], pefile.DIRECTORY_ENTRY["IMAGE_DIRECTORY_ENTRY_DELAY_IMPORT"]])
        slots = [i.address - pe.OPTIONAL_HEADER.ImageBase for d in (*pe.DIRECTORY_ENTRY_IMPORT, *getattr(pe, "DIRECTORY_ENTRY_DELAY_IMPORT", [])) for i in d.imports]
        names = sorted(p.entries) + slots  # stub 0 is the exit
        self.stub = {a: STUBS + STUB * (i + 1) for i, a in enumerate(names)}
        self.target = {v: k for k, v in self.stub.items()}
        for i in range(len(names) + 1):  # mov dword [HOST], i ; jmp [HOST + 8]
            at = STUBS + STUB * i
            mem[at:at + STUB] = b"\xC7\x05" + struct.pack("<iI", HOST - at - 10, i) + b"\xFF\x25" + struct.pack("<i", HOST + 8 - at - 16)
        self._patch()
        self.code = bytes(mem)  # what the recompiler reads: no relocations, like the file
        old = pe.OPTIONAL_HEADER.ImageBase
        for r in p.relocs:
            v, = struct.unpack_from("<Q", mem, r)
            struct.pack_into("<Q", mem, r, BASE + (self.stub.get(v - old, v - old) if not self.in_text(r) else v - old))
        for s in slots:
            struct.pack_into("<Q", mem, s, BASE + self.stub[s])

    def in_text(self, rva: int) -> bool:
        s = self.p.img.pe.sections[0]
        return s.VirtualAddress <= rva < s.VirtualAddress + s.Misc_VirtualSize

    def _patch(self) -> None:
        lift, mem, stub = self.p.lifter(), self.mem, self.stub

        for f in self.p.host:  # the runtime replaces them: a trap on both sides
            mem[f] = 0xCC

        def aim(end: int, target: int) -> None:
            struct.pack_into("<i", mem, end - 4, stub[target] - end)

        for f, ranges in self.p.bodies.items():
            ins = lift.decode(ranges)
            here = {x[0] for x in ins}
            for a, z, m, o in ins:
                if m in ("call", "jmp") or m[0] == "j":
                    if o.startswith("0x") and (t := int(o, 16)) in stub and (t not in here or m == "call") and z >= 5:
                        aim(a + z, t)
                elif m == "lea" and "[rip" in o:
                    t = a + z + struct.unpack_from("<i", mem, a + z - 4)[0]
                    if t in self.p.entries:
                        aim(a + z, t)
                elif m in ("cpuid", "xgetbv"):
                    mem[a:a + z] = b"\xCC" + b"\x90" * (z - 1)
                elif APPROXIMATE.match(m):
                    b = mem[a:a + z]
                    k = next(i for i in range(z) if b[i] in (0x52, 0x53) and (b[i - 1] == 0x0F or m[0] == "v" and i in (2, 3)))
                    mem[a + k] = 0x51
                elif "gs:[" in o:
                    b = bytes(mem[a:a + z])
                    if b[0] == 0x65 and b[2] == 0x8B and b[3] & 0xC7 == 4 and b[4] == 0x25 and z == 9:
                        at = TEB + struct.unpack_from("<i", b, 5)[0] - (a + 7)
                        mem[a:a + z] = bytes([b[1], 0x8B, b[3] & 0x38 | 5]) + struct.pack("<i", at) + b"\x66\x90"

    def read(self, rva: int, n: int) -> bytes:
        return self.code[rva:rva + n]

    def write(self, out: Path) -> None:
        out.write_bytes(self.mem)

    def arguments(self, work: Path) -> list[str]:
        """What the runners need to know: the image file, the writable section, __chkstk, the end of the code."""
        s = {x.Name.rstrip(b"\0"): x for x in self.p.img.pe.sections}
        data, text = s[b".data"], s[b".text"]
        return [str(work / "image.bin"), *map(str, (data.VirtualAddress, data.VirtualAddress + data.Misc_VirtualSize,
                self.stub.get(self.p.overrides.get("chkstk", 0), 0), text.VirtualAddress + text.Misc_VirtualSize))]
