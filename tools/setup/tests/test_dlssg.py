"""Tests for the DLSS frame generation job (des_setup/dlssg.py): the pin table, the licence gate and the combined licence
text, skipping when built, the release zip's range reader, and the build's commands. No network and no compiler: the
downloads are stand-ins.

  cd tools/setup && python -m unittest tests.test_dlssg
"""
import hashlib
import json
import os
import random
import re
import subprocess
import sys
import tempfile
import unittest
import zipfile
from io import BytesIO
from pathlib import Path
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from des_setup import __main__ as cli, dlssg, fetch, journal  # noqa: E402

PINS = dlssg.load_pins()
SHA = lambda b: hashlib.sha256(b).hexdigest()  # noqa: E731


def licence_bytes(name):
    return f"licence of {name}  \r\nsecond line\t\r\n\r\n\r\n".encode()


def stand_in_pins():
    """The pin table with small, known sizes: the licences' are the stand-in's texts, their combined sum is pinned
    again, and every other file is one byte."""
    p = json.loads(json.dumps(PINS))
    for f in p["licences"]:
        f["size"] = len(licence_bytes(f["path"]))
        f["sha256"] = SHA(licence_bytes(f["path"]))
    for f in [p["model"]] + p["headers"] + p["dlls"]:
        f["size"], f["sha256"] = 1, SHA(b"x")
    p["licence_sha256"] = SHA(dlssg.licence_text(p, {f["path"]: licence_bytes(f["path"]) for f in p["licences"]}))
    return p


class Fetched:
    """fetch.fetch's stand-in: records what was asked for, writes the licences' stand-in texts and one byte for the rest."""

    def __init__(self):
        self.asked = []

    def __call__(self, e, cache, progress=None, allow_http=False, timeout=60, note=None, dest=None):
        self.asked.append(e["name"])
        Path(dest).parent.mkdir(parents=True, exist_ok=True)
        Path(dest).write_bytes(licence_bytes(e["name"]) if "licences" in Path(dest).parts else b"x")
        return Path(dest)


def fake_dlls(data, pins, progress=None, note=None, fetch_fn=None):
    """fetch_dlls' stand-in."""
    cache = dlssg.cache_dir(data, pins)
    for f in pins["dlls"]:
        (cache / f["path"]).parent.mkdir(parents=True, exist_ok=True)
        (cache / f["path"]).write_bytes(b"x")
    return {}


class PinTable(unittest.TestCase):
    def test_the_five_dlls_the_headers_and_the_licences_are_pinned_by_size_and_sum(self):
        self.assertEqual([Path(f["path"]).name for f in PINS["dlls"]],
                         ["sl.interposer.dll", "sl.common.dll", "sl.dlss_g.dll", "sl.reflex.dll", "sl.pcl.dll"])
        self.assertEqual(len(PINS["headers"]), 12)
        self.assertEqual({Path(f["path"]).name for f in PINS["headers"]},
                         {"sl.h", "sl_dlss_g.h", "sl_pcl.h", "sl_reflex.h", "sl_struct.h", "sl_consts.h",
                          "sl_version.h", "sl_result.h", "sl_appidentity.h", "sl_device_wrappers.h", "sl_core_api.h",
                          "sl_core_types.h"})
        self.assertEqual([f["save_as"] for f in PINS["licences"]],
                         ["nvngx_dlss.license.txt", "reflex.license.txt", "license.txt"])
        files = [PINS["model"]] + PINS["licences"] + PINS["headers"] + PINS["dlls"]
        paths = [f["path"] for f in files]
        self.assertEqual(len(paths), len(set(paths)))
        for f in files + [PINS["zip"]]:
            self.assertRegex(f["sha256"], r"\A[0-9a-f]{64}\Z", f.get("path", "zip"))
            self.assertGreater(f["size"], 0, f.get("path", "zip"))
        self.assertEqual(sum(f["size"] for f in PINS["headers"]), 105083)
        self.assertRegex(PINS["licence_sha256"], r"\A[0-9a-f]{64}\Z")

    def test_two_tags_on_https(self):
        self.assertEqual(PINS["dlss_base"], f"https://raw.githubusercontent.com/NVIDIA/DLSS/{PINS['dlss_tag']}/")
        self.assertEqual(PINS["streamline_base"],
                         f"https://raw.githubusercontent.com/NVIDIA-RTX/Streamline/{PINS['streamline_tag']}/")
        self.assertTrue(PINS["zip"]["url"].startswith("https://github.com/NVIDIA-RTX/Streamline/releases/download/"
                                                      f"{PINS['streamline_tag']}/"))
        for kind in ("model", "licence", "header"):
            for e, rel in dlssg.items(PINS, kind):
                self.assertTrue(e["url"].startswith("https://"), e["url"])
                self.assertFalse(rel.startswith("/") or ".." in rel.split("/"), rel)
        e, rel = dlssg.items(PINS, "model")[0]
        self.assertEqual((e["url"], rel), (PINS["dlss_base"] + "lib/Windows_x86_64/rel/nvngx_dlssg.dll",
                                           "lib/Windows_x86_64/rel/nvngx_dlssg.dll"))
        e, rel = dlssg.items(PINS, "licence")[2]
        self.assertEqual((e["url"], rel), (PINS["streamline_base"] + "license.txt", "licences/license.txt"))

    def test_every_licence_has_a_name_and_a_page_at_the_pinned_tag(self):
        # (the game's licence screen shows each by its title with a link, and keys its receipt to licence_sha256)
        self.assertEqual(PINS["page_base"],
                         f"https://github.com/NVIDIA-RTX/Streamline/blob/{PINS['streamline_tag']}/")
        for f in PINS["licences"]:
            self.assertTrue(f["title"].strip(), f["path"])

    def test_nothing_of_nvidias_is_in_the_tree(self):
        here = Path(dlssg.__file__).parent
        names = {p.name.lower() for p in here.iterdir()}
        self.assertFalse(names & {"nvngx_dlssg.dll", "sl.interposer.dll", "sl.h", "license.txt", "licence.txt"})

    def test_an_unsafe_path_is_refused(self):
        with tempfile.TemporaryDirectory() as t:
            p = Path(t) / "dlssg.json"
            bad = json.loads(json.dumps(PINS))
            bad["headers"][0]["path"] = "../x"
            p.write_text(json.dumps(bad), encoding="utf-8")
            with self.assertRaises(ValueError):
                dlssg.load_pins(p)
            bad = json.loads(json.dumps(PINS))
            bad["licences"][0]["save_as"] = "a/b.txt"
            p.write_text(json.dumps(bad), encoding="utf-8")
            with self.assertRaises(ValueError):
                dlssg.load_pins(p)


