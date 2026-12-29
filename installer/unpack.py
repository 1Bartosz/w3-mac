"""Unpacks the game from GOG's offline installer: setup_<game>.exe and the setup_<game>-<n>.bin beside it.

  python3 unpack.py <setup.exe> <folder for the game> [--language pl-PL|all]

It is an Inno Setup archive (5.6.2 for the game's 5.02). Two tables in the exe list the files and where their data are.
GOG cuts every file of the game into pieces of up to 10 MiB, each packed with zlib, and writes in the calls that the
setup makes before and after a piece which file it belongs to and what its MD5 is. Only those pieces are unpacked here:
the rest is what Windows needs (GOG's own pictures, Microsoft's libraries).

A file gets its name when all its pieces were right, so an unpacking that stopped goes on from there."""
import argparse
import concurrent.futures as cf
import hashlib
import lzma
import os
import re
import struct
import sys
import threading
import zlib
from pathlib import Path, PurePosixPath
from typing import Callable, NamedTuple

LOADER = b"rDlPtS\xcd\xe6\xd7{\x0b*"
VERSION = b"Inno Setup Setup Data (5.6.2) (u)"
SLICE = b"idska32\x1a"  # starts every .bin; then its size
CHUNK = b"zlb\x1a"      # stands before the data of a piece


class Bad(Exception):
    """What is wrong with the archive; .kind is for a message in the user's language, .name the file."""
    def __init__(self, kind: str, name: str = ""):
        super().__init__(f"{kind}: {name}" if name else kind)
        self.kind, self.name = kind, name


class Piece(NamedTuple):
    at: int        # in the file of the game
    size: int      # unpacked
    md5: str       # of the unpacked
    slice: int     # the .bin, from 0
    offset: int    # in it, of CHUNK
    packed: int


class File(NamedTuple):
    name: str
    size: int
    languages: frozenset  # none: for every one
    pieces: list


