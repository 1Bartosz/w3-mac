#!/usr/bin/env python3
# /// script
# requires-python = ">=3.11"
# dependencies = ["pefile>=2023.2.7", "capstone>=5,<6"]
# ///
"""recomp/overrides of one version of an exe, carried over to another version of it.

Every address in recomp/overrides/<sha256 of the old>.toml is looked up in the new exe by the code that stands there: the
instructions from the start of its function to the end of its .pdata range (for a function without one, to its last
instruction before the padding), with what the linker fills in left out: displacements of calls, jumps out of the function
rip-relative operands and RVAs of tables. The place must be the only one in the new exe, or the only one whose calls go to
the found places of what the old one called; and so must the calls of every other found function.

Anything not found, or found twice, is [RED] and nothing is written: that function changed and needs a person.
A comment that names an address keeps the old one, so read the result before committing it.

--at gives the place of a function that did change, once a person has read both; its lines need reading again.

Usage: uv run tools/port_overrides.py <old exe> <new exe> [--at <old RVA>=<new RVA>]... [--write]
"""
from __future__ import annotations

import argparse
import hashlib
import re
import sys
import tomllib
from pathlib import Path

import capstone
import pefile
from capstone import x86

ROOT = Path(__file__).resolve().parent.parent
LONGEST = 4096


class Exe:
    def __init__(self, path: Path):
        self.sha = hashlib.sha256(path.read_bytes()).hexdigest()
        self.pe = pefile.PE(str(path), fast_load=True)
        self.pe.parse_data_directories([pefile.DIRECTORY_ENTRY["IMAGE_DIRECTORY_ENTRY_EXCEPTION"]])
        self.image = bytes(self.pe.get_memory_mapped_image())
        self.end = {e.struct.BeginAddress: e.struct.EndAddress for e in self.pe.DIRECTORY_ENTRY_EXCEPTION}
        self.code = [(s.VirtualAddress, s.VirtualAddress + s.Misc_VirtualSize) for s in self.pe.sections if s.Characteristics & 0x20000000]
        self.md = capstone.Cs(capstone.CS_ARCH_X86, capstone.CS_MODE_64)
        self.md.detail = True

    def body(self, rva: int):
        """The instructions of the function at rva."""
        end, out = self.end.get(rva), []
        for i in self.md.disasm(self.image[rva:end or rva + LONGEST], rva):
            if not end and i.mnemonic == "int3":
                break
            out.append(i)
        return out

    def pattern(self, rva: int) -> tuple[bytes, dict[int, int]]:
        """A regular expression for the function's code, and {offset of a call: its target}."""
        code, calls = self.body(rva), {}
        last, out = code[-1].address + code[-1].size, b""
        for i in code:
            b, hole = bytes(i.bytes), None
            target = i.operands[0].imm if i.operands and i.operands[0].type == x86.X86_OP_IMM and \
                (i.group(capstone.CS_GRP_CALL) or i.group(capstone.CS_GRP_JUMP)) else None
            if target is not None and not rva <= target < last:
                hole = (i.imm_offset, i.imm_size)
                calls[i.address - rva] = target
            elif any(o.type == x86.X86_OP_MEM and (o.mem.base == x86.X86_REG_RIP or i.disp_size == 4 and 0x10000 <= o.mem.disp < len(self.image))
                     for o in i.operands):  # the second: a table by its RVA from the image base
                hole = (i.disp_offset, 4)
            if hole:
                at, n = hole
                out += re.escape(b[:at]) + b"[\\s\\S]{%d}" % n + re.escape(b[at + n:])
            else:
                out += re.escape(b)
        return out, calls

    def find(self, pattern: bytes) -> list[int]:
        rx = re.compile(b"(?=" + pattern + b")")
        return [m.start() for lo, hi in self.code for m in rx.finditer(self.image, lo, hi)]

    def target(self, at: int) -> int:
        i = next(self.md.disasm(self.image[at:at + 16], at))
        return i.operands[0].imm