class Gate(unittest.TestCase):
    def test_only_the_combined_licences_sum_is_accepted(self):
        sha = dlssg.licence_sha(PINS)
        dlssg.check_accept(PINS, sha)
        dlssg.check_accept(PINS, sha.upper() + "\n")
        for bad in (None, "", "yes", sha[:-1], "0" * 64, PINS["model"]["sha256"], PINS["licences"][0]["sha256"]):
            with self.assertRaises(dlssg.Refused, msg=bad):
                dlssg.check_accept(PINS, bad)

    def test_nothing_is_fetched_before_it(self):
        with tempfile.TemporaryDirectory() as t:
            got = Fetched()
            with self.assertRaises(dlssg.Refused):
                dlssg.run(t, accept="no", fetch_fn=got)
            with self.assertRaises(dlssg.Refused):
                dlssg.run(t, fetch_fn=got)
            self.assertEqual(got.asked, [])
            self.assertFalse((Path(t) / "downloads").exists())

    def test_the_licences_alone_are_fetched_for_showing(self):
        pins = stand_in_pins()
        with tempfile.TemporaryDirectory() as t:
            got = Fetched()
            r = dlssg.run(t, licence_only=True, pins=pins, fetch_fn=got)
            self.assertEqual(got.asked, [f["path"] for f in pins["licences"]])
            self.assertEqual(r.state, "licence")
            self.assertEqual(r.path, dlssg.licence_path(t, pins))
            self.assertEqual(SHA(r.path.read_bytes()), dlssg.licence_sha(pins))
            self.assertFalse((dlssg.cache_dir(t, pins) / "bin").exists())

    def test_a_licence_text_that_is_not_the_pinned_one_is_an_error(self):
        pins = stand_in_pins()
        pins["licence_sha256"] = "0" * 64
        with tempfile.TemporaryDirectory() as t:
            with self.assertRaises(journal.StepFailed):
                dlssg.run(t, licence_only=True, pins=pins, fetch_fn=Fetched())
            self.assertFalse(dlssg.licence_path(t, pins).exists())

    def test_the_combined_text_is_made_the_same_way_every_time(self):
        pins = stand_in_pins()
        files = {f["path"]: licence_bytes(f["path"]) for f in pins["licences"]}
        text = dlssg.licence_text(pins, files).decode("utf-8")
        a, b, c = (f["path"] for f in pins["licences"])
        self.assertEqual(text, (
            f"{pins['licences'][0]['title']}\n\nlicence of {a}\nsecond line\n\n"
            f"{pins['licences'][1]['title']}\n\nlicence of {b}\nsecond line\n\n"
            f"{pins['licences'][2]['title']}\n\nlicence of {c}\nsecond line\n"))
        self.assertEqual(dlssg.licence_text(pins, files), dlssg.licence_text(pins, files))
        self.assertTrue(pins["licences"][0]["title"].startswith("NVIDIA RTX SDKs licence"))
        self.assertEqual(pins["licences"][1]["title"], "NVIDIA Reflex licence")
        self.assertEqual(pins["licences"][2]["title"], "NVIDIA Streamline licence")
        # line ends and a BOM do not change it; a Windows-1252 quote is read as one
        files[a] = b"\xef\xbb\xbf" + files[a].replace(b"\r\n", b"\n")
        files[b] = b"it\x92s\r\n"
        text2 = dlssg.licence_text(pins, files).decode("utf-8")
        self.assertEqual(text2.replace("it’s", "licence of " + b + "\nsecond line"), text)


