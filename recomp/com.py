#!/usr/bin/env python3
"""The COM bridge between the game (Win64 calls through tables of x86 addresses) and a native D3D12/DXGI
library (arm64 C++ objects): writes com_gen.inc, which host/w3dx/com.cpp includes.

clang parses the headers (host/w3dx/d3d.hpp) and this reads its syntax tree: every interface with its base,
its methods in the order of the table, and their parameters. Each method becomes one host function
`m_<interface>_<n>(Ctx *c)`, which takes the arguments from the context as recomp/thunks.py does, translates
what differs between the two sides, calls the native method and returns to the game. What differs:

  interface pointers    the game holds stand-ins (host/w3dx/objects.hpp): arguments, arrays and structures with
                        them are unwrapped, results wrapped. `REFIID riid, void **` results by their IID
  WCHAR                 2 bytes in the game, 4 in the native library: strings and the DXGI descriptions
  HWND                  an NSView in the native library
  structures by value   up to 8 bytes in a register, else a pointer to a copy

Structures are otherwise the same bytes on both sides (tests/test_com.py compares the layouts). The generator
looks through every structure for the fields above: one that has them and is not in TAKES or GIVES makes the
method stop with [RED] when the game calls it, never pass the wrong bytes on.

Use: recomp/com.py -o com_gen.inc -- <clang include flags>
"""
from __future__ import annotations

import argparse
import json
import re
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
HEADER = ROOT / "host/w3dx/d3d.hpp"
GPR = ("cx", "dx", "r8", "r9")
# structures host/w3dx/structures.hpp translates: arguments (class In<T>) and results (class Out<T>)
TAKES = {"D3D12_RESOURCE_BARRIER", "D3D12_TEXTURE_COPY_LOCATION", "D3D12_GRAPHICS_PIPELINE_STATE_DESC",
         "D3D12_COMPUTE_PIPELINE_STATE_DESC", "D3D12_PIPELINE_STATE_STREAM_DESC", "D3D12_STATE_OBJECT_DESC",
         "DXGI_SWAP_CHAIN_DESC"}
GIVES = {"DXGI_ADAPTER_DESC", "DXGI_ADAPTER_DESC1", "DXGI_ADAPTER_DESC2", "DXGI_ADAPTER_DESC3", "DXGI_OUTPUT_DESC",
         "DXGI_OUTPUT_DESC1", "DXGI_SWAP_CHAIN_DESC"}
# what a void * hides from the search
HIDDEN = {"D3D12_PIPELINE_STATE_STREAM_DESC", "D3D12_STATE_OBJECT_DESC"}
# arrays whose length is not the argument before them: the index of the length
COUNTS = {("ID3D12Device1", "SetEventOnMultipleFenceCompletion"): 2, ("IDXGISwapChain3", "ResizeBuffers1"): 0}
# methods of a command list that host/w3dx/constants.cpp takes over, and what it wants to know before the others
RING = {
    "CopyBufferRegion": "ring_copy(c, {what}, {this}, {0}, {1}, {2}, {3}, {4})",
    "ResourceBarrier": "ring_barrier(c, {what}, {this}, (u32){0}, {1})",
    "SetGraphicsRootConstantBufferView": "ring_cbv(c, {what}, {this}, 0, (u32){0}, {1})",
    "SetComputeRootConstantBufferView": "ring_cbv(c, {what}, {this}, 1, (u32){0}, {1})",
}
RING_BEFORE = {
    "Close": "ring_close({this})", "Reset": "recording_clear({this})",
    "SetGraphicsRootSignature": "ring_signature({this}, 0, {0})", "SetComputeRootSignature": "ring_signature({this}, 1, {0})",
    **{f"Set{x}Root{y}View": "ring_use_at({this}, {1})" for x in ("Graphics", "Compute") for y in ("ShaderResource", "UnorderedAccess")},
    **{x: "ring_off({this})" for x in ("SetPredication", "ExecuteIndirect", "ExecuteBundle", "ClearState", "Barrier")},
}
VIEWS = {
    "CreateConstantBufferView": "ring_view_at({0}, {1})", "CreateShaderResourceView": "ring_view({0}, {2})",
    "CreateUnorderedAccessView": "ring_view({0}, {3})", "CopyDescriptors": "ring_views_copied((u32){6}, (u32){3}, {4}, {5})",
    "CopyDescriptorsSimple": "if ((u32){3} == D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV) ring_views_copied({2}, (u32){0})",
}
ARRAYS = {("ID3D12GraphicsCommandList", "ResourceBarrier"): 0}  # arrays of structures in TAKES: the index of the length


