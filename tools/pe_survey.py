#!/usr/bin/env python3
# /// script
# requires-python = ">=3.11"
# dependencies = ["pefile>=2023.2.7", "capstone>=5.0"]
# ///
"""Static survey of an x86-64 PE image for the w3 recompilation project (phase 2).

Independent of Ghidra on purpose: its counts are the second, independent
pass that tools/f2_compare.py compares against the Ghidra analysis.

Collects what the static recompiler's front end relies on:
  * sections, entry point, image base, SHA-256 (the key for address-bound knowledge);
  * imports / delay imports by DLL (the w3win work list) and exports;
  * .pdata / .xdata: function starts, chained fragments, SEH / C++ EH handlers;
  * load config: Control Flow Guard function table (valid indirect-call targets);
  * base relocations, and the DIR64 ones whose target lies in executable code;
  * MSVC x64 RTTI: type descriptors, complete object locators, vtables and slots;
  * TLS callbacks;
  * optional (--census): capstone linear sweep over .pdata ranges, instruction classes.

Usage:
  uv run tools/pe_survey.py <file.exe|dll> [-o out.json] [--md out.md] [--census]
"""
from __future__ import annotations

import argparse
import collections
import hashlib
import json
import re
import struct
import sys
import time
from array import array
from pathlib import Path

import pefile

sys.path.insert(0, str(Path(__file__).resolve().parent))
from pe import IMAGE_REL_BASED_DIR64, IMAGE_SCN_MEM_EXECUTE, Image, import_thunk_map  # noqa: E402

IMAGE_SCN_MEM_READ = 0x40000000
IMAGE_SCN_MEM_WRITE = 0x80000000

UNW_FLAG_EHANDLER = 0x1
UNW_FLAG_UHANDLER = 0x2
UNW_FLAG_CHAININFO = 0x4

IMAGE_REL_BASED_ABSOLUTE = 0
IMAGE_REL_BASED_HIGHLOW = 3

IMAGE_GUARD_CF_INSTRUMENTED = 0x100
IMAGE_GUARD_CF_FUNCTION_TABLE_PRESENT = 0x400
IMAGE_GUARD_CF_LONGJUMP_TABLE_PRESENT = 0x10000
IMAGE_GUARD_CF_FUNCTION_TABLE_SIZE_MASK = 0xF0000000
IMAGE_GUARD_CF_FUNCTION_TABLE_SIZE_SHIFT = 28

# DLLs that come with Windows (or the MSVC runtime) and are therefore the host's
# job, not something shipped with the game. Anything else is a game-side DLL.
SYSTEM_DLL_RE = re.compile(
    r"^(api-ms-win-.*|ext-ms-win-.*|kernel32|kernelbase|ntdll|user32|gdi32|advapi32|shell32|"
    r"shlwapi|ole32|oleaut32|comctl32|comdlg32|ws2_32|wsock32|winmm|version|setupapi|"
    r"dbghelp|imm32|crypt32|bcrypt|secur32|iphlpapi|psapi|wininet|winhttp|rpcrt4|"
    r"userenv|powrprof|hid|cfgmgr32|dwmapi|uxtheme|winspool\.drv|normaliz|wintrust|"
    r"d3d11|d3d12|dxgi|d3dcompiler_\d+|dinput8|xinput\d_\d|xinput9_1_0|xaudio2_\d|"
    r"x3daudio1_\d|dsound|mf.*|avrt|mmdevapi|propsys|"
    r"msvcp\d+|msvcp\d+_.*|vcruntime\d+|vcruntime\d+_\d|ucrtbase|concrt\d+|vcomp\d+)\.dll$",
    re.IGNORECASE,
)

