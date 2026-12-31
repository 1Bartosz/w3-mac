#!/usr/bin/env python3
# /// script
# requires-python = ">=3.11"
# dependencies = ["pefile"]
# ///
"""The port as a macOS application that depends on nothing in the folders it was built in.

Usage: uv run tools/app.py <folder of recomp/generate.py, with w3run-proto> --mullion <the --mullion of generate.py>
                           --out "Witcher 3.app" [--game <installed game, for its icon>] [--id local.w3.witcher3]

Inside are the program, the recompiled game code, our graphics and Mullion; the game itself stays outside, and the first
start asks for its folder (host/w3win/app.m). The application holds code made from the user's exe: it is for the user's
own Macs, never for publishing. It is signed ad hoc: on another Mac macOS asks before it opens it.

Checks, each ends the build: every library is inside or of the system, no path of this Mac is left in a load command,
nothing needs a newer macOS than recomp/build.py says, no instruction that an M1 does not have."""

import argparse
import concurrent.futures as cf
import datetime
import plistlib
import re
import shutil
import struct
import subprocess
import sys
import tempfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent / "recomp"))
from build import MACOS, NEEDS  # noqa: E402

SYSTEM = ("/usr/lib/", "/System/Library/")
GAME = "libw3game-proto.dylib"
LIBRARIES = ("d3d12/d3d12core.dylib", "dxgi/dxgi.dylib", "nativemetal/winemetal.dylib", "win32/w3win32.dylib")


def run(*cmd) -> str:
    return subprocess.run([str(c) for c in cmd], capture_output=True, text=True, check=True).stdout


def number(version: str) -> tuple[int, ...]:
    return tuple(int(x) for x in version.split("."))


def rpaths(binary: Path) -> list[str]:
    return re.findall(r"cmd LC_RPATH\n.*\n\s+path (.*) \(offset", run("otool", "-l", binary))


def foreign(disassembly: str) -> list[str]:
    """Lines of llvm-objdump that are no instruction of the processor asked for. A jump table in the code is a row of
    small numbers: the negative ones look the same, and no instruction starts with 0xffff."""
    return [x for x in disassembly.splitlines() if "<unknown>" in x and not re.search(r":\s+ffff[0-9a-f]{4}\s", x)]


def unnamed(binary: Path) -> None:
    """The home folder of this Mac out of the texts in a binary (Metal keeps the path of each shader), at the same length."""
    home, data = str(Path.home()).encode(), binary.read_bytes()
    if home in data:
        binary.write_bytes(data.replace(home, b"/build".ljust(len(home), b"_")[:len(home)]))


def problems(binary: Path, inside: set[str], macos: str) -> list[str]:
    load = run("otool", "-l", binary)
    out = [f"needs {x}" for x in re.findall(r"^\t(\S+) \(compat", run("otool", "-L", binary), re.M)
           if not x.startswith(SYSTEM) and not (x.startswith("@rpath/") and x[7:] in inside)]
    out += [f"runs only from {x}" for x in re.findall(r"^\s+(?:path|name) (/\S+)", load, re.M) if not x.startswith(SYSTEM)]
    out += [f"asks for macOS {x}" for x in re.findall(r"^\s+minos (\S+)", load, re.M) if number(x) > number(macos)]
    r = subprocess.Popen(["xcrun", "llvm-objdump", "-d", "--mcpu=apple-m1", str(binary)], stdout=subprocess.PIPE, text=True)
    lines = [x for x in r.stdout if "<unknown>" in x]  # the whole text of the game's code is gigabytes
    if r.wait():
        out.append("cannot be disassembled")
    return out + [f"not for an M1: {x.strip()}" for x in foreign("".join(lines))[:5]]


def exe_icon(exe: Path) -> bytes | None:
    """The largest icon of a Windows program, as an .ico file of one picture."""
    import pefile
    with pefile.PE(exe, fast_load=True) as pe:
        pe.parse_data_directories([pefile.DIRECTORY_ENTRY["IMAGE_DIRECTORY_ENTRY_RESOURCE"]])
        best = None
        for kind in pe.DIRECTORY_ENTRY_RESOURCE.entries if hasattr(pe, "DIRECTORY_ENTRY_RESOURCE") else ():
            for name in kind.directory.entries if kind.id == pefile.RESOURCE_TYPE["RT_ICON"] else ():
                at = name.directory.entries[0].data.struct
                if best is None or at.Size > best.Size:
                    best = at
        if best is None:
            return None
        picture = pe.get_data(best.OffsetToData, best.Size)
    if picture.startswith(b"\x89PNG"):
        width, height = struct.unpack_from(">II", picture, 16)
    else:
        width, height = struct.unpack_from("<II", picture, 4)
        height //= 2  # the picture and its mask
    return struct.pack("<HHHBBBBHHII", 0, 1, 1, width & 255, height & 255, 0, 0, 1, 32, len(picture), 22) + picture


