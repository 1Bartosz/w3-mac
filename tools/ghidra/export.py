#!/usr/bin/env python3
"""Export what the recompiler's front end needs from an analyzed Ghidra program (phase 2).

Run after headless auto-analysis. PyGhidra 3.2 ships with Ghidra and its JPype wheel tops out
at CPython 3.13, so run it through run_export.sh, which picks that interpreter.

Writes (into --out-dir, which belongs under ~/w3-work, never in the repository):
  functions.tsv  every Ghidra function: entry RVA, body size, ranges, thunk, calling convention, name
  bodies.tsv     every function's address ranges and how many switch statements Ghidra recovered in it
  targets.tsv    each indirect-call target candidate from pe_survey --targets, classified by what
                 Ghidra has there (function entry / inside a function / code outside functions / no code)
  lea_targets.tsv  code addresses taken by LEA/ADR (function pointers without a relocation)
  imports.tsv    each imported function: DLL, name, call sites, calling functions
  summary.json   counts, switch tables, bookmarks by type, the location of every SYSCALL
"""
from __future__ import annotations

import argparse
import collections
import json
import os
import sys
from pathlib import Path

GHIDRA = Path(os.environ.get("GHIDRA_INSTALL_DIR", "/opt/homebrew/opt/ghidra/libexec"))


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("project_dir", type=Path)
    ap.add_argument("project_name")
    ap.add_argument("program", help="program path inside the project, e.g. /witcher3.exe")
    ap.add_argument("--targets", type=Path, help="pe_survey --targets TSV to classify")
    ap.add_argument("--out-dir", type=Path, required=True)
    ap.add_argument("--census", action="store_true",
                    help="per-function instruction census with capstone (x86-64 or AArch64), census.tsv")
    args = ap.parse_args()
    args.out_dir.mkdir(parents=True, exist_ok=True)

    import pyghidra

    pyghidra.start(install_dir=GHIDRA)
    project = pyghidra.open_project(str(args.project_dir), args.project_name)
    try:
        with pyghidra.program_context(project, args.program) as program:
            summary = export(program, args)
    finally:
        project.close()
    (args.out_dir / "summary.json").write_text(json.dumps(summary, indent=1))
    print(json.dumps({k: v for k, v in summary.items() if k != "syscalls"}, indent=1))
    return 0


def export(program, args) -> dict:
    """Writes the files, each by one function below, and returns the summary."""
    out = args.out_dir
    functions = write_functions(program, out)
    targets, by_source = write_targets(program, args.targets, out) if args.targets else (collections.Counter(), {})
    leas = write_lea_targets(program, out)
    imports = write_imports(program, out)
    switches, bookmarks = count_switches(program), count_bookmarks(program)
    syscalls = find_syscalls(program)
    census = write_census(program, out) if args.census else None
    return {
        "census": census,
        "program": args.program,
        "image_base": hex(program.getImageBase().getOffset()),
        **functions,
        "external_symbols": imports,
        "switch_statements": switches["switchD"],
        "switch_tables": switches["switchdata"],
        "switch_cases": switches["caseD"],
        "bookmarks": dict(bookmarks.most_common()),
        "targets": dict(targets.most_common()),
        "targets_not_at_pdata_start_by_source": {k: dict(v) for k, v in by_source.items()},
        "lea_targets": dict(leas.most_common()),
        "syscalls": syscalls,
    }


def rva_of(program):
    base = program.getImageBase().getOffset()
    return lambda addr: addr.getOffset() - base


def symbols(program):
    it = program.getSymbolTable().getSymbolIterator(True)
    while it.hasNext():
        yield it.next()


def place(program, addr) -> str:
    """What Ghidra has at an address where a function could start."""
    fm = program.getFunctionManager()
    if fm.getFunctionAt(addr) is not None:
        return "function_entry"
    if fm.getFunctionContaining(addr) is not None:
        return "inside_function"
    return "code_outside_function" if program.getListing().getInstructionAt(addr) is not None else "no_code"


