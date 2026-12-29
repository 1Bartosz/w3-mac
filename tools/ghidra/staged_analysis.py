#!/usr/bin/env python3
"""Auto-analysis of a program already imported with `analyzeHeadless -import -noanalysis`, in
stages that are each saved, for binaries too large for one headless import+analysis.

  1. seed      disassemble and create functions at the starts from tools/pe_seeds.py, in chunks,
               saving after each chunk
  2. pointers  make a pointer at every DIR64 relocation site outside code (pe_seeds.py --pointers)
  3. analyze   full auto-analysis with Ghidra's default analyzers, minus --disable, then save

A background thread logs the Java heap and the analyzer the main thread is in every --every
seconds; when the heap first passes 50% and 80% it also logs a class histogram (jcmd). The JVM
writes a heap dump on OutOfMemoryError into $HEAP_DUMP_DIR. Heap size: $MAXMEM (default 24G).

Usage: run_staged.sh <project dir> <project name> <program path> --seeds seeds.tsv
           [--pointers pointers.tsv] [--disable "Create Address Tables"] [--skip-seed]
"""
from __future__ import annotations

import argparse
import os
import subprocess
import sys
import threading
import time
from pathlib import Path

GHIDRA = Path(os.environ.get("GHIDRA_INSTALL_DIR", "/opt/homebrew/opt/ghidra/libexec"))
T0 = time.time()


def log(msg: str) -> None:
    print(f"[{time.time() - T0:7.0f}s] {msg}", flush=True)


def heap() -> str:
    from java.lang import Runtime  # type: ignore
    rt = Runtime.getRuntime()
    used = (rt.totalMemory() - rt.freeMemory()) / 2**30
    return f"heap {used:.1f}/{rt.maxMemory() / 2**30:.0f} GB"


def active_analyzer(main_thread) -> str:
    """The innermost analyzer (or analysis command) on the main thread's stack."""
    for frame in main_thread.getStackTrace():
        cls = str(frame.getClassName())
        if cls.endswith(("Analyzer", "AnalysisCommand", "Cmd")) and "AutoAnalysisManager" not in cls:
            return f"{cls.rsplit('.', 1)[-1]}.{frame.getMethodName()}"
    return "-"


def histogram(tag: str) -> None:
    from java.lang import System  # type: ignore
    jcmd = Path(str(System.getProperty("java.home"))) / "bin" / "jcmd"  # the running JDK's, not /usr/bin
    out = subprocess.run([str(jcmd), str(os.getpid()), "GC.class_histogram"], capture_output=True, text=True)
    log(f"class histogram at {tag}:\n" + "\n".join(out.stdout.splitlines()[:30]))


