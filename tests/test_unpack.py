#!/usr/bin/env python3
"""installer/unpack.py and how installer/install.py uses it, on a small archive made here in the format of GOG's offline
installer (Inno Setup 5.6.2): names, pieces across two .bin files, languages, and what is wrong with a download.

Usage: uv run tests/test_unpack.py"""
# /// script
# requires-python = ">=3.11"
# dependencies = ["capstone>=5", "pefile"]
# ///
import hashlib
import lzma
import random
import struct
import sys
import tempfile
import zlib
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
sys.path[:0] = [str(ROOT / "tools"), str(ROOT / "installer")]
import install  # noqa: E402
import unpack  # noqa: E402

BIN = 40_000  # bytes of a .bin
PIECE = 9_000


def text(*s: str) -> bytes:
    return b"".join(struct.pack("<I", 2 * len(x)) + x.encode("utf-16le") for x in s)


def block(b: bytes) -> bytes:
    lz = lzma.compress(b, lzma.FORMAT_RAW, filters=[{"id": lzma.FILTER_LZMA1, "lc": 3, "lp": 0, "pb": 2, "dict_size": 1 << 16}])
    b = bytes([93]) + struct.pack("<I", 1 << 16) + lz
    out = b"".join(struct.pack("<I", zlib.crc32(b[i:i + 4096])) + b[i:i + 4096] for i in range(0, len(b), 4096))
    head = struct.pack("<IB", len(out), 1)
    return struct.pack("<I", zlib.crc32(head)) + head + out


def archive(setup: Path, files: list[tuple[str, str, bytes]]) -> None:
    """<files>: name, languages, content."""
    md5 = lambda b: hashlib.md5(b).hexdigest()  # noqa: E731
    bins, records, places = [bytearray(12)], [], []
    for name, languages, data in files:
        pieces = [data[i:i + PIECE] for i in range(0, len(data), PIECE)]
        for i, p in enumerate(pieces):
            raw = zlib.compress(p)
            if len(bins[-1]) >= BIN - 4:
                bins.append(bytearray(12))
            first, offset, rest = len(bins) - 1, len(bins[-1]), b"zlb\x1a" + raw
            while rest:
                if len(bins[-1]) == BIN:
                    bins.append(bytearray(12))
                n = BIN - len(bins[-1])
                bins[-1] += rest[:n]
                rest = rest[n:]
            before = f"before_install('{md5(data)}', '{name}', {len(pieces)})" if i == 0 else ""
            check = "check_if_install('" + "".join(x + "#" for x in languages.split()) + "','32#64#','')"
            records.append(text("", f"{{tmp}}/{md5(raw)}", "", "", "", "", "", check, f"after_install('{md5(p)}', {len(raw)}, {len(p)})", before)
                           + struct.pack("<20siiqh4sB", bytes(20), len(places), 0, 0, -1, bytes(4), 0))
            places.append(struct.pack("<IIIqqq20sqIIH", first, len(bins) - 1, offset, 0, len(raw), len(raw), bytes(20), 0, 0, 0, 2))
    table = text(*["x"] * 34) + struct.pack("<16I", 1, 2, 1, 1, 1, 1, 1, len(records) + 1, len(places), *[0] * 7) + bytes(93)
    table += text(*["l"] * 10) + bytes(21) + 2 * (text("a", "b") + bytes(4)) + text("p") + text(*["t"] * 4) + bytes(30)
    table += text(*["c"] * 5) + bytes(42) + text(*["k"] * 6) + bytes(26) + text(*["d"] * 7) + bytes(27)
    table += text(*[""] * 10) + struct.pack("<20siiqh4sB", bytes(20), -1, 0, 0, -1, bytes(4), 1) + b"".join(records)
    head = bytes(100) + unpack.LOADER + struct.pack("<8I", 1, 0, 0, 0, 0, 200, 0, 0)
    setup.write_bytes(head.ljust(200, b"\0") + unpack.VERSION.ljust(64, b"\0") + block(table) + block(b"".join(places)))
    for i, b in enumerate(bins):
        b[:12] = unpack.SLICE + struct.pack("<I", len(b))
        setup.with_name(f"{setup.stem}-{i + 1}.bin").write_bytes(b)