def block(b: bytes, at: int) -> tuple[bytes, int]:
    """A compressed block of the setup's tables, and where the next one starts."""
    crc, size, packed = struct.unpack_from("<IIB", b, at)
    if zlib.crc32(b[at + 4:at + 9]) != crc:
        raise Bad("damaged")
    at += 9
    end, out = at + size, bytearray()
    while at < end:
        crc, = struct.unpack_from("<I", b, at)
        part = b[at + 4:min(at + 4100, end)]
        if zlib.crc32(part) != crc:
            raise Bad("damaged")
        out += part
        at += 4 + len(part)
    if not packed:
        return bytes(out), end
    p = out[0]
    lz = {"id": lzma.FILTER_LZMA1, "lc": p % 9, "lp": p // 9 % 5, "pb": p // 45, "dict_size": struct.unpack_from("<I", out, 1)[0]}
    return lzma.LZMADecompressor(lzma.FORMAT_RAW, filters=[lz]).decompress(bytes(out[5:])), end


class Table:
    """Reads the records of the first table one after another."""
    def __init__(self, b: bytes):
        self.b, self.at = b, 0

    def skip(self, strings: int, rest: int = 0) -> None:
        for _ in range(strings):
            self.at += 4 + struct.unpack_from("<I", self.b, self.at)[0]
        self.at += rest

    def text(self) -> str:
        start = self.at + 4
        self.skip(1)
        return self.b[start:self.at].decode("utf-16le")

    def ints(self, form: str) -> tuple:
        v = struct.unpack_from("<" + form, self.b, self.at)
        self.at += struct.calcsize("<" + form)
        return v


def contents(setup: Path) -> list[File]:
    """The files of the game in the archive."""
    b = setup.read_bytes()
    at = b.find(LOADER)
    if at < 0:
        raise Bad("not a setup", setup.name)
    start = struct.unpack_from("<12s8I", b, at)[6]
    if not b.startswith(VERSION, start):
        raise Bad("another format", setup.name)
    try:
        table, at = block(b, start + 64)
        places, _ = block(b, at)
        return listed(Table(table), places)
    except (struct.error, IndexError, lzma.LZMAError, UnicodeDecodeError) as e:
        raise Bad("damaged", setup.name) from e


def listed(t: Table, places: bytes) -> list[File]:
    t.skip(34)  # the setup's own strings
    languages, messages, permissions, types, components, tasks, folders, files, *_ = t.ints("16I")
    t.skip(0, 93)
    for count, strings, rest in ((languages, 10, 21), (messages, 2, 4), (permissions, 1, 0), (types, 4, 30), (components, 5, 42),
                                 (tasks, 6, 26), (folders, 7, 27)):
        for _ in range(count):
            t.skip(strings, rest)
    out, left = [], 0
    for _ in range(files):
        t.skip(7)
        check, after, before = t.text(), t.text(), t.text()
        place = t.ints("20siiqh4sB")[1]
        if m := re.fullmatch(r"before_install\('(\w{32})', '([^']+)', (\d+)\)", before):
            if left:
                raise Bad("damaged")
            name, left = PurePosixPath(m[2].replace("\\", "/")), int(m[3])
            if name.is_absolute() or ".." in name.parts or ":" in str(name):
                raise Bad("damaged", str(name))
            tags = re.match(r"check_if_install\('([^']*)'", check)
            out.append(File(str(name), 0, frozenset(filter(None, tags[1].split("#"))) if tags else frozenset(), []))
        if m := re.fullmatch(r"after_install\('(\w{32})', (\d+), (\d+)\)", after):
            if not left:
                raise Bad("damaged")
            first, _, offset, inside, _, packed = struct.unpack_from("<IIIqqq", places, 74 * place)
            if inside or packed != int(m[2]):
                raise Bad("damaged", out[-1].name)
            f = out[-1]
            f.pieces.append(Piece(f.size, int(m[3]), m[1], first, offset, packed))
            out[-1] = f._replace(size=f.size + int(m[3]))
            left -= 1
    if left or not out:
        raise Bad("damaged" if out else "not the game")
    return out


def chosen(files: list[File], language: str) -> list[File]:
    """English and one language more, as GOG's setup does it, or "all". Of files with one name for each language, one."""
    own = "en-US" if language == "all" else language
    best: dict[str, File] = {}
    for f in files:
        if language != "all" and f.languages and not f.languages & {"en-US", own}:
            continue
        old = best.get(f.name.lower())
        if old is None or own in f.languages and own not in old.languages:
            best[f.name.lower()] = f
    return list(best.values())


class Slices:
    """The .bin files, read as one: a piece may start in one and end in the next."""
    def __init__(self, setup: Path, files: list[File]):
        self.paths = [setup.with_name(f"{setup.stem}-{n + 1}.bin") for n in range(1 + max(p.slice for f in files for p in f.pieces))]
        self.fds: list[int] = []
        self.sizes: list[int] = []
        if missing := [p.name for p in self.paths if not p.is_file()]:
            raise Bad("missing", ", ".join(missing))
        try:
            for p in self.paths:
                self.fds.append(os.open(p, os.O_RDONLY))
                head = os.pread(self.fds[-1], 12, 0)
                self.sizes.append(os.fstat(self.fds[-1]).st_size)
                if head[:8] != SLICE or struct.unpack("<I", head[8:])[0] != self.sizes[-1]:
                    raise Bad("incomplete", p.name)
        except BaseException:
            self.close()
            raise

    def close(self) -> None:
        for fd in self.fds:
            os.close(fd)
        self.fds = []

    def read(self, n: int, at: int, size: int) -> bytes:
        out = bytearray()
        while size:
            if n >= len(self.fds):
                raise Bad("damaged", self.paths[-1].name)
            part = os.pread(self.fds[n], min(size, self.sizes[n] - at), at)
            if not part and at < self.sizes[n]:
                raise Bad("damaged", self.paths[n].name)
            out += part
            size -= len(part)
            at += len(part)
            if at >= self.sizes[n]:
                n, at = n + 1, 12
        return bytes(out)

    def piece(self, p: Piece) -> bytes:
        raw = self.read(p.slice, p.offset, 4 + p.packed)
        try:
            data = zlib.decompress(raw[4:], bufsize=max(p.size, 1)) if raw[:4] == CHUNK else b""
        except zlib.error:
            data = b""
        if len(data) != p.size or hashlib.md5(data, usedforsecurity=False).hexdigest() != p.md5:
            raise Bad("damaged", self.paths[p.slice].name)
        return data


def missing_size(files: list[File], to: Path) -> int:
    """Bytes still to be written."""
    return sum(f.size for f in files if not whole(f, to))


def whole(f: File, to: Path) -> bool:
    p = to / f.name
    return p.is_file() and p.stat().st_size == f.size


def unpack(setup: Path, files: list[File], to: Path, progress: Callable[[int, int], None] = lambda done, all_: None) -> None:
    """Writes the files that are not there yet. Pieces of all of them go at the same time, each to its place."""
    files = [f for f in files if not whole(f, to)]
    size, done, lock = sum(f.size for f in files), 0, threading.Lock()
    if not files:
        return
    slices = Slices(setup, files)
    wrong: list[BaseException] = []  # the first is what went wrong; after it the other pieces give up

    def one(fd: int, p: Piece) -> None:
        nonlocal done
        if wrong:
            raise wrong[0]
        try:
            data, at = memoryview(slices.piece(p)), p.at
            while data:
                n = os.pwrite(fd, data, at)
                data, at = data[n:], at + n
        except BaseException as e:
            wrong.append(e)
            raise
        with lock:
            done += p.size
            progress(done, size)

    waiting: list[tuple] = []

    def finish() -> None:
        f, part, fd, work = waiting.pop(0)
        cf.wait(work)
        os.close(fd)
        for w in work:
            w.result()  # raises what went wrong
        part.replace(to / f.name)

    with cf.ThreadPoolExecutor(min(8, os.cpu_count() or 1)) as pool:
        try:
            for f in files:
                path = to / f.name
                path.parent.mkdir(parents=True, exist_ok=True)
                part = path.with_name(path.name + ".part")
                fd = os.open(part, os.O_WRONLY | os.O_CREAT | os.O_TRUNC, 0o644)
                waiting.append((f, part, fd, [pool.submit(one, fd, p) for p in f.pieces]))
                if len(waiting) > 64:  # open files
                    finish()
            while waiting:
                finish()
        except BaseException as e:
            wrong.append(e)
            for _, _, fd, work in waiting:
                cf.wait(work)
                os.close(fd)
            raise wrong[0]
        finally:
            slices.close()


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("setup", type=Path)
    ap.add_argument("to", type=Path)
    ap.add_argument("--language", default="all")
    a = ap.parse_args()
    try:
        files = chosen(contents(a.setup), a.language)
        print(f"{len(files)} files, {sum(f.size for f in files) / 1e9:.1f} GB", flush=True)
        unpack(a.setup, files, a.to)
    except Bad as e:
        print(f"[RED] {e}")
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
