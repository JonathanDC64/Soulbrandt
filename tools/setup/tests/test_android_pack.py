"""Tests for the Android game pack (des_setup/android_pack.py, docs/203 s12): a game folder is packed (nested, mixed
case, an empty folder, an empty file, cache/ left out) and read back with a small reader of the format; the parts split
at the limit, a second run writes nothing, a changed file is written again, parts above the count go, names that
differ only by case are refused.

  cd tools/setup && python -m unittest tests.test_android_pack
"""
import hashlib
import os
import struct
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from des_setup import android, android_pack as ap, journal  # noqa: E402

LIMIT = 4 * 4096 + 100      # (a part holds four aligned pages and a bit: small enough to split a small game)


def read_pack(folder):
    """(header fields per part, entries by name, the parts' bytes): the format's reader."""
    folder = Path(folder)
    heads, parts = [], {}
    k = 1
    while (folder / f"game-{k}.pack").is_file():
        parts[k] = (folder / f"game-{k}.pack").read_bytes()
        h = parts[k]
        assert h[:8] == b"SBPACK01", h[:8]
        ver, num, cnt, n, ioff, isz = struct.unpack_from("<IIIIQQ", h, 8)
        heads.append((ver, num, cnt, n, ioff, isz, h[40:64]))
        k += 1
    first = heads[0]
    entries, p, order = {}, first[4], []
    for _ in range(first[3]):
        kind, part, nlen, zero, off, size, mtime = struct.unpack_from("<BBHIQQq", parts[1], p)
        name = parts[1][p + 32:p + 32 + nlen].decode("utf-8")
        p += 32 + nlen
        entries[name] = (kind, part, off, size, mtime)
        order.append(name)
    assert p == first[4] + first[5]
    return heads, entries, order, parts