X87_MNEMONICS = {
    "fld", "fst", "fstp", "fild", "fist", "fistp", "fisttp", "fadd", "faddp", "fsub", "fsubp",
    "fsubr", "fsubrp", "fmul", "fmulp", "fdiv", "fdivp", "fdivr", "fdivrp", "fcom", "fcomp",
    "fcompp", "fcomi", "fcomip", "fucom", "fucomp", "fucompp", "fucomi", "fucomip", "fchs",
    "fabs", "fsqrt", "fsin", "fcos", "fsincos", "fptan", "fpatan", "f2xm1", "fyl2x", "fyl2xp1",
    "fscale", "frndint", "fprem", "fprem1", "fxch", "fldz", "fld1", "fldpi", "fldl2e", "fldln2",
    "fldl2t", "fldlg2", "fnstsw", "fstsw", "fnstcw", "fstcw", "fldcw", "fninit", "finit",
    "fnclex", "fwait", "wait", "ffree", "fxam", "ftst", "fbld", "fbstp", "fnsave", "frstor",
}
STRING_MNEMONICS = re.compile(r"^(rep[a-z]* )?(movs[bwdq]?|stos[bwdq]?|lods[bwdq]?|scas[bwdq]?|cmps[bwdq]?)$")
SPECIAL_MNEMONICS = {
    "cpuid", "rdtsc", "rdtscp", "xgetbv", "xsave", "xsavec", "xsaveopt", "xrstor", "fxsave",
    "fxrstor", "syscall", "int", "int3", "ud2", "pause", "mfence", "lfence", "sfence",
    "prefetchw", "clflush", "rdrand", "rdseed", "crc32", "popcnt", "lzcnt", "tzcnt",
    "pdep", "pext", "bzhi", "andn", "shlx", "shrx", "sarx", "rorx", "mulx",
}


# ---------------------------------------------------------------- sections / header

def survey_header(img: Image, path: Path, data: bytes) -> dict:
    pe = img.pe
    fh, oh = pe.FILE_HEADER, pe.OPTIONAL_HEADER
    return {
        "file": path.name,
        "size": len(data),
        "sha256": hashlib.sha256(data).hexdigest(),
        "machine": hex(fh.Machine),
        "is_x64": fh.Machine == 0x8664,
        "is_dll": bool(fh.Characteristics & 0x2000),
        "timestamp": fh.TimeDateStamp,
        "image_base": hex(oh.ImageBase),
        "entry_rva": hex(oh.AddressOfEntryPoint),
        "size_of_image": oh.SizeOfImage,
        "section_alignment": oh.SectionAlignment,
        "subsystem": oh.Subsystem,
        "dll_characteristics": hex(oh.DllCharacteristics),
        "dynamic_base": bool(oh.DllCharacteristics & 0x40),
        "high_entropy_va": bool(oh.DllCharacteristics & 0x20),
        "guard_cf_flag": bool(oh.DllCharacteristics & 0x4000),
        "sections": [
            {
                "name": s["name"],
                "rva": hex(s["rva"]),
                "vsize": s["vsize"],
                "raw_size": s["raw_size"],
                "perms": ("R" if s["flags"] & IMAGE_SCN_MEM_READ else "-")
                + ("W" if s["flags"] & IMAGE_SCN_MEM_WRITE else "-")
                + ("X" if s["flags"] & IMAGE_SCN_MEM_EXECUTE else "-"),
            }
            for s in img.sections
        ],
    }


# ---------------------------------------------------------------- imports / exports

def survey_imports(img: Image) -> dict:
    pe = img.pe
    pe.parse_data_directories(directories=[
        pefile.DIRECTORY_ENTRY["IMAGE_DIRECTORY_ENTRY_IMPORT"],
        pefile.DIRECTORY_ENTRY["IMAGE_DIRECTORY_ENTRY_DELAY_IMPORT"],
        pefile.DIRECTORY_ENTRY["IMAGE_DIRECTORY_ENTRY_EXPORT"],
    ])

    def collect(entries):
        out = {}
        for e in entries or []:
            dll = e.dll.decode("latin-1")
            names = []
            for imp in e.imports:
                if imp.name:
                    names.append(imp.name.decode("latin-1"))
                else:
                    names.append(f"#{imp.ordinal}")
            out.setdefault(dll, []).extend(names)
        return out

    imports = collect(getattr(pe, "DIRECTORY_ENTRY_IMPORT", None))
    delay = collect(getattr(pe, "DIRECTORY_ENTRY_DELAY_IMPORT", None))
    exports = []
    if hasattr(pe, "DIRECTORY_ENTRY_EXPORT"):
        for sym in pe.DIRECTORY_ENTRY_EXPORT.symbols:
            exports.append({
                "name": sym.name.decode("latin-1") if sym.name else None,
                "ordinal": sym.ordinal,
                "rva": hex(sym.address),
                "forwarder": sym.forwarder.decode("latin-1") if sym.forwarder else None,
            })
    all_dlls = sorted(set(imports) | set(delay), key=str.lower)
    return {
        "imports": imports,
        "delay_imports": delay,
        "game_dlls": [d for d in all_dlls if not SYSTEM_DLL_RE.match(d)],
        "system_dlls": [d for d in all_dlls if SYSTEM_DLL_RE.match(d)],
        "import_count": sum(len(v) for v in imports.values()),
        "delay_import_count": sum(len(v) for v in delay.values()),
        "exports": exports,
    }


