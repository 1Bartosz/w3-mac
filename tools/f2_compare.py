#!/usr/bin/env python3
# /// script
# requires-python = ">=3.11"
# dependencies = ["pefile>=2023.2.7"]
# ///
"""Phase 2 gate check: compare the function sets of two independent passes and settle the
indirect-call target candidates.

Inputs: the PE image, pe_survey's --targets TSV and the Ghidra export directory
(tools/ghidra/run_export.sh). Output: a markdown report (fine to keep in docs/) and, with
--entries, the merged function-entry list the recompiler's front end starts from.

Usage:
  uv run tools/f2_compare.py <image> <ghidra export dir> --md report.md [--entries out.tsv]
"""
from __future__ import annotations

import argparse
import bisect
import collections
import csv
import json
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
from pe import Image, load_overrides  # noqa: E402
from pe_survey import survey_pdata  # noqa: E402


class Settler:
    """Decides what an address Ghidra made no function of is. Every function with unwind info lies
    in a .pdata range, so an address inside one is mid-function; an address in executable code
    outside all of them is a leaf function (or thunk). The byte before it says nothing: leaf
    functions also follow a tail `jmp` or the previous function's jump table without padding."""

    def __init__(self, img: Image, ranges: list[tuple[int, int]]):
        self.img = img
        self.ranges = sorted(ranges)
        self.starts = [b for b, _ in self.ranges]

    def kind(self, rva: int) -> str:
        if not self.img.is_exec(rva):
            return "data"
        i = bisect.bisect_right(self.starts, rva) - 1
        if i >= 0 and self.ranges[i][0] < rva < self.ranges[i][1]:
            return "mid_function"
        return "start"


def read_tsv(path: Path) -> list[dict]:
    with path.open() as f:
        return list(csv.DictReader(f, delimiter="\t"))