class PackTest(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        root = Path(self.tmp.name)
        self.game, self.out = root / "game", root / "out"
        self.files = {
            "PS3_GAME/PARAM.SFO": b"sfo" * 10,
            "PS3_GAME/USRDIR/EBOOT.BIN": b"e" * 5000,
            "PS3_GAME/USRDIR/movie/Intro.pam": bytes(range(256)) * 40,
            "PS3_GAME/USRDIR/zero.bin": b"",
            "PS3_GAME/USRDIR/big.dat": b"b" * 9000,
            "PS3_GAME/Zed.txt": b"z",
        }
        for rel, data in self.files.items():
            p = self.game / rel
            p.parent.mkdir(parents=True, exist_ok=True)
            p.write_bytes(data)
        (self.game / "PS3_GAME" / "EmptyDir").mkdir()
        (self.game / "cache").mkdir()
        (self.game / "cache" / "junk.bin").write_bytes(b"j" * 100)

    def pack(self, limit=ap.PART_LIMIT, **kw):
        return ap.pack(self.game, self.out, limit=limit, **kw)

    def test_the_pack_reads_back(self):
        self.assertTrue(self.pack())
        heads, entries, order, parts = read_pack(self.out)
        self.assertEqual(len(parts), 1)
        self.assertEqual(heads[0][:3], (1, 1, 1))
        self.assertNotIn("cache", entries)
        self.assertFalse(any(n.lower().startswith("cache") for n in entries))
        self.assertEqual(entries["PS3_GAME/USRDIR/movie"][0], 1)
        self.assertEqual(entries["PS3_GAME/EmptyDir"][0], 1)
        self.assertEqual(entries["PS3_GAME/EmptyDir"][3], 0)
        self.assertEqual(entries["PS3_GAME/USRDIR/zero.bin"][3], 0)
        self.assertEqual(order, sorted(order, key=ap.sort_key))
        self.assertEqual(order[0], "PS3_GAME")                     # (a folder before what is in it)
        for rel, data in self.files.items():
            kind, part, off, size, mtime = entries[rel]
            self.assertEqual((kind, size), (0, len(data)))
            self.assertEqual(off % 4096, 0)
            self.assertEqual(parts[part][off:off + size], data, rel)
            self.assertEqual(mtime, int((self.game / rel).stat().st_mtime))
        first = heads[0]
        self.assertGreaterEqual(min(e[2] for e in entries.values() if e[0] == 0 and e[3]), first[4] + first[5])
        self.assertEqual(first[3], len(entries))

    def test_the_order_is_by_lowercase_ascii_bytes(self):
        (self.game / "PS3_GAME" / "USRDIR" / "Alpha.bin").write_bytes(b"a")
        (self.game / "PS3_GAME" / "USRDIR" / "beta.bin").write_bytes(b"b")
        self.pack()
        order = read_pack(self.out)[2]
        i = [order.index(f"PS3_GAME/USRDIR/{n}") for n in ("Alpha.bin", "beta.bin", "big.dat")]
        self.assertEqual(i, sorted(i))

    def test_the_stamp_is_the_sha256_of_the_sorted_lines_in_every_part(self):
        self.pack(LIMIT)
        heads, entries, order, parts = read_pack(self.out)
        h = hashlib.sha256()
        for rel in sorted((n for n in entries if entries[n][0] == 0), key=ap.sort_key):
            st = (self.game / rel).stat()
            h.update(f"{rel}\t{st.st_size}\t{st.st_mtime_ns}\n".encode())
        self.assertGreater(len(parts), 1)
        for i, hd in enumerate(heads, 1):
            self.assertEqual(hd[6], h.digest()[:24])
            self.assertEqual((hd[0], hd[1], hd[2]), (1, i, len(parts)))
            if i > 1:
                self.assertEqual((hd[3], hd[4], hd[5]), (0, 0, 0))

    def test_parts_split_at_the_limit_and_no_file_spans(self):
        self.pack(LIMIT)
        heads, entries, order, parts = read_pack(self.out)
        self.assertGreater(len(parts), 1)
        for k, b in parts.items():
            self.assertLessEqual(len(b), LIMIT)
        for rel, data in self.files.items():
            kind, part, off, size, mtime = entries[rel]
            self.assertEqual(parts[part][off:off + size], data, rel)
            self.assertLessEqual(off + size, len(parts[part]))

    def test_a_file_bigger_than_a_part_is_refused(self):
        with self.assertRaises(journal.StepFailed):
            self.pack(4096 + 100)

    def test_a_second_run_writes_nothing(self):
        self.assertTrue(self.pack())
        before = {p.name: p.stat().st_mtime_ns for p in self.out.iterdir()}
        self.assertFalse(self.pack())
        self.assertEqual(before, {p.name: p.stat().st_mtime_ns for p in self.out.iterdir()})

    def test_a_changed_file_is_written_again(self):
        self.pack()
        p = self.game / "PS3_GAME" / "Zed.txt"
        p.write_bytes(b"zz")
        os.utime(p, (1_700_000_000, 1_700_000_000))
        self.assertTrue(self.pack())
        entries, parts = read_pack(self.out)[1], read_pack(self.out)[3]
        kind, part, off, size, _ = entries["PS3_GAME/Zed.txt"]
        self.assertEqual(parts[part][off:off + size], b"zz")

    def test_a_damaged_or_missing_part_is_written_again(self):
        self.pack(LIMIT)
        (self.out / "game-2.pack").write_bytes(b"short")
        self.assertTrue(self.pack(LIMIT))
        (self.out / "game-2.pack").unlink()
        self.assertTrue(self.pack(LIMIT))
        self.assertFalse(self.pack(LIMIT))

    def test_cache_changes_do_not_matter(self):
        self.pack()
        (self.game / "cache" / "more.bin").write_bytes(b"m")
        self.assertFalse(self.pack())

    def test_parts_above_the_count_and_halves_go(self):
        self.pack(LIMIT)
        n = len(read_pack(self.out)[3])
        (self.out / f"game-{n + 1}.pack").write_bytes(b"old")
        (self.out / "game-1.pack.part").write_bytes(b"half")
        (self.out / "keep.txt").write_bytes(b"k")
        self.assertFalse(self.pack(LIMIT))
        self.assertFalse((self.out / f"game-{n + 1}.pack").exists())
        (self.out / f"game-{n + 1}.pack").write_bytes(b"old")
        (self.game / "PS3_GAME" / "Zed.txt").write_bytes(b"changed!")
        self.assertTrue(self.pack(LIMIT))
        self.assertFalse((self.out / f"game-{n + 1}.pack").exists())
        self.assertFalse((self.out / "game-1.pack.part").exists())
        self.assertTrue((self.out / "keep.txt").exists())
        self.assertFalse(list(self.out.glob("*.part")))

    def test_a_pack_with_fewer_parts_removes_the_extra(self):
        self.pack(LIMIT)
        self.assertGreater(len(read_pack(self.out)[3]), 1)
        self.assertTrue(self.pack())
        self.assertEqual(len(read_pack(self.out)[3]), 1)
        self.assertFalse((self.out / "game-2.pack").exists())

    def test_names_that_differ_by_case_are_refused(self):
        (self.game / "PS3_GAME" / "USRDIR" / "ZERO.BIN").write_bytes(b"x")
        if len({p.name for p in (self.game / "PS3_GAME" / "USRDIR").iterdir() if p.name.lower() == "zero.bin"}) < 2:
            self.skipTest("this file system keeps one name for both")
        with self.assertRaises(journal.StepFailed) as c:
            self.pack()
        self.assertIn("apart from capitals", str(c.exception))
        self.assertFalse(list(self.out.glob("game-*")) if self.out.exists() else [])

    def test_case_collision_in_scan(self):
        from unittest import mock
        class Fake:
            def __init__(self, name):
                self.name, self.path = name, str(self.game_path / name)

            def is_dir(self):
                return True

        Fake.game_path = self.game
        with mock.patch.object(ap.os, "scandir", lambda g: iter([Fake("Dir"), Fake("dir")])):
            with self.assertRaises(journal.StepFailed) as c:
                ap.scan(self.game)
        self.assertIn("apart from capitals", str(c.exception))
        self.assertEqual(ap.sort_key("A/b\u00c9"), "a/b\u00c9".encode())     # (only A-Z fold)

    def link(self, target: Path, at: Path) -> bool:
        """A folder link at `at` to `target`: a symlink, else (Windows, no right to make one) a junction."""
        try:
            os.symlink(target, at, target_is_directory=True)
            return True
        except (OSError, NotImplementedError):
            pass
        if os.name == "nt":
            r = subprocess.run(["cmd", "/c", "mklink", "/J", str(at), str(target)], capture_output=True)
            return r.returncode == 0
        return False

    def test_a_linked_folder_is_followed_and_a_loop_is_left_out(self):
        elsewhere = Path(self.tmp.name) / "elsewhere"
        elsewhere.mkdir()
        (elsewhere / "linked.bin").write_bytes(b"L" * 10)
        if not self.link(elsewhere, self.game / "PS3_GAME" / "Linked"):
            self.skipTest("this system makes no folder links")
        self.link(self.game, self.game / "PS3_GAME" / "Loop")          # (back to a folder above: left out)
        self.pack()
        entries, parts = read_pack(self.out)[1], read_pack(self.out)[3]
        kind, part, off, size, _ = entries["PS3_GAME/Linked/linked.bin"]
        self.assertEqual(parts[part][off:off + size], b"L" * 10)
        self.assertFalse(any(n.startswith("PS3_GAME/Loop") for n in entries))

    def test_a_linked_folder_is_followed_in_the_scan_with_a_mocked_loop(self):
        from unittest import mock
        real = os.path.realpath
        with mock.patch.object(ap.os.path, "realpath", lambda p: real(self.game) if str(p).endswith("Back") else real(p)):
            (self.game / "PS3_GAME" / "Back").mkdir()
            (self.game / "PS3_GAME" / "Back" / "x.bin").write_bytes(b"x")
            names = [e.name for e in ap.scan(self.game)]
        self.assertIn("PS3_GAME/USRDIR/EBOOT.BIN", names)
        self.assertFalse(any(n.startswith("PS3_GAME/Back") for n in names))

    def test_halves_go_when_up_to_date_and_after_a_failed_write(self):
        self.pack()
        (self.out / "game-1.pack.part").write_bytes(b"half")
        self.assertFalse(self.pack())
        self.assertFalse((self.out / "game-1.pack.part").exists())
        (self.game / "PS3_GAME" / "Zed.txt").write_bytes(b"changed")
        from unittest import mock
        with mock.patch.object(ap, "_copy", side_effect=OSError(5, "boom")):
            with self.assertRaises(OSError):
                self.pack()
        self.assertFalse(list(self.out.glob("*.part")))

    def test_a_full_disk_while_writing_says_how_much_room_it_needs(self):
        import errno
        from unittest import mock
        with mock.patch.object(ap, "_copy", side_effect=OSError(errno.ENOSPC, "full")):
            with self.assertRaises(journal.StepFailed) as c:
                self.pack()
        self.assertIn("free on", str(c.exception))
        self.assertFalse(list(self.out.glob("*.part")))

    def test_progress_reaches_the_total_in_bytes(self):
        seen = []
        self.pack(progress=lambda d, t: seen.append((d, t)))
        total = sum(len(d) for d in self.files.values())
        self.assertEqual(seen[-1], (total, total))
        self.assertIn((total, total), seen)
        self.assertEqual([d for d, _ in seen], sorted(d for d, _ in seen))

    def test_the_modules_stamp_goes_first_when_the_pack_is_written(self):
        folder = android.copy_folder(self.out)
        folder.mkdir(parents=True)
        (folder / android.MODULE_STAMP).write_text("s")
        self.assertTrue(android.pack_game(self.game, self.out))
        self.assertFalse((folder / android.MODULE_STAMP).exists())
        self.assertTrue((folder / "game-1.pack").is_file())
        (folder / android.MODULE_STAMP).write_text("s")
        self.assertFalse(android.pack_game(self.game, self.out))      # (up to date: the stamp stays)
        self.assertTrue((folder / android.MODULE_STAMP).exists())

    def test_not_enough_free_space_says_so_and_writes_nothing(self):
        from unittest import mock
        with mock.patch.object(ap, "_free", lambda p: 10):
            with self.assertRaises(journal.StepFailed) as c:
                self.pack()
        self.assertIn("free", str(c.exception))
        self.assertFalse(list(self.out.glob("game-*")) if self.out.exists() else [])


if __name__ == "__main__":
    unittest.main()
