"""Tests for the DLAA job (des_setup/dlss.py): the pin table, the licence gate, skipping when built, and the build's
commands. No network and no compiler: the download is a stand-in.

  cd tools/setup && python -m unittest tests.test_dlss
"""
import hashlib
import json
import os
import re
import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from des_setup import dlss, journal  # noqa: E402

PINS = dlss.load_pins()


class Fetched:
    """fetch.fetch's stand-in: records what was asked for, writes a small file of the pinned name."""

    def __init__(self):
        self.asked = []

    def __call__(self, e, cache, progress=None, allow_http=False, timeout=60, note=None, dest=None):
        self.asked.append(e["name"])
        Path(dest).parent.mkdir(parents=True, exist_ok=True)
        Path(dest).write_bytes(b"x")
        return Path(dest)


class PinTable(unittest.TestCase):
    def test_every_file_is_pinned_by_size_and_sum(self):
        paths = [f["path"] for f in PINS["files"]]
        self.assertEqual(len(paths), len(set(paths)))
        for f in PINS["files"]:
            self.assertRegex(f["sha256"], r"\A[0-9a-f]{64}\Z", f["path"])
            self.assertGreater(f["size"], 0, f["path"])
        self.assertIn(PINS["licence"], paths)
        self.assertIn(PINS["model"], paths)
        self.assertIn(dlss.NGX_LIB, paths)

    def test_one_commit_on_https(self):
        self.assertRegex(PINS["commit"], r"\A[0-9a-f]{40}\Z")
        self.assertEqual(PINS["base"], f"https://raw.githubusercontent.com/NVIDIA/DLSS/{PINS['commit']}/")
        e = dlss._entry(PINS, dlss.pin(PINS, PINS["licence"]))
        self.assertEqual(e["url"], PINS["base"] + "LICENSE.txt")

    def test_nothing_of_nvidias_is_in_the_tree(self):
        here = Path(dlss.__file__).parent
        names = {p.name.lower() for p in here.iterdir()}
        self.assertFalse(names & {"nvngx_dlss.dll", "nvsdk_ngx_d.lib", "nvsdk_ngx.h", "license.txt"})

    def test_an_unsafe_path_is_refused(self):
        with tempfile.TemporaryDirectory() as t:
            p = Path(t) / "dlss.json"
            p.write_text(json.dumps({"files": [{"path": "../x", "size": 1, "sha256": "0" * 64}]}), encoding="utf-8")
            with self.assertRaises(ValueError):
                dlss.load_pins(p)


class Gate(unittest.TestCase):
    def test_only_the_licences_sum_is_accepted(self):
        sha = dlss.licence_sha(PINS)
        dlss.check_accept(PINS, sha)
        dlss.check_accept(PINS, sha.upper() + "\n")
        for bad in (None, "", "yes", sha[:-1], "0" * 64, dlss.pin(PINS, PINS["model"])["sha256"]):
            with self.assertRaises(dlss.Refused, msg=bad):
                dlss.check_accept(PINS, bad)

    def test_nothing_is_fetched_before_it(self):
        with tempfile.TemporaryDirectory() as t:
            got = Fetched()
            with self.assertRaises(dlss.Refused):
                dlss.run(t, accept="no", fetch_fn=got)
            with self.assertRaises(dlss.Refused):
                dlss.run(t, fetch_fn=got)
            self.assertEqual(got.asked, [])
            self.assertFalse((Path(t) / "downloads").exists())

    def test_the_licence_alone_is_fetched_for_showing(self):
        with tempfile.TemporaryDirectory() as t:
            got = Fetched()
            r = dlss.run(t, licence_only=True, fetch_fn=got)
            self.assertEqual(got.asked, ["LICENSE.txt"])
            self.assertEqual(r.state, "licence")
            self.assertEqual(r.path, dlss.cache_dir(t, PINS) / "LICENSE.txt")
            self.assertTrue(r.path.is_file())


