#!/usr/bin/env python3
# /// script
# requires-python = ">=3.11"
# dependencies = ["capstone>=5", "pefile"]
# ///
"""The runtime (runtime/: threads, TEB, TLS and FLS, thunks, calls into the game, modules).

Without game files: tests/runtime/unit.c, hand-written functions in place of lifted code, built with
the runtime and run. It also runs once with one deliberate fault in runtime/enter.c (the stack
arguments one slot too high) and must then fail: the negative control.

With the rt fixture (tests/fixtures/rt, needs Homebrew's clang-cl and lld-link): builds rt.exe and
win.exe, surveys them without Ghidra (tools/small_pe_survey.py), recompiles them with
recomp/generate.py and runs them under w3run. "rt.exe --no-unknown" must print
tests/fixtures/rt/expected.txt byte for byte, and without the switch it must stop with a "[RED] "
line before "rt: end". two.exe and its guest.dll (tests/fixtures/dll) are recompiled into one library and
must print their expected.txt; with a DLL of another build w3run must refuse to start. "win.exe --check" (the w3win functions), with stdout a file and
stdin /dev/null as on Windows, must print expected-win.txt byte for byte and nothing on stderr.

Host functions (host/w3win): tests/runtime/host_unit.c, waits.c (limits of time), peeks.c (reading messages with a busy mouse) and wakes.c (many threads on the kernel objects) without an image, and a check
that every w3_<name> defined there has a signature in host/win32.sigs with as many arguments, each of
a C type of its class (an integer of the same width, a pointer for ptr).

Usage: uv run tests/test_runtime.py [--no-fixture] [--work ~/w3-work]
"""
from __future__ import annotations

import argparse
import concurrent.futures
import plistlib
import re
import shutil
import struct
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / "recomp"))  # build, thunks
from build import ORDERS, OWN_CFLAGS, RUNTIME, W3_CFLAGS, frameworks, language, order_flags  # noqa: E402

SOURCES = ("image.c", "dispatch.c", "teb.c", "enter.c", "modules.c", "except.c", "unwind.c", "fault.c", "float.c")
FAULT = ("Q64(sp + 8 + 8u * (u64)i, bits)", "Q64(sp + 16 + 8u * (u64)i, bits)")


WALL_CLOCK = (("ms ? clock_gettime_nsec_np(CLOCK_UPTIME_RAW) +", "ms ? ({ struct timespec t; clock_gettime(CLOCK_REALTIME, &t); (u64)t.tv_sec * 1000000000 + (u64)t.tv_nsec; }) +"),
              ("    u64 now = end ? clock_gettime_nsec_np(CLOCK_UPTIME_RAW) : 0;\n    if (now >= end) return 0;\n", "    if (!end) return 0;\n    const u64 now = 0;\n"),
              ("    pthread_cond_timedwait_relative_np(cv, m, &left);\n    return 1;\n", "    return !pthread_cond_timedwait(cv, m, &left);\n"))
# Faults for tests/runtime/wakes.c in a copy of sync.c: the text, its replacement, what the test must say
WAKES = {
    "wakes a thread whose wait goes on": ("if ((w->result = look(w)) == PENDING) continue;", "if ((w->result = look(w)) == PENDING) { pthread_cond_signal(w->woken); continue; }", "FAIL who is woken"),
    "a limit that wins over a result": ("return w.result == PENDING ? WAIT_TIMEOUT_", "return w.result == PENDING || clock_gettime_nsec_np(CLOCK_UPTIME_RAW) >= end ? WAIT_TIMEOUT_", "FAIL a signal and the limit"),
    "a mutex given to who released it": ("while (k < w->n && !ready(w->os[k], w->me, 1)) k++;", "while (k < w->n && !ready(w->os[k], w3_thread_id(), 1)) k++;", "FAIL mutex"),
    "objects taken before all are ready": ("while (k < w->n && ready(w->os[k], w->me, 0)) k++;", "while (k < w->n && ready(w->os[k], w->me, 1)) k++;", "FAIL mutex"),
}
HOST_SOURCES = sorted((ROOT / "host").glob("w3win/*.c")) + sorted((ROOT / "host").glob("w3win/*.m"))
WIDTH = {"u8": 8, "s8": 8, "BYTE": 8, "BOOLEAN": 8, "u16": 16, "s16": 16, "WORD": 16, "WCHAR": 16,
         "u32": 32, "s32": 32, "DWORD": 32, "BOOL": 32, "LONG": 32, "UINT": 32, "HRESULT": 32,
         "u64": 64, "s64": 64, "SIZE_T": 64, "HANDLE": 64, "ULONG_PTR": 64, "LONGLONG": 64, "SOCKET": 64}
HANDLES = re.search(r"typedef u64 (HANDLE[^;]*);", (ROOT / "host/win.h").read_text())[1].replace(",", " ").split()
CLASS = {"i8": 8, "u8": 8, "i16": 16, "u16": 16, "i32": 32, "u32": 32, "i64": 64}


