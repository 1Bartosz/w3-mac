#!/usr/bin/env python3
"""Runs the tests of the areas a change touches, as CONTRIBUTING.md asks, each with a limit of time and memory.

  lifter   lifter and semantics (recomp/)
  runtime  runtime and host (runtime/, host/w3win); at the end the whole exe is built and started, which takes the screen
  memory   memory order and atomics
  com      the D3D12 bridge (host/w3dx, recomp/com.py); it takes the screen
  all      all of them

Independent tests run side by side, at most --jobs at a time; those that measure time, need all threads to overlap or take
the screen run alone. A test is a process group of its own. When it passes its limit of time, or its processes together
that of memory, the whole group is killed; so are the processes that a finished test leaves behind. When the kernel's own
memory grows by --kernel GB, everything is killed: a test caught in a loop of faults once took the Mac down that way, with
little memory of its own.

Exits with 1 when a test fails, passes a limit or cannot run because something it needs is missing, and when a file
tests/test_*.py is not in the list below. What is left out on purpose is listed at the end.

Usage: python3 tests/run.py <area>... [--jobs 3] [--shards 0,60,...] [--only NAME,...] [--no-start] [--logs DIR]
       python3 tests/run.py --self-test      a test that passes, one that fails, one that hangs, one that takes too much memory
"""
from __future__ import annotations

import argparse
import collections
import os
import re
import shutil
import signal
import subprocess
import sys
import tempfile
import time
from dataclasses import dataclass
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
WORK = Path("~/w3-work").expanduser()
GAME = WORK / "bin/w3-pc-5.02/bin/x64_dx12/witcher3.exe"
AREAS = ("lifter", "runtime", "memory", "com")


@dataclass
class Test:
    name: str
    areas: str
    cmd: list
    seconds: int
    gigabytes: float
    alone: bool = False
    needs: tuple = ()  # files, folders and programs
    note: str = ""     # what it leaves out


def tests(a) -> list[Test]:
    def uv(name: str, *args) -> list:
        return ["uv", "run", ROOT / "tests" / name, *args]
    survey, gen = ["--survey", ROOT / "survey"], a.gen.expanduser()
    names, clang = [ROOT / f"survey/w3-pc-5.02.{k}.tsv" for k in ("bodies", "entries", "jump-tables")], "/opt/homebrew/opt/llvm/bin/clang-cl"
    mullion = WORK / "mullion-next/build/src/d3d12/d3d12core.dylib"
    return [
        Test("args", "lifter", uv("test_args.py"), 120, 2),
        Test("unchanged", "lifter", uv("test_unchanged.py"), 120, 2),
        Test("volatile-metadata", "lifter memory", uv("test_volatile_metadata.py", "--exe", GAME, *survey), 600, 4, needs=(GAME, *names)),
        Test("pe-survey", "lifter", uv("test_pe_survey.py"), 120, 2, needs=(clang,)),
        Test("semantics", "lifter", uv("test_semantics.py"), 900, 6),
        Test("code", "lifter", uv("test_code.py", GAME, *survey, "--name", "w3-pc-5.02", "--work", gen, "--shards", a.shards, "--jobs", "4"), 1800, 12,
             needs=(GAME, *names), note=f"only shards {a.shards} of 0-560 (--shards)"),
        Test("warnings", "runtime", uv("test_warnings.py", "runtime"), 300, 4),
        Test("runtime", "runtime", uv("test_runtime.py"), 900, 8, needs=(clang,)),
        Test("unpack", "runtime", uv("test_unpack.py"), 120, 2),
        Test("sigbus", "runtime memory", uv("test_sigbus.py"), 180, 2),
        Test("thunks", "runtime", uv("test_thunks.py", "--exe", GAME), 300, 3, needs=(GAME,)),
        Test("eh", "runtime", uv("test_eh.py"), 900, 8, needs=(WORK / "bin/eh-fixture/eh.exe",)),
        Test("start", "runtime", uv("test_start.py", GAME, *survey, "--work", gen), 1500, 30, True, (GAME, *names, mullion)),
        Test("litmus", "memory", uv("test_litmus.py"), 1200, 3, True),
        Test("warnings-w3dx", "com", uv("test_warnings.py", "w3dx"), 300, 3, needs=(WORK / "mullion-next/src",)),
        Test("graphics-cache", "com", uv("test_graphics_cache.py"), 300, 3, needs=(WORK / "mullion-next/src",)),
        Test("com", "com", uv("test_com.py"), 1200, 12, True, (mullion, "x86_64-w64-mingw32-gcc")),
    ]