def watcher(main_thread, stop: threading.Event, every: int) -> None:
    from java.lang import Runtime  # type: ignore
    marks = [0.5, 0.8]
    while not stop.wait(every):
        log(f"{heap()} | {active_analyzer(main_thread)}")
        rt = Runtime.getRuntime()
        if marks and (rt.totalMemory() - rt.freeMemory()) / rt.maxMemory() > marks[0]:
            histogram(f"{marks.pop(0):.0%}")


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("project_dir", type=Path)
    ap.add_argument("project_name")
    ap.add_argument("program", help="program path inside the project, e.g. /witcher3.exe")
    ap.add_argument("--seeds", type=Path, help="pe_seeds.py TSV (rva, source)")
    ap.add_argument("--pointers", type=Path, help="pe_seeds.py --pointers TSV (rva)")
    ap.add_argument("--disable", action="append", default=[], help="analyzer to turn off (repeatable)")
    ap.add_argument("--skip-seed", action="store_true", help="the seed and pointer stages are already saved")
    ap.add_argument("--chunk", type=int, default=20000)
    ap.add_argument("--every", type=int, default=60, help="seconds between heap log lines")
    args = ap.parse_args()

    import pyghidra
    dumps = Path(os.environ.get("HEAP_DUMP_DIR", Path.home() / "w3-work/ghidra/heapdumps"))
    dumps.mkdir(parents=True, exist_ok=True)
    launcher = pyghidra.HeadlessPyGhidraLauncher(install_dir=GHIDRA)
    launcher.add_vmargs(f"-Xmx{os.environ.get('MAXMEM', '24G')}", "-XX:+HeapDumpOnOutOfMemoryError",
                        f"-XX:HeapDumpPath={dumps}")
    launcher.start()
    from ghidra.app.cmd.disassemble import DisassembleCommand  # type: ignore
    from ghidra.app.cmd.function import CreateFunctionCmd  # type: ignore
    from ghidra.app.plugin.core.analysis import AutoAnalysisManager  # type: ignore
    from ghidra.app.script import GhidraScriptUtil  # type: ignore
    from ghidra.program.model.address import AddressSet  # type: ignore
    from ghidra.program.model.data import PointerDataType  # type: ignore
    from ghidra.program.model.listing import Program  # type: ignore
    from java.lang import Thread  # type: ignore
    from ghidra.program.model.symbol import SourceType  # type: ignore
    from ghidra.program.util import GhidraProgramUtilities  # type: ignore
    from ghidra.util.task import ConsoleTaskMonitor  # type: ignore

    project = pyghidra.open_project(str(args.project_dir), args.project_name)
    monitor = ConsoleTaskMonitor()
    stop = threading.Event()
    threading.Thread(target=watcher, args=(Thread.currentThread(), stop, args.every), daemon=True).start()
    try:
        with pyghidra.program_context(project, args.program) as program:
            log(f"opened {program.getName()}, {program.getFunctionManager().getFunctionCount()} functions, {heap()}")
            base = program.getImageBase()
            fm = program.getFunctionManager()

            if not args.skip_seed:
                rvas = [int(line.split("\t")[0], 16) for line in args.seeds.read_text().splitlines()[1:]]
                made = failed = 0
                for i in range(0, len(rvas), args.chunk):
                    chunk = [base.add(r) for r in rvas[i:i + args.chunk]]
                    tx = program.startTransaction(f"seed {i}")
                    ok = False
                    try:
                        starts = AddressSet()
                        for a in chunk:
                            starts.add(a)
                        DisassembleCommand(starts, None, True).applyTo(program, monitor)
                        for a in chunk:
                            if fm.getFunctionAt(a) is not None:
                                continue
                            if CreateFunctionCmd(None, a, None, SourceType.ANALYSIS).applyTo(program, monitor):
                                made += 1
                            else:
                                failed += 1
                        ok = True
                    finally:
                        program.endTransaction(tx, ok)
                    program.save(f"seed {i}", monitor)
                    log(f"seeded {min(i + args.chunk, len(rvas))}/{len(rvas)}: made {made}, failed {failed}, {heap()}")
                if failed:
                    log(f"[RED] {failed} seeds did not become functions")

            if args.pointers and not args.skip_seed:
                listing = program.getListing()
                ptr = PointerDataType()
                sites = [int(line, 16) for line in args.pointers.read_text().splitlines()[1:]]
                made = busy = 0
                for i in range(0, len(sites), args.chunk * 5):
                    tx = program.startTransaction(f"pointers {i}")
                    ok = False
                    try:
                        for r in sites[i:i + args.chunk * 5]:
                            a = base.add(r)
                            d = listing.getDataAt(a)
                            if d is not None and d.isPointer():
                                continue
                            if listing.isUndefined(a, a.add(7)):
                                listing.createData(a, ptr)
                                made += 1
                            else:
                                busy += 1
                        ok = True
                    finally:
                        program.endTransaction(tx, ok)
                    program.save(f"pointers {i}", monitor)
                    log(f"pointers {min(i + args.chunk * 5, len(sites))}/{len(sites)}: made {made}, "
                        f"site already holds other data {busy}, {heap()}")

            GhidraScriptUtil.acquireBundleHostReference()
            tx = program.startTransaction("Analyze")
            ok = False
            try:
                options = program.getOptions(Program.ANALYSIS_PROPERTIES)
                for name in args.disable:
                    if not options.contains(name):
                        raise SystemExit(f"no analyzer option named {name!r}")
                    options.setBoolean(name, False)
                    log(f"off: {name}")
                mgr = AutoAnalysisManager.getAnalysisManager(program)
                mgr.initializeOptions()
                mgr.reAnalyzeAll(None)
                log(f"analysis start, {heap()}")
                mgr.startAnalysis(monitor, True)
                GhidraProgramUtilities.markProgramAnalyzed(program)
                ok = not monitor.isCancelled()
                log(f"analysis done ({'ok' if ok else '[RED] cancelled'}), {fm.getFunctionCount()} functions, {heap()}")
                print(mgr.getMessageLog().toString())
            finally:
                program.endTransaction(tx, ok)
                GhidraScriptUtil.releaseBundleHostReference()
            if ok:
                program.save("auto-analysis", monitor)
                log("saved")
    finally:
        stop.set()
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
