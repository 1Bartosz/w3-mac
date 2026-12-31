#!/usr/bin/env python3
"""The installer: an application that makes the port on the user's Mac from the user's own copy of the game.

Usage: uv run tools/installer.py <folder of recomp/generate.py, with w3run-proto> --mullion <the --mullion of generate.py>
         --llvm <LLVM with clang and lld> --python <python-build-standalone> --survey <folder> --out "Witcher 3 Installer.app"

Nothing in it comes from the game's files. The port's own parts are ready: the runtime and the host, compiled; our
graphics and Mullion; the application without the game's code (tools/app.py --empty). What depends on the exe is made on
the user's Mac: recomp/generate.py lifts it to C, the clang inside compiles that and lld links it, with our few headers
(installer/include) and text stubs of the system's libraries in place of Apple's SDK. So the user needs no Xcode, no
Homebrew and no Python. The survey (addresses of functions and jump tables) goes in, because Ghidra made it.

The runtime is compiled here with the same clang: preserve_none, the calling convention of the recompiled code, may
differ between compilers."""
# /// script
# requires-python = ">=3.11"
# dependencies = ["capstone>=5", "pefile"]
# ///

import argparse
import concurrent.futures as cf
import os
import plistlib
import re
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
sys.path[:0] = [str(ROOT / "recomp"), str(ROOT / "tools")]
import app  # noqa: E402
import generate  # noqa: E402
import stubs  # noqa: E402
from build import MACOS, NEEDS, ORDERS, OWN_CFLAGS, frameworks, language, order_flags  # noqa: E402

NAMES = ("w3-pc-5.02", "w3-physx-5.02")  # surveys: the exe, PhysX3Common_x64.dll
NOT_IN_PYTHON = ("test", "idlelib", "tkinter", "turtledemo", "ensurepip", "lib2to3", "config-*", "site-packages")
MACHO = (b"\xcf\xfa\xed\xfe", b"\xca\xfe\xba\xbe")


def run(*cmd, warnings: bool = False, **k) -> str:
    r = subprocess.run([str(c) for c in cmd], capture_output=True, text=True, **k)
    if warnings:
        print(r.stderr, end="")
    if r.returncode:
        sys.exit(f"[RED] {' '.join(map(str, cmd))[:300]}\n{r.stderr[-3000:]}")
    return r.stdout


def binaries(folder: Path) -> list[Path]:
    return [f for f in sorted(folder.rglob("*")) if f.is_file() and not f.is_symlink() and f.open("rb").read(4) in MACHO]


def compiler(llvm: Path, to: Path) -> None:
    """clang, lld and the libraries that they load, which find each other in <to>/lib."""
    (to / "bin").mkdir(parents=True)
    (to / "lib").mkdir()
    todo = []
    for name, places in (("clang", ("bin/clang",)), ("ld64.lld", ("bin/ld64.lld", "bin/lld"))):
        found = next((llvm / p for p in places if (llvm / p).exists()), None)
        if not found:
            sys.exit(f"[RED] no {name} in {llvm}")
        shutil.copy2(found.resolve(), to / "bin" / name)
        todo.append((to / "bin" / name, found.resolve()))
    while todo:
        f, was = todo.pop()
        for x in re.findall(r"^\t(\S+) \(compat", run("otool", "-L", f), re.M)[1 if f.suffix == ".dylib" else 0:]:
            if x.startswith(app.SYSTEM):
                continue
            tries = [Path(x)] if x.startswith("/") else [Path(str(r).replace("@loader_path", str(was.parent)).replace("@executable_path", str(was.parent))) / Path(x).name
                                                         for r in (*app.rpaths(was), "@loader_path")]
            real = next((t for t in tries if t.exists()), None)
            if not real:
                sys.exit(f"[RED] {f.name} needs {x}, which is not there")
            new = to / "lib" / Path(x).name
            if not new.exists():
                shutil.copy2(real.resolve(), new)
                new.chmod(0o755)
                todo.append((new, real.resolve()))
            run("install_name_tool", "-change", x, f"@rpath/{new.name}", f)
        for r in app.rpaths(f):
            run("install_name_tool", "-delete_rpath", r, f)
        run("install_name_tool", "-add_rpath", "@loader_path/../lib", f)
        if f.suffix == ".dylib":
            run("install_name_tool", "-id", f"@rpath/{f.name}", f)
        run("codesign", "--force", "--sign", "-", f)
    headers = max(llvm.glob("lib/clang/*/include"))  # stdint.h, stddef.h, arm_neon.h
    kept = to / "lib/clang" / headers.parent.name / "include"
    kept.mkdir(parents=True)
    for h in ("stdint.h", "stddef.h", "arm_neon.h", "arm_bf16.h", "arm_vector_types.h", *(x.name for x in headers.glob("__stddef*.h"))):
        if (headers / h).exists():
            shutil.copy2(headers / h, kept / h)
    if not (llvm / "LICENSE.TXT").exists():
        sys.exit(f"[RED] no LICENSE.TXT in {llvm}: it goes with the compiler")
    shutil.copy2(llvm / "LICENSE.TXT", to / "LICENSE.TXT")