def syntax_tree(flags: list[str]) -> dict:
    r = subprocess.run(["clang++", "-std=c++20", "-w", "-x", "c++", *flags, "-fsyntax-only", "-Xclang", "-ast-dump=json", str(HEADER)],
                       capture_output=True, text=True)
    if r.returncode:
        raise SystemExit(r.stderr[:2000])
    return json.loads(r.stdout)


def words(q: str) -> set[str]:
    return set(re.findall(r"\w+", q))


class Headers:
    def __init__(self, tree: dict):
        self.alias = {}  # typedefs of one name for another: ID3DBlob
        self.interfaces, self.records = {}, {}  # name -> (base, [(method, return type, [(parameter, type)])]); name -> [(field, type)]
        self.read(tree)
        self.interfaces = {"IUnknown": self.interfaces["IUnknown"], **self.interfaces}
        self.alias = {k: v for k, v in self.alias.items() if k != v and (v in self.interfaces or v in self.records)}
        special = set(self.interfaces) | set(k for k, v in self.alias.items() if v in self.interfaces) | {"WCHAR", "LPCWSTR", "LPWSTR", "HWND", "HANDLE"}
        self.carriers = set(HIDDEN)  # the structures that hold something to translate, directly or through others
        while True:
            more = {r for r, types in self.records.items() if r not in self.carriers and r not in self.interfaces
                    and any(words(t) & (special | self.carriers) or "PFN" in t or "(*" in t for _, t in types)}
            if not more:
                break
            self.carriers |= more

    def read(self, n: dict) -> None:
        for x in n.get("inner", []):
            if x.get("kind") == "LinkageSpecDecl":
                self.read(x)
            elif x.get("kind") == "TypedefDecl":
                self.alias[x["name"]] = re.sub(r"^(struct|enum|union) ", "", x["type"]["qualType"])
            elif x.get("kind") == "CXXRecordDecl" and x.get("completeDefinition") and x.get("name"):
                name = x["name"]
                methods = [m for m in x.get("inner", []) if m["kind"] == "CXXMethodDecl" and m.get("pure")]
                base = x["bases"][0]["type"]["qualType"] if x.get("bases") else None
                if name == "IUnknown" or base and methods or base in self.interfaces:
                    self.interfaces[name] = base, [
                        (m["name"], m["type"]["qualType"].split("(")[0].strip(),
                         [(p.get("name", ""), p["type"]["qualType"]) for p in m.get("inner", []) if p["kind"] == "ParmVarDecl"])
                        for m in methods]
                else:
                    self.records[name] = self.fields(x)

    def fields(self, x: dict) -> list[tuple[str, str]]:
        out = []
        for f in x.get("inner", []):
            if f["kind"] == "FieldDecl":
                out.append((f.get("name", ""), f["type"]["qualType"]))
            elif f["kind"] == "CXXRecordDecl" and not f.get("isImplicit"):
                out += self.fields(f)
        return out

    def table(self, name: str) -> list[tuple[str, int]]:
        """(declaring interface, index there) for every entry of the interface's table."""
        base, methods = self.interfaces[name]
        return (self.table(base) if base else []) + [(name, i) for i in range(len(methods))]


