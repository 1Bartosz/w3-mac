"""Text stubs (.tbd) of what a library takes from macOS, only the names it uses: with them it links without Apple's SDK."""
import re
import subprocess
from pathlib import Path


def write(library: Path, folder: Path) -> int:
    """From a library linked against the SDK. Returns the number of names."""
    installed = {}
    for path in re.findall(r"^\t(/\S+) \(compat", subprocess.run(["otool", "-L", str(library)], capture_output=True, text=True, check=True).stdout, re.M):
        installed[Path(path).name.split(".")[0]] = path
    names: dict[str, set[str]] = {}
    for line in subprocess.run(["nm", "-m", "-u", str(library)], capture_output=True, text=True, check=True).stdout.splitlines():
        if m := re.search(r"external (\S+) \(from (\S+)\)", line):
            names.setdefault(m[2].split(".")[0], set()).add(m[1])
    folder.mkdir(parents=True, exist_ok=True)
    for lib, symbols in sorted(names.items()):
        if lib == "dynamic_lookup" or lib not in installed:
            continue
        classes = sorted(s.removeprefix("_OBJC_CLASS_$_") for s in symbols if s.startswith("_OBJC_CLASS_$_"))
        meta = {s.removeprefix("_OBJC_METACLASS_$_") for s in symbols if s.startswith("_OBJC_METACLASS_$_")}
        plain = sorted(s for s in symbols if not s.startswith(("_OBJC_CLASS_$_", "_OBJC_METACLASS_$_")))
        text = f"--- !tapi-tbd\ntbd-version:     4\ntargets:         [ arm64-macos ]\ninstall-name:    '{installed[lib]}'\nexports:\n  - targets:         [ arm64-macos ]\n"
        if plain:
            text += "    symbols:         [ " + ", ".join(f"'{s}'" for s in plain) + " ]\n"
        if classes or meta:
            text += "    objc-classes:    [ " + ", ".join(sorted({*classes, *meta})) + " ]\n"
        (folder / f"{lib}.tbd").write_text(text + "...\n")
    return sum(map(len, names.values()))
