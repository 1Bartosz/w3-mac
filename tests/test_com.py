#!/usr/bin/env python3
# /// script
# requires-python = ">=3.11"
# dependencies = ["capstone>=5", "pefile"]
# ///
"""The COM bridge between the game and the native D3D12 library: recomp/com.py and host/w3dx.

  layouts     every structure of the D3D12 and DXGI headers has the same size and field offsets in a Windows
              x64 program and in the native library, except those with WCHAR arrays (structures.hpp copies them)
  d3d.exe     tests/fixtures/d3d: a Windows D3D12 program, recompiled like the game and run on Mullion; it
              draws, reads the pixels back and checks what the bridge
              translates, and the constants whose copies host/w3dx/constants.cpp leaves out; then once more
              with W3_DIRECT_CONSTANTS=0, which makes them, and W3_COPY_ON_MAIN=0, copy queues of its own
  frames      in the same runs: FidelityFX's frame generation, asked for as the game does, leaves the presented picture
              alone; in one more with W3_FRAMEGEN=show the picture is the one between the last two (macOS 27)
  shape       in the same runs: the picture of d3d.exe's second swap chain keeps its shape in the window, when
              it is made and after ResizeBuffers1 (tests/fixtures/d3d/shape.m looks)
  pipelines   every line of host/w3dx/pipelines.inc is one that prepare.cpp reads whole
  shaders     the compiled form of each of our shaders is of its present source (gfx/shaders/compile.py); with one of
              them in the place of d3d.exe's own compute shader, all three ways to make a pipeline take it, and
              none does with W3_OWN_SHADERS=0
  control     the bridge with a fault put in, d3d.exe must fail each time: a wrong place for a stack argument;
              a copy left out for good; a copy that does not reach the constants already bound;
              a swap chain with new buffers that the window does not hear of

Needs the native Mullion (docs/building.md), Homebrew's mingw-w64 and a logged-in display.
Usage: uv run tests/test_com.py [--mullion ~/w3-work/mullion-next] [--work ~/w3-work]
"""
from __future__ import annotations

import argparse
import os
import re
import shutil
import struct
import subprocess
import sys
import tempfile
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
sys.path[:0] = [str(ROOT / "recomp"), str(ROOT / "gfx/shaders")]
import compile as shaders  # noqa: E402  gfx/shaders/compile.py
from com import Headers, syntax_tree  # noqa: E402


def pipelines(text: str) -> list[str]:
    """What is wrong in the list of prepared pipelines, line by line (tools/pipelines.py has the format)."""
    shader, state = r"(?:-|[0-9a-f]{32})", r"(?: \d+:[0-9a-f]{1,8})*"
    forms = [rf"common{state}", r"c [0-9a-f]{16} [0-9a-f]{32}", rf"g [0-9a-f]{{16}} [0-9a-f]{{32}}(?: {shader}){{4}}{state}(?: [A-Za-z_]+(?: \d+){{6}})*"]
    lines = [x for x in text.splitlines() if not x.startswith("//")]
    wrong = [x for x in lines if not any(re.fullmatch(f'"{f}",', x) for f in forms) or any(int(w) >= 164 for w in re.findall(r" (\d+):", x))]
    return wrong + ([] if lines and lines[0].startswith('"common') else ["the first line is not the common state"])