def method(h: Headers, iface: str, n: int) -> str:
    name, ret, params = h.interfaces[iface][1][n]
    what = f"{iface}::{name}"
    before, args, after, stop = [], [], [], ""

    def raw(k: int) -> str:  # argument k of the method; `this` is argument 0 of the call
        k += 1
        return f"G({GPR[k]})" if k < 4 else f"P64(c->sp + {0x28 + 8 * (k - 4):#x})"

    for k, (_, q) in enumerate(params):
        a = raw(k)
        plain = re.sub(r"\bconst\b", "", q).replace(" ", "")  # without const: T, T*, T**
        base = plain.rstrip("*&")
        base = h.alias.get(base, base)
        stars = plain.count("*")
        if name == "SetPrivateDataInterface" and base == "IUnknown":  # may be an object of the game
            before.append(f"Unknown a{k}({a});")
            args.append(f"a{k}.p")
        elif base in h.interfaces and stars == 1:
            args.append(f"unwrap<{base}>(c, {a}, \"{what}\")")
        elif base in h.interfaces and stars == 2 and "const" in q:
            i = COUNTS.get((iface, name), k - 1 if k and params[k - 1][1] in ("UINT", "UINT32") else None)
            if i is None:
                stop = f"an array of {base} of unknown length"
                break
            length = f"(UINT){raw(i)}"
            if name == "ResizeBuffers1":  # 0 keeps the number of buffers, and the array has that many
                length = f'buffers(unwrap<{iface}>(c, G(cx), "{what}"), {length})'
            before.append(f"Unwrapped<{base}> a{k}(c, {a}, {length}, \"{what}\");")
            args.append(f"a{k}.p")
        elif base in h.interfaces and stars == 2:
            args.append(f"({base} **){a}")
            after.append(f"wrap_result({a}, I_{base});")
        elif q == "void **" and k and params[k - 1][1] in ("const IID &", "const GUID &", "REFIID"):
            before.append(f"int i{k} = interface_of({raw(k - 1)}, {a}, \"{what}\"); if (i{k} < 0) {{ G(ax) = (u32)E_NOINTERFACE; c->sp += 8; return; }}")
            args.append(f"(void **){a}")
            after.append(f"wrap_result({a}, i{k});")
        elif q in ("const WCHAR *", "LPCWSTR"):
            before.append(f"Wide a{k}({a});")
            args.append(f"a{k}.p")
        elif base == "HWND" and not stars:
            args.append(f"view_of({a})")
        elif "PFN" in q or "(*" in q or "CALLBACK" in q:
            stop = f"a callback ({q})"
            break
        elif base in h.carriers or base in ("WCHAR", "HWND") or base == "HANDLE" and stars:
            out = name.startswith("Get") or "const" not in q and base != "DXGI_SWAP_CHAIN_DESC"
            if stars == 1 and out and base in GIVES:
                before.append(f"Out<{base}> a{k}({a});")
                args.append(f"a{k}.p")
                after.append(f"a{k}.give();")
            elif stars == 1 and not out and base in TAKES:
                i = ARRAYS.get((iface, name))
                before.append(f"In<{base}> a{k}(c, {a}, {1 if i is None else '(UINT)' + raw(i)}, \"{what}\");")
                args.append(f"a{k}.p")
            else:
                stop = f"{q} is not translated"
                break
        elif plain.endswith("&"):
            args.append(f"*({q[:-1].strip()} *){a}")
        elif stars:
            args.append(f"({q}){a}")
        elif base in ("FLOAT", "float"):
            args.append(f"F4(X({k + 1}))[0]" if k < 3 else f"f32_((u32){a})")
        else:
            args.append(f"by_value<{base}>({a})")

    words_of = {"what": f'"{what}"', "this": "G(cx)"}
    raws = [raw(k) for k in range(len(params))]
    if iface.startswith("ID3D12GraphicsCommandList") and not stop:
        # the object is looked at before its method unwraps it
        look = [RING_BEFORE[name].format(*raws, **words_of)] if name in RING_BEFORE else []
        for k, (_, q) in enumerate(params):
            if q == "ID3D12Resource *":
                look.append(f"ring_use(G(cx), {raws[k]})")
            elif "D3D12_TEXTURE_COPY_LOCATION" in q:
                look.append(f"ring_use(G(cx), P64({raws[k]}))")
        if look:
            before.insert(0, f'unwrap<{iface}>(c, G(cx), "{what}");')
            before[1:1] = [x + ";" for x in look]
    if iface == "ID3D12Device" and name in VIEWS:
        before.insert(0, VIEWS[name].format(*raws) + ";")
    if iface.startswith("ID3D12Device") and re.fullmatch(r"Create(Committed|Placed|Reserved)Resource\d?", name):
        after.append(f"ring_made({raws[-1]});")
    if iface.startswith("ID3D12Device") and re.fullmatch(r"CreateCommandList\d?", name):
        after.append(f"if ({raws[-1]}) recording_clear(P64({raws[-1]}));")
    if iface == "ID3D12Device" and name == "CreateDescriptorHeap":
        after.append(f"ring_heap(unwrap<{iface}>(c, G(cx), \"{what}\"), {raws[-1]});")
    if iface == "ID3D12Device" and name == "CreateCommandQueue":  # first: then the game's pointer is a stand-in
        after.insert(0, f'queue_made(unwrap<{iface}>(c, G(cx), "{what}"), (const D3D12_COMMAND_QUEUE_DESC *){raws[0]}, *(const GUID *){raws[1]}, {raws[2]});')
    if iface == "ID3D12Device" and name == "CreateRootSignature":  # first: then the game's pointer is a stand-in
        after.insert(0, f'if ({raws[-1]}) prepare_pipelines(unwrap<{iface}>(c, G(cx), "{what}"), (const void *){raws[1]}, {raws[2]}, (const void *)P64({raws[-1]}));')
    if iface.startswith("IDXGISwapChain") and name in ("Present", "Present1"):
        before.append(f"presented((UINT){raws[1]});")
        before.append(f'framegen_present(unwrap<{iface}>(c, G(cx), "{what}"), (UINT){raws[1]});')
    if iface.startswith("IDXGIFactory") and name.startswith("CreateSwapChain"):  # first: then the game's pointer is a stand-in
        after.insert(0, f"if ({raws[-1]}) sized((IUnknown *)P64({raws[-1]}));")
    if iface.startswith("IDXGISwapChain") and name.startswith("ResizeBuffers"):
        after.append(f'sized(unwrap<{iface}>(c, G(cx), "{what}"));')
    if name == "GetPrivateData" and not stop:
        after.append(f"private_data({raw(1)}, {raw(2)});")
    head = f"static void m_{iface}_{n}(Ctx *c) {{  // {name}\n"
    if stop:
        return head + f'    stop(c, "{what}: {stop}");\n}}\n'
    if iface == "ID3D12GraphicsCommandList" and name in RING:
        return head + f"    {RING[name].format(*raws, **words_of)};\n    c->sp += 8;\n}}\n"
    call = f"unwrap<{iface}>(c, G(cx), \"{what}\")->{name}({', '.join(args)})"
    body = [*before]
    if ret == "void":
        body += [f"{call};", *after]
    elif ret == "HRESULT":
        body += [f"HRESULT r = {call};", *([f"if (r >= 0) {{ {' '.join(after)} }}"] if after else []),
                 f"if (r < 0) failed(\"{what}\", r);", "G(ax) = (u32)r;"]
    else:
        body += [f"auto r = {call};", *after, "G(ax) = to_rax(r);"]
    # the translated arguments go before the return address does: their destructors run here
    return head + "    {\n" + "".join(f"        {b}\n" for b in body) + "    }\n    c->sp += 8;\n}\n"


