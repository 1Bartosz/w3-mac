#!/usr/bin/env python3
# /// script
# requires-python = ">=3.11"
# dependencies = ["capstone>=5", "pefile"]
# ///
"""recomp/generate.py compiles a file of host/w3dx again exactly when something it depends on has changed.

A copy of host/, runtime/ and Mullion's headers is changed in one place at a time, one for each kind of dependency, and
the files that got a new object must be the ones that include that place. With the change taken back the old objects serve
again. A source with an error must end the build with the compiler's words, and a compiler that is killed half way must
leave nothing that looks like an object.

Usage: uv run tests/test_graphics_cache.py [--mullion ~/w3-work/mullion-next]
"""
from __future__ import annotations

import argparse
import contextlib
import io
import os
import shutil
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / "recomp"))
import com  # noqa: E402
import generate  # noqa: E402

BRIDGE = {"com", "objects", "structures", "constants", "queues"}
ALL = BRIDGE | {"upscale", "framegen", "prepare", "shaders", "handles"}
LINE = "\nextern int w3_test_change;\n"
# what changes, the file, what is added at its end (BASE: the folder of the copies), the files to compile again
CHANGES = [
    ("a source", "host/w3dx/upscale.cpp", LINE, {"upscale"}),
    ("our header", "host/w3dx/d3d.hpp", LINE, ALL - {"handles"}),
    ("our header, included by another", "host/w3dx/settings.hpp", LINE, {"framegen"}),
    ("the bridge's header, included by others", "host/w3dx/objects.hpp", LINE, BRIDGE),
    ("a header of the host", "host/w3win/w3win.h", LINE, {"handles"}),
    ("a header of the runtime", "runtime/w3rt.h", LINE, BRIDGE | {"upscale", "framegen", "handles"}),
    ("the list of pipelines", "host/w3dx/pipelines.inc", '"common",\n', {"prepare"}),
    ("a compiled shader", "host/w3dx/shaders/sharpen.inc", "0x0,\n", {"upscale"}),
    ("a header of Mullion", "mullion/src/d3d12/d3d12_interfaces.hpp", LINE, {"upscale", "framegen"}),
    ("a header of Mullion, included by another", "mullion/src/util/com/com_guid.hpp", LINE, {"upscale", "framegen"}),
    ("a new header that hides one of Mullion", "host/w3dx/d3d12_interfaces.hpp", '#include "BASE/mullion/src/d3d12/d3d12_interfaces.hpp"' + LINE, {"upscale", "framegen"}),
]


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--mullion", type=Path, default=Path("~/w3-work/mullion-next"))
    ap.add_argument("--jobs", type=int, default=4)
    a = ap.parse_args()
    results = []

    def report(ok: bool, what: str) -> None:
        results.append(ok)
        print(f"{'PASS' if ok else 'FAIL'} {what}", flush=True)

    with tempfile.TemporaryDirectory() as d:
        base = Path(d).resolve()
        o = base / "gfx"
        o.mkdir()
        for x in ("host", "runtime"):
            shutil.copytree(ROOT / x, base / x)
        for x in ("src", "include"):
            shutil.copytree(a.mullion.expanduser() / "src" / x, base / "mullion" / x)
        generate.HOST = base / "host"

        def objects() -> dict[str, tuple[Path, int]]:
            """Name of each file: its object, and when that was made."""
            with contextlib.redirect_stdout(io.StringIO()):
                made = generate.graphics_objects(base / "mullion", o, base / "runtime", a.jobs)
            return {x.name.split("-")[0]: (x, x.stat().st_mtime_ns) for x in made}

        def stopped() -> str:
            """What a build that must stop says."""
            try:
                objects()
            except SystemExit as e:
                return str(e.code)
            return ""

        first = objects()
        report(first.keys() == ALL, f"{len(first)} files compiled")

        def change(what: str, want: set[str]) -> None:
            now = objects()
            again = {n for n in ALL if now[n][0] != first[n][0]}
            report(again == want, f"{what}: compiled again {', '.join(sorted(again)) or 'nothing'}" + ("" if again == want else f", not {', '.join(sorted(want))}"))

        for f in [x for r in ("host", "runtime", "mullion") for x in (base / r).rglob("*") if x.is_file()] + [o / "com_gen.inc"]:
            os.utime(f)
        report(objects() == first, "new times of all files alone: nothing compiled again")
        for what, file, more, want in CHANGES:
            f = base / file
            old = f.read_bytes() if f.exists() else None
            f.write_bytes((old or b"") + more.replace("BASE", str(base)).encode())
            change(what, want)
            f.write_bytes(old) if old is not None else f.unlink()
        flags, text = generate.OWN_CFLAGS, com.generate
        generate.OWN_CFLAGS = [*flags, "-DW3_TEST_CHANGE"]
        change("a flag", ALL)
        generate.OWN_CFLAGS, com.generate = flags, lambda h: text(h) + LINE
        change("com_gen.inc", {"com"})
        com.generate = text
        report(objects() == first, "all changes taken back: the first objects serve again")

        source = base / "host/w3dx/prepare.cpp"
        good = source.read_text()
        for what, bad, says in (("an error", good + "\nint w3_test_change = no_such_name;\n", "use of undeclared identifier 'no_such_name'"),
                                ("a missing header", '#include "no_such_file.hpp"\n' + good, "'no_such_file.hpp' file not found")):
            source.write_text(bad)
            said = [stopped(), stopped()]  # the second one must not take anything that the first left
            report(all("[RED] prepare.cpp: " in x and says in x for x in said), f"{what} stops the build with the compiler's words")
        source.write_text(good + LINE)

        # a compiler that writes a part of the object and is killed
        tools, path = base / "bin", os.environ["PATH"]
        tools.mkdir()
        fake, real = tools / "clang++", shutil.which("clang++")
        fake.write_text(f'#!/bin/sh\ncase " $* " in *" -c "*) for out; do :; done; echo part > "$out"; kill -9 $$;; esac\nexec "{real}" "$@"\n')
        fake.chmod(0o755)
        before = {*o.glob("*.o")}
        os.environ["PATH"] = f"{tools}:{path}"
        said = stopped()
        os.environ["PATH"] = path
        report("[RED] prepare.cpp: " in said and {*o.glob("*.o")} == before and any(x.read_text() == "part\n" for x in o.glob("prepare-*.tmp")),
               "a killed compiler stops the build and leaves no object")
        change("the build after it", {"prepare"})
    print(f"{sum(results)} of {len(results)} checks passed")
    return 0 if all(results) else 1


if __name__ == "__main__":
    sys.exit(main())
