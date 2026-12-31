#!/usr/bin/env python3
"""All code of an executable, recompiled, against the original under Rosetta.

Every function is run from its start and from every place something jumps to, with random registers,
flags and memory. Calls go to a recorder that returns made-up results. Compared: all registers at
every call and at the end, the order and targets of the calls, and all memory at the end. Both sides
read the same patched image at the same address; see recomp/testimage.py.

The C is what recomp/generate.py would compile, plus a switch at the top and a counter per block.

A run is void when both sides stop at the same kind of dead end (an address where nothing can be,
a division error, too much memory). "stop" lines are runs where only one side did.

Usage: uv run tests/test_code.py <exe> --survey survey --name w3-pc-5.02 [--work ~/w3-work/gen]
         [--runs 8] [--first 0] [--shards 0-480,500] [--rest] [--break N] [--dump SHARD:ENTRY:RUN [--step]]
"""
# /// script
# requires-python = ">=3.11"
# dependencies = ["capstone>=5", "pefile", "unicorn"]
# ///
from __future__ import annotations

import argparse
import bisect
import collections
import concurrent.futures as cf
import hashlib
import os
import random
import re
import struct
import subprocess
import sys
import tempfile
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
sys.path[:0] = [str(ROOT / "recomp"), str(ROOT / "tests")]
from build import RUNTIME, W3_CFLAGS  # noqa: E402
from image import Program  # noqa: E402
from lifter import LOCALS  # noqa: E402
from regs import ARG_MASK, Protocol, protocol  # noqa: E402
from testimage import TestImage  # noqa: E402

PER_SHARD = 300
CODE = ROOT / "tests" / "code"
T: TestImage
KIND = ["Rosetta aborted", "done", "calls", "bad address", "trap", "too much memory", "endless", "hang", "split atomic"]


def load(args) -> None:
    global T
    T = TestImage(Program(*args))


def damage(text: str, r: random.Random) -> str | None:
    """One operator of one function replaced by another."""
    body = text.index("}\n", text.index("switch(c->rip-IMG)"))
    swaps = [("+", "-"), ("-", "+"), ("&", "|"), ("|", "&"), (">>", "<<"), ("<<", ">>"), ("==", "!="), ("<", "<="), ("*", "+"), ("32", "16"), ("[0]", "[1]")]
    spots = [(m.start(), a, b) for a, b in swaps for m in re.finditer(r"(?<![<>=&|+\-])" + re.escape(a) + r"(?![<>=&|+\-])", text[body:])]
    if not spots:
        return None
    at, a, b = r.choice(spots)
    return text[:body + at] + b + text[body + at + len(a):]


def guarded(cmd: list[str], env: dict, megabytes: int = 700, seconds: int = 900, progress: str = "") -> subprocess.CompletedProcess:
    """Runs one side and kills it when it grows or hangs. Not optional: a runner caught in a loop of
    faults once filled the kernel's memory and took the whole machine down. With progress, the file that
    the runner writes before every case, also when that stands still: a case takes 8 runs of at most 20 s."""
    with tempfile.TemporaryFile("w+") as out, tempfile.TemporaryFile("w+") as err:
        p, t, why = subprocess.Popen(cmd, stdout=out, stderr=err, env=env), time.time(), ""
        while p.poll() is None:
            time.sleep(.05)
            rss = subprocess.run(["ps", "-o", "rss=", "-p", str(p.pid)], capture_output=True, text=True).stdout.strip()
            if int(rss or 0) > megabytes * 1024 or time.time() - t > seconds:
                why = f"killed after {time.time() - t:.0f} s at {int(rss or 0) // 1024} MB"
                p.kill()
            elif progress and os.path.exists(progress) and time.time() - max(t, os.path.getmtime(progress)) > 200:
                why = "stands still, "
                p.kill()
        out.seek(0), err.seek(0)
        return subprocess.CompletedProcess(cmd, p.wait(), out.read(), why + err.read())