def generate(h: Headers) -> str:
    names = list(h.interfaces)
    out = [f"// Generated by recomp/com.py from host/w3dx/d3d.hpp: {len(names)} interfaces. Do not edit.\n"]
    out.append("enum {\n" + "".join(f"    I_{n},\n" for n in names) + "    INTERFACES\n};\n\n")
    for n in names:
        out += [method(h, n, i) for i in range(len(h.interfaces[n][1]))]
    functions = [(n, i) for n in names for i in range(len(h.interfaces[n][1]))]
    at = {f: k for k, f in enumerate(functions)}
    out.append("\nstatic const struct { Fn *fn; const char *name; } methods[] = {\n")
    out += [f'    {{m_{n}_{i}, "{n}::{h.interfaces[n][1][i][0]}"}},\n' for n, i in functions]
    out.append("};\nstatic const unsigned short entries[] = {  // every table, one after another: indexes of methods[]\n")
    start, where = 0, {}
    for n in names:
        t = h.table(n)
        where[n] = start, len(t)
        start += len(t)
        out.append(f"    {', '.join(str(at[e]) for e in t)},  // {n}\n")
    out.append("};\nconst Interface interfaces[] = {\n")
    for n in names:
        base = h.interfaces[n][0]
        out.append(f'    {{"{n}", __uuidof({n}), {"I_" + base if base else -1}, {where[n][0]}, {where[n][1]}}},\n')
    out.append("};\n")
    return "".join(out)


def write(out: Path, flags: list[str]) -> str:
    text = generate(Headers(syntax_tree(flags)))
    if not out.exists() or out.read_text() != text:
        out.write_text(text)
    return text


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("-o", "--out", type=Path, required=True)
    ap.add_argument("flags", nargs="*", help="include flags for clang, after --")
    a = ap.parse_args()
    text = write(a.out, a.flags)
    print(f"{text.count('static void m_')} methods, {text.count('stop(c, ')} of them stop -> {a.out}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