def write_functions(program, out: Path) -> dict[str, int]:
    from ghidra.program.model.symbol import SourceType

    fm, rva = program.getFunctionManager(), rva_of(program)
    # Switch statements per function: the decompiler's switch analysis puts a "switchD..." label
    # in the function's namespace.
    switches_in = collections.Counter()
    for sym in symbols(program):
        if sym.getName().startswith("switchD"):
            fn = fm.getFunctionContaining(sym.getAddress())
            if fn is not None:
                switches_in[fn.getEntryPoint().getOffset()] += 1

    count = {"functions": 0, "thunks": 0, "named_functions": 0}
    with (out / "functions.tsv").open("w") as f, (out / "bodies.tsv").open("w") as fb:
        f.write("entry_rva\tbody_bytes\tranges\tthunk\tcallconv\tname\n")
        fb.write("entry_rva\tstart_rva\tend_rva\tswitches\n")
        for fn in fm.getFunctions(True):
            if fn.isExternal():
                continue
            body, thunk, entry = fn.getBody(), fn.isThunk(), fn.getEntryPoint()
            named = fn.getSymbol().getSource() != SourceType.DEFAULT
            count["functions"] += 1
            count["thunks"] += thunk
            count["named_functions"] += named
            for r in body.getAddressRanges():
                fb.write(f"{rva(entry):#x}\t{rva(r.getMinAddress()):#x}\t{rva(r.getMaxAddress()) + 1:#x}\t{switches_in[entry.getOffset()]}\n")
            f.write(f"{rva(entry):#x}\t{body.getNumAddresses()}\t{body.getNumAddressRanges()}\t"
                    f"{int(thunk)}\t{fn.getCallingConventionName()}\t{fn.getName() if named else ''}\n")
    return count


def write_targets(program, targets: Path, out: Path):
    """Indirect-call target candidates. Returns the counts by class, and by source and class of those at no .pdata start."""
    base, fm, listing = program.getImageBase(), program.getFunctionManager(), program.getListing()
    rva = rva_of(program)
    classes, by_source = collections.Counter(), collections.defaultdict(collections.Counter)
    with targets.open() as src, (out / "targets.tsv").open("w") as f:
        next(src)
        f.write("rva\tsources\tpdata_start\tghidra\tfunction_rva\toffset\n")
        for line in src:
            t_hex, sources, pdata_start = line.rstrip("\n").split("\t")
            addr = base.add(int(t_hex, 16))
            fn = fm.getFunctionAt(addr) or fm.getFunctionContaining(addr)
            cls = place(program, addr)
            if cls == "inside_function" and listing.getInstructionAt(addr) is None:
                cls = "inside_function_not_insn"
            classes[cls] += 1
            if pdata_start == "0":
                by_source[sources][cls] += 1
            f_rva = f"{rva(fn.getEntryPoint()):#x}" if fn is not None else ""
            off = (addr.getOffset() - fn.getEntryPoint().getOffset()) if fn is not None else ""
            f.write(f"{t_hex}\t{sources}\t{pdata_start}\t{cls}\t{f_rva}\t{off}\n")
    return classes, by_source


def write_lea_targets(program, out: Path) -> collections.Counter:
    """Code addresses taken by LEA (RIP-relative on x86-64, ADRP+ADD on arm64 resolves the same
    way in Ghidra): function pointers with no relocation, so pe_survey cannot see them."""
    listing, refs, mem = program.getListing(), program.getReferenceManager(), program.getMemory()
    targets = set()
    for blk in mem.getBlocks():
        if not blk.isExecute():
            continue
        src_it = refs.getReferenceSourceIterator(blk.getStart(), True)
        while src_it.hasNext():
            src = src_it.next()
            if src.compareTo(blk.getEnd()) > 0:
                break
            insn = listing.getInstructionAt(src)
            if insn is None or insn.getMnemonicString().upper() not in ("LEA", "ADR", "ADD"):
                continue
            for r in refs.getReferencesFrom(src):
                t = r.getToAddress()
                tb = mem.getBlock(t)
                if tb is not None and tb.isExecute():
                    targets.add(t)
    classes, rva = collections.Counter(), rva_of(program)
    with (out / "lea_targets.tsv").open("w") as f:
        f.write("rva\tghidra\n")
        for t in sorted(targets, key=lambda a: a.getOffset()):
            cls = place(program, t)
            classes[cls] += 1
            f.write(f"{rva(t):#x}\t{cls}\n")
    return classes