# tests that are not run here: the areas they belong to, and why
BY_HAND = {}


def unlisted(folder: Path, known: list[Test]) -> list[str]:
    """The tests of the folder that neither list has: a new one that nobody would run."""
    named = {Path(x).name for t in known for x in t.cmd if isinstance(x, Path)} | {*BY_HAND}
    return sorted(x.name for x in folder.glob("test_*.py") if x.name not in named)


def self_tests() -> list[Test]:
    """What this program has to notice. The hanging one ignores SIGTERM and has a child, which must go too."""
    hang = "import signal, subprocess, sys, time; signal.signal(signal.SIGTERM, signal.SIG_IGN); " \
           "subprocess.Popen([sys.executable, '-c', 'import time; time.sleep(300) # w3-self-test']); time.sleep(300)"
    grow = "import time\nx = []\nwhile True: x.append(bytearray(b'x') * (20 << 20)); time.sleep(.05)"
    left = "import subprocess, sys; subprocess.Popen([sys.executable, '-c', 'import time; time.sleep(300) # w3-self-test'], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)"
    py = [sys.executable, "-c"]
    return [Test("passes", "", [*py, "print('fine')"], 20, 1), Test("fails", "", [*py, "print('wrong'); raise SystemExit(1)"], 20, 1),
            Test("hangs", "", [*py, hang], 3, 1), Test("grows", "", [*py, grow], 60, .5), Test("leaves-a-child", "", [*py, left], 20, 1),
            Test("no-program", "", ["w3-no-such-program"], 20, 1), Test("no-file", "", [*py, ""], 20, 1, needs=("/w3-no-such-file",)),
            Test("alone", "", [*py, ""], 20, 1, True)]


SELF_WANT = {"passes": "PASS", "fails": "exit 1", "hangs": "killed: more than 3 s", "grows": "killed: more than 0.5 GB", "leaves-a-child": "PASS",
             "no-program": "cannot run", "no-file": "cannot run", "alone": "PASS"}


def groups() -> dict[int, tuple[int, list[int]]]:
    """Of every process group: its memory in kB and its living processes."""
    out: dict = collections.defaultdict(lambda: (0, []))
    for line in subprocess.run(["ps", "-axo", "pgid=,pid=,rss=,stat="], capture_output=True, text=True, check=True).stdout.splitlines():
        g, pid, rss, stat = line.split(None, 3)
        if not stat.startswith("Z"):
            out[int(g)] = (out[int(g)][0] + int(rss), [*out[int(g)][1], int(pid)])
    return out


def wired() -> float:
    """The memory of the kernel, in GB."""
    text = subprocess.run(["vm_stat"], capture_output=True, text=True, check=True).stdout
    return int(re.search(r"Pages wired down:\s+(\d+)", text)[1]) * int(re.search(r"page size of (\d+)", text)[1]) / 1e9