def host_signatures() -> list[str]:
    """Problems: host functions without a signature, or whose C types do not fit it. The signatures
    are host/win32.sigs and every exe's host/sigs/*.sigs: one host function serves them all, so two
    that bind it differently are a problem too."""
    import re
    from thunks import parse
    sigs, bad = {}, []
    for f in [ROOT / "host/win32.sigs", *sorted((ROOT / "host/sigs").glob("*.sigs"))]:
        for x in parse(f.read_text()):
            old = sigs.setdefault(x.cn, x)
            if (old.ret, old.args) != (x.ret, x.args):
                bad.append(f"{f.name}: w3_{x.cn} is {x.ret}({', '.join(x.args)}), elsewhere {old.ret}({', '.join(old.args)})")
    for src in HOST_SOURCES:
        for m in re.finditer(r"^(?!static)([A-Za-z_][\w \*]*?)\bw3_(\w+)\(([^)]*)\)\s*\{", src.read_text(), re.M):
            name, params = m[2], [p.strip() for p in m[3].split(",") if p.strip() and p.strip() != "void"]
            if name.startswith(("thread_", "win", "wcslen", "utf", "appkit_", "input_")):
                continue  # runtime primitives and w3win's own helpers
            sig = sigs.get(name)
            if not sig:
                bad.append(f"{src.name}: w3_{name} has no signature")
                continue
            if len(params) != len(sig.fixed):
                bad.append(f"{src.name}: w3_{name} has {len(params)} arguments, the signature {len(sig.fixed)}")
                continue
            for k, (p, cls) in enumerate(zip(params, sig.fixed)):
                t = p.rsplit(" ", 1)[0] if " " in p else p
                ptr = "*" in p
                if cls == "ptr" and not (ptr or t.split()[-1] in (*HANDLES, "u64")):
                    bad.append(f"{src.name}: w3_{name} argument {k} {p!r} for ptr")
                elif cls in CLASS and (ptr or WIDTH.get(t.split()[-1]) != CLASS[cls]):
                    bad.append(f"{src.name}: w3_{name} argument {k} {p!r} for {cls}")
    return bad


def host_unit(work: Path) -> subprocess.CompletedProcess:
    exe = work / "host_unit"
    rt = [RUNTIME / s for s in ("dispatch.c", "teb.c", "enter.c", "modules.c", "except.c", "unwind.c", "fault.c", "float.c", "image.c")]
    objs = []
    for src in HOST_SOURCES:   # the .m files need Objective-C; objects named by folder, so equal stems do not collide
        o = work / f"{src.parent.name}_{src.stem}{src.suffix.replace('.', '_')}.o"
        subprocess.run(["clang", *OWN_CFLAGS, f"-I{RUNTIME}", *language(src), "-c", str(src), "-o", str(o)], check=True)
        objs.append(o)
    subprocess.run(["clang", *OWN_CFLAGS, f"-I{RUNTIME}", str(ROOT / "tests/runtime/host_unit.c"), *map(str, rt), *map(str, objs),
                    *frameworks(), "-o", str(exe)], check=True)
    return subprocess.run([str(exe)], capture_output=True, text=True, timeout=60)


def peeks(work: Path) -> bool:
    """The messages with a mouse that never stops (tests/runtime/peeks.c), on the other objects that host_unit made. The negative control
    goes to the main thread for every message: reading them must have no end."""
    source, faulty = ROOT / "host/w3win/messages.c", work / "messages-every.c"
    text, limit = source.read_text(), "if (clock_gettime_nsec_np(CLOCK_UPTIME_RAW) - atomic_load(&last) < 1000000) return;"
    assert text.count(limit) == 1, "the negative control no longer matches host/w3win/messages.c"
    faulty.write_text(text.replace(limit, ""))
    rt = [RUNTIME / s for s in ("dispatch.c", "teb.c", "enter.c", "modules.c", "except.c", "unwind.c", "fault.c", "float.c", "image.c")]
    objs = [o for o in sorted(work.glob("w3win_*.o")) if o.name != "w3win_messages_c.o"]
    results = []
    for src in (source, faulty):
        exe = work / f"peeks-{src.stem}"
        subprocess.run(["clang", *OWN_CFLAGS, f"-I{RUNTIME}", f"-I{source.parent}", f'-DMESSAGES="{src}"', str(ROOT / "tests/runtime/peeks.c"),
                        *map(str, rt), *map(str, objs), *frameworks(), "-o", str(exe)], check=True)
        results.append(subprocess.run([str(exe)], capture_output=True, text=True, timeout=30))
    good, bad = results
    ok, caught = good.returncode == 0 and good.stdout.strip() == "ok", bad.stdout.strip() == "the messages have no end"
    print(f"{'PASS' if ok else 'FAIL'} messages with a mouse that never stops" + ("" if ok else f": {good.stdout.strip()} {good.stderr.strip()}"))
    print(f"{'PASS' if caught else 'FAIL'} negative control: a trip to the main thread for every message {'caught' if caught else 'NOT CAUGHT'}")
    return ok and caught