class Comparison:
    """Our function starts and Ghidra's, what settles the difference, and the sections of the report."""

    def __init__(self, image: Path, ghidra_dir: Path):
        self.img = Image.open(image)
        _, primary, all_ranges = survey_pdata(self.img)
        self.settle = Settler(self.img, all_ranges)
        self.pdata = {b for b, _ in primary}
        self.fragments = {b for b, _ in all_ranges} - self.pdata
        rows = lambda name: read_tsv(ghidra_dir / name)  # noqa: E731
        self.ghidra = {int(r["entry_rva"], 16): r for r in rows("functions.tsv")}
        self.targets, self.imports = rows("targets.tsv"), rows("imports.tsv")
        self.leas = rows("lea_targets.tsv") if (ghidra_dir / "lea_targets.tsv").exists() else []
        self.summary = json.loads((ghidra_dir / "summary.json").read_text())
        self.not_entries = {o["rva"] for o in load_overrides(image).get("not_entry", [])}
        self.new: dict[int, str] = {}  # starts neither list has -> where they come from
        self._settle_targets()
        self._settle_leas()

    def _settle_targets(self) -> None:
        """Candidates Ghidra did not make functions of."""
        self.target_kinds = collections.Counter()
        for t in self.targets:
            cls = t["ghidra"]
            if cls in ("code_outside_function", "no_code"):
                r = int(t["rva"], 16)
                kind = self.settle.kind(r)
                self.target_kinds[(cls, kind)] += 1
                if kind == "start":
                    self.new[r] = f"target:{cls}"

    def _settle_leas(self) -> None:
        """Code addresses taken by LEA: function pointers that have no relocation."""
        self.lea_kinds = collections.Counter()
        self.mid_function: list[int] = []
        for t in self.leas:
            r = int(t["rva"], 16)
            if r in self.pdata or r in self.ghidra or r in self.new:
                self.lea_kinds["known"] += 1
            elif self.settle.kind(r) == "mid_function":
                self.lea_kinds["mid_function"] += 1
                self.mid_function.append(r)
            else:
                kind = "ret0_stub" if self.img.read(r, 3) == b"\xc2\x00\x00" else "code"
                self.lea_kinds[kind] += 1
                self.new[r] = f"lea:{kind}"

    def entries(self) -> dict[int, str]:
        """Every start the front end should know, with its sources."""
        out = {r: "pdata" for r in self.pdata}
        for r in self.ghidra:
            out[r] = out.get(r, "") + ("," if r in out else "") + "ghidra"
        for r, src in self.new.items():
            out.setdefault(r, src)
        for r in self.not_entries:
            out.pop(r, None)
        return out

    def functions_md(self) -> list[str]:
        ghidra = self.ghidra.keys()
        only_pdata, only_ghidra = self.pdata - ghidra, ghidra - self.pdata
        fragment = only_ghidra & self.fragments
        thunk = {r for r in only_ghidra if self.ghidra[r]["thunk"] == "1"}
        rest = only_ghidra - fragment - thunk
        indirect = rest & {int(t["rva"], 16) for t in self.targets}
        return [
            "## Functions",
            "",
            "| | Count |",
            "|---|---|",
            f"| Functions of `.pdata` (without fragments) | {len(self.pdata):,} |",
            f"| Functions of Ghidra | {len(ghidra):,} (thunks: {self.summary['thunks']:,}, named: {self.summary['named_functions']:,}) |",
            f"| In both | {len(self.pdata & ghidra):,} |",
            f"| Only in `.pdata` | {len(only_pdata):,} |",
            f"| Only in Ghidra | {len(only_ghidra):,} |",
            f"| … the start of a fragment of `.pdata` (Ghidra splits the function otherwise) | {len(fragment):,} |",
            f"| … thunks | {len(thunk):,} |",
            f"| … targets of indirect calls (vtables, relocations, exports) | {len(indirect):,} |",
            f"| … the rest (called directly, no unwind info: leaf functions) | {len(rest - indirect):,} |",
            "",
        ]

    def targets_md(self) -> list[str]:
        n = len(self.targets)
        unresolved = [t for t in self.targets if t["ghidra"] in ("code_outside_function", "no_code")
                      and int(t["rva"], 16) not in self.new]
        resolved = sum(1 for t in self.targets if t["ghidra"] == "function_entry") + sum(1 for v in self.new.values() if v.startswith("target:"))
        only_pdata = self.pdata - self.ghidra.keys()
        return [
            "## Candidates for targets of indirect calls",
            "",
            f"{n:,} different addresses (vtables, DIR64 relocations to code, exports).",
            "",
            "| What Ghidra has there | Count |",
            "|---|---|",
            *(f"| {k} | {v:,} |" for k, v in self.summary["targets"].items()),
            "",
            "Addresses that Ghidra made no function of, by their place in `.pdata` (code outside the unwind ranges is a leaf function):",
            "",
            "| Class | Start of a function | Inside a function | Data (not code) |",
            "|---|---|---|---|",
            *(f"| {cls} | {self.target_kinds[(cls, 'start')]:,} | {self.target_kinds[(cls, 'mid_function')]:,} | {self.target_kinds[(cls, 'data')]:,} |"
              for cls in ("code_outside_function", "no_code")),
            "",
            f"**Settled as the start of a function: {resolved:,} of {n:,} ({100 * resolved / n:.2f}%).** "
            f"Candidates inside a function (`inside_function`): {self.summary['targets'].get('inside_function', 0)}.",
            "",
            f"The others ({len(unresolved)}): "
            + ", ".join(f"`{t['rva']}` ({t['sources']}, {self.settle.kind(int(t['rva'], 16))})" for t in unresolved[:30]) + ".",
            "",
            f"Functions only in `.pdata` ({len(only_pdata)}): " + ", ".join(f"`{r:#x}`" for r in sorted(only_pdata)[:20]) + ".",
            "",
        ]

    def leas_md(self) -> list[str]:
        return [
            "## Code addresses taken by LEA",
            "",
            "Pointers to functions taken by `lea reg, [rip+…]` have no relocation, so `pe_survey` does not see them.",
            "",
            "| | Count |",
            "|---|---|",
            f"| Code addresses of LEA | {len(self.leas):,} |",
            f"| Already known (`.pdata`, Ghidra, targets of relocations) | {self.lea_kinds['known']:,} |",
            f"| New: a function of one instruction, `ret 0` | {self.lea_kinds['ret0_stub']:,} |",
            f"| New: other code | {self.lea_kinds['code']:,} |",
            f"| Inside a function (where `catch` blocks return to, not entries) | {self.lea_kinds['mid_function']:,} |",
            "",
            "The new starts are in the entry list (source `lea:`)."
            + (" Inside functions: " + ", ".join(f"`{r:#x}`" for r in sorted(self.mid_function)) + "." if self.mid_function else ""),
            "",
            f"Struck out by `recomp/overrides` (`not_entry`): {', '.join(f'`{r:#x}`' for r in sorted(self.not_entries)) or 'none'}.",
            "",
        ]

    def analysis_md(self) -> list[str]:
        s = self.summary
        return [
            "## Jump tables and bookmarks of the analysis",
            "",
            f"- `switch` statements found by Ghidra: {s.get('switch_statements', '?'):,}; tables: {s.get('switch_tables', '?'):,}; `case` labels: {s.get('switch_cases', '?'):,}.",
            f"- `SYSCALL` instructions in the code, by Ghidra: {len(s['syscalls'])}.",
            "- Bookmarks of the analysis:",
            "",
            "| Kind | Count |",
            "|---|---|",
            *(f"| {k} | {v:,} |" for k, v in s["bookmarks"].items()),
            "",
        ]

    def imports_md(self) -> list[str]:
        by_dll = collections.defaultdict(lambda: [0, 0, 0])  # functions, used, call sites
        for i in self.imports:
            d, sites = by_dll[i["dll"]], int(i["call_sites"])
            d[0] += 1
            d[1] += sites > 0
            d[2] += sites
        used = sum(d[1] for d in by_dll.values())
        top = sorted(self.imports, key=lambda i: -int(i["call_sites"]))[:25]
        return [
            "## Imports",
            "",
            f"{len(self.imports):,} imported functions; {used:,} have call sites in the code, {len(self.imports) - used:,} have none (called only through a pointer, or never).",
            "",
            "| DLL | Functions | Used | Call sites |",
            "|---|---|---|---|",
            *(f"| `{dll}` | {n} | {used} | {sites:,} |" for dll, (n, used, sites) in sorted(by_dll.items(), key=lambda kv: -kv[1][2])),
            "", "Called most:", "", "| Function | Sites | Callers |", "|---|---|---|",
            *(f"| `{i['dll']}!{i['name']}` | {int(i['call_sites']):,} | {int(i['callers']):,} |" for i in top),
            "",
        ]


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("image", type=Path)
    ap.add_argument("ghidra_dir", type=Path)
    ap.add_argument("--md", type=Path, required=True)
    ap.add_argument("--entries", type=Path, help="merged function entries (rva, sources) for the front end")
    args = ap.parse_args()
    c = Comparison(args.image, args.ghidra_dir)
    if args.entries:
        args.entries.write_text("rva\tsources\n" + "".join(f"{r:#x}\t{src}\n" for r, src in sorted(c.entries().items())))
    md = [
        f"# Function entries: `{args.image.name}` (Ghidra ↔ `.pdata` ↔ `pe_survey`)",
        "",
        "Written by `tools/f2_compare.py` from `pe_survey --targets` and the export of Ghidra (`tools/ghidra/run_export.sh`).",
        "",
        *c.functions_md(), *c.targets_md(), *c.leas_md(), *c.analysis_md(), *c.imports_md(),
    ]
    args.md.parent.mkdir(parents=True, exist_ok=True)
    args.md.write_text("\n".join(md))
    print("\n".join(md[:40]))
    return 0


if __name__ == "__main__":
    sys.exit(main())