# ---------------------------------------------------------------- .pdata / .xdata

def survey_pdata(img: Image) -> tuple[dict, list[tuple[int, int]], list[tuple[int, int]]]:
    """Returns the summary, the primary function ranges, and every code range (primary + chained fragments)."""
    rva, size = img.dir_entry(3)  # IMAGE_DIRECTORY_ENTRY_EXCEPTION
    if not rva or not size:
        return {"present": False}, [], []
    raw = img.read(rva, size - size % 12)
    entries = list(struct.iter_unpack("<III", raw))

    primary: list[tuple[int, int]] = []
    all_ranges: list[tuple[int, int]] = []
    chained = 0
    eh_counts = collections.Counter()
    handlers = collections.Counter()
    bad_unwind = 0
    version_counts = collections.Counter()
    for begin, end, unwind in entries:
        if begin == 0 and end == 0:
            continue
        all_ranges.append((begin, end))
        if unwind & 1:
            # Low bit set: points at another RUNTIME_FUNCTION (ARM64EC/indirect form); rare on x64.
            chained += 1
            continue
        hdr = img.read(unwind, 4)
        if len(hdr) < 4:
            bad_unwind += 1
            continue
        version = hdr[0] & 7
        flags = hdr[0] >> 3
        code_count = hdr[2]
        version_counts[version] += 1
        if flags & UNW_FLAG_CHAININFO:
            chained += 1
        else:
            primary.append((begin, end))
        if flags & (UNW_FLAG_EHANDLER | UNW_FLAG_UHANDLER):
            kind = []
            if flags & UNW_FLAG_EHANDLER:
                kind.append("E")
            if flags & UNW_FLAG_UHANDLER:
                kind.append("U")
            eh_counts["".join(kind)] += 1
            handler_rva = img.u32(unwind + 4 + ((code_count + 1) & ~1) * 2)
            handlers[handler_rva] += 1

    covered = sum(e - b for b, e in primary)
    covered_all = sum(e - b for b, e in all_ranges)
    exec_bytes = sum(sec["vsize"] for sec in img.sections if sec["flags"] & IMAGE_SCN_MEM_EXECUTE)
    return {
        "present": True,
        "runtime_functions": len(entries),
        "primary_functions": len(primary),
        "chained_fragments": chained,
        "bytes_covered": covered,
        "bytes_covered_with_fragments": covered_all,
        "executable_bytes": exec_bytes,
        "unwind_versions": dict(version_counts),
        "bad_unwind": bad_unwind,
        "with_handler": dict(eh_counts),
        "handler_rvas": {hex(k): v for k, v in handlers.most_common()},
    }, primary, all_ranges


def name_handlers(img: Image, handler_rvas: dict[str, int]) -> dict[str, int]:
    """Name handlers that are `jmp [rip+IAT]` stubs to an imported function."""
    iat = import_thunk_map(img)
    named = {}
    for h_hex, n in handler_rvas.items():
        h = int(h_hex, 16)
        code = img.read(h, 6)
        label = h_hex
        if code[:2] == b"\xff\x25":  # jmp qword ptr [rip+disp32]
            slot = h + 6 + struct.unpack_from("<i", code, 2)[0]
            if slot in iat:
                label = f"{h_hex} -> {iat[slot]}"
        named[label] = n
    return named


# ---------------------------------------------------------------- load config / CFG

