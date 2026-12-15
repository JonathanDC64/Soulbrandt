"""The game pack for the phone (docs/203 s12): the game folder as a few big files, game-1.pack ... game-N.pack, written
straight into the folder the player copies onto the phone. Thousands of small files take hours over a USB cable; a
few big ones take minutes, and the app reads the game from them as it is (no unpacking, no extra space).

Format (version 1, all little-endian):
  every part starts with a 64-byte header: 0 "SBPACK01"; 8 u32 version (1); 12 u32 part number (1-based);
  16 u32 part count; 20 u32 entry count (part 1; else 0); 24 u64 index offset (part 1; else 0); 32 u64 index size
  (part 1; else 0); 40 the first 24 bytes of the pack's stamp (the same in every part).
  The index (part 1, right after the header): one record per entry, sorted by the name with A-Z made lowercase (byte
  order): u8 kind (0 file, 1 folder), u8 part, u16 name length, u32 0, u64 offset, u64 size, s64 mtime (Unix
  seconds), then the name (UTF-8, "/" between parts, relative to the game folder, original case). Folders are
  listed too (size 0, offset 0); so is an empty file (offset 0).
  Data: a file's bytes at its offset in its part, offsets aligned to 4096; no file spans two parts; a part is at
  most PART_LIMIT bytes.
  The stamp: SHA-256 over the sorted lines "<name>\\t<size>\\t<mtime_ns>\\n" of the files packed.

The game folder's top-level cache/ is left out. Names that differ only by case are refused (the phone's storage
would not tell them apart). The parts are written through .part files; when every part on disk already carries the
new stamp (and the right number, count and size) nothing is written, and parts above the count are removed.
"""
import errno
import hashlib
import os
import re
import shutil
import struct
from pathlib import Path

from . import journal

STEP = "android:pack"
MAGIC = b"SBPACK01"
VERSION = 1
HEADER = 64
ALIGN = 4096
PART_LIMIT = 2 << 30            # (2 GiB: FAT32 cards and 32-bit sizes over MTP)
STAMP_LEN = 24
LEFT_OUT = ("cache",)           # (the game folder's top-level folders that stay out)
NAME = "game-{}.pack"
PART_FILE = re.compile(r"^game-([0-9]+)\.pack(\.part)?$")
CHUNK = 4 << 20
GB = 1 << 30
_LOWER = bytes((c + 32) if 65 <= c <= 90 else c for c in range(256))


def part_name(k: int) -> str:
    return NAME.format(k)


def sort_key(name: str) -> bytes:
    """The index order: the UTF-8 bytes with A-Z made lowercase."""
    return name.encode("utf-8").translate(_LOWER)