def bridge_folder(root, text="int a;\n"):
    b = Path(root) / "bridge"
    (b / "defs").mkdir(parents=True, exist_ok=True)
    (b / "bridge.c").write_bytes(text.encode())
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
        out = dlss.out_dir(self.data)
        out.mkdir(parents=True)
        (out / dlss.BRIDGE_DLL).write_bytes(b"b")
        (out / dlss.MODEL_DLL).write_bytes(b"m" * dlss.pin(PINS, PINS["model"])["size"])
        want = dlss.wanted(PINS, self.bridge, self.cc, self.ld)
        (out / dlss.STAMP).write_text(json.dumps(want), encoding="utf-8")
        return out

    def run_job(self):
        got = Fetched()
        r = dlss.run(self.data, dlss.licence_sha(PINS), bridge=self.bridge, cc=self.cc, ld=self.ld, fetch_fn=got)
        return r, got

    @unittest.skipUnless(os.name == "nt", "the job is Windows-only")
    def test_built_from_the_same_things_does_nothing(self):
        out = self.built()
        r, got = self.run_job()
        self.assertEqual((r.state, r.path), ("skip", out))
        self.assertEqual(got.asked, [])

    def test_what_changes_the_stamp(self):
        self.built()
        want = dlss.wanted(PINS, self.bridge, self.cc, self.ld)
        self.assertTrue(dlss.current(self.data, PINS, want))
        (self.bridge / "bridge.c").write_bytes(b"int b;\n")
        self.assertFalse(dlss.current(self.data, PINS, dlss.wanted(PINS, self.bridge, self.cc, self.ld)))
        (self.bridge / "bridge.c").write_bytes(b"int a;\n")
        self.assertTrue(dlss.current(self.data, PINS, dlss.wanted(PINS, self.bridge, self.cc, self.ld)))
        (self.root / "cc.exe").write_bytes(b"another compiler")
        self.assertFalse(dlss.current(self.data, PINS, dlss.wanted(PINS, self.bridge, self.cc, self.ld)))
        self.assertNotEqual(dlss.wanted(PINS, self.bridge)["nvidia"], "")

    def test_a_missing_or_short_file_is_not_current(self):
        out = self.built()
        want = dlss.wanted(PINS, self.bridge, self.cc, self.ld)
        (out / dlss.MODEL_DLL).write_bytes(b"short")
        self.assertFalse(dlss.current(self.data, PINS, want))
        (out / dlss.MODEL_DLL).write_bytes(b"m" * dlss.pin(PINS, PINS["model"])["size"])
        (out / dlss.BRIDGE_DLL).unlink()
        self.assertFalse(dlss.current(self.data, PINS, want))

    def test_line_ends_do_not_change_the_source_sum(self):
        a = dlss.source_hash(self.bridge)
        (self.bridge / "bridge.c").write_bytes(b"int a;\r\n")
        self.assertEqual(dlss.source_hash(self.bridge), a)

    def test_the_pinned_compiler_is_known_without_fetching_it(self):
        self.assertRegex(dlss.compiler_id(), r"\Apinned:[0-9a-f]{64}\Z")
        self.assertTrue(dlss.compiler_id(self.cc, self.ld).startswith("local:"))

    @unittest.skipUnless(os.name == "nt", "the job is Windows-only")
    def test_a_missing_source_stops_it(self):
        with self.assertRaises(journal.StepFailed):
            dlss.run(self.data, dlss.licence_sha(PINS), bridge=self.root / "nowhere", fetch_fn=Fetched())


class Commands(unittest.TestCase):
    def test_the_steps_are_build_bridge_cmakes(self):
        cc, ld = ["clang.exe", "--driver-mode=cl"], ["lld-link.exe"]
        steps = dlss.build_commands(cc, ld, "B", "S", "O")
        self.assertEqual([s for s, _ in steps], [f"lib-{d}" for d in dlss.IMPLIBS] + ["cc-shims", "cc-bridge", "link"])
        cmds = dict(steps)
        for d in dlss.IMPLIBS:
            c = cmds[f"lib-{d}"]
            self.assertEqual(c[:1] + c[1:3], ld + ["/lib", "/nologo"])
            self.assertIn(f"/def:{Path('B') / 'defs' / (d + '.def')}", c)
            self.assertIn("/machine:x64", c)
        for n in ("shims", "bridge"):
            c = cmds[f"cc-{n}"]
            self.assertEqual(c[:2], cc)
            for flag in ("/nologo", "/c", "/O2", "/GS-", "/X", "/Zl", "/std:c17", "-Wno-everything"):
                self.assertIn(flag, c)
            self.assertIn(f"/I{Path('S') / 'include'}", c)
            self.assertEqual(c[-1], str(Path("B") / (n + ".c")))
        link = cmds["link"]
        for flag in ("/dll", "/entry:bridge_main", "/nodefaultlib", "/machine:x64", "/manifest:no",
                     "/merge:.CRT=.rdata", "/opt:ref", "/opt:icf"):
            self.assertIn(flag, link)
        self.assertIn(str(Path("S") / dlss.NGX_LIB), link)
        self.assertEqual(len([x for x in link if x.endswith(".lib")]), len(dlss.IMPLIBS) + 1)

    def test_it_matches_the_cmake_recipe_when_the_source_is_here(self):
        """The libraries and flags are the ones in build_bridge.cmake (a dev tree with ps3recomp has it)."""
        cmake = dlss.compile_step.SRC / dlss.BRIDGE / "build_bridge.cmake"
        if not cmake.is_file():
            self.skipTest("no ps3recomp with the bridge in this tree")
        text = cmake.read_text(encoding="utf-8")
        self.assertEqual(tuple(re.search(r"foreach\(d ([^)]*)\)", text).group(1).split()), dlss.IMPLIBS)


if __name__ == "__main__":
    unittest.main()