class Run:
    def __init__(self, test: Test, log: Path):
        self.test, self.log, self.peak, self.result, self.left, self.start = test, log, 0, "", 0, time.time()
        self.out = log.open("wb")
        self.p = subprocess.Popen([str(x) for x in test.cmd], stdin=subprocess.DEVNULL, stdout=self.out, stderr=subprocess.STDOUT, cwd=ROOT, start_new_session=True)

    def kill(self) -> None:
        try:
            os.killpg(self.p.pid, signal.SIGKILL)  # the group has the number of its first process
        except (ProcessLookupError, PermissionError):  # nobody is left, or only ones that are ending
            pass

    def poll(self, now: dict) -> bool:
        """Has it ended? Kills it at a limit."""
        kb = now.get(self.p.pid, (0, []))[0]
        self.peak = max(self.peak, kb)
        t = self.test
        if self.p.poll() is None:
            if time.time() - self.start > t.seconds:
                self.result = f"killed: more than {t.seconds} s"
            elif kb > t.gigabytes * 1024 ** 2:
                self.result = f"killed: more than {t.gigabytes:g} GB"
            else:
                return False
            self.kill()
            self.p.wait()
        elif self.p.pid in now and (others := groups().get(self.p.pid)):  # as it is after the end; the group keeps its number for as long as one lives
            self.left = len(others[1])
            self.kill()
        self.out.close()
        self.result = self.result or ("PASS" if not self.p.returncode else f"exit {self.p.returncode}" if self.p.returncode > 0 else f"ended by signal {-self.p.returncode}")
        self.seconds = time.time() - self.start
        return True


def missing(t: Test) -> list[str]:
    return [str(x) for x in t.needs if not (Path(x).exists() if "/" in str(x) else shutil.which(str(x)))]


def run_all(todo: list[Test], jobs: int, logs: Path, kernel: float) -> dict[str, str]:
    results, running, at_first = {}, [], wired()
    todo = sorted(todo, key=lambda t: t.alone)  # the lonely ones last; else in the order of the list

    def say(name: str, result: str, more: str = "") -> None:
        results[name] = result
        print(f"{'PASS' if result == 'PASS' else 'FAIL'} {name}{'' if result == 'PASS' else ': ' + result}{more}", flush=True)
    try:
        while todo or running:
            while todo and len(running) < jobs and not (running and (todo[0].alone or running[0].test.alone)):
                t = todo.pop(0)
                if gone := missing(t):
                    say(t.name, "cannot run", f", there is no {', no '.join(gone)}")
                    continue
                try:
                    running.append(Run(t, logs / f"{t.name}.log"))
                except OSError as e:
                    say(t.name, "cannot run", f", {e}")
            time.sleep(.25)
            now, grown = groups(), wired() - at_first
            for r in [r for r in running if r.poll(now)]:
                running.remove(r)
                say(r.test.name, r.result, f" ({r.seconds:.0f} s, {r.peak / 1024 ** 2:.1f} GB)" + (f", left {r.left} processes behind, killed" if r.left else ""))
                if r.result != "PASS":
                    print("".join(f"     {x}\n" for x in r.log.read_text(errors="replace").splitlines()[-25:]) + f"     all of it: {r.log}", flush=True)
            if grown > kernel:
                print(f"[RED] the kernel's memory grew by {grown:.1f} GB: everything is stopped", flush=True)
                for r in running:
                    say(r.test.name, "killed: the kernel's memory grew")
                for t in todo:
                    say(t.name, "not started")
                break
    finally:  # also at Ctrl-C and SIGTERM
        for r in running:
            r.kill()
    return results