def write_imports(program, out: Path) -> int:
    """Imports: call sites through the external symbol and through its IAT slot."""
    fm, listing, refs = program.getFunctionManager(), program.getListing(), program.getReferenceManager()
    # Mach-O and ELF call imports through stubs (PLT / __stubs) that Ghidra makes thunk functions of:
    # count calls to those thunks, not the stub's own load of the GOT slot.
    import_thunks = collections.defaultdict(list)
    for fn in fm.getFunctions(True):
        if fn.isThunk():
            target = fn.getThunkedFunction(True)
            if target is not None and target.isExternal():
                import_thunks[target.getEntryPoint()].append(fn)

    def call_sites(address, stubs) -> set:
        sites, seen = set(), set()
        pending = [address] + [t.getEntryPoint() for t in stubs]
        while pending:
            a = pending.pop()
            if a in seen:
                continue
            seen.add(a)
            for r in refs.getReferencesTo(a):
                frm = r.getFromAddress()
                if listing.getInstructionAt(frm) is not None:
                    if not any(t.getBody().contains(frm) for t in stubs):
                        sites.add(frm)
                elif len(seen) < 8:
                    pending.append(frm)  # the IAT slot: follow references to it
        return sites

    n = 0
    with (out / "imports.tsv").open("w") as f:
        f.write("dll\tname\tcall_sites\tcallers\tsample_callers\n")
        for sym in program.getSymbolTable().getExternalSymbols():
            n += 1
            loc = program.getExternalManager().getExternalLocation(sym)
            dll = loc.getLibraryName() if loc is not None else sym.getParentNamespace().getName()
            sites = call_sites(sym.getAddress(), import_thunks.get(sym.getAddress(), []))
            callers = collections.Counter()
            for s in sites:
                fn = fm.getFunctionContaining(s)
                callers[fn.getName() if fn else "?"] += 1
            sample = ",".join(name for name, _ in callers.most_common(5))
            full = sym.getName(True)
            name = full[len(dll) + 2:] if full.startswith(dll + "::") else full
            f.write(f"{dll}\t{name}\t{len(sites)}\t{len(callers)}\t{sample}\n")
    return n


def count_switches(program) -> collections.Counter:
    """The decompiler's switch analysis names each switch "switchD..." and its table "switchdata..."."""
    count = collections.Counter()
    for sym in symbols(program):
        name = sym.getName()
        for key in ("switchD", "switchdata", "caseD"):
            if name.startswith(key):
                count[key] += 1
    return count


def count_bookmarks(program) -> collections.Counter:
    """Errors and unresolved jumps."""
    count = collections.Counter()
    it = program.getBookmarkManager().getBookmarksIterator()
    while it.hasNext():
        b = it.next()
        count[f"{b.getTypeString()}: {b.getCategory()}"] += 1
    return count


def find_syscalls(program) -> list[dict]:
    """SYSCALL instructions (0f 05 at an instruction start)."""
    import jpype

    fm, listing, mem, rva = program.getFunctionManager(), program.getListing(), program.getMemory(), rva_of(program)
    pattern = jpype.JArray(jpype.JByte)(bytes([0x0F, 0x05]))
    out = []
    for block in mem.getBlocks():
        if not block.isExecute():
            continue
        a, end = block.getStart(), block.getEnd()
        while a is not None and a.compareTo(end) <= 0:
            a = mem.findBytes(a, end, pattern, None, True, None)
            if a is None:
                break
            insn = listing.getInstructionAt(a)
            if insn is not None and insn.getMnemonicString().upper() == "SYSCALL":
                fn = fm.getFunctionContaining(a)
                out.append({"rva": f"{rva(a):#x}", "function": fn.getName() if fn else None,
                            "function_rva": f"{rva(fn.getEntryPoint()):#x}" if fn else None})
            a = a.add(1)
    return out