def port_objects(toolchain: Path, llvm: Path, port: Path, scratch: Path) -> None:
    """The runtime and the host, compiled with the toolchain's clang and the SDK of this Mac, and the stubs to link them."""
    (toolchain / "host").mkdir()
    sdk = run("xcrun", "--show-sdk-path").strip()
    flags = [*OWN_CFLAGS, *order_flags(ORDERS[0], args=True), "--no-default-config", "-resource-dir", str(max(llvm.glob("lib/clang/*"))), "-isysroot", sdk, f"-I{ROOT / 'runtime'}"]

    def one(i_src) -> None:
        i, src = i_src
        run(toolchain / "bin/clang", *flags, *language(src, "-fno-objc-msgsend-selector-stubs", "-fno-objc-msgsend-class-selector-stubs"),
            "-c", src, "-o", toolchain / "host" / f"{i:02}-{src.stem}.o", warnings=True)
    with cf.ThreadPoolExecutor() as pool:
        list(pool.map(one, enumerate(generate.own_sources())))
    # what the host takes from macOS: from a library of the whole port, linked here against the SDK
    names = [x for x in (port / "objects-proto.txt").read_text().split()]
    game = names[:len(names) - len(generate.own_sources())]  # the exe's own; only this Mac sees them
    listed = scratch / "objects.txt"
    listed.write_text("\n".join([*game, *map(str, sorted((toolchain / "host").glob("*.o")))]))
    whole = scratch / "libw3game-proto.dylib"
    generate.link_lld(toolchain, listed, whole, [], "-syslibroot", sdk, "-lSystem", "-lobjc", *frameworks("Foundation", "CoreFoundation", "CoreGraphics"))
    # -undefined dynamic_lookup lets every missing name through, and only the start of the game would show it: ours are
    # the host functions that nothing implements (weak, 0) or that our graphics has
    missing = [m[1] for x in run("nm", "-m", "-u", whole).splitlines() if (m := re.search(r"external (\S+) \(dynamically looked up\)", x))]
    if bad := [x for x in missing if not x.startswith("_w3_")]:
        sys.exit(f"[RED] nothing has {', '.join(bad[:10])}")
    print(f"{stubs.write(whole, toolchain / 'stubs')} names of macOS")


def python(source: Path, to: Path) -> None:
    """The interpreter and its library without what the recompiler never imports, and the two packages it needs."""
    version = next(source.glob("lib/python3.*")).name
    (to / "bin").mkdir(parents=True)
    shutil.copy2(source / "bin" / version, to / "bin/python3")
    shutil.copytree(source / "lib" / version, to / "lib" / version, ignore=shutil.ignore_patterns(*NOT_IN_PYTHON, "__pycache__", "*tkinter*", "*.a"))
    for x in (to / "lib" / version).glob("_sysconfigdata*.py"):  # capstone reads it; it names the folder on this Mac
        x.write_text(x.read_text().replace(str(source), "/python"))
    for x in source.glob("lib/libpython3*.dylib"):
        run("install_name_tool", "-id", f"@rpath/{x.name}", shutil.copy2(x, to / "lib" / x.name))
    site = to / "lib" / version / "site-packages"
    site.mkdir()
    import capstone  # noqa: PLC0415
    import pefile  # noqa: PLC0415
    here = Path(pefile.__file__).parent
    shutil.copytree(Path(capstone.__file__).parent, site / "capstone", ignore=shutil.ignore_patterns("__pycache__", "include", "*.a"))
    shutil.copytree(here / "ordlookup", site / "ordlookup", ignore=shutil.ignore_patterns("__pycache__"))
    for x in (here / "pefile.py", *here.glob("pefile-*.dist-info"), *here.glob("capstone-*.dist-info")):
        (shutil.copytree if x.is_dir() else shutil.copy2)(x, site / x.name)
    for f in binaries(to):
        run("codesign", "--force", "--sign", "-", f)
    run(to / "bin/python3", "-I", "-B", "-c", "import capstone, pefile, concurrent.futures, multiprocessing, tomllib, plistlib")


def recompiler(to: Path, survey: Path, sha: list[str]) -> None:
    """generate.py and what it reads, in the folders of the repository."""
    for x in ("recomp", "recomp/overrides", "tools", "runtime", "host/sigs", "survey"):
        (to / x).mkdir(parents=True, exist_ok=True)
    for x in (ROOT / "recomp").glob("*.py"):
        shutil.copy2(x, to / "recomp" / x.name)
    for x in ("tools/app.py", "tools/pe.py", "runtime/ctx.h", "runtime/w3rt.h", "host/win32.sigs", "installer/install.py", "installer/unpack.py"):
        shutil.copy2(ROOT / x, to / x.removeprefix("installer/"))
    for s in sha:
        for x in (f"recomp/overrides/{s}.toml", f"host/sigs/{s}.sigs"):
            if (ROOT / x).exists():
                shutil.copy2(ROOT / x, to / x)
    for n in NAMES:
        for k in ("bodies", "entries", "jump-tables"):
            shutil.copy2(survey / f"{n}.{k}.tsv", to / "survey")