def self_test(logs: Path, kernel: float) -> int:
    good = True
    for jobs in (1, 3):
        results = run_all(self_tests(), jobs, logs, kernel)
        good &= results == SELF_WANT
        time.sleep(.5)
        alive = subprocess.run(["pgrep", "-f", "sleep\\(300\\) # w3-self-test"], capture_output=True, text=True).stdout.split()
        good &= not alive
        print(f"{'PASS' if results == SELF_WANT else 'FAIL'} --jobs {jobs}: the results are {'as' if results == SELF_WANT else 'not as'} they should be; "
              f"{len(alive)} processes left")
    # the limit on the kernel's memory, with one that is passed at once
    results = run_all([Test("waits", "", ["sleep", "60"], 90, 1), Test("later", "", ["true"], 9, 1, True)], 1, logs, -1000)
    stopped = results == {"waits": "killed: the kernel's memory grew", "later": "not started"}
    print(f"{'PASS' if stopped else 'FAIL'} the limit on the kernel's memory")
    with tempfile.TemporaryDirectory() as d:
        for x in ("test_new.py", "test_known.py", "other.py"):
            (Path(d) / x).touch()
        found = unlisted(Path(d), [Test("known", "", [Path(d) / "test_known.py"], 1, 1)]) == ["test_new.py"]
    print(f"{'PASS' if found else 'FAIL'} a test that is not in the list")
    good &= stopped and found
    print("ALL PASS" if good else "FAILED")
    return 0 if good else 1


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("areas", nargs="*", metavar="area", help=", ".join([*AREAS, "all"]))
    ap.add_argument("--jobs", type=int, default=3, help="tests at a time; some have several processes of their own")
    ap.add_argument("--gen", type=Path, default=Path("~/w3-work/gen"), help="folder for the code generated from the game")
    ap.add_argument("--shards", default="0,80,160,240,320,400,480,560", help="of tests/test_code.py; 0-560 is all the code, hours")
    ap.add_argument("--only", default="", help="names of tests, with commas: only these of the areas")
    ap.add_argument("--no-start", action="store_true", help="do not build and start the whole exe")
    ap.add_argument("--kernel", type=float, default=4, help="by how many GB the kernel's memory may grow")
    ap.add_argument("--logs", type=Path, help="by default a new folder for temporary files")
    ap.add_argument("--self-test", action="store_true")
    a = ap.parse_args()
    logs = a.logs.expanduser() if a.logs else Path(tempfile.mkdtemp(prefix="w3-tests-"))
    logs.mkdir(parents=True, exist_ok=True)
    signal.signal(signal.SIGTERM, lambda *_: sys.exit(1))
    signal.signal(signal.SIGHUP, lambda *_: sys.exit(1))
    if a.self_test:
        return self_test(logs, a.kernel)
    if not a.areas or {*a.areas} - {*AREAS, "all"}:
        ap.error(f"the areas are {', '.join(AREAS)} and all")
    known = tests(a)
    chosen = [t for t in known if "all" in a.areas or {*t.areas.split()} & {*a.areas}]
    only = {*filter(None, a.only.split(","))}
    if wrong := only - {t.name for t in chosen}:
        ap.error(f"not in these areas: {', '.join(sorted(wrong))}")
    left = [f"{name}: {why}" for name, (area, why) in BY_HAND.items() if {area, "all"} & {*a.areas}]
    left += [f"{t.name}: not in --only" for t in chosen if only and t.name not in only]
    chosen = [t for t in chosen if not only or t.name in only]
    if a.no_start:
        left += ["start: the whole exe was not built and started (--no-start)"] * any(t.name == "start" for t in chosen)
        chosen = [t for t in chosen if t.name != "start"]
    t0 = time.time()
    results = run_all(chosen, a.jobs, logs, a.kernel)
    left += [f"{t.name}: {t.note}" for t in chosen if t.note and results[t.name] != "cannot run"]
    bad = [n for n, r in results.items() if r != "PASS"]
    new = unlisted(ROOT / "tests", known)
    for x in new:
        print(f"FAIL {x}: not in the list of tests/run.py, so nothing runs it")
    if left:
        print("Left out:\n" + "".join(f"  {x}\n" for x in left), end="")
    print(f"{len(results) - len(bad)} of {len(results)} tests passed in {time.time() - t0:.0f} s, logs in {logs}")
    bad += new
    print(f"FAILED: {', '.join(bad)}" if bad else "ALL PASS" if results else "FAILED: nothing ran")
    return 1 if bad or not results else 0


if __name__ == "__main__":
    sys.exit(main())