def waits(work: Path) -> bool:
    """The limits of the waits against a new time of day (tests/runtime/waits.c), on the objects that host_unit made. The negative
    control takes the end from the time of day: it must end at once when the clock goes forward, and hang when it goes back."""
    text, faulty = (RUNTIME / "teb.c").read_text(), work / "teb-clock.c"
    for old, new in WALL_CLOCK:
        assert text.count(old) == 1, "the negative control no longer matches runtime/teb.c"
        text = text.replace(old, new)
    faulty.write_text(text)
    started = []
    for teb in (RUNTIME / "teb.c", faulty):
        exe = work / f"waits-{teb.stem}"
        rt = [teb, *(RUNTIME / s for s in ("dispatch.c", "enter.c", "modules.c", "except.c", "unwind.c", "fault.c", "float.c", "image.c"))]
        subprocess.run(["clang", *OWN_CFLAGS, f"-I{RUNTIME}", str(ROOT / "tests/runtime/waits.c"), *map(str, rt), *map(str, sorted(work.glob("w3win_*.o"))),
                        *frameworks(), "-o", str(exe)], check=True)
        started.append(subprocess.Popen([str(exe)], stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True))
    good, bad = (p.communicate(timeout=60)[0] for p in started)
    ok = started[0].returncode == 0 and good.endswith("ok\n")
    print(f"{'PASS' if ok else 'FAIL'} the limits of the waits and the time of day" + ("" if ok else f" (exit {started[0].returncode})\n{good}"))
    caught = started[1].returncode == 1 and all(x in bad for x in ("FAIL one object: timed out after 0.", "FAIL the end of a thread: timed out after 0.", "still waiting (clock +3600 s)"))
    print(f"{'PASS' if caught else 'FAIL'} negative control: limits taken from the time of day {'caught' if caught else 'NOT CAUGHT'}" + ("" if caught else f"\n{bad}"))
    return ok and caught


def wakes(work: Path) -> bool:
    """Many threads on events, mutexes, semaphores and threads (tests/runtime/wakes.c): as it is, under ThreadSanitizer, and with faults.
    No AddressSanitizer: the fixed address of the image is inside its shadow memory."""
    d = work / "wakes"
    d.mkdir()
    text, rt = (ROOT / "host/w3win/sync.c").read_text(), [RUNTIME / s for s in SOURCES if s != "import_stubs.c"]
    runs = {"many threads on the kernel objects": ([], None, None), "many threads on the kernel objects, ThreadSanitizer": (["-fsanitize=thread"], None, None)}
    for k, (name, (old, new, says)) in enumerate(WAKES.items()):
        assert text.count(old) == 1, f"the negative control no longer matches host/w3win/sync.c: {name}"
        (d / f"sync{k}.c").write_text(text.replace(old, new).replace('#include "w3win.h"', f'#include "{ROOT}/host/w3win/w3win.h"'))
        runs[name] = ([], d / f"sync{k}.c", says)

    def one(item) -> bool:
        k, (name, (flags, sync, says)) = item
        exe, cc = d / f"wakes{k}", ["clang", *OWN_CFLAGS, *flags, f"-I{RUNTIME}"]
        host = sorted(work.glob("w3win_*.o"))
        if sync:
            host = [sync if o.name == "w3win_sync_c.o" else o for o in host]
        elif flags:  # what the test runs, instrumented too
            host = [ROOT / f"host/w3win/{o.stem[6:-2]}.c" if o.stem in ("w3win_sync_c", "w3win_thread_c", "w3win_handles_c") else o for o in host]
        subprocess.run([*cc, str(ROOT / "tests/runtime/wakes.c"), *map(str, rt), *map(str, host), *frameworks(), "-o", str(exe)], check=True)
        r = subprocess.run([str(exe), "5" if says else "60"], capture_output=True, text=True, timeout=300)
        ok = r.returncode == 1 and says in r.stdout if says else r.returncode == 0 and r.stdout.endswith("ok\n")
        print(f"{'PASS' if ok else 'FAIL'} " + (f"negative control: {name} {'caught' if ok else 'NOT CAUGHT'}" if says else name) + ("" if ok else f" (exit {r.returncode})\n{r.stdout}{r.stderr}"))
        return ok

    with concurrent.futures.ThreadPoolExecutor(3) as pool:
        return all(list(pool.map(one, enumerate(runs.items()))))


def pads(work: Path) -> bool:
    """XInput over GameController (host/w3win/pad.m), with controllers of the test's own."""
    exe = work / "pad_test"
    subprocess.run(["clang", *OWN_CFLAGS, "-fobjc-arc", str(ROOT / "tests/runtime/pad_test.m"), str(ROOT / "host/w3win/pad.m"),
                    "-framework", "Foundation", "-framework", "GameController", "-framework", "CoreHaptics", "-o", str(exe)], check=True)
    r = subprocess.run([str(exe)], capture_output=True, text=True, timeout=30)
    ok = r.returncode == 0 and r.stdout.strip() == "ok"
    print(f"{'PASS' if ok else 'FAIL'} pads" + ("" if ok else f": {r.stdout.strip()} {r.stderr.strip()} (exit {r.returncode})"))
    return ok


