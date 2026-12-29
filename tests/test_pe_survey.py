#!/usr/bin/env python3
# /// script
# requires-python = ">=3.11"
# dependencies = ["pefile>=2023.2.7", "capstone>=5.0"]
# ///
"""Check tools/pe_survey.py against independent readers on an MSVC-ABI test image.

Builds tests/fixtures/msvc_like (clang-cl + lld-link, no CRT), surveys it, and compares
every count with llvm-readobj (imports, unwind handlers, CFG table, base relocations)
and with lld-link's map file (vtables and complete object locators).

Usage: uv run tests/test_pe_survey.py [work dir]
"""
from __future__ import annotations

import json
import re
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
READOBJ = "/opt/homebrew/opt/llvm/bin/llvm-readobj"


def readobj(*args: str) -> str:
    return subprocess.run([READOBJ, *args], check=True, capture_output=True, text=True).stdout


def main() -> int:
    work = Path(sys.argv[1]) if len(sys.argv) > 1 else Path(tempfile.mkdtemp(prefix="pe_survey_test_"))
    subprocess.run(["sh", str(ROOT / "tests/fixtures/msvc_like/build.sh"), str(work)], check=True)
    exe = work / "msvc_like.exe"
    subprocess.run([sys.executable, str(ROOT / "tools/pe_survey.py"), str(exe), "--census",
                    "-o", str(work / "survey.json"), "--vtables", str(work / "vtables.tsv"),
                    "--md", str(work / "survey.md")], check=True)
    r = json.loads((work / "survey.json").read_text())
    failures = []

    def check(what, got, want):
        ok = got == want
        print(f"{'ok  ' if ok else 'FAIL'} {what}: survey={got!r} reference={want!r}")
        if not ok:
            failures.append(what)

    # Imports
    imp = readobj("--coff-imports", str(exe))
    want_imports = sorted(re.findall(r"Symbol: (\S+)", imp))
    got_imports = sorted(n for names in r["imports"]["imports"].values() for n in names)
    check("imported functions", got_imports, want_imports)

    # .pdata and handlers
    unw = readobj("--unwind", str(exe))
    check("RUNTIME_FUNCTION entries", r["pdata"]["runtime_functions"], unw.count("StartAddress:"))
    check("functions with a handler", sum(r["pdata"]["with_handler"].values()), unw.count("ExceptionHandler"))
    handler_names = sorted(k.split("!")[-1] for k in r["handlers_named"] for _ in range(r["handlers_named"][k]))
    check("handler names", handler_names,
          sorted(["__CxxFrameHandler3", "__CxxFrameHandler3", "__C_specific_handler"]))

    # Control Flow Guard
    lc = readobj("--coff-load-config", str(exe))
    fid = re.search(r"GuardFidTable \[(.*?)\]", lc, re.S)
    check("CFG function table", r["load_config"]["cf_function_count"], len(re.findall(r"0x[0-9A-F]+", fid.group(1))))

    # Base relocations
    rel = readobj("--coff-basereloc", str(exe))
    check("DIR64 relocations", r["relocs"]["by_type"].get("DIR64", 0), rel.count("Type: DIR64"))

    # RTTI: vtables and COLs as placed by the linker
    mp = (work / "msvc_like.map").read_text()
    map_vt = sorted(int(m, 16) - 0x140000000 for m in re.findall(r"\?\?_7(?!type_info)\S+\s+([0-9a-f]{16})", mp))
    got_vt = sorted(int(line.split("\t")[0], 16) for line in (work / "vtables.tsv").read_text().splitlines()[1:])
    check("vtable RVAs", got_vt, map_vt)
    check("complete object locators", r["rtti"]["complete_object_locators"], len(re.findall(r"\?\?_R4", mp)))
    classes = sorted(line.split("\t")[1] for line in (work / "vtables.tsv").read_text().splitlines()[1:])
    check("vtable classes", classes, ["A", "B", "D", "D", "ns::C"])

    # Every vtable slot must be a CFG-valid target.
    check("vtable targets subset of CFG", r["indirect_targets"]["union"], r["load_config"]["cf_function_count"])

    print(f"\n{'FAILED: ' + ', '.join(failures) if failures else 'all checks passed'} ({work})")
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