def write_census(program, out: Path) -> dict:
    rows, totals = run_census(program, program.getFunctionManager(), rva_of(program))
    with (out / "census.tsv").open("w") as f:
        f.write("entry_rva\tinstructions\tbytes\tflags\n")
        for e, ni, nb, fl in rows:
            f.write(f"{e:#x}\t{ni}\t{nb}\t{','.join(sorted(fl))}\n")
    return totals


ARM64_FLAGS = {
    "atomic_exclusive": ("ldxr", "ldaxr", "stxr", "stlxr", "ldxp", "ldaxp", "stxp", "stlxp"),
    "atomic_lse": ("cas", "ldadd", "ldclr", "ldeor", "ldset", "ldsmax", "ldsmin", "ldumax", "ldumin", "swp",
                   "stadd", "stclr", "steor", "stset"),
    "acquire_release": ("ldar", "stlr", "ldapr"),
    "barrier": ("dmb", "dsb", "isb"),
}


def run_census(program, fm, rva):
    """Per-function instruction classes. Returns (rows, totals): rows are (entry rva, instructions,
    bytes, flags); totals count instructions per class and functions per flag."""
    import re

    import capstone
    import jpype

    proc = str(program.getLanguage().getProcessor()).lower()
    arm = proc.startswith("aarch64")
    md = capstone.Cs(capstone.CS_ARCH_ARM64, capstone.CS_MODE_ARM) if arm else \
        capstone.Cs(capstone.CS_ARCH_X86, capstone.CS_MODE_64)
    md.skipdata = True
    mem = program.getMemory()
    vreg = re.compile(r"\bv\d+\.|\bq\d+\b")
    insn_classes = collections.Counter()
    fn_flags = collections.Counter()
    rows = []
    n_insn_total = 0
    for fn in fm.getFunctions(True):
        if fn.isExternal() or fn.isThunk():
            continue
        flags = set()
        ni = nb = 0
        for r in fn.getBody().getAddressRanges():
            size = int(r.getLength())
            buf = jpype.JArray(jpype.JByte)(size)
            try:
                got = mem.getBytes(r.getMinAddress(), buf)
            except Exception:
                continue
            code = bytes(memoryview(buf))[:got]
            nb += got
            for _a, _s, m, ops in md.disasm_lite(code, r.getMinAddress().getOffset()):
                ni += 1
                if arm:
                    for name, prefixes in ARM64_FLAGS.items():
                        if m.startswith(prefixes):
                            flags.add(name)
                            insn_classes[name] += 1
                    if vreg.search(ops):
                        insn_classes["neon"] += 1
                        flags.add("neon")
                    if m in ("br", "blr", "braa", "blraa", "braaz", "blraaz"):
                        insn_classes["indirect_branch"] += 1
                        flags.add("indirect_branch")
                    if m == "mrs" and "tpidr" in ops:
                        insn_classes["tls"] += 1
                        flags.add("tls")
                    if m in ("svc", "hvc", "brk", "udf"):
                        insn_classes[m] += 1
                        flags.add("special")
                else:
                    base_m = m.split(" ")[-1]
                    if m.startswith("lock") or (base_m == "xchg" and "ptr" in ops):
                        insn_classes["lock"] += 1
                        flags.add("lock")
                    if base_m.startswith("v") and ("ymm" in ops or "zmm" in ops):
                        insn_classes["avx256"] += 1
                        flags.add("avx256")
                    elif "xmm" in ops:
                        insn_classes["sse_or_avx128"] += 1
                    if "gs:" in ops:
                        insn_classes["gs"] += 1
                        flags.add("gs")
        n_insn_total += ni
        for f in flags:
            fn_flags[f] += 1
        rows.append((rva(fn.getEntryPoint()), ni, nb, flags))
    totals = {"arch": "aarch64" if arm else "x86-64", "functions": len(rows), "instructions": n_insn_total,
              "instruction_classes": dict(insn_classes.most_common()),
              "functions_with_flag": dict(fn_flags.most_common())}
    return rows, totals


if __name__ == "__main__":
    sys.exit(main())