def menu(work: Path) -> bool:
    """The game's graphics menu as the port gives it (host/w3win/menu.c), on small files of the test's own."""
    exe = work / "menu_test"
    subprocess.run(["clang", *OWN_CFLAGS, f"-I{ROOT / 'host/w3win'}", f"-I{ROOT / 'host'}", f"-I{RUNTIME}", str(ROOT / "tests/runtime/menu_test.c"), "-o", str(exe)], check=True)
    r = subprocess.run([str(exe)], capture_output=True, text=True, timeout=30)
    ok = r.returncode == 0 and r.stdout.strip() == "ok"
    print(f"{'PASS' if ok else 'FAIL'} the port's menu" + ("" if ok else f": {r.stdout.strip()} {r.stderr.strip()} (exit {r.returncode})"))
    return ok


def application(work: Path) -> bool:
    """The start of the port as an application (host/w3win/app.m), and what tools/app.py takes for a foreign instruction."""
    sys.path.insert(0, str(ROOT / "tools"))
    from app import foreign  # noqa: PLC0415
    exe, game = work / "app_test", work / "app_game"
    shutil.rmtree(game, ignore_errors=True)
    game.mkdir()
    subprocess.run(["clang", *OWN_CFLAGS, "-fobjc-arc", str(ROOT / "tests/runtime/app_test.m"), "-framework", "AppKit", "-o", str(exe)], check=True)
    r = subprocess.run([str(exe), str(game)], capture_output=True, text=True, timeout=30)
    code = " 10: 6e42fc20     \t<unknown>\n 14: ffffff60     \t<unknown>\n 18: d65f03c0     \tret\n"  # bfdot, a jump table, ret
    ok = r.returncode == 0 and r.stdout.strip() == "ok" and [x.split()[1] for x in foreign(code)] == ["6e42fc20"]
    print(f"{'PASS' if ok else 'FAIL'} the port as an application" + ("" if ok else f": {r.stdout.strip()} {r.stderr.strip()} (exit {r.returncode})"))
    return ok