def layouts(mullion: Path) -> bool:
    src = mullion / "src"
    include = [f"-I{src / d}" for d in ("include/native/windows", "include/native/mingw14", "include/native/directx", "src/d3d12")]
    h = Headers(syntax_tree(include))
    records = {r: [n for n, _ in f if n] for r, f in h.records.items()
               if r.startswith(("D3D", "DXGI")) and f and not any(t.startswith("WCHAR[") for _, t in f)}
    with tempfile.TemporaryDirectory() as tmp:
        t = Path(tmp)
        head = f'#include "{ROOT}/host/w3dx/d3d.hpp"\n#include <stddef.h>\n'
        ask = ['#include <cstdio>\n', head, "template <class X> void one(const char *);\nint main() {\n"]
        for r, fields in records.items():
            ask.append(f'  printf("static_assert(sizeof({r}) == %zu);\\n", sizeof({r}));\n')
            # a member of a named inner structure is not one of r, and a bit field has no offset
            ask += [f'  []<class X>(X *) {{ if constexpr (requires(X x) {{ &x.{f}; }}) printf("static_assert(offsetof({r}, {f}) == %zu);\\n", '
                    f'offsetof(X, {f})); }}(({r} *)0);\n' for f in fields]
        (t / "ask.cpp").write_text("".join(ask) + "}\n")
        subprocess.run(["clang++", "-std=c++20", "-w", *include, str(t / "ask.cpp"), "-o", str(t / "ask")], check=True)
        said = subprocess.run([str(t / "ask")], capture_output=True, text=True, check=True).stdout
        (t / "windows.cpp").write_text(head + said)
        (t / "cstdint").write_text("#include <stdint.h>\n")
        (t / "cstring").write_text("#include <string.h>\nnamespace std { using ::memcmp; }\n")
        gcc = shutil.which("x86_64-w64-mingw32-gcc")
        sysroot = subprocess.run([gcc, "-print-sysroot"], capture_output=True, text=True).stdout.strip()
        libc = next(p for p in (Path(sysroot) / "include", Path(sysroot) / "x86_64-w64-mingw32/include", Path(sysroot) / "mingw/include")
                    if (p / "string.h").exists())
        c = subprocess.run(["clang++", "--target=x86_64-pc-windows-msvc", "-std=c++20", "-w", "-ferror-limit=0", "-nostdinc++", "-nostdlibinc",
                            f"-I{t}", *include, "-isystem", str(libc), "-fsyntax-only", str(t / "windows.cpp")], capture_output=True, text=True)
    ok = c.returncode == 0 and len(records) > 250
    print(f"{'PASS' if ok else 'FAIL'} layouts: {len(records)} structures, {said.count('offsetof')} fields")
    if not ok:
        print("\n".join(x for x in c.stderr.splitlines() if "error" in x)[:3000])
    return ok


def build(root: Path, work: Path, mullion: Path, exe: Path) -> Path | None:
    survey = work / "survey/d3d"
    subprocess.run(["uv", "run", str(root / "tools/small_pe_survey.py"), str(exe), "--survey", str(survey), "--name", "d3d"],
                   check=True, capture_output=True)
    g = subprocess.run(["uv", "run", str(root / "recomp/generate.py"), str(exe), "--survey", str(survey), "--name", "d3d", "--work", str(work / "gen"),
                        "--sigs", str(ROOT / "tests/fixtures/d3d/d3d.sigs"), "--mullion", str(mullion)], capture_output=True, text=True)
    if g.returncode:
        print(g.stdout + g.stderr)
        return None
    return Path(g.stdout.split("start it with: ")[1].split()[0])


def shape(err: str) -> bool:
    """The client area of d3d.exe's window is 784x561. Of 500 rows of the game its picture gets 500 when it has the
    window's size, then 500 * (784 * 200 / 320) / 561 = 437, and 500 * (784 * 240 / 400) / 561 = 419."""
    rows = [int(x.split()[2]) for x in err.splitlines() if x.startswith("SHAPE resizeAspect ")]
    return len(rows) >= 2 and abs(rows[-2] - 437) <= 1 and abs(rows[-1] - 419) <= 1 and all(499 <= r <= 500 for r in rows[:-2])


def run(w3run: Path, exe: Path, **env: str) -> tuple[bool, str, str]:
    with tempfile.TemporaryDirectory() as d:  # the library writes its log to the current folder
        r = subprocess.run([str(w3run), "--timeout", "60", "--data-dir", d, str(exe)], capture_output=True, text=True, timeout=90,
                           stdin=subprocess.DEVNULL, cwd=d, errors="replace", env={**os.environ, "DYLD_INSERT_LIBRARIES": str(exe.parent / "shape.dylib"), **env})
    return r.returncode == 0 and r.stdout.endswith("all good\n") and "[RED]" not in r.stdout and shape(r.stderr), r.stdout, r.stderr


def square(text: str) -> tuple[int, int]:
    """Where d3d.exe found the square of its last frame, in half pixels from where it drew it, and of how many pixels.
    Drawn: 0 and 25600. Halfway to the frame before: -40, as it moves 40 pixels a frame."""
    m = re.search(r"^frames: square (-?\d+) from the drawn one, (\d+) pixels$", text, re.M)
    return (int(m[1]), int(m[2])) if m else (9999, 0)