class Entry:
    __slots__ = ("name", "folder", "size", "mtime_ns", "path", "part", "offset")

    def __init__(self, name, folder, size=0, mtime_ns=0, path=None):
        self.name, self.folder, self.size, self.mtime_ns, self.path = name, folder, size, mtime_ns, path
        self.part, self.offset = 1, 0

    def record(self) -> bytes:
        nb = self.name.encode("utf-8")
        return struct.pack("<BBHIQQq", 1 if self.folder else 0, self.part, len(nb), 0, self.offset, self.size,
                           self.mtime_ns // 1_000_000_000) + nb


def scan(game) -> list:
    """The entries of the game folder, sorted as the index is. Raises journal.StepFailed (a sentence for the player)
    for a name that is not UTF-8 or too long, or two names that differ only by case."""
    game = Path(game)
    found, seen = [], {}

    def add(e):
        try:
            k = sort_key(e.name)
        except UnicodeEncodeError:
            raise journal.StepFailed(STEP, f"A file name in the game folder cannot be copied to the phone: {e.name!r}.")
        if len(k) > 0xFFFF:
            raise journal.StepFailed(STEP, f"A file name in the game folder is too long: {e.name[:80]}...")
        if k in seen:
            raise journal.StepFailed(STEP, f"Two files in the game folder have the same name apart from capitals: "
                                           f"{seen[k]} and {e.name}. The phone cannot keep both.")
        seen[k] = e.name
        found.append((k, e))

    def walk(folder: Path, rel: str, above: frozenset):
        """One folder: its links to folders (and junctions) are followed; one that leads back to a folder above it
        (a loop) is left out."""
        try:
            kids = sorted(os.scandir(folder), key=lambda d: d.name)
        except OSError:
            return
        for d in kids:
            name = f"{rel}/{d.name}" if rel else d.name
            try:
                is_dir = d.is_dir()           # (follows links)
            except OSError:
                continue
            if is_dir:
                if not rel and d.name.lower() in LEFT_OUT:
                    continue
                real = os.path.realpath(d.path)
                if real in above:
                    continue
                add(Entry(name, True))
                walk(Path(d.path), name, above | {real})
                continue
            try:
                st = d.stat()
            except OSError:
                continue
            add(Entry(name, False, st.st_size, st.st_mtime_ns, Path(d.path)))

    walk(game, "", frozenset({os.path.realpath(game)}))
    found.sort(key=lambda t: t[0])
    return [e for _, e in found]


def stamp_of(entries) -> bytes:
    h = hashlib.sha256()
    for e in entries:
        if not e.folder:
            h.update(f"{e.name}\t{e.size}\t{e.mtime_ns}\n".encode("utf-8"))
    return h.digest()


def layout(entries, limit=PART_LIMIT) -> int:
    """Gives each file its part and offset (no file spans two parts, offsets aligned); returns the part count."""
    index_size = sum(32 + len(e.name.encode("utf-8")) for e in entries)
    part, off = 1, _align(HEADER + index_size)
    for e in entries:
        if e.folder or e.size == 0:
            e.part, e.offset = 1, 0
            continue
        if e.size > limit - ALIGN:
            raise journal.StepFailed(STEP, f"A game file is too big for the phone's storage: {e.name}.")
        if off + e.size > limit and off > ALIGN:
            part, off = part + 1, ALIGN
        e.part, e.offset = part, off
        off = _align(off + e.size)
    return part


def _align(n: int) -> int:
    return (n + ALIGN - 1) // ALIGN * ALIGN


def _header(part, count, n_entries, index_off, index_size, stamp) -> bytes:
    return (MAGIC + struct.pack("<IIIIQQ", VERSION, part, count, n_entries, index_off, index_size)
            + stamp[:STAMP_LEN])


def _lengths(entries, count) -> list:
    """Each part's size in bytes: the end of its last file (part 1: the index at least)."""
    index_size = sum(32 + len(e.name.encode("utf-8")) for e in entries)
    size = [0] * (count + 1)
    size[1] = HEADER + index_size
    for k in range(2, count + 1):
        size[k] = HEADER
    for e in entries:
        if not e.folder and e.size:
            size[e.part] = max(size[e.part], e.offset + e.size)
    return size


def _up_to_date(out: Path, count, stamp, size) -> bool:
    for k in range(1, count + 1):
        p = out / part_name(k)
        try:
            if p.stat().st_size != size[k]:
                return False
            with open(p, "rb") as f:
                h = f.read(HEADER)
        except OSError:
            return False
        if len(h) != HEADER or h[:8] != MAGIC:
            return False
        ver, num, cnt = struct.unpack_from("<III", h, 8)
        if (ver, num, cnt) != (VERSION, k, count) or h[40:40 + STAMP_LEN] != stamp[:STAMP_LEN]:
            return False
    return True


def _free(path: Path) -> int:
    p = Path(path)
    while not p.exists() and p.parent != p:
        p = p.parent
    return shutil.disk_usage(p).free


def pack(game, out, limit=PART_LIMIT, progress=None, note=None, clear_first=()) -> bool:
    """The game folder as parts game-1.pack ... in the folder out (the docstring). progress(done, total) counts bytes;
    clear_first: files in out removed before the first byte is written (the module's stamp: a folder cut off while
    the pack is half written must not look ready). Returns True when it wrote the parts, False when they were
    up to date. Raises journal.StepFailed, its message a sentence for the player."""
    game, out = Path(game), Path(out)
    progress = progress or (lambda done, total: None)
    note = note or (lambda s: None)
    if not game.is_dir():
        raise journal.StepFailed(STEP, "The game folder is missing.")
    entries = scan(game)
    count = layout(entries, limit)
    stamp = stamp_of(entries)
    size = _lengths(entries, count)
    total = sum(e.size for e in entries if not e.folder)
    n_files = sum(1 for e in entries if not e.folder)
    if _up_to_date(out, count, stamp, size):
        _remove_stale(out, count)
        _remove_halves(out)
        note(f"ok   the game pack is up to date ({count} parts, {n_files} files)")
        progress(max(1, total), max(1, total))
        return False
    out.mkdir(parents=True, exist_ok=True)
    _remove_halves(out)                                   # (a stopped run's halves: their room counts as free)
    _remove_stale(out, count)                             # (parts of an older, bigger pack: so does theirs)
    old = sum(_size(out / part_name(k)) for k in range(1, count + 1))
    need = max(sum(size) - old, min(sum(size), limit))
    free = _free(out)
    if free < need:
        raise _no_room(out, need, free)
    for name in clear_first:
        (out / name).unlink(missing_ok=True)
    index = b"".join(e.record() for e in entries)
    done = [0]
    progress(0, max(1, total))
    try:
        for k in range(1, count + 1):
            mine = [e for e in entries if not e.folder and e.size and e.part == k]
            mine.sort(key=lambda e: e.offset)
            head = _header(k, count, len(entries) if k == 1 else 0, HEADER if k == 1 else 0,
                           len(index) if k == 1 else 0, stamp)
            dst = out / (part_name(k) + ".part")
            with open(dst, "wb") as f:
                f.write(head)
                if k == 1:
                    f.write(index)
                for e in mine:
                    _pad(f, e.offset)
                    _copy(e, f, done, total, progress)
                _pad(f, size[k])
            os.replace(dst, out / part_name(k))
    except OSError as e:
        if e.errno == errno.ENOSPC:
            raise _no_room(out, need, _free(out)) from e
        raise
    finally:
        _remove_halves(out)
    note(f"ok   the game pack: {n_files} files in {count} parts, {total // (1 << 20)} MB")
    progress(max(1, total), max(1, total))
    return True


def _no_room(out: Path, need: int, free: int) -> journal.StepFailed:
    where = out.drive or str(out)
    return journal.StepFailed(STEP, f"Setup needs about {need / GB:.1f} GB free on {where} for the game. "
                                    f"{free / GB:.1f} GB is free.")


def _remove_halves(out: Path):
    """Every game-K.pack.part: a stopped or failed write's."""
    if not out.is_dir():
        return
    for p in out.iterdir():
        m = PART_FILE.match(p.name)
        if m and m.group(2):
            p.unlink(missing_ok=True)


def _size(p: Path) -> int:
    try:
        return p.stat().st_size
    except OSError:
        return 0


def _pad(f, to: int):
    n = to - f.tell()
    while n > 0:
        m = min(n, CHUNK)
        f.write(bytes(m))
        n -= m


def _copy(e: Entry, f, done, total, progress):
    left = e.size
    with open(e.path, "rb") as src:
        while left > 0:
            b = src.read(min(CHUNK, left))
            if not b:
                break
            f.write(b)
            left -= len(b)
            done[0] += len(b)
            progress(done[0], max(1, total))
        if left or src.read(1):
            raise journal.StepFailed(STEP, f"A game file changed while it was copied: {e.name}. Run this again.")


def _remove_stale(out: Path, count: int):
    if not out.is_dir():
        return
    for p in out.iterdir():
        m = PART_FILE.match(p.name)
        if m and int(m.group(1)) > count:
            p.unlink(missing_ok=True)