def icon(game: Path, resources: Path) -> bool:
    """The game's own icon for the application: GOG's file, or the one in witcher3.exe. False: there is none."""
    found = sorted(game.glob("goggame-*.ico"), key=lambda p: p.stat().st_size)
    with tempfile.TemporaryDirectory(suffix=".iconset") as d, tempfile.TemporaryDirectory() as own:
        if not found:
            data = exe_icon(game / "bin/x64_dx12/witcher3.exe")
            if not data:
                return False
            found = [Path(own) / "game.ico"]
            found[0].write_bytes(data)
        for size in (16, 32, 128, 256):
            for scale in (1, 2):
                run("sips", "-s", "format", "png", "-z", size * scale, size * scale, found[-1], "--out",
                    Path(d) / f"icon_{size}x{size}{'@2x' if scale == 2 else ''}.png")
        run("iconutil", "-c", "icns", d, "-o", resources / "icon.icns")
    return True


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("port", type=Path)
    ap.add_argument("--mullion", type=Path, required=True)
    ap.add_argument("--out", type=Path, required=True)
    ap.add_argument("--game", type=Path)
    ap.add_argument("--id", default="local.w3.witcher3")
    ap.add_argument("--empty", action="store_true", help="without the code made from the exe: installer/install.py puts it in on the user's Mac")
    a = ap.parse_args()
    port, mullion, out = a.port.expanduser().resolve(), a.mullion.expanduser().resolve(), a.out.expanduser().absolute()
    if out.suffix != ".app":
        ap.error("--out must end in .app")
    old = out / "Contents/Info.plist"
    if out.exists() and not (old.exists() and "W3ExeSHA256" in plistlib.loads(old.read_bytes())):
        ap.error(f"{out} is there and is not an application of this tool")
    if not re.fullmatch(r"[0-9a-f]{64}", port.name):
        ap.error("the folder of generate.py has the SHA-256 of the exe for its name")

    macos = MACOS.split("=")[1]
    out.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=out.parent, prefix=".app") as d:  # the old one stays until the new one is good
        new = Path(d) / out.name
        c = new / "Contents"
        for x in ("MacOS", "Frameworks", "Resources"):
            (c / x).mkdir(parents=True)
        program = c / "MacOS/witcher3"
        shutil.copy2(port / "w3run-proto", program)
        sources = [*([] if a.empty else [port / GAME]), port / "libw3gfx-proto.dylib", *(mullion / "build/src" / x for x in LIBRARIES)]
        libraries = [Path(shutil.copy2(s, c / "Frameworks" / s.name)) for s in sources]
        for f in (program, *libraries):  # the list of object files: paths of this Mac
            run("strip", "-S", f)
            unnamed(f)
        for f, to in ((program, "@executable_path/../Frameworks"), *((x, "@loader_path") for x in libraries)):
            run("install_name_tool", *(y for x in rpaths(f) for y in ("-delete_rpath", x)), "-add_rpath", to, f)
        for x in sorted((mullion / "src").glob("LICENSE*")) + sorted((mullion / "src").glob("COPYING*")):
            shutil.copy2(x, c / "Resources" / f"Mullion-{x.name}")
        for x in sorted((mullion / "src/docs/licenses").glob("*.txt")):
            shutil.copy2(x, c / "Resources" / f"Mullion-{x.name}")
        today = datetime.date.today()
        info = {
            "CFBundleName": out.stem, "CFBundleDisplayName": out.stem, "CFBundleIdentifier": a.id, "CFBundleExecutable": program.name,
            "CFBundlePackageType": "APPL", "CFBundleInfoDictionaryVersion": "6.0", "CFBundleShortVersionString": "5.02",
            "CFBundleVersion": f"{today.year}.{today.month}.{today.day}", "CFBundleDevelopmentRegion": "en",
            "CFBundleLocalizations": ["en", "pl"], "LSMinimumSystemVersion": NEEDS, "NSHighResolutionCapable": True,
            "LSApplicationCategoryType": "public.app-category.role-playing-games", "LSSupportsGameMode": True, "GCSupportsGameMode": True,
            "GCSupportsControllerUserInteraction": True, "GCSupportedGameControllers": [{"ProfileName": "ExtendedGamepad"}],
            "W3ExeSHA256": port.name,
        }
        if a.game and icon(a.game.expanduser(), c / "Resources"):
            info["CFBundleIconFile"] = "icon"
        (c / "Info.plist").write_bytes(plistlib.dumps(info))
        names = {GAME, *(x.name for x in libraries)}
        with cf.ThreadPoolExecutor() as pool:
            wrong = [(f.name, w) for f, ws in zip([program, *libraries], pool.map(lambda f: problems(f, names, macos), [program, *libraries])) for w in ws]
        for f, w in wrong:
            print(f"[RED] {f}: {w}")
        if wrong:
            return 1
        for f in (*libraries, new):
            run("codesign", "--force", "--sign", "-", f)
        run("codesign", "--verify", "--deep", "--strict", new)
        if out.exists():
            shutil.rmtree(out)
        new.rename(out)
    size = sum(f.stat().st_size for f in out.rglob("*") if f.is_file())
    print(f"{out}: {size / 1e6:.0f} MB, macOS {NEEDS} and newer, any Mac with Apple silicon by its instructions")
    return 0


if __name__ == "__main__":
    sys.exit(main())
