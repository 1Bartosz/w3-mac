"""The work of the installer on the user's Mac (tools/installer.py puts it there; installer/main.m shows it).

  python3 install.py --game <folder of the game> --out <Witcher 3.app> --exe <SHA-256> --dll <SHA-256>
  python3 install.py --game <setup_….exe from GOG> --to <folder to unpack it to> --language <pl-PL, …, all> --out … --exe … --dll …

Lines for the window: "@<part of the whole, 0 to 1> <text>", and "!<text>" for what went wrong; the rest is the log."""
import argparse
import hashlib
import os
import plistlib
import re
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

HERE = Path(__file__).resolve().parent
RESOURCES = HERE.parent
WORK = Path.home() / "Library/Caches/local.w3.installer"
FREE = 4e9  # bytes: the C, the objects and the application
POLISH = os.environ.get("W3_LANG", "").startswith("pl")
UNPACKING = 0.6  # its part of the whole
MARK = ".unpacking"  # in the folder of the game until every file is there
sys.path[:0] = [str(HERE / "tools"), str(HERE)]
import app  # noqa: E402
import unpack  # noqa: E402


def say(en: str, pl: str) -> str:
    return pl if POLISH else en


class Wrong(Exception):
    pass


before = 0.0  # what of the whole is behind us when the building starts


def step(part: float, text: str) -> None:
    print(f"@{before + (1 - before) * part:.3f} {text}", flush=True)


def versions(game: Path, sha: dict[str, str]) -> None:
    for name, want in sha.items():
        f = game / "bin/x64_dx12" / name
        if not f.is_file():
            raise Wrong(say(f"There is no bin/x64_dx12/{name} in this folder.", f"W tym folderze nie ma pliku bin/x64_dx12/{name}."))
        if hashlib.sha256(f.read_bytes()).hexdigest() != want:
            raise Wrong(say(f"{name} is from another version of the game. The port needs 5.02 from GOG.",
                            f"{name} pochodzi z innej wersji gry. Port wymaga wersji 5.02 z GOG."))


def volume(p: Path) -> Path:
    """The nearest folder that is there: for the space and the disk that <p> will be on."""
    while not p.exists():
        p = p.parent
    return p


def space(need: dict[Path, float]) -> None:
    """Enough of it for each folder; those on one disk need it together."""
    disks: dict[int, list] = {}
    for p, size in need.items():
        disks.setdefault(volume(p).stat().st_dev, [volume(p), 0.0])[1] += size
    for p, size in disks.values():
        if (free := shutil.disk_usage(p).free) < size:
            raise Wrong(say(f"There is not enough free space for {p}: {size / 1e9:.0f} GB are needed, {free / 1e9:.0f} GB are free.",
                            f"Za mało miejsca na dysku z {p}: potrzeba {size / 1e9:.0f} GB, wolne jest {free / 1e9:.0f} GB."))


def place(out: Path) -> None:
    info = out / "Contents/Info.plist"
    if out.exists() and not (info.exists() and "W3ExeSHA256" in plistlib.loads(info.read_bytes())):
        raise Wrong(say(f"{out} is there already and is not this port.", f"{out} już istnieje i nie jest tym portem."))


BAD = {"not a setup": ("{} is not an offline installer from GOG.", "{} nie jest instalatorem offline z GOG."),
       "another format": ("{} is of a kind that this installer cannot unpack. Install the game on Windows and choose its folder.",
                          "{} ma format, którego ten instalator nie rozpakuje. Zainstaluj grę w Windows i wskaż jej folder."),
       "not the game": ("There are no files of the game in this installer from GOG.", "W tym instalatorze z GOG nie ma plików gry."),
       "missing": ("Files are missing beside the setup: {}. Download them from GOG to the same folder.",
                   "Obok instalatora brakuje plików: {}. Pobierz je z GOG do tego samego folderu."),
       "incomplete": ("{} was not downloaded whole. Download it again.", "Plik {} nie pobrał się w całości. Pobierz go ponownie."),
       "damaged": ("{} is damaged. Download it again.", "Plik {} jest uszkodzony. Pobierz go ponownie.")}