def icon_exe(side: int) -> bytes:
    """A Windows program that is nothing but two icons, of 16 and of <side> red points a side."""
    def picture(n: int) -> bytes:
        return struct.pack("<IIIHHIIIIII", 40, n, 2 * n, 1, 32, 0, 0, 0, 0, 0, 0) + b"\0\0\xff\xff" * (n * n) + bytes((n + 31) // 32 * 4 * n)
    pictures = [picture(16), picture(side)]
    rva, at = 0x1000, 0x90  # the resources: the folder of kinds, of icons, of languages of each, then what each is
    r = struct.pack("<IIHHHHII", 0, 0, 0, 0, 0, 1, 3, 0x80000018) + struct.pack("<IIHHHHIIII", 0, 0, 0, 0, 0, 2, 1, 0x80000038, 2, 0x80000050)
    r += b"".join(struct.pack("<IIHHHHII", 0, 0, 0, 0, 0, 1, 0, x) for x in (0x68, 0x78))
    r += struct.pack("<IIII", rva + at, len(pictures[0]), 0, 0) + struct.pack("<IIII", rva + at + len(pictures[0]), len(pictures[1]), 0, 0)
    r = r.ljust(at, b"\0") + b"".join(pictures)
    size = (len(r) + 511) // 512 * 512
    folders = bytes(16) + struct.pack("<II", rva, len(r)) + bytes(104)
    head = b"MZ".ljust(60, b"\0") + struct.pack("<I", 64) + b"PE\0\0" + struct.pack("<HHIIIHH", 0x8664, 1, 0, 0, 0, 240, 0x22)
    head += struct.pack("<HBBIIIIIQIIHHHHHHIIIIHHQQQQII", 0x20b, 14, 0, 0, size, 0, 0, 0, 0x140000000, 0x1000, 512, 6, 0, 0, 0, 6, 0, 0,
                        rva + (size + 4095) // 4096 * 4096, 512, 0, 2, 0, 0x100000, 0x1000, 0x100000, 0x1000, 0, 16) + folders
    head += struct.pack("<8sIIIIIIHHI", b".rsrc", len(r), rva, size, 512, 0, 0, 0, 0, 0x40000040)
    return head.ljust(512, b"\0") + r.ljust(size, b"\0")


def installer(work: Path) -> bool:
    """The installer (tools/installer.py): the checks of installer/install.py, our headers against the C of a small function, and
    a library linked with text stubs (tools/stubs.py) in place of the SDK."""
    import hashlib  # noqa: PLC0415
    import importlib.util  # noqa: PLC0415
    import stubs  # noqa: PLC0415
    d = work / "installer"
    shutil.rmtree(d, ignore_errors=True)
    (d / "port/tools").mkdir(parents=True)
    for x in ("install.py", "unpack.py"):
        shutil.copy2(ROOT / "installer" / x, d / "port" / x)
    shutil.copy2(ROOT / "tools/app.py", d / "port/tools/app.py")
    spec = importlib.util.spec_from_file_location("install", d / "port/install.py")
    install = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(install)

    def refused(*a) -> bool:
        try:
            install.place(a[1])
            install.versions(a[0], a[2])
        except install.Wrong:
            return True
        return False
    game, out = d / "game", d / "New.app"
    (game / "bin/x64_dx12").mkdir(parents=True)
    sha = {"witcher3.exe": hashlib.sha256(b"abc").hexdigest()}
    bad = [] if refused(game, out, sha) else ["no exe"]
    (game / "bin/x64_dx12/witcher3.exe").write_bytes(b"abd")
    bad += [] if refused(game, out, sha) else ["another exe"]
    (game / "bin/x64_dx12/witcher3.exe").write_bytes(b"abc")
    bad += ["the right exe"] if refused(game, out, sha) else []
    out.mkdir()
    bad += [] if refused(game, out, sha) else ["another application in the place"]

    (d / "a.c").write_text('#include "w3rt.h"\n#include <stdio.h>\n__attribute__((noinline)) double g(double x) { return fmod(x, 3) + sqrtf(4) + floor(x); }\n'
                           'int h(int x) { jmp_buf b; char s[9]; return _setjmp(b) ? 0 : snprintf(s, 9, "%d", x); }\n')
    sdk, own, first, second = [], ["-nostdlibinc", "-isystem", str(ROOT / "installer/include")], d / "sdk.dylib", d / "stubs.dylib"
    for flags, to in ((sdk, d / "sdk.o"), (own, d / "own.o")):
        subprocess.run(["clang", *W3_CFLAGS, *flags, f"-I{RUNTIME}", "-c", str(d / "a.c"), "-o", str(to)], check=True)
    link = ["ld", "-dylib", "-arch", "arm64", "-platform_version", "macos", "15.0", "15.0", "-install_name", "@rpath/x.dylib"]
    path = subprocess.run(["xcrun", "--show-sdk-path"], capture_output=True, text=True, check=True).stdout.strip()
    subprocess.run([*link, str(d / "sdk.o"), "-syslibroot", path, "-lSystem", "-o", str(first)], check=True)
    stubs.write(first, d / "stubs")
    r = subprocess.run([*link, str(d / "own.o"), *map(str, (d / "stubs").glob("*.tbd")), "-syslibroot", str(d), "-o", str(second)], capture_output=True, text=True)
    if r.returncode:
        bad.append(r.stderr)
    else:
        import ctypes  # noqa: PLC0415
        lib = ctypes.CDLL(str(second))
        lib.g.restype, lib.g.argtypes = ctypes.c_double, [ctypes.c_double]
        bad += [] if lib.g(7.5) == 1.5 + 2 + 7 and lib.h(1234) == 4 else ["the linked library gives other numbers"]
    # the last step, with a folder that `defaults` could take for a list; the setting goes to a file of ours
    odd, run, inside = d / 'Witcher 3 (GOG) [x] "y"', install.app.run, d / "Witcher 3.app/Contents"
    for x in (odd, inside / "MacOS", inside / "Frameworks", inside / "Resources"):
        x.mkdir(parents=True)
    (inside / "Info.plist").write_bytes(plistlib.dumps({"CFBundleIdentifier": "local.w3.test", "CFBundleExecutable": "w3", "CFBundlePackageType": "APPL"}))
    subprocess.run(["clang", "-x", "c", "-", "-o", str(inside / "MacOS/w3")], input="int main(void) { return 0; }", text=True, check=True)
    install.app.run = lambda *c: run(*c[:2], d / "settings.plist", *c[3:]) if c[0] == "defaults" else run(*c)
    try:
        # the icon comes from the exe; without one, or with an exe that cannot be read, the application is made all the same
        for exe, there in ((None, False), (b"abc", False), (icon_exe(256), True)):
            if exe:
                (odd / "bin/x64_dx12").mkdir(parents=True, exist_ok=True)
                (odd / "bin/x64_dx12/witcher3.exe").write_bytes(exe)
            install.finish(first, odd, d / "done/Witcher 3.app")
            made = d / "done/Witcher 3.app/Contents"
            named = "CFBundleIconFile" in plistlib.loads((made / "Info.plist").read_bytes())
            bad += [] if (named, (made / "Resources/icon.icns").exists()) == (there, there) else [f"the icon with {exe and exe[:3]}: {named}"]
        width = run("sips", "-g", "pixelWidth", made / "Resources/icon.icns").split()[-1]
        bad += [] if width == "512" else [f"the icon is {width} wide"]
        saved = plistlib.loads((d / "settings.plist").read_bytes())
        bad += [] if saved == {"game": str(odd)} else [f"the setting is {saved}"]
    except subprocess.CalledProcessError as e:
        bad.append(f"the last step: {e.stderr.strip()}")
    print(f"{'FAIL' if bad else 'PASS'} the installer" + (f": {bad}" if bad else ""))
    return not bad


def try_fault(work: Path) -> bool:
    """Lookup of __try scopes, and a null write that names the scope on stderr."""
    exe = work / "try_fault"
    subprocess.run(["clang", *OWN_CFLAGS, f"-I{RUNTIME}", str(ROOT / "tests/runtime/try_fault.c"), str(RUNTIME / "fault.c"),
                    "-o", str(exe)], check=True)
    look = subprocess.run([str(exe), "lookup"], capture_output=True, text=True, timeout=10)
    ok_look = look.returncode == 0 and look.stdout.strip() == "ok"
    print(f"{'PASS' if ok_look else 'FAIL'} __try scope lookup" + (f": {look.stderr.strip()}" if not ok_look else ""))
    fault = subprocess.run([str(exe)], capture_output=True, text=True, timeout=10)
    line = next((x for x in fault.stderr.splitlines() if x.startswith("[RED] hardware fault in __try scope")), "")
    ok_fault = fault.returncode == 4 and "0x40ad0-0x40ae0" in line and "filter 0x1" in line
    print(f"{'PASS' if ok_fault else 'FAIL'} hardware fault names __try scope: {line or fault.stderr.strip() or f'exit {fault.returncode}'}")
    return ok_look and ok_fault and try_stamp(work)


def try_stamp(work: Path) -> bool:
    """Lifted code stamps the scope, and clears it when the range ends."""
    lift = subprocess.run(
        ["uv", "run", "--with", "capstone", "--with", "pefile", "python", "-c",
         "import sys; sys.path.insert(0, 'recomp'); from lifter import Lifter\n"
         "code = bytes.fromhex('8b01c3')\n"
         "def read(a, n):\n"
         "    off = a - 0x1000\n"
         "    return code[off:off+n] if 0 <= off < len(code) else b'\\xc3' * n\n"
         "lifter = Lifter(read, {0x1000}, {})\n"
         "lifter.seh_ranges = [(0x1000, 0x1002)]\n"
         "sys.stdout.write(lifter.function(0x1000, [(0x1000, 0x1003)]))\n"],
        cwd=ROOT, capture_output=True, text=True)
    if lift.returncode:
        print("FAIL could not lift __try stamp: " + lift.stderr.strip())
        return False
    text = lift.stdout
    if "c->x86_pc=" not in text or "c->x86_pc=0;" not in text:
        print("FAIL lifted __try code does not stamp and clear x86_pc")
        print(text)
        return False
    src = work / "try_stamp.c"
    src.write_text('#include "ctx.h"\n#include "w3rt.h"\n' + text)
    main = work / "try_stamp_main.c"
    main.write_text(r'''
#include "ctx.h"
#include "w3rt.h"
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/ucontext.h>
#include <unistd.h>
const W3TryScope w3_try_scopes[] = {{0x1000, 0x1002, 1}};
const u32 w3_try_scope_count = 1;
int w3_readonly(u64 a) { (void)a; return 0; }
int w3_fix_unaligned(void *u) { (void)u; return 0; }
static Ctx current;
Ctx *w3_ctx(void) { return &current; }
void w3_red(Ctx *c, u64 rva, const char *what) { (void)c; fprintf(stderr, "[RED] %s\n", what); _exit(3); }
void f_1000(Ctx *);
static void on_fault(int sig, siginfo_t *si, void *ctx) {
    ucontext_t *u = ctx;
    w3_on_fault(sig, si->si_addr, (u64)u->uc_mcontext->__ss.__pc);
    _exit(4);
}
int main(int argc, char **argv) {
    struct sigaction sa = {0};
    sa.sa_sigaction = on_fault;
    sa.sa_flags = SA_SIGINFO;
    sigaction(SIGSEGV, &sa, 0);
    sigaction(SIGBUS, &sa, 0);
    memset(&current, 0, sizeof current);
    u64 *stack = mmap(0, 4096, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANON, -1, 0);
    current.sp = (u64)(stack + 8);
    if (argc > 1) {
        int *cell = mmap(0, 4096, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANON, -1, 0);
        *cell = 7;
        current.cx = (u64)cell;
        f_1000(&current);
        *(volatile int *)0 = 1;
        return 2;
    }
    current.cx = 0;
    f_1000(&current);
    return 2;
}
''')
    exe = work / "try_stamp"
    built = subprocess.run(["clang", *W3_CFLAGS, f"-I{RUNTIME}", str(src), str(main), str(RUNTIME / "fault.c"),
                            "-o", str(exe)], capture_output=True, text=True)
    if built.returncode:
        print("FAIL lifted __try stamp did not compile: " + built.stderr.strip())
        return False
    inside = subprocess.run([str(exe)], capture_output=True, text=True, timeout=10)
    line = next((x for x in inside.stderr.splitlines() if x.startswith("[RED] hardware fault in __try scope")), "")
    ok_in = inside.returncode == 4 and "0x1000-0x1002" in line
    print(f"{'PASS' if ok_in else 'FAIL'} lifted __try fault names the scope: {line or inside.stderr.strip()}")
    after = subprocess.run([str(exe), "after"], capture_output=True, text=True, timeout=10)
    named = any(x.startswith("[RED] hardware fault in __try scope") for x in after.stderr.splitlines())
    ok_after = after.returncode == 4 and not named and "[RED] " in after.stderr
    print(f"{'PASS' if ok_after else 'FAIL'} fault after the scope does not name it: {after.stderr.splitlines()[0] if after.stderr else 'no stderr'}")
    return ok_in and ok_after


def run(work: Path, enter: Path) -> subprocess.CompletedProcess:
    exe = work / "unit"
    srcs = [ROOT / "tests/runtime/unit.c", enter, *(RUNTIME / s for s in SOURCES if s != "enter.c")]
    subprocess.run(["clang", *OWN_CFLAGS, f"-I{RUNTIME}", *map(str, srcs), "-o", str(exe)], check=True)
    return subprocess.run([str(exe)], capture_output=True, text=True, timeout=60)


def orders(work: Path) -> bool:
    """tests/runtime/order.c under every W3_ORDER: right values at every offset, and under sigbus a trap
    on the first access across 16 bytes (the negative control: the test does reach such accesses)."""
    good = True
    for order in ORDERS:
        exe = work / f"order-{order}"
        subprocess.run(["clang", *OWN_CFLAGS, *order_flags(order), f"-I{RUNTIME}", str(ROOT / "tests/runtime/order.c"), "-o", str(exe)], check=True)
        r = subprocess.run([str(exe)], capture_output=True, text=True, timeout=60)
        ok = r.returncode < 0 if order == "sigbus" else r.returncode == 0 and r.stdout.strip() == "ok"
        what = f"killed by signal {-r.returncode}" if r.returncode < 0 else (r.stdout.strip() or f"exit {r.returncode}")
        print(f"{'PASS' if ok else 'FAIL'} ordered memory, {order}: {what}" + (" (expected: no handler)" if order == "sigbus" else ""))
        good &= ok
    return good


def recompile(base: Path, exe: Path, name: str, *extra: str, dll: Path | None = None) -> Path | None:
    """The w3run of exe (with dll in the same library), or None (with the output printed) when a step fails."""
    survey = base / "survey/rt-fixture"
    for image, n in [(exe, name)] + ([(dll, dll.stem)] if dll else []):
        subprocess.run(["uv", "run", str(ROOT / "tools/small_pe_survey.py"), str(image), "--survey", str(survey), "--name", n],
                       check=True, capture_output=True)
    if dll:
        extra = (*extra, "--module", f"{dll}={dll.stem}")
    g = subprocess.run(["uv", "run", str(ROOT / "recomp/generate.py"), str(exe), "--survey", str(survey), "--name", name,
                        "--work", str(base / "gen"), *extra], capture_output=True, text=True)
    if g.returncode:
        print(g.stdout + g.stderr)
        return None
    return Path(g.stdout.split("start it with: ")[1].split()[0])


def two_images(base: Path) -> bool:
    """tests/fixtures/dll: an exe and its DLL in one library; a DLL of another build must not be loaded."""
    out = base / "bin/dll-fixture"
    subprocess.run(["sh", str(ROOT / "tests/fixtures/dll/build.sh"), str(out)], check=True, capture_output=True)
    # the SList functions that only the PhysX DLL imports have their signatures in its file
    sigs = ROOT / "host/sigs/89b0067b6e85fcf02c89cdeeb3de21a5fcbb8598e38e5b7e2655f316a6074091.sigs"
    run = recompile(base, out / "two.exe", "two", "--sigs", str(sigs), dll=out / "guest.dll")
    if not run:
        return False
    go = lambda exe: subprocess.run([str(run), "--timeout", "30", "--win-path", "C:\\two\\two.exe", "--data-dir", d, str(exe)],
                                    capture_output=True, text=True, timeout=60)
    with tempfile.TemporaryDirectory() as d:
        a = go(out / "two.exe")
        want = (ROOT / "tests/fixtures/dll/expected.txt").read_text()
        same = a.returncode == 0 and a.stdout == want and not a.stderr
        print(f"{'PASS' if same else 'FAIL'} two.exe with guest.dll under w3run: {'same as' if same else 'differs from'} expected.txt")
        if not same:
            print(a.stdout + a.stderr)
        dll = bytearray((out / "guest.dll").read_bytes())
        dll[int.from_bytes(dll[0x3C:0x40], "little") + 8] ^= 1  # TimeDateStamp: another build
        (Path(d) / "guest.dll").write_bytes(dll)
        (Path(d) / "two.exe").write_bytes((out / "two.exe").read_bytes())
        b = go(Path(d) / "two.exe")
    refused = b.returncode == 2 and b.stderr.startswith("[RED] ") and "not the build" in b.stderr and not b.stdout
    print(f"{'PASS' if refused else 'FAIL'} guest.dll of another build: {b.stderr.splitlines()[0] if b.stderr else '(nothing)'}")
    return same and refused


def fixture(base: Path) -> bool:
    out = base / "bin/rt-fixture"
    subprocess.run(["sh", str(ROOT / "tests/fixtures/rt/build.sh"), str(out)], check=True, capture_output=True)
    exe = out / "rt.exe"
    run = recompile(base, exe, "rt", "--sigs", str(ROOT / "tests/fixtures/rt/rt.sigs"), "--host", str(ROOT / "tests/runtime/rt_host.c"))
    if not run:
        return False
    expected = (ROOT / "tests/fixtures/rt/expected.txt").read_bytes()
    data = tempfile.TemporaryDirectory()  # drive C: of the programs
    a = subprocess.run([str(run), "--timeout", "30", "--win-path", "C:\\rt\\rt.exe", "--data-dir", data.name, str(exe), "--no-unknown"],
                       capture_output=True, timeout=60)
    same = a.returncode == 0 and a.stdout == expected
    print(f"{'PASS' if same else 'FAIL'} rt.exe --no-unknown under w3run: {'same as' if same else 'differs from'} expected.txt")
    if not same:
        print(a.stdout.decode(errors="replace") + a.stderr.decode(errors="replace"))
    b = subprocess.run([str(run), "--timeout", "30", "--data-dir", data.name, str(exe)], capture_output=True, text=True, timeout=60)
    red = b.returncode != 0 and b.stderr.startswith("[RED] ") and "rt: end" not in b.stdout
    print(f"{'PASS' if red else 'FAIL'} rt.exe with the unknown call: {b.stderr.splitlines()[0] if b.stderr else '(nothing)'}")

    win = out / "win.exe"
    wrun = recompile(base, win, "win", *(x for f in sorted((ROOT / "host/sigs").glob("*.sigs")) for x in ("--sigs", str(f))))
    if not wrun:
        return False
    with tempfile.TemporaryDirectory() as d:
        path = Path(d) / "out.txt"
        with open(path, "wb") as o, open("/dev/null", "rb") as i:
            c = subprocess.run([str(wrun), "--timeout", "60", "--win-path", "C:\\rt\\win.exe", "--data-dir", d, str(win), "--check"],
                               stdin=i, stdout=o, stderr=subprocess.PIPE, timeout=90)
        got = path.read_bytes()
    want = (ROOT / "tests/fixtures/rt/expected-win.txt").read_bytes()
    ok = c.returncode == 0 and got == want and not c.stderr
    print(f"{'PASS' if ok else 'FAIL'} win.exe --check under w3run: {'same as' if got == want else 'differs from'} expected-win.txt"
          + (f", exit {c.returncode}" if c.returncode else "") + (", stderr not empty" if c.stderr else ""))
    if not ok:
        import difflib
        print("".join(difflib.unified_diff(want.decode(errors="replace").splitlines(True), got.decode(errors="replace").splitlines(True),
                                           "expected-win.txt", "w3run")) + c.stderr.decode(errors="replace"))
    return same and red and ok


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--no-fixture", action="store_true")
    ap.add_argument("--work", type=Path, default=Path("~/w3-work"))
    a = ap.parse_args()
    with tempfile.TemporaryDirectory() as d:
        work = Path(d)
        good = run(work, RUNTIME / "enter.c")
        print(good.stdout + good.stderr, end="")
        bad_src = work / "enter.c"
        text = (RUNTIME / "enter.c").read_text()
        assert FAULT[0] in text, "the negative control no longer matches runtime/enter.c"
        bad_src.write_text(text.replace(*FAULT).replace('#include "w3rt.h"', f'#include "{RUNTIME}/w3rt.h"'))
        bad = run(work, bad_src)
        hu = host_unit(work)
        waits_ok = waits(work)
        peeks_ok = peeks(work)
        wakes_ok = wakes(work)
        ordered = orders(work)
        try_ok = try_fault(work)
        pads_ok = pads(work)
        menu_ok = menu(work) & application(work) & installer(work)
    ok = good.returncode == 0 and good.stdout.strip() == "ok"
    caught = bad.returncode != 0
    print(f"{'PASS' if ok else 'FAIL'} runtime unit test; negative control {'caught' if caught else 'NOT CAUGHT'}")
    hu_ok = hu.returncode == 0 and hu.stdout.strip() == "ok"
    print(f"{'PASS' if hu_ok else 'FAIL'} host unit test (host/w3win)")
    if not hu_ok:
        print(hu.stdout + hu.stderr)
    problems = host_signatures()
    print(f"{'PASS' if not problems else 'FAIL'} host functions against host/win32.sigs and host/sigs" + "".join("\n  " + p for p in problems))
    fx = a.no_fixture or all([two_images(a.work.expanduser()), fixture(a.work.expanduser())])
    return 0 if ok and caught and ordered and hu_ok and not problems and fx and try_ok and pads_ok and menu_ok and waits_ok and peeks_ok and wakes_ok else 1


if __name__ == "__main__":
    sys.exit(main())