def survey_load_config(img: Image) -> tuple[dict, set[int]]:
    pe = img.pe
    pe.parse_data_directories(directories=[pefile.DIRECTORY_ENTRY["IMAGE_DIRECTORY_ENTRY_LOAD_CONFIG"]])
    lc = getattr(pe, "DIRECTORY_ENTRY_LOAD_CONFIG", None)
    if lc is None:
        return {"present": False}, set()
    s = lc.struct
    guard_flags = getattr(s, "GuardFlags", 0) or 0
    table_va = getattr(s, "GuardCFFunctionTable", 0) or 0
    count = getattr(s, "GuardCFFunctionCount", 0) or 0
    stride = 4 + ((guard_flags & IMAGE_GUARD_CF_FUNCTION_TABLE_SIZE_MASK) >> IMAGE_GUARD_CF_FUNCTION_TABLE_SIZE_SHIFT)
    targets: set[int] = set()
    if table_va and count:
        raw = img.read(table_va - img.base, count * stride)
        for i in range(count):
            targets.add(struct.unpack_from("<I", raw, i * stride)[0])
    return {
        "present": True,
        "size": getattr(s, "Size", None),
        "security_cookie": hex(getattr(s, "SecurityCookie", 0) or 0),
        "guard_flags": hex(guard_flags),
        "cf_instrumented": bool(guard_flags & IMAGE_GUARD_CF_INSTRUMENTED),
        "cf_function_table_present": bool(guard_flags & IMAGE_GUARD_CF_FUNCTION_TABLE_PRESENT),
        "cf_longjump_table_present": bool(guard_flags & IMAGE_GUARD_CF_LONGJUMP_TABLE_PRESENT),
        "cf_function_count": count,
        "cf_entry_stride": stride,
        "chpe_metadata": hex(getattr(s, "CHPEMetadataPointer", 0) or 0),
    }, targets


# ---------------------------------------------------------------- relocations

def survey_relocs(img: Image) -> tuple[dict, set[int]]:
    if not all(img.dir_entry(5)):  # IMAGE_DIRECTORY_ENTRY_BASERELOC
        return {"present": False}, set()
    types = collections.Counter()
    code_targets: set[int] = set()
    in_code_sites = 0
    size_of_image = img.pe.OPTIONAL_HEADER.SizeOfImage
    for t, site in img.relocations():
        types[t] += 1
        if t == IMAGE_REL_BASED_DIR64:
            target = struct.unpack_from("<Q", img.read(site, 8))[0] - img.base
            if 0 <= target < size_of_image and img.is_exec(target):
                code_targets.add(target)
                if img.is_exec(site):
                    in_code_sites += 1
    names = {0: "ABSOLUTE", 3: "HIGHLOW", 10: "DIR64"}
    return {
        "present": True,
        "by_type": {names.get(k, str(k)): v for k, v in types.items()},
        "dir64_to_code_unique_targets": len(code_targets),
        "dir64_sites_inside_code": in_code_sites,
    }, code_targets


# ---------------------------------------------------------------- MSVC RTTI

def demangle_type(name: str) -> str:
    """'.?AVCFoo@Bar@@' -> 'Bar::CFoo' (plain names only; templates are left mangled)."""
    m = re.match(r"^\.\?A[VUW](.*)@@$", name)
    if not m:
        return name
    body = m.group(1)
    if "?$" in body:
        return name
    return "::".join(reversed(body.split("@")))


