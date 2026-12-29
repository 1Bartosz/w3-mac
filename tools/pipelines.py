#!/usr/bin/env python3
"""The list of the engine's fixed pipelines, host/w3dx/pipelines.inc, from the shader caches of Mullion.

  tools/pipelines.py <game folder> <exe> <shaders_400.v183.db>... >host/w3dx/pipelines.inc

The port's cache is in $(getconf DARWIN_USER_CACHE_DIR)mullion/w3run-proto: it grows as the game is played. A list made
from it alone lacks what the port no longer makes with the game's own shaders (host/w3dx/shaders), so give older ones too.
Mullion records every pipeline the game makes, whole, in its shader cache (d3d12_pipeline_replay.cpp). This keeps
those whose shaders are all in the game's staticshaderDx12_0.cache or the exe, with a root signature that the engine
shares between many, and writes their state with the shaders' digests: no shader and no root signature gets out.
Lines, each a C string:
  common <word>:<hex>...      the graphics description's 32-bit words other than 0, as most pipelines have them
  c <root signature> <CS>
  g <root signature> <VS> <PS> <DS> <HS> <GS> <word>:<hex>... <input element>...
A root signature is the FNV-1a of its blob, a shader the digest in its container, - is none. An input element is
its name, index, format, slot, offset, class and step rate.
"""
import collections
import hashlib
import shutil
import sqlite3
import struct
import sys
import tempfile
from pathlib import Path

DESC = 656  # the size of the graphics description
PADDING = {25, 137, 141, 157, 163}  # its words that no field has: the game leaves anything there
STENCIL = 128  # two bytes of masks, and two that no field has
BIAS = (116, 117, 118)  # the depth bias: Metal takes it with the draws, so nothing more is compiled for another one,
DEPTH = 153  # unless there is no depth format here: Mullion may then add it in a shader
MANY = 7  # a root signature with fewer pipelines than this is one effect's own


def fnv(b: bytes) -> str:
    h = 0xcbf29ce484222325
    for x in b:
        h = (h ^ x) * 0x100000001b3 & (1 << 64) - 1
    return f"{h:016x}"


def containers(b: bytes):
    i = -4
    while (i := b.find(b"DXBC", i + 4)) >= 0 and i + 32 <= len(b):
        size, = struct.unpack_from("<I", b, i + 24)
        if 32 < size <= len(b) - i:
            yield b[i:i + size]


class Record:
    def __init__(self, b: bytes):
        self.b, self.at = b, 0

    def raw(self, n: int) -> bytes:
        self.at += n
        return self.b[self.at - n:self.at]

    def blob(self) -> bytes:
        return self.raw(int.from_bytes(self.raw(8), "little"))


def records(db: Path):
    with tempfile.TemporaryDirectory() as t:  # a copy, with its journal: the game may have it open
        for f in db.parent.glob(db.name + "*"):
            shutil.copy(f, t)
        c = sqlite3.connect(Path(t) / db.name)
        table, = c.execute("select name from sqlite_master where name like 'cache_%'").fetchone()
        for (v,) in c.execute(f"select value from {table}"):
            v = bytes(v)
            if len(v) > 29 and v[:4] == b"\1\0\0\0" and hashlib.sha1(v[:-20]).digest() == v[-20:]:
                yield Record(v[4:-20])
        c.close()


def main() -> int:
    if len(sys.argv) < 4:
        print(__doc__)
        return 2
    names: dict[bytes, str] = {b"": "-"}
    digests: dict[str, bytes] = {}
    for f in (Path(sys.argv[1]) / "content/content0/staticshaderDx12_0.cache", Path(sys.argv[2])):
        for s in containers(f.read_bytes()):
            d = s[4:20].hex()
            if digests.setdefault(d, s) == s:  # else the digest names two shaders, and the first is found
                names[s] = d
    found = set()
    for db in sys.argv[3:]:
        for r in records(Path(db)):
            compute = r.raw(1) == b"\1"
            signature = r.blob()
            desc = r.raw(56 if compute else DESC)
            codes = [r.blob() for _ in range(1 if compute else 7)]
            if not signature or any(c not in names for c in codes):
                continue
            shaders = [names[c] for c in codes]
            if compute:
                if not any(desc):
                    found.add(("c", fnv(signature), shaders[0], (), ()))
                continue
            words = struct.unpack(f"<{DESC // 4}I", desc)
            words = [0 if i in PADDING else w & 0xffff if i == STENCIL else w for i, w in enumerate(words)]
            if shaders[5:] != ["-", "-"] or r.blob():  # mesh shaders, stream output
                continue
            elements = []
            while r.at + 8 < len(r.b) and len(r.b) - r.at > 2:
                name = r.blob()[:-1].decode()
                elements.append((name, *struct.unpack("<6I", r.raw(32)[8:])))
            if r.b[r.at:] != b"\0\0":  # depth bounds, a later depth stencil description
                continue
            found.add(("g", fnv(signature), " ".join(shaders[:5]), tuple(words), tuple(elements)))
    kept = {}  # of those that differ in the bias alone, the first
    for x in sorted(found):
        kept.setdefault((x[:3], tuple(w for i, w in enumerate(x[3]) if i not in BIAS or not x[3][DEPTH]), x[4]), x)
    found = set(kept.values())
    many = {s for s, n in collections.Counter(x[1] for x in found).items() if n >= MANY}
    found = sorted(x for x in found if x[1] in many)
    graphics = [x[3] for x in found if x[0] == "g"]
    common = [collections.Counter(c).most_common(1)[0][0] for c in zip(*graphics)]
    print('// Written by tools/pipelines.py, which says what a line is. Do not edit.')
    print('"common', *(f"{i}:{w:x}" for i, w in enumerate(common) if w), end='",\n')
    for kind, signature, shaders, words, elements in found:
        state = [f"{i}:{w:x}" for i, (w, c) in enumerate(zip(words, common)) if w != c]
        print(f'"{" ".join([kind, signature, shaders, *state, *(str(v) for e in elements for v in e)])}",')
    print(f"{len(found)} pipelines, {len(many)} root signatures", file=sys.stderr)
    return 0


if __name__ == "__main__":
    sys.exit(main())