def main() -> int:
    bad, r = [], random.Random(1)
    install.step = lambda part, text: None

    def expect(name: str, ok: bool) -> None:
        if not ok:
            bad.append(name)

    def fails(kind: str, what) -> bool:
        try:
            what()
        except unpack.Bad as e:
            return e.kind == kind
        except install.Wrong as e:
            return kind in str(e)
        return False
    exe, every = r.randbytes(50_000), "pl-PL en-US de-DE"
    files = [("bin\\x64_dx12\\witcher3.exe", every, exe), ("bin/x64_dx12/PhysX3Common_x64.dll", every, b"dll"), ("content\\big ś.bundle", every, r.randbytes(200_001)),
             ("content/pl.w3speech", "pl-PL", r.randbytes(20_000)), ("content/de.w3speech", "de-DE", r.randbytes(20_000)),
             ("game.info", "de-DE", b"de"), ("game.info", "en-US", b"en"), ("game.info", "pl-PL", b"pl")]
    sha = {"witcher3.exe": hashlib.sha256(exe).hexdigest(), "PhysX3Common_x64.dll": hashlib.sha256(b"dll").hexdigest()}
    with tempfile.TemporaryDirectory() as t:
        d = Path(t)
        setup = d / "setup_game_(1).exe"
        archive(setup, files)
        bins = sorted(d.glob("*.bin"))
        expect("several .bin files", len(bins) > 5)

        def tree(p: Path) -> dict:
            return {str(f.relative_to(p)): f.read_bytes() for f in p.rglob("*") if f.is_file()}

        def want(*names: str, info: bytes) -> dict:
            return {n.replace("\\", "/"): c for n, _, c in files if n.startswith(("bin", "content/", "content\\big")) and not n.endswith("speech") or n in names} | {"game.info": info}
        for language, speech, info in (("en-US", (), b"en"), ("pl-PL", ("content/pl.w3speech",), b"pl"), ("all", ("content/pl.w3speech", "content/de.w3speech"), b"en")):
            install.unpacked(setup, d / language, language, sha)
            expect(f"the files for {language}", tree(d / language) == want(*speech, info=info))
        # a second time: nothing to do; a folder with something else in it: refused; an interrupted one: finished
        install.unpacked(setup, d / "en-US", "en-US", sha)
        big = d / "en-US/content/big ś.bundle"
        big.unlink()
        expect("a folder that is not ours", fails("already", lambda: install.unpacked(setup, d / "en-US", "en-US", sha)))
        (d / "en-US" / install.MARK).touch()
        big.with_name(big.name + ".part").write_bytes(b"half")
        install.unpacked(setup, d / "en-US", "en-US", sha)
        expect("an interrupted unpacking goes on", tree(d / "en-US") == want(info=b"en"))
        expect("another version", fails("another version", lambda: install.unpacked(setup, d / "x", "en-US", sha | {"witcher3.exe": "0" * 64})) and not (d / "x").exists())
        # downloads
        b = bins[2]
        whole = b.read_bytes()

        def run() -> None:
            install.unpacked(setup, d / "y", "en-US", sha)
        b.unlink()
        expect("a .bin that is missing", fails("missing", run) and not (d / "y").exists())
        b.write_bytes(whole[:-1])
        expect("a .bin that is not whole", fails("incomplete", run) and not (d / "y").exists())
        b.write_bytes(whole[:20_000] + bytes([whole[20_000] ^ 1]) + whole[20_001:])
        expect("a wrong byte", fails("damaged", run))
        expect("no name for a file with a wrong byte", (d / "y" / install.MARK).exists() and all(c == want(info=b"en").get(n) for n, c in tree(d / "y").items()
                                                                                              if n != install.MARK and not n.endswith(".part")))
        b.write_bytes(whole)
        run()
        expect("after the right .bin came", {n: c for n, c in tree(d / "y").items()} == want(info=b"en"))
        (d / "other.exe").write_bytes(b"MZ" + bytes(1000))
        expect("another program", fails("not a setup", lambda: unpack.contents(d / "other.exe")))
        s = setup.read_bytes()
        (d / "new.exe").write_bytes(s.replace(b"(5.6.2)", b"(6.4.0)"))
        expect("another version of Inno Setup", fails("another format", lambda: unpack.contents(d / "new.exe")))
        (d / "cut.exe").write_bytes(s[:-50])
        expect("an exe that is not whole", fails("damaged", lambda: unpack.contents(d / "cut.exe")))
        for name in ("..\\x", "/etc/x", "C:\\x"):
            archive(d / "evil.exe", [(name, every, b"x")])
            expect(f"a file for {name}", fails("damaged", lambda: unpack.contents(d / "evil.exe")))
    print(f"{'FAIL' if bad else 'PASS'} the unpacking" + (f": {bad}" if bad else ""))
    return bool(bad)


if __name__ == "__main__":
    sys.exit(main())
