"""The inputs of the recompiler for one executable: code, function bodies, jump tables, relocations, overrides."""
from __future__ import annotations

import bisect
import collections
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent / "tools"))
from pe import IMAGE_REL_BASED_DIR64, Image, load_overrides, read_bodies  # noqa: E402

import eh  # noqa: E402
import volatile_metadata  # noqa: E402
from lifter import Lifter  # noqa: E402


class Program:
    at = 0  # where move() put the image

    def __init__(self, exe: Path, survey: Path, name: str):
        """survey/<name>.{bodies,entries,jump-tables}.tsv come from tools/jump_tables.py."""
        self.img = Image.open(exe)

        def rows(kind: str):
            return (x.split("\t") for x in (survey / f"{name}.{kind}.tsv").read_text().splitlines()[1:])

        self.bodies = read_bodies(survey / f"{name}.bodies.tsv")
        self.entries = {int(c[0], 16) for c in rows("entries")}
        self.tables = {int(c[1], 16): [int(x, 16) for x in c[7].split(",")] for c in rows("jump-tables")}
        self.overrides = load_overrides(exe)
        for x in self.overrides.get("split", []):
            self._split(x["function"], x["at"])
        self.host = {h["rva"]: "w3_host_" + h["name"] for h in self.overrides.get("host_function", [])}
        self.no_return = {x["rva"] for x in self.overrides.get("no_return", [])}
        self.weak = frozenset(x["function"] for x in self.overrides.get("weak_order", []))
        if bad := self.weak - self.bodies.keys():
            raise ValueError(f"weak_order: not functions: {sorted(map(hex, bad))}")
        self.metadata = volatile_metadata.read(self.img)
        if self.metadata and (bad := [f for f in self.weak if self.metadata.covers(f)]):
            raise ValueError(f"weak_order: the volatile metadata covers {sorted(map(hex, bad))} already")
        self.relocs = frozenset(at for kind, at in self.img.relocations() if kind == IMAGE_REL_BASED_DIR64)
        # Sections without write access; the loader writes the IAT in .rdata before any code runs.
        self.readonly = tuple((x.VirtualAddress, x.VirtualAddress + x.Misc_VirtualSize) for x in self.img.pe.sections
                              if not x.Characteristics & 0x80000000)
        self._tries, _ = eh.tries(self.img, self.overrides)
        # (begin, end, filter) for __try/__except; also the flat ranges for x86_pc stamps.
        self.try_scopes = sorted({(lo, hi, t.filter) for t in self._tries if t.kind == "seh" for lo, hi in t.ranges})
        self.seh_ranges = [(lo, hi) for lo, hi, _ in self.try_scopes]

    def move(self, at: int) -> "Program":
        """Puts a DLL at the RVA at of the process: every address the lifter sees, and with it every name and
        number in the C, is then at + the RVA in the file, so that one dispatch table and one runtime serve all
        images. The content of the image keeps its own RVAs: code adds them to the address of its own
        header, which moves with the code. self.img stays the file."""
        if self.at or not at:
            raise ValueError("move: once, and not to 0")
        code = [(s.VirtualAddress, s.VirtualAddress + s.Misc_VirtualSize) for s in self.img.pe.sections if s.Characteristics & 0x20000000]
        if bad := next((r for r in self.relocs if any(a <= r < z for a, z in code)), None):
            raise ValueError(f"move: an absolute address in code at {bad:#x}, which semantics.OLD_BASE does not cover")
        self.at = at
        self.bodies = collections.defaultdict(list, {f + at: [(a + at, z + at) for a, z in rr] for f, rr in self.bodies.items()})
        self.entries = {x + at for x in self.entries}
        self.tables = {x + at: [t + at for t in tt] for x, tt in self.tables.items()}
        self.host = {f + at: n for f, n in self.host.items()}
        self.weak = frozenset(f + at for f in self.weak)
        if self.metadata:
            m = self.metadata
            self.metadata = volatile_metadata.VolatileMetadata((x + at for x in m.sorted), [(a + at, z + at) for a, z in m.ranges])
        self.relocs = frozenset(x + at for x in self.relocs)
        self.readonly = tuple((a + at, z + at) for a, z in self.readonly)
        moved = lambda f: f + at if 1 < f < 1 << 31 else f  # 0, 1 and -1 are constants, not code
        self._tries = [eh.Try(t.begin + at, [(a + at, z + at) for a, z in t.ranges], {x + at for x in t.targets}, t.kind,
                              moved(t.filter)) for t in self._tries]
        self.try_scopes = [(a + at, z + at, moved(f)) for a, z, f in self.try_scopes]
        self.seh_ranges = [(lo, hi) for lo, hi, _ in self.try_scopes]
        self.no_return = {f + at for f in self.no_return}
        return self

    def read(self, rva: int, n: int) -> bytes:
        return self.img.read(rva - self.at, n)

    def _split(self, fn: int, at: int) -> None:
        """Makes the code of fn from at on a function of its own, so that a short path in front of it
        loads and keeps only its own registers. A jump over the cut becomes a tail call, which keeps
        everything; one back into the first part would be a [RED] "not a function"."""
        ranges = self.bodies.get(fn, [])
        if at in self.bodies or at in self.entries or not any(a <= at < z for a, z in ranges) or at == fn:
            raise ValueError(f"split: {at:#x} is not inside {fn:#x}, or is a function already")
        self.bodies[fn] = [(a, min(z, at)) for a, z in ranges if a < at]
        self.bodies[at] = [(max(a, at), z) for a, z in ranges if z > at]
        self.entries.add(at)

    def lifter(self) -> Lifter:
        lifter = Lifter(self.read, self.entries, self.tables, self.relocs, self.host, self.readonly)
        lifter.guarded = self.guarded()
        lifter.seh_ranges = self.seh_ranges
        lifter.weak = self.weak
        lifter.sem.metadata = self.metadata
        return lifter

    def guarded(self) -> list[tuple[int, int, frozenset[int]]]:
        """The try ranges of the image (recomp/eh.py), cut where any of them starts or ends into
        disjoint sorted (start, end, continuations of every range over it), so that one lookup
        answers for nested ranges however far back the outer one starts."""
        if not hasattr(self, "_guarded"):
            ranges = [(a, z, t.targets) for t in self._tries for a, z in t.ranges if a < z]
            cuts = sorted({x for a, z, _ in ranges for x in (a, z)})
            over: dict[int, set[int]] = {}
            for a, z, targets in ranges:
                for x in cuts[bisect.bisect_left(cuts, a):bisect.bisect_left(cuts, z)]:
                    over.setdefault(x, set()).update(targets)
            self._guarded = [(x, cuts[bisect.bisect_right(cuts, x)], frozenset(over[x])) for x in sorted(over)]
        return self._guarded

    def closure(self, roots) -> list[int]:
        """The functions and everything they call or jump to directly."""
        lift, seen, todo = self.lifter(), set(), list(roots)
        while todo:
            f = todo.pop()
            if f in seen or f not in self.bodies:
                continue
            seen.add(f)
            ins = lift.decode(self.bodies[f])
            here = {x[0] for x in ins}
            for _, _, m, o in ins:
                if lift.flow(m) in ("call", "jmp", "jcc") and o.startswith("0x") and (t := int(o, 16)) not in here:
                    todo.append(t)
        return sorted(seen)