def icon(to: Path, scratch: Path) -> None:
    pictures = scratch / "icon.iconset"
    pictures.mkdir()
    run("clang", "-fobjc-arc", ROOT / "installer/icon.m", "-framework", "AppKit", "-o", scratch / "icon")
    run(scratch / "icon", pictures)
    run("iconutil", "-c", "icns", pictures, "-o", to)


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("port", type=Path)
    for x in ("mullion", "llvm", "python", "survey", "out"):
        ap.add_argument(f"--{x}", type=Path, required=True)
    ap.add_argument("--dll", required=True, help="SHA-256 of the user's PhysX3Common_x64.dll")
    ap.add_argument("--dmg", action="store_true", help="also a disk image next to it, to hand over")
    a = ap.parse_args()
    port, out = a.port.expanduser().resolve(), a.out.expanduser().absolute()
    old = out / "Contents/Info.plist"
    if out.suffix != ".app" or out.exists() and not (old.exists() and "W3Installer" in plistlib.loads(old.read_bytes())):
        ap.error("--out must end in .app, and what is there must be an installer of this tool")
    macos = MACOS.split("=")[1]
    commit = run("git", "-C", a.mullion.expanduser() / "src", "rev-parse", "HEAD").strip()
    if commit not in (ROOT / "installer/NOTICES.md").read_text():
        ap.error(f"installer/NOTICES.md names another source of Mullion than {commit}, the one of --mullion")
    out.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=out.parent, prefix=".installer") as d:
        new = Path(d) / out.name
        c, res = new / "Contents", new / "Contents/Resources"
        (c / "MacOS").mkdir(parents=True)
        compiler(a.llvm.expanduser().resolve(), res / "toolchain")
        shutil.copytree(ROOT / "installer/include", res / "toolchain/include")
        port_objects(res / "toolchain", a.llvm.expanduser().resolve(), port, Path(d))
        python(a.python.expanduser().resolve(), res / "python")
        recompiler(res / "port", a.survey.expanduser(), [port.name, a.dll])
        run(sys.executable, ROOT / "tools/app.py", port, "--mullion", a.mullion, "--out", res / "Witcher 3.app", "--empty")
        run("clang", MACOS, "-O2", "-fobjc-arc", ROOT / "installer/main.m", "-framework", "AppKit", "-framework", "Metal", "-o", c / "MacOS/installer")
        icon(res / "icon.icns", Path(d))
        (c / "Info.plist").write_bytes(plistlib.dumps({
            "CFBundleName": out.stem, "CFBundleIdentifier": "local.w3.installer", "CFBundleExecutable": "installer", "CFBundleIconFile": "icon", "CFBundlePackageType": "APPL",
            "CFBundleInfoDictionaryVersion": "6.0", "CFBundleShortVersionString": "5.02", "CFBundleVersion": "1", "CFBundleDevelopmentRegion": "en",
            "CFBundleLocalizations": ["en", "pl"], "LSMinimumSystemVersion": NEEDS, "NSHighResolutionCapable": True, "W3Installer": True,
            "W3ExeSHA256": port.name, "W3DllSHA256": a.dll}))
        shutil.copy2(ROOT / "installer/NOTICES.md", res / "NOTICES.md")
        found = binaries(new)
        home = str(Path.home()).encode()
        if named := [f.relative_to(new) for f in new.rglob("*") if f.is_file() and home in f.read_bytes()]:
            sys.exit(f"[RED] the home folder of this Mac is in {', '.join(map(str, named))}")
        wrong = [f"{f.relative_to(new)} asks for macOS {x}" for f in found for x in re.findall(r"^\s+minos (\S+)", run("otool", "-l", f), re.M)
                 if app.number(x) > app.number(macos)]
        print("\n".join(f"[RED] {w}" for w in wrong))
        if wrong and not os.environ.get("W3_ANY_MACOS"):
            return 1
        for f in found:
            if f != c / "MacOS/installer" and ".app/Contents" not in str(f.relative_to(new / "Contents")):
                run("codesign", "--force", "--sign", "-", f)
        run("codesign", "--force", "--sign", "-", new)
        run("codesign", "--verify", "--strict", new)
        if out.exists():
            shutil.rmtree(out)
        new.rename(out)
    print(f"{out}: {sum(f.stat().st_size for f in out.rglob('*') if f.is_file() and not f.is_symlink()) / 1e6:.0f} MB")
    if a.dmg:
        image = out.with_suffix(".dmg")
        run("hdiutil", "create", "-ov", "-format", "ULMO", "-volname", out.stem, "-srcfolder", out, image)
        print(f"{image}: {image.stat().st_size / 1e6:.0f} MB")
    return 0


if __name__ == "__main__":
    sys.exit(main())