def bridge_folder(root, text="int a;\n"):
    b = Path(root) / "bridge"
    (b / "defs").mkdir(parents=True, exist_ok=True)
    (b / "inc").mkdir(exist_ok=True)
    (b / "bridge_sl.cpp").write_bytes(text.encode())
    (b / "shims.c").write_bytes(b"int s;\n")
    (b / "defs" / "kernel32.def").write_bytes(b"LIBRARY kernel32\n")
    return b


class Skip(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.root = Path(self.tmp.name)
        self.bridge = bridge_folder(self.root)
        self.data = self.root / "data"
        (self.root / "cc.exe").write_bytes(b"cc")
        (self.root / "ld.exe").write_bytes(b"ld")
        self.cc, self.ld = str(self.root / "cc.exe"), str(self.root / "ld.exe")

    def tearDown(self):
        self.tmp.cleanup()

    def built(self):
        out = dlssg.out_dir(self.data)
        out.mkdir(parents=True)
        (out / dlssg.BRIDGE_DLL).write_bytes(b"b")
        for name, size in dlssg.out_files(PINS):
            (out / name).write_bytes(b"m" * size)
        want = dlssg.wanted(PINS, self.bridge, self.cc, self.ld)
        (out / dlssg.STAMP).write_text(json.dumps(want), encoding="utf-8")
        return out

    @unittest.skipUnless(os.name == "nt", "the job is Windows-only")
    def test_built_from_the_same_things_does_nothing(self):
        out = self.built()
        got = Fetched()
        r = dlssg.run(self.data, dlssg.licence_sha(PINS), bridge=self.bridge, cc=self.cc, ld=self.ld, fetch_fn=got,
                      dll_fn=lambda *a, **k: self.fail("the DLLs were fetched"))
        self.assertEqual((r.state, r.path), ("skip", out))
        self.assertEqual(got.asked, [])

    def test_what_changes_the_stamp(self):
        self.built()
        want = dlssg.wanted(PINS, self.bridge, self.cc, self.ld)
        self.assertTrue(dlssg.current(self.data, PINS, want))
        (self.bridge / "bridge_sl.cpp").write_bytes(b"int b;\n")
        self.assertFalse(dlssg.current(self.data, PINS, dlssg.wanted(PINS, self.bridge, self.cc, self.ld)))
        (self.bridge / "bridge_sl.cpp").write_bytes(b"int a;\n")
        self.assertTrue(dlssg.current(self.data, PINS, dlssg.wanted(PINS, self.bridge, self.cc, self.ld)))
        (self.root / "cc.exe").write_bytes(b"another compiler")
        self.assertFalse(dlssg.current(self.data, PINS, dlssg.wanted(PINS, self.bridge, self.cc, self.ld)))
        other = json.loads(json.dumps(PINS))
        other["dlls"][0]["sha256"] = "0" * 64
        self.assertNotEqual(dlssg.identity(other), dlssg.identity(PINS))
        other = json.loads(json.dumps(PINS))
        other["comment"] = "another"
        self.assertEqual(dlssg.identity(other), dlssg.identity(PINS))
        self.assertIn(PINS["dlss_tag"], dlssg.identity(PINS))
        self.assertIn(PINS["streamline_tag"], dlssg.identity(PINS))

    def test_a_missing_or_short_file_is_not_current(self):
        out = self.built()
        want = dlssg.wanted(PINS, self.bridge, self.cc, self.ld)
        for name, size in dlssg.out_files(PINS):
            (out / name).write_bytes(b"short")
            self.assertFalse(dlssg.current(self.data, PINS, want), name)
            (out / name).write_bytes(b"m" * size)
            self.assertTrue(dlssg.current(self.data, PINS, want), name)
            (out / name).unlink()
            self.assertFalse(dlssg.current(self.data, PINS, want), name)
            (out / name).write_bytes(b"m" * size)
        (out / dlssg.BRIDGE_DLL).unlink()
        self.assertFalse(dlssg.current(self.data, PINS, want))

    @unittest.skipUnless(os.name == "nt", "the job is Windows-only")
    def test_a_missing_source_stops_it(self):
        with self.assertRaises(journal.StepFailed):
            dlssg.run(self.data, dlssg.licence_sha(PINS), bridge=self.root / "nowhere", fetch_fn=Fetched())

    @unittest.skipIf(os.name == "nt", "off Windows only")
    def test_off_windows_it_says_so(self):
        with self.assertRaises(journal.StepFailed):
            dlssg.run(self.data, dlssg.licence_sha(PINS), bridge=self.bridge, fetch_fn=Fetched())


# ---- the release zip, read by ranges ----

def make_zip(entries, filler=0):
    """An in-memory zip: {name: (bytes, stored?)}, then `filler` bytes of data that cannot be compressed."""
    buf = BytesIO()
    with zipfile.ZipFile(buf, "w") as z:
        for name, (data, stored) in entries.items():
            z.writestr(name, data, zipfile.ZIP_STORED if stored else zipfile.ZIP_DEFLATED)
        if filler:
            z.writestr(zipfile.ZipInfo("filler.bin"), random.Random(7).randbytes(filler), zipfile.ZIP_STORED)
    return buf.getvalue()


class Ranges:
    """read_range over bytes: counts the requests and the bytes sent. ignore: the server that does not do ranges."""

    def __init__(self, blob, ignore=False):
        self.blob, self.ignore, self.requests, self.sent = blob, ignore, [], 0

    def __call__(self, start, end):
        self.requests.append((start, end))
        if self.ignore:
            raise dlssg.RangeFailed("the server answered 200, not 206")
        part = self.blob[-end:] if start is None else self.blob[start:end + 1]
        self.sent += len(part)
        return part, len(self.blob)


DLL_DATA = {"bin/x64/a.dll": (b"A" * 5000 + b"tail", False), "bin/x64/b.dll": (bytes(range(256)) * 20, True),
            "bin/x64/c.dll": (random.Random(3).randbytes(3000), False), "other/x": (b"nothing", False)}


def wanted_of(names, data=DLL_DATA):
    return {n: (len(data[n][0]), SHA(data[n][0])) for n in names}


class ZipReader(unittest.TestCase):
    def test_stored_and_deflated_entries_are_read_and_checked(self):
        blob = make_zip(DLL_DATA, filler=200000)
        rd = Ranges(blob)
        names = ["bin/x64/a.dll", "bin/x64/b.dll", "bin/x64/c.dll"]
        got = dlssg.read_zip_entries(rd, wanted_of(names))
        self.assertEqual({n: got[n] for n in names}, {n: DLL_DATA[n][0] for n in names})
        # the end of the zip once (its directory is in it), then each file's header and bytes: no more, and not the filler
        self.assertEqual(rd.requests[0], (None, dlssg.TAIL))
        self.assertEqual(len(rd.requests), 1 + 2 * len(names))
        self.assertLess(rd.sent, 100000)

    def test_progress_counts_the_files_bytes(self):
        seen = []
        dlssg.read_zip_entries(Ranges(make_zip(DLL_DATA)), wanted_of(["bin/x64/a.dll", "bin/x64/b.dll"]),
                               lambda d, a: seen.append((d, a)))
        total = len(DLL_DATA["bin/x64/a.dll"][0]) + len(DLL_DATA["bin/x64/b.dll"][0])
        self.assertEqual(seen[-1], (total, total))

    def test_a_damaged_entry_is_an_error(self):
        blob = bytearray(make_zip(DLL_DATA))
        at = bytes(blob).index(bytes(range(256)))                   # (the stored entry's data)
        blob[at + 10] ^= 0xFF
        with self.assertRaises(fetch.FetchError):
            dlssg.read_zip_entries(Ranges(bytes(blob)), wanted_of(["bin/x64/b.dll"]))
        # a deflated one: its bytes cut short or changed
        blob = bytearray(make_zip(DLL_DATA))
        lo = bytes(blob).index(b"PK\x03\x04") + 30 + len("bin/x64/a.dll")
        blob[lo + 3] ^= 0xFF
        with self.assertRaises(fetch.FetchError):
            dlssg.read_zip_entries(Ranges(bytes(blob)), wanted_of(["bin/x64/a.dll"]))

    def test_a_file_that_is_not_the_pinned_one_is_an_error(self):
        wanted = wanted_of(["bin/x64/a.dll"])
        wanted["bin/x64/a.dll"] = (wanted["bin/x64/a.dll"][0], "0" * 64)
        with self.assertRaises(fetch.FetchError):
            dlssg.read_zip_entries(Ranges(make_zip(DLL_DATA)), wanted)
        wanted["bin/x64/a.dll"] = (7, SHA(b"x"))
        with self.assertRaises(fetch.FetchError):
            dlssg.read_zip_entries(Ranges(make_zip(DLL_DATA)), wanted)

    def test_a_missing_entry_is_an_error(self):
        with self.assertRaises(fetch.FetchError) as cm:
            dlssg.read_zip_entries(Ranges(make_zip(DLL_DATA)), {"bin/x64/none.dll": (1, SHA(b"x"))})
        self.assertIn("not in the release zip", str(cm.exception))

    def test_not_a_zip_cannot_be_read_by_ranges(self):
        with self.assertRaises(dlssg.RangeFailed):
            dlssg.read_zip_entries(Ranges(b"<html>not found</html>" * 10), wanted_of([]))

    def test_zip64_directory(self):
        """More than 65,535 entries: the end-of-directory record says 0xFFFF and zip64's record has the numbers."""
        buf = BytesIO()
        with zipfile.ZipFile(buf, "w") as z:
            for i in range(65540):
                z.writestr(zipfile.ZipInfo(f"d/{i}"), b"", zipfile.ZIP_STORED)
            z.writestr("bin/x64/a.dll", DLL_DATA["bin/x64/a.dll"][0], zipfile.ZIP_DEFLATED)
        blob = buf.getvalue()
        self.assertEqual(blob[blob.rindex(b"PK\x05\x06") + 10:blob.rindex(b"PK\x05\x06") + 12], b"\xff\xff")
        got = dlssg.read_zip_entries(Ranges(blob), wanted_of(["bin/x64/a.dll"]))
        self.assertEqual(got["bin/x64/a.dll"], DLL_DATA["bin/x64/a.dll"][0])


class Dlls(unittest.TestCase):
    """fetch_dlls: by ranges, else the whole zip."""

    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.data = Path(self.tmp.name) / "data"
        self.pins = json.loads(json.dumps(PINS))
        names = ["bin/x64/a.dll", "bin/x64/b.dll", "bin/x64/c.dll"]
        self.pins["dlls"] = [{"path": n, "size": len(DLL_DATA[n][0]), "sha256": SHA(DLL_DATA[n][0])} for n in names]
        self.blob = make_zip(DLL_DATA, filler=100000)
        self.cache = dlssg.cache_dir(self.data, self.pins)
        self.notes = []

    def tearDown(self):
        self.tmp.cleanup()

    def no_fetch(self, *a, **k):
        self.fail("the whole zip was fetched")

    def test_by_ranges_into_the_cache(self):
        rd = Ranges(self.blob)
        got = dlssg.fetch_dlls(self.data, self.pins, note=self.notes.append, fetch_fn=self.no_fetch, ranges=rd)
        for f in self.pins["dlls"]:
            self.assertEqual(got[f["path"]].read_bytes(), DLL_DATA[f["path"]][0])
            self.assertEqual(got[f["path"]], self.cache / f["path"])
        self.assertEqual(len(rd.requests), 7)
        self.assertEqual(list(self.cache.rglob("*.part")), [])
        # a second time everything is there: no request at all
        rd2 = Ranges(self.blob)
        dlssg.fetch_dlls(self.data, self.pins, fetch_fn=self.no_fetch, ranges=rd2)
        self.assertEqual(rd2.requests, [])

    def test_only_what_is_missing_or_damaged_is_read(self):
        dlssg.fetch_dlls(self.data, self.pins, fetch_fn=self.no_fetch, ranges=Ranges(self.blob))
        (self.cache / "bin/x64/b.dll").write_bytes(b"damaged")
        rd = Ranges(self.blob)
        dlssg.fetch_dlls(self.data, self.pins, fetch_fn=self.no_fetch, ranges=rd)
        self.assertEqual(len(rd.requests), 1 + 2)
        self.assertEqual((self.cache / "bin/x64/b.dll").read_bytes(), DLL_DATA["bin/x64/b.dll"][0])

    def test_a_server_that_ignores_ranges_gets_the_whole_zip(self):
        asked = []

        def whole(e, cache, progress=None, allow_http=False, timeout=60, note=None, dest=None):
            asked.append((e["url"], e["size"], e["sha256"], Path(dest)))
            Path(dest).parent.mkdir(parents=True, exist_ok=True)
            Path(dest).write_bytes(self.blob)
            return Path(dest)
        rd = Ranges(self.blob, ignore=True)
        got = dlssg.fetch_dlls(self.data, self.pins, note=self.notes.append, fetch_fn=whole, ranges=rd)
        self.assertEqual(len(asked), 1)
        self.assertEqual(asked[0][:3], (self.pins["zip"]["url"], self.pins["zip"]["size"], self.pins["zip"]["sha256"]))
        for f in self.pins["dlls"]:
            self.assertEqual(got[f["path"]].read_bytes(), DLL_DATA[f["path"]][0])
        self.assertFalse(asked[0][3].exists())                       # (the 276 MB zip is not kept)
        self.assertTrue(any("by ranges" in n for n in self.notes))

    def test_a_damaged_entry_is_an_error_and_the_whole_zip_is_not_tried(self):
        blob = bytearray(self.blob)
        at = bytes(blob).index(bytes(range(256)))
        blob[at + 3] ^= 0xFF
        with self.assertRaises(fetch.FetchError):
            dlssg.fetch_dlls(self.data, self.pins, fetch_fn=self.no_fetch, ranges=Ranges(bytes(blob)))
        self.assertFalse((self.cache / "bin/x64/b.dll").exists())

    def test_the_whole_zip_is_checked_too(self):
        blob = bytearray(self.blob)
        at = bytes(blob).index(bytes(range(256)))
        blob[at + 3] ^= 0xFF

        def whole(e, cache, progress=None, allow_http=False, timeout=60, note=None, dest=None):
            Path(dest).parent.mkdir(parents=True, exist_ok=True)
            Path(dest).write_bytes(bytes(blob))
            return Path(dest)
        with self.assertRaises(fetch.FetchError):
            dlssg.fetch_dlls(self.data, self.pins, fetch_fn=whole, ranges=Ranges(self.blob, ignore=True))
        self.assertFalse((self.cache / "bin/x64/b.dll").exists())


class Commands(unittest.TestCase):
    def test_the_steps_are_build_sl_bridge_cmakes(self):
        cc, ld = ["clang.exe", "--driver-mode=cl"], ["lld-link.exe"]
        steps = dlssg.build_commands(cc, ld, "B", "S", "O")
        self.assertEqual([s for s, _ in steps], ["lib-kernel32", "cc-shims", "cc-bridge", "link"])
        cmds = dict(steps)
        lib = cmds["lib-kernel32"]
        self.assertEqual(lib[:3], ld + ["/lib", "/nologo"])
        self.assertIn(f"/def:{Path('B') / 'defs' / 'kernel32.def'}", lib)
        self.assertIn(f"/out:{Path('O') / 'kernel32.lib'}", lib)
        self.assertIn("/machine:x64", lib)
        common = ["/nologo", "/c", "/O2", "/GS-", "/X", "/Zl", f"/I{Path('B') / 'inc'}", "/IB", f"/I{Path('S') / 'include'}",
                  "-Wno-everything"]
        for n, std, extra, src in (("shims", "/std:c17", ["/clang:-fno-builtin"], "shims.c"),
                                   ("bridge", "/std:c++17", ["/GR-", "/Zc:threadSafeInit-"], "bridge_sl.cpp")):
            c = cmds["cc-shims" if n == "shims" else "cc-bridge"]
            self.assertEqual(c[:2], cc)
            for flag in common + [std] + extra:
                self.assertIn(flag, c)
            self.assertIn(f"/Fo{Path('O') / ('shims.obj' if n == 'shims' else 'bridge_sl.obj')}", c)
            self.assertEqual(c[-1], str(Path("B") / src))
            self.assertLess(c.index(f"/I{Path('B') / 'inc'}"), c.index(f"/I{Path('S') / 'include'}"))   # (our inc/ first)
        link = cmds["link"]
        for flag in ("/dll", "/entry:bridge_main", "/nodefaultlib", "/machine:x64", "/manifest:no",
                     "/merge:.CRT=.rdata", "/opt:ref", "/opt:icf", f"/out:{Path('O') / 'des_sl_bridge.dll'}"):
            self.assertIn(flag, link)
        self.assertEqual(link[-3:], [str(Path("O") / n) for n in ("shims.obj", "bridge_sl.obj", "kernel32.lib")])

    def test_it_matches_the_cmake_recipe_when_the_source_is_here(self):
        """The flags are the ones in build_sl_bridge.cmake (a dev tree with ps3recomp has it)."""
        cmake = dlssg.compile_step.SRC / dlssg.BRIDGE / "build_sl_bridge.cmake"
        if not cmake.is_file():
            self.skipTest("no ps3recomp with the frame generation bridge in this tree")
        text = cmake.read_text(encoding="utf-8")
        common = [f.strip('"') for f in re.search(r"set\(CF ([^)]*)\)", text).group(1).split()]
        steps = dict(dlssg.build_commands(["cc"], ["ld"], "B", "S", "O"))
        for flag in common:
            if not flag.startswith("/I"):
                self.assertIn(flag, steps["cc-shims"])
                self.assertIn(flag, steps["cc-bridge"])
        self.assertEqual(len([f for f in common if f.startswith("/I")]), 3)


class FakeCompile:
    """compile.Compile's stand-in: its commands are logged, not run; the link step makes the bridge DLL."""

    ran = []

    def __init__(self, data, jr, cc, ld):
        self.data, self.cc, self.ld = Path(data), list(cc), [str(ld)]   # (command lists, as Compile has them)

    def _log(self, step):
        return self.data / "setup" / "logs" / (step + ".log")

    def _exec(self, step, cmd, cwd, run=None, name=None):
        FakeCompile.ran.append(step)
        if step == "dlssg-link":
            Path(cwd, dlssg.BRIDGE_DLL).write_bytes(b"bridge")
        return 0, "", None


@unittest.skipUnless(os.name == "nt", "the job is Windows-only")
class WholeJob(unittest.TestCase):
    """run() after the gate with the downloads and the compiler faked: no network, no tools."""

    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.root = Path(self.tmp.name)
        self.bridge = bridge_folder(self.root)
        self.data = self.root / "data"
        (self.root / "cc.exe").write_bytes(b"cc")
        (self.root / "ld.exe").write_bytes(b"ld")
        self.pins = stand_in_pins()
        FakeCompile.ran = []

    def tearDown(self):
        self.tmp.cleanup()

    def job(self, got):
        return dlssg.run(self.data, dlssg.licence_sha(self.pins), bridge=self.bridge, cc=str(self.root / "cc.exe"),
                         ld=str(self.root / "ld.exe"), pins=self.pins, fetch_fn=got, dll_fn=fake_dlls)

    def test_files_land_by_rename_and_the_stamp_comes_last_and_a_second_run_skips(self):
        out = dlssg.out_dir(self.data)
        replaced, stamp_at_put = [], []
        real_replace = os.replace

        def replace(src, dest):
            replaced.append((Path(src).name, Path(dest).name))
            stamp_at_put.append((Path(dest).parent / dlssg.STAMP).exists())
            real_replace(src, dest)
        got = Fetched()
        with mock.patch.object(dlssg.compile_step, "Compile", FakeCompile), \
                mock.patch.object(dlssg.os, "replace", replace):
            r = self.job(got)
        self.assertEqual((r.state, r.path), ("ok", out))
        self.assertEqual(got.asked, [f["path"] for f in self.pins["licences"]] + [f["path"] for f in self.pins["headers"]]
                         + [self.pins["model"]["path"]])
        names = [dlssg.BRIDGE_DLL, dlssg.MODEL_DLL] + [Path(f["path"]).name for f in self.pins["dlls"]] + \
            [f["save_as"] for f in self.pins["licences"]]
        self.assertEqual([x for x in replaced if x[1] in names], [(n + ".part", n) for n in names])
        self.assertEqual([s for s, d in zip(stamp_at_put, replaced) if d[1] in names], [False] * len(names))
        self.assertEqual(sorted(p.name for p in out.iterdir()), sorted(names + [dlssg.STAMP]))
        self.assertEqual(FakeCompile.ran[-1], "dlssg-link")
        self.assertEqual(FakeCompile.ran, ["dlssg-lib-kernel32", "dlssg-cc-shims", "dlssg-cc-bridge", "dlssg-link"])
        stamp = json.loads((out / dlssg.STAMP).read_text(encoding="utf-8"))
        self.assertEqual(stamp, dlssg.wanted(self.pins, self.bridge, str(self.root / "cc.exe"), str(self.root / "ld.exe")))
        self.assertEqual(set(stamp), {"recipe", "bridge", "streamline", "compiler"})
        self.assertEqual(SHA(dlssg.licence_path(self.data, self.pins).read_bytes()), dlssg.licence_sha(self.pins))
        self.assertFalse((self.data / "setup" / "dlssg_obj").exists())
        # the second run finds everything current: nothing fetched, nothing compiled
        again, ran = Fetched(), len(FakeCompile.ran)
        with mock.patch.object(dlssg.compile_step, "Compile", FakeCompile):
            r2 = dlssg.run(self.data, dlssg.licence_sha(self.pins), bridge=self.bridge, cc=str(self.root / "cc.exe"),
                           ld=str(self.root / "ld.exe"), pins=self.pins, fetch_fn=again,
                           dll_fn=lambda *a, **k: self.fail("fetched"))
        self.assertEqual(r2.state, "skip")
        self.assertEqual(again.asked, [])
        self.assertEqual(len(FakeCompile.ran), ran)

    def test_the_bar_reaches_the_build_part_after_the_downloads(self):
        seen = []
        with mock.patch.object(dlssg.compile_step, "Compile", FakeCompile):
            dlssg.run(self.data, dlssg.licence_sha(self.pins), bridge=self.bridge, cc=str(self.root / "cc.exe"),
                      ld=str(self.root / "ld.exe"), pins=self.pins, fetch_fn=Fetched(), dll_fn=fake_dlls,
                      progress=seen.append)
        self.assertEqual(seen[-1], 1.0)
        self.assertEqual(seen, sorted(seen))
        self.assertIn(dlssg.SDK_PART, seen)

    def test_a_failed_compile_leaves_no_stamp(self):
        class Failing(FakeCompile):
            def _exec(self, step, cmd, cwd, run=None, name=None):
                return (1, "error: nope", None) if step == "dlssg-cc-bridge" else super()._exec(step, cmd, cwd)
        with mock.patch.object(dlssg.compile_step, "Compile", Failing):
            with self.assertRaises(journal.StepFailed):
                self.job(Fetched())
        self.assertFalse((dlssg.out_dir(self.data) / dlssg.STAMP).exists())

    def in_use(self, times):
        """os.replace refuses the bridge DLL `times` times (a running game has it loaded), then works."""
        real, left, bridge = os.replace, [1] * times, dlssg.out_dir(self.data) / dlssg.BRIDGE_DLL

        def replace(src, dest):
            if left and Path(dest) == bridge:
                left.pop()
                raise PermissionError(5, "Access is denied")
            real(src, dest)
        return mock.patch.object(dlssg.os, "replace", replace)

    def test_a_bridge_the_game_has_loaded_is_renamed_aside_and_the_job_says_so(self):
        out, notes = dlssg.out_dir(self.data), []
        out.mkdir(parents=True)
        (out / dlssg.BRIDGE_DLL).write_bytes(b"old")
        with mock.patch.object(dlssg.compile_step, "Compile", FakeCompile), self.in_use(1):
            r = dlssg.run(self.data, dlssg.licence_sha(self.pins), bridge=self.bridge, cc=str(self.root / "cc.exe"),
                          ld=str(self.root / "ld.exe"), pins=self.pins, fetch_fn=Fetched(), dll_fn=fake_dlls,
                          note=notes.append)
        self.assertEqual(r.state, "ok")
        self.assertEqual((out / (dlssg.BRIDGE_DLL + ".old")).read_bytes(), b"old")
        self.assertNotEqual((out / dlssg.BRIDGE_DLL).read_bytes(), b"old")
        self.assertTrue((out / dlssg.STAMP).is_file())
        said = [n for n in notes if "in use" in n]
        self.assertEqual(len(said), 1)
        self.assertIn(dlssg.BRIDGE_DLL, said[0])

    def test_a_bridge_that_cannot_be_replaced_is_a_dlssg_step_failure_and_leaves_no_stamp(self):
        out = dlssg.out_dir(self.data)
        out.mkdir(parents=True)
        (out / dlssg.BRIDGE_DLL).write_bytes(b"old")
        with mock.patch.object(dlssg.compile_step, "Compile", FakeCompile), self.in_use(2):
            with self.assertRaises(journal.StepFailed) as ctx:
                self.job(Fetched())
        self.assertEqual(ctx.exception.step, "dlssg")
        self.assertIn("Close the game", ctx.exception.message)
        self.assertEqual((out / dlssg.BRIDGE_DLL).read_bytes(), b"old")
        self.assertFalse((out / dlssg.STAMP).exists())


class CommandLine(unittest.TestCase):
    def test_the_subcommand_is_parsed(self):
        seen = []
        with mock.patch.object(cli, "cmd_dlssg", lambda a: seen.append(a) or 0):
            self.assertEqual(cli.main(["dlssg", "--data", "X", "--licence"]), 0)
            self.assertEqual(cli.main(["dlssg", "--data", "X", "--accept", "ab" * 32, "--bridge", "B", "--cc", "c",
                                       "--ld", "l"]), 0)
        a, b = seen
        self.assertTrue(a.licence)
        self.assertIsNone(a.accept)
        self.assertEqual(Path(a.data), Path("X").resolve())
        self.assertEqual((b.licence, b.accept), (False, "ab" * 32))
        self.assertEqual((b.bridge, b.cc, b.ld), ("B", "c", "l"))

    def test_one_of_the_two_is_needed(self):
        with mock.patch.object(cli, "cmd_dlssg", lambda a: 0), mock.patch("sys.stderr"):
            for argv in (["dlssg", "--data", "X"], ["dlssg", "--data", "X", "--licence", "--accept", "a"]):
                with self.assertRaises(SystemExit) as cm:
                    cli.main(argv)
                self.assertEqual(cm.exception.code, 2)


class NothingOfNvidiasIsTracked(unittest.TestCase):
    def test_no_nvidia_file_is_in_the_repository(self):
        root = Path(__file__).resolve().parents[3]
        try:
            tracked = subprocess.run(["git", "ls-files", "-z"], cwd=root, capture_output=True, check=True).stdout
        except (OSError, subprocess.CalledProcessError):
            self.skipTest("no git, or not a checkout")
        names = [p.decode("utf-8", "replace") for p in tracked.split(b"\0") if p]
        self.assertTrue(names)
        nvidias = {Path(f["path"]).name.lower() for f in PINS["dlls"] + PINS["headers"]} | {"nvngx_dlssg.dll"}
        bad = [n for n in names if n.rsplit("/", 1)[-1].lower() in nvidias]
        self.assertEqual(bad, [])


if __name__ == "__main__":
    unittest.main()