def survey_rtti(img: Image) -> tuple[dict, set[int], list[dict]]:
    """Find x64 type descriptors, complete object locators and the vtables that follow them."""
    rdata = [s for s in img.sections if not s["flags"] & IMAGE_SCN_MEM_EXECUTE and s["raw_size"]]
    data_secs = [s for s in img.sections if s["raw_size"]]

    # Type descriptors: { void* pVFTable; void* spare; char name[]; } with name ".?AV..." / ".?AU...".
    tds: dict[int, str] = {}
    for s in data_secs:
        buf = img.section_bytes(s)
        for pat in (b".?AV", b".?AU"):
            i = buf.find(pat)
            while i != -1:
                end = buf.find(b"\0", i)
                if end != -1 and end - i < 4096 and i >= 16:
                    tds[s["rva"] + i - 16] = buf[i:end].decode("latin-1", "replace")
                i = buf.find(pat, i + 4)

    # Complete object locators (x64): sig=1, offset, cdOffset, pTypeDescriptor, pClassDescriptor, pSelf (all RVAs).
    cols: dict[int, int] = {}
    for s in rdata:
        buf = img.section_bytes(s)
        usable = len(buf) - len(buf) % 4
        arr = array("I")
        arr.frombytes(buf[:usable])
        if sys.byteorder != "little":
            arr.byteswap()
        base = s["rva"]
        n = len(arr) - 5
        j = 0
        while True:
            try:
                j = arr.index(1, j, n)
            except ValueError:
                break
            col_rva = base + j * 4
            if arr[j + 5] == col_rva and arr[j + 3] in tds:
                cols[col_rva] = arr[j + 3]
            j += 1

    # Vtables: a qword in read-only data pointing at a COL; vtable[0] is the next qword.
    col_vas = {img.base + r: r for r in cols}
    vtables: list[dict] = []
    slot_targets: set[int] = set()
    for s in rdata:
        buf = img.section_bytes(s)
        start_pad = (-s["rva"]) % 8
        usable = (len(buf) - start_pad) - (len(buf) - start_pad) % 8
        q = array("Q")
        q.frombytes(buf[start_pad:start_pad + usable])
        if sys.byteorder != "little":
            q.byteswap()
        for idx, v in enumerate(q):
            if v in col_vas:
                vt_rva = s["rva"] + start_pad + (idx + 1) * 8
                slots = 0
                k = idx + 1
                while k < len(q):
                    t = q[k] - img.base
                    if not (0 <= t < img.pe.OPTIONAL_HEADER.SizeOfImage and img.is_exec(t)):
                        break
                    slot_targets.add(t)
                    slots += 1
                    k += 1
                td = cols[col_vas[v]]
                vtables.append({"rva": hex(vt_rva), "class": demangle_type(tds[td]), "slots": slots})

    classes_with_vtables = {v["class"] for v in vtables}
    return {
        "type_descriptors": len(tds),
        "complete_object_locators": len(cols),
        "vtables": len(vtables),
        "classes_with_vtables": len(classes_with_vtables),
        "vtable_slots_total": sum(v["slots"] for v in vtables),
        "vtable_unique_targets": len(slot_targets),
    }, slot_targets, vtables


# ---------------------------------------------------------------- TLS

def survey_tls(img: Image) -> dict:
    pe = img.pe
    pe.parse_data_directories(directories=[pefile.DIRECTORY_ENTRY["IMAGE_DIRECTORY_ENTRY_TLS"]])
    tls = getattr(pe, "DIRECTORY_ENTRY_TLS", None)
    if tls is None:
        return {"present": False}
    s = tls.struct
    callbacks = []
    cb_va = s.AddressOfCallBacks
    if cb_va:
        rva = cb_va - img.base
        for i in range(64):
            v = struct.unpack_from("<Q", img.read(rva + i * 8, 8))[0]
            if not v:
                break
            callbacks.append(hex(v - img.base))
    return {
        "present": True,
        "raw_data_size": s.EndAddressOfRawData - s.StartAddressOfRawData,
        "zero_fill": s.SizeOfZeroFill,
        "callbacks": callbacks,
    }


# ---------------------------------------------------------------- instruction census

def survey_census(img: Image, functions: list[tuple[int, int]]) -> dict:
    import capstone

    md = capstone.Cs(capstone.CS_ARCH_X86, capstone.CS_MODE_64)
    md.skipdata = True
    mnem = collections.Counter()
    cat = collections.Counter()
    gs_uses = fs_uses = 0
    total = 0
    t0 = time.time()
    for begin, end in functions:
        code = img.read(begin, end - begin)
        for _addr, _size, m, ops in md.disasm_lite(code, img.base + begin):
            total += 1
            mnem[m] += 1
            base_m = m.split(" ")[-1]
            if m.startswith("lock"):
                cat["lock"] += 1
            if base_m.startswith("v") and base_m not in ("verr", "verw"):
                cat["avx(vex/evex)"] += 1
                if "ymm" in ops:
                    cat["avx-256"] += 1
                if "zmm" in ops:
                    cat["avx-512"] += 1
            elif "xmm" in ops:
                cat["sse"] += 1
            if base_m in X87_MNEMONICS:
                cat["x87"] += 1
            if STRING_MNEMONICS.match(m):
                cat["string"] += 1
            if base_m in SPECIAL_MNEMONICS:
                cat[base_m] += 1
            if "gs:" in ops:
                gs_uses += 1
            if "fs:" in ops:
                fs_uses += 1
            if base_m.startswith("j") and ops.startswith(("q", "r")):
                cat["indirect_jmp"] += 1
            if base_m == "call" and not ops.startswith("0x"):
                cat["indirect_call"] += 1
    cat["gs_segment"] = gs_uses
    cat["fs_segment"] = fs_uses
    return {
        "instructions": total,
        "seconds": round(time.time() - t0, 1),
        "categories": dict(cat.most_common()),
        "top_mnemonics": dict(mnem.most_common(60)),
    }