def shown(err: str) -> tuple[int, list[float]]:
    """Of the window of the frames in between, the one whose picture is half as wide at first: how many pictures the
    screen was given, and the times between those that came on it, in ms."""
    lines = [x.split() for x in err.splitlines() if x.startswith("SHOWN ") and len(x.split()) == 4]
    layer = next((x[1] for x in lines if x[2] == "392"), "")
    times = sorted(float(x[3]) for x in lines if x[1] == layer and float(x[3]))
    return sum(x[1] == layer for x in lines), [b - a for a, b in zip(times, times[1:])]


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--mullion", type=Path, default=Path("~/w3-work/mullion-next"))
    ap.add_argument("--work", type=Path, default=Path("~/w3-work"))
    a = ap.parse_args()
    mullion, work = a.mullion.expanduser(), a.work.expanduser()
    good = layouts(mullion)
    text = (ROOT / "host/w3dx/pipelines.inc").read_text()
    wrong = pipelines(text)
    # a shader's digest one digit short has to be noticed
    good &= not wrong and len(pipelines(re.sub(r"([0-9a-f]{31})[0-9a-f]( )", r"\1\2", text, count=1))) == 1
    print(f"{'PASS' if good else 'FAIL'} the prepared pipelines: {text.count(chr(10)) - 2} in the list" + "".join(f"\n     {x}" for x in wrong[:5]))

    old = [x.name for x in shaders.sources() if x.with_suffix(".inc").read_text().splitlines()[0] != shaders.head(x)]
    print(f"{'FAIL' if old else 'PASS'} our shaders are compiled from their present sources" + "".join(f"\n     {x}: run gfx/shaders/compile.py" for x in old))
    good &= not old

    out = work / "bin/d3d-fixture"
    subprocess.run(["sh", str(ROOT / "tests/fixtures/d3d/build.sh"), str(out)], check=True)
    exe = out / "d3d.exe"
    subprocess.run(["clang", "-dynamiclib", "-fobjc-arc", "-framework", "AppKit", "-framework", "QuartzCore", "-framework", "Metal",
                    str(ROOT / "tests/fixtures/d3d/shape.m"), "-o", str(out / "shape.dylib")], check=True)
    w3run = build(ROOT, work, mullion, exe)
    if not w3run:
        return 1
    ok, text, err = run(w3run, exe)
    ok &= square(text) == (0, 25600)
    print(f"{'PASS' if ok else 'FAIL'} d3d.exe on Mullion: {sum(x.endswith(' OK') for x in text.splitlines())} checks" if ok else "FAIL d3d.exe\n" + text + err)
    print("".join(f"     {x}\n" for x in text.splitlines() if x.startswith("measured")), end="")
    good &= ok
    one = "kolejki kopiowania: jedna\n" in text
    print("PASS its copy queues are the main queue" if one else "FAIL its copy queues are not the main queue")
    good &= one

    ok, text, err = run(w3run, exe, W3_DIRECT_CONSTANTS="0", W3_COPY_ON_MAIN="0")
    ok &= "kolejki kopiowania: dwie\n" in text
    print("PASS d3d.exe with the copies of its constants and queues of its own" if ok else "FAIL d3d.exe with W3_DIRECT_CONSTANTS=0 W3_COPY_ON_MAIN=0\n" + text + err)
    print("".join(f"     {x}\n" for x in text.splitlines() if x.startswith("measured: SetGraphicsRootConst")), end="")
    good &= ok

    ok, text, err = run(w3run, exe, W3_FRAMEGEN="show")
    at, pixels = square(text)
    ok &= abs(at + 40) <= 4 and abs(pixels - 25600) < 1300
    print(f"PASS the frame between the last two: the square is {at / 2} pixels from the last" if ok else "FAIL d3d.exe with W3_FRAMEGEN=show\n" + text + err)
    good &= ok

    # half of the times is enough: the program changes its buffers on the way, and other tests may run beside it
    # both are shown: of twice 6 frames 5 have one before them, but for one that starts anew as at a cut, each picture for 25 ms (the built-in screen) or 30 (100 Hz)
    single = shown(run(w3run, exe, W3_FRAMEGEN="0")[2])[0]
    ok, text, err = run(w3run, exe, W3_FRAMEGEN="25")
    n, times = shown(err)
    even = sum(24 <= x <= 31 for x in times)
    ok &= square(text) == (0, 25600) and (single, n) == (12, 21) and even >= max(4, 0.5 * len(times))
    print(f"{'PASS' if ok else 'FAIL'} the frames between are shown too: {n} pictures, {single} without them, {even} of {len(times)} times even" + ("" if ok else f"\n     {times}\n" + text + err))
    good &= ok

    for name in ("pacer", "backlog", "sixty", "hdr"):
        with tempfile.TemporaryDirectory() as tmp:
            subprocess.run(["clang++", "-std=c++20", "-Wall", "-Werror", str(ROOT / f"tests/fixtures/{name}.cpp"), "-o", f"{tmp}/{name}"], check=True)
            r = subprocess.run([f"{tmp}/{name}"], capture_output=True, text=True)
        print(r.stdout, end="")
        good &= r.returncode == 0

    line = '        return f"G({GPR[k]})" if k < 4 else f"P64(c->sp + {0x28 + 8 * (k - 4):#x})"'
    faults = [("stack arguments one slot off", "recomp/com.py", line, line.replace("{0x28 + 8 * (k - 4):#x}", "{0x28 + 8 * (k - 4) + (8 if k > 5 else 0):#x}")),
              ("a held copy never made", "host/w3dx/constants.cpp", "    l->CopyBufferRegion(to, 0, h->from, h->at, RING_BYTES);\n", ""),
              ("bound constants not moved by a copy", "host/w3dx/constants.cpp", "return ring_bind(l, r, h->ring, h->va);", "return;"),
              ("new buffers not told to the window", "recomp/com.py", 'name.startswith("ResizeBuffers")', "False")]
    # not a fault: our shader for d3d.exe's own, named by the digest in its container
    words = [int(x, 16) for x in (ROOT / "tests/fixtures/d3d/copy.inc").read_text().split("\n", 1)[1].replace(",", " ").split()[1:5]]
    game = re.search(r'\{"([0-9a-f]{32})", ', (ROOT / "host/w3dx/shaders.cpp").read_text())[1]
    faults.append(("", "host/w3dx/shaders.cpp", f'{{"{game}", ', f'{{"{struct.pack("<4I", *words).hex()}", '))
    with tempfile.TemporaryDirectory() as tmp:
        def broken(n: int) -> Path | None:
            _, file, old, new = faults[n]
            copy = Path(tmp) / str(n)
            for d in ("recomp", "runtime", "host", "tools"):
                shutil.copytree(ROOT / d, copy / d, ignore=shutil.ignore_patterns("__pycache__", ".venv"))
            source = (copy / file).read_text()
            assert source.count(old) == 1, f"the line of the fault is gone from {file}"
            (copy / file).write_text(source.replace(old, new))
            return build(copy, copy / "work", mullion, exe)

        with ThreadPoolExecutor(len(faults)) as pool:
            built = list(pool.map(broken, range(len(faults))))
        *built, swapped = built
        if swapped:
            _, text, err = run(swapped, exe)
            red = [x for x in text.splitlines() if "WRONG" in x]
            ok = len(red) == 3 and all(x.startswith(("shader: plain", "shader: pipeline")) for x in red) and "our shader instead" in err
            ok &= run(swapped, exe, W3_OWN_SHADERS="0")[0]
        else:
            ok = False
        print("PASS our shader in the place of the program's, and off with W3_OWN_SHADERS=0" if ok else "FAIL our shader in the place of the program's\n" + (text + err if swapped else ""))
        good &= ok
        for (what, *_), bad in zip(faults, built):
            caught = bad is not None and not run(bad, exe)[0]  # it has to build: else it shows nothing
            print(f"{'PASS' if caught else 'FAIL'} negative control: {what}: {'noticed' if caught else 'not noticed'}")
            good &= caught
    print("ALL PASS" if good else "FAILED")
    return 0 if good else 1


if __name__ == "__main__":
    sys.exit(main())