def addresses(o: dict) -> list[tuple[str, int, int]]:
    """(what, the function to look for, the address itself) of every address of the exe in an overrides file."""
    out = [(k, a, a) for k in ("c_handlers", "fh4_handlers", "fh3_handlers", "gs_handlers", "not_entry") for a in o.get(k, [])]
    out += [("chkstk", o["chkstk"], o["chkstk"])] if "chkstk" in o else []
    for k in ("host_function", "no_return"):
        out += [(x["name"], x["rva"], x["rva"]) for x in o.get(k, [])]
    for x in o.get("shared_tail", []):
        out.append(("shared_tail", x["function"], x["function"]))
        out += [("shared_tail " + e, None, x[e]) for e in ("start", "end")]
    for x in o.get("split", []):
        out += [("split", x["function"], x["function"]), ("split at", x["function"], x["at"])]
    out += [("weak_order", x["function"], x["function"]) for x in o.get("weak_order", [])]
    return out


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("old", type=Path)
    ap.add_argument("new", type=Path)
    ap.add_argument("--write", action="store_true", help="write recomp/overrides/<sha256 of the new>.toml")
    ap.add_argument("--at", action="append", default=[], metavar="OLD=NEW")
    a = ap.parse_args()
    old, new = Exe(a.old.expanduser()), Exe(a.new.expanduser())
    path = ROOT / f"recomp/overrides/{old.sha}.toml"
    text = path.read_text()
    known = {"c_handlers", "fh4_handlers", "fh3_handlers", "gs_handlers", "not_entry", "chkstk", "host_function", "no_return",
             "shared_tail", "split", "weak_order"}
    o = tomllib.loads(text)
    bad = [f"the key {k} is not one this tool knows" for k in o if k not in known]
    moved, calls, twins = {}, {}, {}
    for x in a.at:
        f, g = (int(n, 16) for n in x.split("="))
        moved[f], calls[f] = g, {}
        if g not in new.end:
            bad.append(f"--at {x}: no function of .pdata starts there")
    for what, function, at in addresses(o):
        if function is None:  # in or at the end of another function: the .pdata range it belongs to
            function = max(f for f, e in old.end.items() if f <= at <= e)
        if function not in moved:
            pattern, calls[function] = old.pattern(function)
            found = twins[function] = new.find(pattern)
            if len(found) > 1:  # settled below, by what they call
                continue
            if len(found) != 1:
                bad.append(f"{what} {function:#x}: {len(found)} places with this code {[hex(x) for x in found[:5]]}")
                continue
            moved[function] = found[0]
        moved.setdefault(at, moved[function] + at - function)
    for f, places in twins.items():
        if len(places) > 1:
            same = [p for p in places if all(new.target(p + at) == moved[t] for at, t in calls[f].items() if t in moved)]
            if len(same) != 1 or not any(t in moved for t in calls[f].values()):
                bad.append(f"{f:#x}: {len(places)} places with this code, {len(same)} with its calls {[hex(x) for x in places[:5]]}")
            else:
                moved[f] = same[0]
    for what, _, at in addresses(o):
        print(f"{what:32} {at:#x} -> {moved[at]:#x}" if at in moved else f"{what:32} {at:#x} -> ?")
    checked = 0
    for f, cs in calls.items():
        for offset, target in cs.items():
            if f in moved and target in moved:
                checked += 1
                if new.target(moved[f] + offset) != moved[target]:
                    bad.append(f"{f:#x}: its call at +{offset:#x} goes elsewhere in the new exe")
    print(f"{len(moved)} addresses, {checked} calls among them agree")
    for b in bad:
        print(f"[RED] {b}")
    if bad:
        return 1
    if a.write:
        out = ROOT / f"recomp/overrides/{new.sha}.toml"
        out.write_text(re.sub(r"0x[0-9a-f]+", lambda m: hex(moved.get(int(m[0], 16), int(m[0], 16))), text))
        left = sorted({m for m in re.findall(r"0x[0-9a-f]{5,}", out.read_text()) if int(m, 16) not in moved.values()})
        print(f"{out}\naddresses not carried over, read these lines: {left}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