def unpacked(setup: Path, to: Path, language: str, sha: dict[str, str]) -> None:
    """The game from GOG's offline installer in <to>. The version is checked first, with the two files that show it."""
    files = unpack.chosen(unpack.contents(setup), language)
    need = unpack.missing_size(files, to)
    if to.exists() and (not to.is_dir() or any(to.iterdir()) and not (to / MARK).exists()) and need:
        raise Wrong(say(f"{to} is there already. Choose another place, or this folder itself if the game is in it.",
                        f"{to} już istnieje. Wybierz inne miejsce albo wskaż ten folder, jeśli jest w nim gra."))
    space({to: need, Path.home(): FREE})
    if not need:
        return
    unpack.Slices(setup, files).close()  # every .bin is there, and whole
    with tempfile.TemporaryDirectory(prefix="w3-version") as d:
        unpack.unpack(setup, [f for f in files if f.name in {f"bin/x64_dx12/{x}" for x in sha}], Path(d))
        versions(Path(d), sha)
    to.mkdir(parents=True, exist_ok=True)
    (to / MARK).touch()
    shown = -1

    def progress(done: int, size: int) -> None:
        nonlocal shown
        if (now := done * 500 // size) > shown:
            shown = now
            step(done / size * UNPACKING, say(f"Unpacking the game: {done / 1e9:.1f} of {size / 1e9:.1f} GB", f"Rozpakowywanie gry: {done / 1e9:.1f} z {size / 1e9:.1f} GB"))
    unpack.unpack(setup, files, to, progress)
    (to / MARK).unlink()


def jobs() -> int:
    """One for each processor, but no more than the memory holds: a worker takes up to about 1 GB."""
    return max(1, min(os.cpu_count() or 1, int(os.sysconf("SC_PAGE_SIZE") * os.sysconf("SC_PHYS_PAGES") / 1e9) - 2))


def build(game: Path, exe: str) -> Path:
    folder = game / "bin/x64_dx12"
    cmd = [sys.executable, "-I", "-B", "-u", HERE / "recomp/generate.py", folder / "witcher3.exe", "--survey", HERE / "survey", "--name", "w3-pc-5.02",
           "--module", f"{folder / 'PhysX3Common_x64.dll'}=w3-physx-5.02", "--work", WORK, "--toolchain", RESOURCES / "toolchain", "--jobs", jobs()]
    p = subprocess.Popen([str(c) for c in cmd], stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
    compiling = say("Compiling the game's code", "Kompilowanie kodu gry")
    for line in p.stdout:
        if m := re.match(r"compiled (\d+) of (\d+)", line):
            step(0.2 + 0.75 * int(m[1]) / int(m[2]), f"{compiling}: {m[1]} / {m[2]}")
        else:
            print(line, end="", flush=True)
            if re.match(r"[\d,]+ functions", line):
                step(0.2, compiling)
    lib = WORK / exe / app.GAME
    if p.wait() or not lib.exists():
        raise Wrong(say("The game's code could not be built. The log says why.", "Nie udało się zbudować kodu gry. Przyczyna jest w logu."))
    return lib


def finish(lib: Path, game: Path, out: Path) -> None:
    out.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=out.parent, prefix=".w3") as d:
        new = Path(d) / out.name
        shutil.copytree(RESOURCES / "Witcher 3.app", new, symlinks=True)
        code = Path(shutil.copy2(lib, new / "Contents/Frameworks" / lib.name))
        try:
            if app.icon(game, new / "Contents/Resources"):
                f = new / "Contents/Info.plist"
                f.write_bytes(plistlib.dumps(plistlib.loads(f.read_bytes()) | {"CFBundleIconFile": "icon"}))
        except Exception as e:  # whatever is wrong with it, it is only a picture
            print("no icon:", e)
        for x in (code, new):
            app.run("codesign", "--force", "--sign", "-", x)
        app.run("codesign", "--verify", "--deep", "--strict", new)
        if out.exists():
            shutil.rmtree(out)
        new.rename(out)
    app.run("defaults", "write", plistlib.loads((out / "Contents/Info.plist").read_bytes())["CFBundleIdentifier"], "game", "-string", game)  # without -string a ( or [ in the path is syntax


def main() -> int:
    ap = argparse.ArgumentParser()
    for x in ("game", "out"):
        ap.add_argument(f"--{x}", type=Path, required=True)
    ap.add_argument("--to", type=Path)
    ap.add_argument("--language", default="en-US")
    for x in ("exe", "dll"):
        ap.add_argument(f"--{x}", required=True)
    a = ap.parse_args()
    if os.getpgrp() != os.getpid():
        os.setpgid(0, 0)  # the window ends the whole group: the compilers too
    game, out, sha = a.game.resolve(), a.out.absolute(), {"witcher3.exe": a.exe, "PhysX3Common_x64.dll": a.dll}
    global before
    try:
        step(0, say("Checking the game's files", "Sprawdzanie plików gry"))
        place(out)
        if game.is_file():
            if not a.to:
                ap.error("--to: where to unpack the game")
            setup, game = game, a.to.absolute()
            unpacked(setup, game, a.language, sha)
            before = UNPACKING
        space({Path.home(): FREE})
        versions(game, sha)
        step(0.02, say("Translating the game's code", "Tłumaczenie kodu gry"))
        lib = build(game, a.exe)
        step(0.96, say("Putting the application together", "Składanie aplikacji"))
        finish(lib, game, out)
    except Wrong as e:
        print(f"!{e}", flush=True)
        return 1
    except unpack.Bad as e:
        print(f"{e}\n!{say(*BAD[e.kind]).format(e.name or a.game.name)}", flush=True)
        return 1
    except (OSError, subprocess.CalledProcessError) as e:
        print(f"!{e} {getattr(e, 'stderr', None) or ''}".replace("\n", " "), flush=True)
        return 1
    shutil.rmtree(WORK, ignore_errors=True)  # after a failure it stays: the next try goes on from there
    step(1, say("Done", "Gotowe"))
    return 0


if __name__ == "__main__":
    sys.exit(main())
