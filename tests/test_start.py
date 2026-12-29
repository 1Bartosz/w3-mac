#!/usr/bin/env python3
"""The whole exe, recompiled with recomp/generate.py, starts under w3run and draws.

It runs for --seconds with an empty folder as its drive C:, so the player's saves and settings are neither read nor
written, and w3run ends it. It passes when it was still running then, presented at least one frame in each of its last ten
seconds, and nothing crashed. The game takes the screen meanwhile. It refuses to start beside another game, from w3run,
the application (tools/app.py) or CrossOver; a program with the application's name checks that it would notice.

Usage: uv run tests/test_start.py <witcher3.exe> --survey survey [--name w3-pc-5.02] [--work ~/w3-work/gen]
         [--mullion ~/w3-work/mullion-next] [--game ~/w3-work/game/w3-pc-5.02] [--seconds 60] [--built]
"""
from __future__ import annotations

import argparse
import hashlib
import os
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent


def games() -> list[str]:
    """The games that run now: by the name of the program (the application, CrossOver), or w3run with the game's exe."""
    found = [subprocess.run(["pgrep", *x], capture_output=True, text=True).stdout.splitlines()
             for x in (("-lx", r"witcher3(\.exe)?"), ("-fl", r"(^|/)w3run[^ /]* .*witcher3\.exe"), ("-fl", r"^[A-Za-z]:\\.*witcher3\.exe"))]
    return sorted({x for lines in found for x in lines})


def busy() -> bool:
    if running := games():
        print("[RED] a game is running: " + "; ".join(x[:200] for x in running))
    return bool(running)


def notices() -> bool:
    """Would games() see the application? One that only sleeps, started without arguments, stands in for it."""
    with tempfile.TemporaryDirectory() as d:
        program = Path(d) / "Witcher 3.app/Contents/MacOS/witcher3"
        program.parent.mkdir(parents=True)
        subprocess.run(["clang", "-x", "c", "-", "-o", str(program)], input="#include <unistd.h>\nint main(void) { sleep(20); }\n", text=True, check=True)
        p = subprocess.Popen([str(program)])
        try:
            return any(x.split()[0] == str(p.pid) for x in games())
        finally:
            p.kill()
            p.wait()


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("exe", type=Path)
    ap.add_argument("--survey", type=Path, required=True)
    ap.add_argument("--name", default="w3-pc-5.02")
    ap.add_argument("--work", type=Path, default=Path("~/w3-work/gen"))
    ap.add_argument("--mullion", type=Path, default=Path("~/w3-work/mullion-next"))
    ap.add_argument("--game", type=Path, default=Path("~/w3-work/game/w3-pc-5.02"))
    ap.add_argument("--seconds", type=int, default=60)
    ap.add_argument("--built", action="store_true", help="start what is in --work, without recomp/generate.py")
    a = ap.parse_args()
    exe, work, game = a.exe.expanduser().resolve(), a.work.expanduser().resolve(), a.game.expanduser().resolve()
    if not (game / "content").is_dir():
        print(f"[RED] no game in {game}")
        return 1
    if busy():
        return 1
    if not notices():
        print("FAIL negative control: a program at Contents/MacOS/witcher3 is not noticed")
        return 1
    w3run = work / hashlib.sha256(exe.read_bytes()).hexdigest() / "w3run-proto"
    if not a.built:
        w3run.unlink(missing_ok=True)  # generate.py also returns 1 for the known open places: the program tells whether it was made
        g = subprocess.run(["uv", "run", str(ROOT / "recomp/generate.py"), str(exe), "--survey", str(a.survey.expanduser()), "--name", a.name, "--work", str(work),
                            "--mullion", str(a.mullion.expanduser()), "--module", f"{exe.parent / 'PhysX3Common_x64.dll'}=w3-physx-5.02"], stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
        print("".join(x + "\n" for x in g.stdout.splitlines() if "compiled in" in x or "warning:" in x and not x.startswith("ld:") or "[RED]" in x))
    if not w3run.exists():
        print("[RED] the exe was not built" + ("" if a.built else ":\n" + g.stdout[-3000:]))
        return 1
    if busy():  # the build takes minutes: somebody may have started one meanwhile
        return 1
    with tempfile.TemporaryDirectory() as d:
        frames = Path(d) / "frames.txt"
        r = subprocess.run([str(w3run), "--timeout", str(a.seconds), "--data-dir", d, "--game-dir", str(game), str(exe)], capture_output=True, text=True,
                           errors="replace", stdin=subprocess.DEVNULL, cwd=d, timeout=a.seconds + 30, env={**os.environ, "W3_FRAME_LOG": str(frames)})
        times = [float(x.split()[0]) for x in frames.read_text().splitlines() if x.strip()] if frames.exists() else []
    red = [x for x in r.stderr.splitlines() if x.startswith("[RED]")]
    alive = r.returncode == 5 and red[-1:] == ["[RED] time limit reached"]
    last = {int(times[-1] - x) for x in times if times[-1] - x < 10} if times else set()
    ok = alive and len(last) == 10
    print(f"{'PASS' if ok else 'FAIL'} the exe under w3run: {f'running after {a.seconds} s' if alive else f'exit {r.returncode}'}, {len(times)} frames")
    for x in dict.fromkeys(red[:-1] if alive else red):
        print(f"     {x[:300]}")
    if not ok:
        print(r.stderr[-3000:])
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