# ---------------------------------------------------------------- report

def to_markdown(r: dict) -> str:
    h = r["header"]
    lines = [f"# PE survey: `{h['file']}`", ""]
    lines += [
        "| Field | Value |", "|---|---|",
        f"| SHA-256 | `{h['sha256']}` |",
        f"| Size | {h['size']:,} B |",
        f"| Machine | {h['machine']} ({'x64' if h['is_x64'] else 'not x64'}){' DLL' if h['is_dll'] else ''} |",
        f"| Image base / entry | {h['image_base']} / {h['entry_rva']} |",
        f"| ASLR / high-entropy VA / CFG flag | {h['dynamic_base']} / {h['high_entropy_va']} / {h['guard_cf_flag']} |",
        "",
        "## Sections", "", "| Name | RVA | VSize | Raw | Perms |", "|---|---|---|---|---|",
    ]
    for s in h["sections"]:
        lines.append(f"| `{s['name']}` | {s['rva']} | {s['vsize']:,} | {s['raw_size']:,} | {s['perms']} |")

    im = r["imports"]
    lines += ["", "## Imports", "",
              f"{im['import_count']} imports, {im['delay_import_count']} delay imports, {len(im['exports'])} exports.", "",
              "| DLL | Kind | Functions |", "|---|---|---|"]
    for kind, table in (("system", im["system_dlls"]), ("game", im["game_dlls"])):
        for d in table:
            n = len(im["imports"].get(d, [])) + len(im["delay_imports"].get(d, []))
            lines.append(f"| `{d}` | {kind} | {n} |")

    p = r["pdata"]
    lines += ["", "## Functions (.pdata)", ""]
    if p.get("present"):
        lines += [
            f"- RUNTIME_FUNCTION entries: {p['runtime_functions']:,}",
            f"- Primary functions: {p['primary_functions']:,}; chained fragments: {p['chained_fragments']:,}",
            f"- Bytes covered: {p['bytes_covered']:,} by primary functions, {p['bytes_covered_with_fragments']:,} with fragments, of {p['executable_bytes']:,} executable bytes",
            f"- With handlers: {p['with_handler']}",
            f"- Unwind versions: {p['unwind_versions']}; unreadable unwind info: {p['bad_unwind']}",
            "", "| Handler | Functions |", "|---|---|",
        ]
        for k, v in list(r.get("handlers_named", {}).items())[:15]:
            lines.append(f"| `{k}` | {v:,} |")
    else:
        lines.append("No exception directory.")

    lc = r["load_config"]
    lines += ["", "## Load config / Control Flow Guard", ""]
    if lc.get("present"):
        lines += [
            f"- GuardFlags: {lc['guard_flags']} (instrumented: {lc['cf_instrumented']}, function table: {lc['cf_function_table_present']}, longjmp table: {lc['cf_longjump_table_present']})",
            f"- CFG function table: {lc['cf_function_count']:,} entries (stride {lc['cf_entry_stride']})",
        ]
    else:
        lines.append("No load config.")

    rl = r["relocs"]
    lines += ["", "## Base relocations", ""]
    if rl.get("present"):
        lines += [f"- By type: {rl['by_type']}",
                  f"- DIR64 pointing into code: {rl['dir64_to_code_unique_targets']:,} unique targets ({rl['dir64_sites_inside_code']:,} sites inside code, i.e. jump tables and the like)"]
    else:
        lines.append("No relocations (fixed image base).")

    rt = r["rtti"]
    lines += ["", "## MSVC RTTI", "",
              f"- Type descriptors: {rt['type_descriptors']:,}",
              f"- Complete object locators: {rt['complete_object_locators']:,}",
              f"- Vtables: {rt['vtables']:,} ({rt['classes_with_vtables']:,} classes), {rt['vtable_slots_total']:,} slots, {rt['vtable_unique_targets']:,} unique targets"]

    it = r["indirect_targets"]
    lines += ["", "## Indirect-call target candidates", "",
              "| Source | Unique RVAs |", "|---|---|"]
    for k, v in it.items():
        lines.append(f"| {k} | {v:,} |")

    t = r["tls"]
    lines += ["", "## TLS", ""]
    lines.append(f"- Raw data {t['raw_data_size']} B, zero fill {t['zero_fill']} B, callbacks: {t['callbacks'] or 'none'}" if t.get("present") else "No TLS directory.")

    if "census" in r:
        c = r["census"]
        lines += ["", "## Instruction census (linear sweep over all .pdata ranges, fragments included)", "",
                  f"{c['instructions']:,} instructions in {c['seconds']} s.", "",
                  "| Class | Count |", "|---|---|"]
        for k, v in c["categories"].items():
            lines.append(f"| {k} | {v:,} |")
    lines.append("")
    return "\n".join(lines)


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("binary", type=Path)
    ap.add_argument("-o", "--out", type=Path, help="full JSON report (put it under ~/w3-work/survey)")
    ap.add_argument("--md", type=Path, help="markdown summary")
    ap.add_argument("--census", action="store_true", help="capstone instruction census (slow on big images)")
    ap.add_argument("--vtables", type=Path, help="write the vtable list (rva, class, slots) as TSV")
    ap.add_argument("--targets", type=Path, help="write indirect-call target candidates (rva, sources, at a .pdata start) as TSV")
    args = ap.parse_args()

    img = Image.open(args.binary)
    if (machine := img.pe.FILE_HEADER.Machine) != 0x8664:
        print(f"[RED] {args.binary.name}: machine {machine:#x} is not x86-64", file=sys.stderr)

    report: dict = {"header": survey_header(img, args.binary, img.data)}
    report["imports"] = survey_imports(img)
    report["pdata"], functions, code_ranges = survey_pdata(img)
    if report["pdata"].get("present"):
        report["handlers_named"] = name_handlers(img, report["pdata"]["handler_rvas"])
    report["load_config"], cfg_targets = survey_load_config(img)
    report["relocs"], reloc_targets = survey_relocs(img)
    report["rtti"], vt_targets, vtables = survey_rtti(img)
    report["tls"] = survey_tls(img)

    starts = {b for b, _ in functions}
    export_targets = {int(e["rva"], 16) for e in report["imports"]["exports"] if not e["forwarder"]}
    union = cfg_targets | vt_targets | reloc_targets | export_targets
    report["indirect_targets"] = {
        "CFG function table": len(cfg_targets),
        "vtable slots": len(vt_targets),
        "DIR64 relocs into code": len(reloc_targets),
        "exports": len(export_targets),
        "union": len(union),
        "union not at a .pdata function start": len(union - starts),
    }
    if args.targets:
        args.targets.parent.mkdir(parents=True, exist_ok=True)
        sources = (("cfg", cfg_targets), ("vtable", vt_targets), ("reloc", reloc_targets), ("export", export_targets))
        with args.targets.open("w") as f:
            f.write("rva\tsources\tpdata_start\n")
            for t in sorted(union):
                src = ",".join(n for n, st in sources if t in st)
                f.write(f"{t:#x}\t{src}\t{int(t in starts)}\n")
    if args.census:
        report["census"] = survey_census(img, code_ranges)

    if args.out:
        args.out.parent.mkdir(parents=True, exist_ok=True)
        args.out.write_text(json.dumps(report, indent=1))
    if args.vtables:
        args.vtables.parent.mkdir(parents=True, exist_ok=True)
        with args.vtables.open("w") as f:
            f.write("rva\tclass\tslots\n")
            for v in vtables:
                f.write(f"{v['rva']}\t{v['class']}\t{v['slots']}\n")
    md = to_markdown(report)
    if args.md:
        args.md.parent.mkdir(parents=True, exist_ok=True)
        args.md.write_text(md)
    else:
        print(md)
    return 0


if __name__ == "__main__":
    sys.exit(main())