def run_both(work, lib, image, text_hi, cases, files, first, runs, env):
    """Both sides on all cases. When Rosetta aborts or hangs in a case twice, that case is left out and the rest go on."""
    stdout, tally, seen, lost, start, tries, spent = [], collections.Counter(), set(), 0, 0, 0, 0.0
    killers = []  # entries that killed our side
    nice, progress = ["nice", "-n", "10"], files[0] + ".progress"
    while True:
        Path(files[0]).write_bytes(b"".join(struct.pack("<III", *c) for c in cases[start:]))
        t = time.time()
        a = guarded([*nice, str(work / "run_arm"), str(lib), *image, files[0], files[1], str(first), str(runs)], {**env, "W3_PROGRESS": progress},
                    progress=progress)  # one that damaged its own process may also go round for ever in its cleaning up
        spent += time.time() - t
        at = Path(progress).read_bytes() if Path(progress).exists() else b""
        Path(progress).unlink(missing_ok=True)
        if a.returncode < 0 and not a.stderr.startswith("killed after") and at and len(killers) < 5:  # it wrote over our own process
            dead = start + struct.unpack("<I", at)[0]
            killers.append(cases[dead][1] & 0x7FFFFFFF)
            cases = cases[:dead] + cases[dead + 1:]
            continue
        x = guarded([*nice, str(work / "run_x86"), *image, text_hi, files[0], files[1], files[2], str(first), str(runs)],
                    {**env, "W3_PROGRESS": progress}, progress=progress) if not a.returncode else a
        raw = Path(files[2]).read_bytes() if Path(files[2]).exists() else b""
        seen |= set(struct.unpack(f"<{len(raw) // 4}I", raw[:len(raw) // 4 * 4]))
        lines = x.stdout.splitlines(True)
        if "rosetta error" not in x.stderr and not x.stderr.startswith("stands still") or not Path(progress).exists():
            stdout += lines
            break
        p = Path(progress).read_bytes()
        at, = struct.unpack_from("<I", p)
        grid = struct.unpack_from(f"<{(len(p) - 4) // 8}Q", p, 4)
        side = int(len(grid) ** .5)
        dead = f"{cases[start + at][1]:#x}" if start + at < len(cases) else ""
        stdout += [y for y in lines if not y.startswith("tally") and y.split()[2:3] != [dead]]  # the runs of the case it died in come again
        tally.update({(k // side, k % side): v for k, v in enumerate(grid) if v})
        tries += 1
        start += at + (tries >= 2)  # a second abort in the same case: leave it out
        lost += tries >= 2
        tries = tries if tries < 2 else 0
        if start >= len(cases):
            break
    Path(progress).unlink(missing_ok=True)
    a.seconds = spent
    x.stdout = "".join(stdout)
    return a, x, lost, tally, seen, killers


def shard(job):
    """Lift and compile one shard, run both sides, read the verdicts."""
    i, fs, work, runs, first, broken, env, rest, *only = job  # only: just these entry words, stepping the original; True after it: our side at -O0
    name = f"{'r' if rest else ''}{i:04}"
    p, t0 = T.p, time.time()
    lifter = p.lifter()
    lifter.read, lifter.hooked, lifter.stubs, lifter.host = T.read, True, T.target, {}
    lifter.enter_all = bool(rest)
    lifter.locals = os.environ.get("W3_LOCALS") == "1"
    lifter.args = os.environ.get("W3_ARGS") == "1"
    if os.environ.get("W3_MASKS"):
        lifter.proto = Protocol.load(Path(os.environ["W3_REGS"]))
        if os.environ.get("W3_NO_CATCH"):  # negative control: the code leaves out what the test still compares
            lifter.proto.catch = {}
    parts, cases, owner, changed = [], [], [], {}
    r = random.Random(f"{i}/{broken}")
    victims = set(r.sample(range(len(fs)), min(broken, len(fs)))) if broken else ()
    for n, f in enumerate(fs):
        at = len(lifter.blocks)
        text = lifter.function(f, p.bodies[f])
        if n in victims and (d := damage(text, r)):
            changed[n] = next((x for x, y in zip(d.split("\n"), text.split("\n")) if x != y), "")[:200]
            text = d
        parts.append(text)
        x87 = any(m[0] == "f" for _, _, m, _ in lifter.decode(p.bodies[f]))  # entered in the middle, its stack would be empty
        if rest:
            cases += [(n, x, f) if x != f else (n, f | 1 << 31, f) for x in lifter.labels if x in rest[f] and not x87]
        else:
            cases += [(n, f | 1 << 31, f)] + [(n, x, f) for x in lifter.labels if x != f and not x87]
        owner += [f] * (len(lifter.blocks) - at)
    if only:
        cases = [c for c in cases if c[1] in only[0]]
    inside = {f for f in fs}
    outside = sorted({int(x, 16) for x in re.findall(r"\bf_([0-9a-f]+)\(c[,)]", "".join(parts))} - inside)
    for f in outside:  # functions that a short jump or the end of another one runs into
        n = len(lifter.blocks)
        head = lifter.signature(f)
        parts.append(lifter.function(f, p.bodies[f]).replace(f"{head}{{", f"static {head}{{"))
        owner += [0] * (len(lifter.blocks) - n)
    protos = "".join(f"static {lifter.signature(f)};" for f in outside)
    text = '#include "hooked.h"\n' + (LOCALS if lifter.locals else "") + protos + "".join(re.sub("|".join(re.escape(lifter.signature(f) + ";") for f in outside) or "$^", "", x) for x in parts)
    if lifter.args:
        text += "".join(f"static void t_{f:x}(Ctx*c){{w3_run_args(c,f_{f:x},{lifter.proto.leave(f) & ARG_MASK:#x});}}\n" for f in fs)
    text += "Fn*const w3_tests[]={" + ",".join(f"{'t' if lifter.args else 'f'}_{f:x}" for f in fs) + f"}};\nconst u32 w3_block_count={len(lifter.blocks)};\n"
    own = f"-{os.getpid()}" if only else ""  # several jobs of one shard may compile it at once
    src = work / f"{name}{'b' if broken else ''}{own}.c"
    src.write_text(text)
    cflags = [*W3_CFLAGS, "-O0"] if only[1:] == [True] else W3_CFLAGS
    if cflags is not W3_CFLAGS:
        name += "z"
    key = hashlib.sha256("\0".join([text, *cflags, *((x).read_text() for x in (RUNTIME / "ctx.h", CODE / "hooked.h"))]).encode()).hexdigest()[:16]
    lib = work / f"{name}-{key}.dylib"
    if not lib.exists():
        for old in work.glob(f"{name}-*.dylib"):
            if not broken:
                old.unlink(missing_ok=True)
        made = lib.with_suffix(f".{os.getpid()}.new")
        c = subprocess.run(["clang", *cflags, f"-I{RUNTIME}", f"-I{CODE}", "-dynamiclib", "-Wl,-undefined,dynamic_lookup", str(src), "-o", str(made)],
                           capture_output=True, text=True)
        if c.returncode:
            return i, {"error": c.stderr[:600], "changed": changed}
        made.rename(lib)
    if only:
        src.unlink()
    t1 = time.time()
    base = work / f"{name}-{os.getpid()}"
    files = [str(base.with_suffix(x)) for x in (".cases", ".ours", ".blocks")]
    Path(files[0]).write_bytes(b"".join(struct.pack("<III", *c) for c in cases))
    *image, text_hi = T.arguments(work)
    e = {**os.environ, **({"W3_DUMP": f"{env[0]:#x}:{env[1]}"} if env else {}), **({"W3_STEP": "1"} if only else {})}
    a, x, lost, tally, seen, killers = run_both(work, lib, image, text_hi, cases, files, first, runs, e)
    t2 = t1 + a.seconds
    t3 = time.time()
    if env:
        return i, {"ours": a.stdout, "theirs": "".join(y for y in x.stdout.splitlines(True) if not re.match("tally|stop|regi|memo|nan|own|same", y))}
    out = {"changed": {fs[n]: v for n, v in changed.items()}, "bad": [], "table": 0, "tally": collections.Counter(), "own": 0, "same": set(), "killers": killers, "blocks": len(owner), "time": (t1 - t0, t2 - t1, t3 - t2),
           "functions": len(fs), "cases": len(cases)}
    if lost:
        out["tally"][0, 0] += lost
    out["tally"].update(tally)
    if a.returncode or x.returncode:
        out["error"] = f"exit {a.returncode} {x.returncode}: {(a.stderr + x.stderr)[:300]}"
    done = seen
    for line in x.stdout.splitlines():
        c = line.split()
        if c[0] in ("registers", "memory", "stop", "nan") and (len(c) != 11 or int(c[1]) >= len(fs)):
            out.setdefault("error", f"cannot read: {line[:200]}")  # cut off when Rosetta aborted
            continue
        if c[0] == "tally":
            out["tally"][int(c[1]), int(c[2])] += int(c[3])
        elif c[0] == "own":
            out["own"] += 1
            out["same"].add((int(c[2], 16), int(c[3])))  # no disagreement up to there
        elif c[0] == "same":
            out["same"].add((int(c[1], 16), int(c[2])))
        elif c[0] == "stop" and int(c[4]) == 4 and int(c[7], 16) in p.tables:
            out["same"].add((int(c[2], 16), int(c[3])))
            out["table"] += 1  # a state in which the index is outside the jump table: the original jumps anywhere
        elif c[0] in ("registers", "memory", "stop", "nan") and len(c) == 11:
            out["bad"].append((c[0], fs[int(c[1])], int(c[2], 16) & 0x7FFFFFFF, *map(int, c[3:7]), c[7], c[8], c[2], c[9], c[10]))
    mine = [b for b in range(len(owner)) if owner[b] and (not rest or lifter.blocks[b] in rest[owner[b]])]
    out["blocks"] = len(mine)
    out["missed"] = [(owner[b], lifter.blocks[b]) for b in mine if b not in done]
    for f in files:
        Path(f).unlink(missing_ok=True)
    return i, out


def void(b: tuple) -> bool:
    """Unicorn met a bad address before the place of the disagreement."""
    return b[-2] == KIND[3] and b[-1] == "unreached"


# Questions per judge process, and seconds without an answer until it counts as stuck. Most take
# milliseconds, but one with long loops between its calls (0x2484d23, run 1) takes 5 s: judge.c allows 5 million
# instructions for each of up to 25 stretches.
# After GIVE_UP such questions the batch is left: a judge that fails at all of them would take hours.
ASK, STALL, GIVE_UP = 200, 180, 3


def ask(job: tuple[list[str], list[str], Path]) -> tuple[list[list[str]], list[str]]:
    """The answers of the judge to some questions, in order. One that kills it or stalls it is named, with
    the stack of a stalled judge beside it, and left out; a new judge gets the rest."""
    command, questions, place = job
    out, errors = [], []
    while len(out) < len(questions):
        name = f"{place}-{len(out)}"
        with open(name + ".in", "w+") as i, open(name + ".out", "w+") as o:
            i.writelines(questions[len(out):])
            i.seek(0)
            p = subprocess.Popen(command, stdin=i, stdout=o)
            size, end = 0, ""
            while not end:
                try:
                    end = f"ended with {p.wait(STALL)}"
                except subprocess.TimeoutExpired:
                    if os.fstat(o.fileno()).st_size != size:  # slow, but it answers
                        size = os.fstat(o.fileno()).st_size
                        continue
                    subprocess.run(["sample", str(p.pid), "1", "-file", name + ".sample"], capture_output=True)
                    p.kill()
                    p.wait()
                    end = f"gave no answer in {STALL} s, its stack is in {name}.sample"
            o.seek(0)
            out += [x.split() for x in o if x.endswith("\n")]
        Path(name + ".in").unlink()
        Path(name + ".out").unlink()
        if len(out) < len(questions):
            errors.append(f"judge {end}; the question: {questions[len(out)].strip()}")
            out.append(["0", "no answer"])
        if len(errors) == GIVE_UP and len(out) < len(questions):
            errors.append(f"judge failed {GIVE_UP} times in one batch, {len(questions) - len(out)} questions not asked")
            out += [["0", "no answer"]] * (len(questions) - len(out))
    return out, errors


def judge(work: Path, bad: list[tuple], jobs: int) -> tuple[list[tuple], list[tuple]]:
    """Adds to every disagreement how the run ends in Unicorn and with whom it agrees; and what went wrong."""
    import unicorn
    home = Path(unicorn.__file__).parent
    tool = work / "judge"
    subprocess.run(["clang", "-O2", "-w", f"-I{home / 'include'}", str(CODE / "judge.c"), str(home / "lib/libunicorn.2.dylib"), f"-Wl,-rpath,{home / 'lib'}", "-o", str(tool)], check=True)
    questions = [f"{b[10]} {b[4]} {b[1]} {b[7]} {b[11]} {b[12]} {b[2]:x}\n" for b in bad]
    command = [str(tool), *T.arguments(work)]
    parts = [(command, questions[i:i + ASK], work / f"judge-{i}") for i in range(0, len(questions), ASK)]
    with cf.ThreadPoolExecutor(jobs) as pool:
        done = list(pool.map(ask, parts))
    out = [x for answers, _ in done for x in answers]
    return [(*b, KIND[int(o[0])], o[1]) for b, o in zip(bad, out, strict=True)], [("judge", e) for _, errors in done for e in errors]


def step_again(bad: list[tuple], jobs: list[tuple], a, args, unoptimized: bool = False) -> tuple[set[tuple], list]:
    """Repeats every run with a disagreement, the original one instruction at a time (W3_STEP in
    run_x86.c). Returns the disagreements that are gone then, and the shards that failed. Gone means that
    the run took place and agreed: one that was left out (Rosetta aborted) still counts. Only those
    runs: Rosetta keeps a translation of every step, and whole shards grow past the limit of guarded().
    With unoptimized, our side is compiled at -O0: clang then neither swaps the operands of + and *, which
    decides between two NaNs, nor drops or moves a load, which decides whether a bad address is read."""
    if not bad:
        return set(), []
    want = collections.defaultdict(set)
    for b in bad:
        want[b[0], b[4]].add(int(b[10], 16))
    again = [(*j[:3], 1, run, *j[5:], entries, unoptimized) for j in jobs for (i, run), entries in sorted(want.items()) if i == j[0]]
    same, errors = set(), []
    with cf.ProcessPoolExecutor(a.jobs, initializer=load, initargs=(args,)) as pool:
        while again:
            alone = []
            for j, (i, o) in zip(again, pool.map(shard, again)):
                if "error" in o and len(j[8]) > 1:  # one entry loops for too long: every entry by itself
                    alone += [(*j[:8], {e}, unoptimized) for e in sorted(j[8])]
                    continue
                if "error" in o:
                    errors.append((i, f"stepping {min(j[8]):#x}:{j[4]}: {o['error']}"))
                same |= {(i, *x) for x in o.get("same", ())}
            again = alone
    return {b for b in bad if (b[0], int(b[10], 16), b[4]) in same}, errors


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("exe", type=Path)
    ap.add_argument("--survey", type=Path, required=True)
    ap.add_argument("--name", required=True)
    ap.add_argument("--work", type=Path, default=Path("~/w3-work/gen"))
    ap.add_argument("--runs", type=int, default=8)
    ap.add_argument("--first", type=int, default=0)
    ap.add_argument("--shards", default="")
    ap.add_argument("--break", dest="damage", type=int, default=0, help="negative control: damage N functions in every shard")
    ap.add_argument("--dump", default="")
    ap.add_argument("--step", action="store_true", help="with --dump: only that entry, the original one instruction at a time")
    ap.add_argument("--rest", action="store_true", help="only the blocks in missed.tsv of the last run, each entered directly; what is still missed goes to missed-rest.tsv")
    ap.add_argument("--locals", action="store_true", help="registers in locals, but every used one written and read at calls (no recomp/regs.py)")
    ap.add_argument("--ctx", action="store_true", help="registers in the context structure")
    ap.add_argument("--no-args", action="store_true", help="as recomp/generate.py --no-args: registers go through the context at every call")
    ap.add_argument("--caught", action="store_true", help="only the functions with calls in try ranges (recomp/eh.py); needs the protocol")
    ap.add_argument("--no-catch", action="store_true", help="with --caught: negative control, the code does not hand over what catch continuations read")
    ap.add_argument("--jobs", type=int, default=max(1, os.cpu_count() - 2))
    a = ap.parse_args()
    if a.locals and a.ctx:
        ap.error("--locals and --ctx exclude each other")
    # the default is the protocol of recomp/regs.py; the test then compares only what it promises
    a.proto = not (a.locals or a.ctx)
    if (a.caught or a.no_catch) and not a.proto:
        ap.error("--caught and --no-catch need the protocol")
    if a.locals or a.proto:
        os.environ["W3_LOCALS"] = "1"
    a.args = a.proto and not a.no_args
    os.environ["W3_ARGS"] = str(int(a.args))
    root = a.work.expanduser() / hashlib.sha256(a.exe.read_bytes()).hexdigest()
    if a.proto:  # the masks of every function and of every stub, for tests/code/common.h
        pr = protocol(a.exe, a.survey.expanduser(), a.name, root, a.jobs)
        os.environ["W3_REGS"] = str(pr.path)
        os.environ["W3_MASKS"] = str(root / "test-proto" / "masks.bin")
        os.environ["W3_SITES"] = str(root / "test-proto" / "sites.bin")
        if a.no_catch:
            os.environ["W3_NO_CATCH"] = "1"
    args = a.exe, a.survey.expanduser(), a.name
    load(args)
    # each variant has its own results, so that --rest never takes the list of another one
    work = a.work.expanduser() / hashlib.sha256(a.exe.read_bytes()).hexdigest() / ("test" + ("-proto" if a.args else "-proto-noargs" if a.proto else "-locals" if a.locals else "")
                                                                                    + ("-nocatch" if a.no_catch else "-caught" if a.caught else ""))
    work.mkdir(parents=True, exist_ok=True)
    T.write(work / "image.bin")
    if a.proto:
        rows = {f: (pr.R[f], pr.W[f], pr.leave(f)) for f in pr.R}
        rows |= {T.stub[f]: rows[f] for f in T.stub if f in rows}
        Path(os.environ["W3_MASKS"]).parent.mkdir(exist_ok=True)
        Path(os.environ["W3_MASKS"]).write_bytes(b"".join(struct.pack("<IIQQQ", k, 0, *rows[k]) for k in sorted(rows)))
        Path(os.environ["W3_SITES"]).write_bytes(b"".join(struct.pack("<IIQ", k, 0, m) for k, m in sorted(pr.catch.items())))
    # A small stack: the kernel kills a process that touches the guard area of its main stack, and random pointers do.
    subprocess.run(["clang", "-O2", "-w", "-Wl,-stack_size,0x100000", str(CODE / "run_arm.c"), str(RUNTIME / "float.c"), str(RUNTIME / "unaligned.c"), "-o", str(work / "run_arm")], check=True)
    subprocess.run(["clang", "-arch", "x86_64", "-O2", "-w", str(CODE / "run_x86.c"), "-o", str(work / "run_x86")], check=True)
    fs, rest = sorted(T.p.bodies), None
    if a.caught:
        backs = sorted(pr.catch)
        fs = [f for f in fs if any(bisect.bisect_right(backs, b) < bisect.bisect_right(backs, e) for b, e in T.p.bodies[f])]
        print(f"functions with calls in try ranges: {len(fs)}, call sites: {len(backs)}")
    if a.rest:
        rest = collections.defaultdict(set)
        for line in (work / "missed.tsv").read_text().splitlines()[1:]:
            f, b = line.split("\t")
            rest[int(f, 16)].add(int(b, 16))
        fs, rest = sorted(rest), dict(rest)
    shards = [fs[i:i + PER_SHARD] for i in range(0, len(fs), PER_SHARD)]
    ranges = [x.partition("-") for x in (a.shards or f"0-{len(shards) - 1}").split(",")]
    pick = sorted({i for lo, _, hi in ranges for i in range(int(lo), int(hi or lo) + 1)})
    if a.dump:
        i, entry, run = a.dump.split(":")
        _, d = shard((int(i), shards[int(i)], work, a.runs, a.first, 0, (int(entry, 16), int(run)), rest, *([{int(entry, 16), int(entry, 16) | 1 << 31}] if a.step else [])))
        for k in ("ours", "theirs"):
            (work / f"dump.{k}").write_text(d[k])
        return subprocess.run(["diff", str(work / "dump.ours"), str(work / "dump.theirs")]).returncode
    jobs = [(i, shards[i], work, a.runs, a.first, a.damage, None, {f: rest[f] for f in shards[i]} if rest else None) for i in pick]
    t, total, bad, missed, errors, times = time.time(), collections.Counter(), [], [], [], [0.0] * 3
    noticed = damaged = 0
    unseen, killers, hits = [], [], set()
    with cf.ProcessPoolExecutor(min(a.jobs, len(jobs)), initializer=load, initargs=(args,)) as pool:
        for i, o in pool.map(shard, jobs):
            if "error" in o:
                errors.append((i, o["error"]))
                if "bad" not in o:
                    continue
            bad += [(i, *b) for b in o["bad"]]
            missed += o["missed"]
            total.update({("t", *k): v for k, v in o["tally"].items()})
            total["blocks"] += o["blocks"]
            total["functions"] += o["functions"]
            total["cases"] += o["cases"]
            total["table"] += o["table"]
            total["own"] += o["own"]
            killers += [f"{i}:{x:#x}" for x in o["killers"]]
            times = [x + y for x, y in zip(times, o["time"])]
            if a.damage:
                hit = {b[1] for b in o["bad"]}
                damaged += len(o["changed"])
                noticed += len(hit & set(o["changed"]))
                hits |= {(i, f) for f in hit & set(o["changed"])}
                unseen += [(f, line, any(f == m[0] for m in o["missed"])) for f, line in o["changed"].items() if f not in hit]
    bad, unanswered = judge(work, bad, a.jobs)
    stepped, again = step_again(bad, jobs, a, args)
    again += unanswered
    plain, more = step_again([b for b in bad if b not in stepped], jobs, a, args, True)
    again += more
    (work / ("bad-rest.tsv" if a.rest else "bad.tsv")).write_text("shard\tkind\tfunction\tentry\trun\tours\ttheirs\tcheckpoint\tour_place\ttheir_place\tentry_word\tour_hash\ttheir_hash\tunicorn\tagrees_with\tstepped\n"
                                  + "".join(f"{b[0]}\t{b[1]}\t{b[2]:#x}\t{b[3]:#x}\t" + "\t".join(map(str, b[4:])) + f"\t{'agrees' if b in stepped else 'agrees at -O0' if b in plain else 'differs'}\n" for b in bad))
    (work / ("missed-rest.tsv" if a.rest else "missed.tsv")).write_text("function\tblock\n" + "".join(f"{f:#x}\t{b:#x}\n" for f, b in missed))
    print(f"{total['functions']:,} functions, {total['cases']:,} entry points, {a.runs} runs each, {time.time() - t:.0f} s "
          f"(cpu: compile {times[0]:.0f}, ours {times[1]:.0f}, Rosetta {times[2]:.0f})")
    print("ended (ours / Rosetta): " + ", ".join(f"{KIND[k[1]]}/{KIND[k[2]] if k[2] else 'not run'} {v:,}" for k, v in total.most_common() if isinstance(k, tuple)))
    print(f"void because a jump table index was out of range: {total['table']:,}")
    print(f"void because the code read where our runner's own process has memory: {total['own']:,}")
    if killers:
        print(f"left out, a wild store killed our runner: {len(killers)} entries: {', '.join(killers[:8])}")
    print(f"blocks verified: {total['blocks'] - len(missed):,} of {total['blocks']:,} ({100 - 100 * len(missed) / max(1, total['blocks']):.2f}%)")
    for kind in ("registers", "memory", "stop", "nan"):
        b = [x for x in bad if x[1] == kind and not void(x) and x not in stepped | plain]
        print(f"{'[RED] ' if b and kind in ('registers', 'memory') else ''}{kind}: {len(b):,} runs in {len({x[2] for x in b}):,} functions, e.g. "
              + "; ".join(f"{x[0]}:{x[3]:#x}:{x[4]} ({KIND[x[5]]}/{KIND[x[6]]})" for x in b[:6]))
    if stepped:
        print(f"gone when the original is run one instruction at a time (wrong upper bits from Rosetta, or a jump to 0 taken for a ret): {len(stepped):,} runs in {len({x[2] for x in stepped}):,} functions")
    if plain:
        print("gone when stepping and with our side at -O0 (which of two NaNs, or a load nobody uses): "
              + ", ".join(f"{k} {n:,}" for k, n in collections.Counter(x[1] for x in plain).most_common()) + f", in {len({x[2] for x in plain}):,} functions")
    lost = [x for x in bad if void(x) and x not in stepped | plain]
    print(f"void because the code read memory of the test itself (Unicorn stops there): {len(lost):,}")
    errors += again
    for i, e in errors[:10]:
        print(f"[RED] shard {i}: {e}")
    if a.damage:
        left = {(b[0], b[2]) for b in bad if b not in stepped | plain}
        print(f"damaged functions noticed: {noticed} of {damaged}; after stepping and -O0 still: {len(left & hits)}")
        (work / "unseen.tsv").write_text("function\tchanged line\tfunction has unverified blocks\n" + "".join(f"{f:#x}\t{l}\t{m}\n" for f, l, m in unseen))
    return 1 if errors or any(x[1] in ("registers", "memory") and not void(x) and x not in stepped | plain for x in bad) else 0


if __name__ == "__main__":
    sys.exit(main())
