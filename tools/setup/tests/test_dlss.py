"""Tests for the DLSS job (des_setup/dlss.py): the pin table, the licence gate, skipping when built, and the build's
commands on Windows and on Linux. No network and no compiler: the download is a stand-in.

  cd tools/setup && python -m unittest tests.test_dlss
"""
import hashlib
import json
import os
import re
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from des_setup import dlss, journal  # noqa: E402

PINS = dlss.load_pins()
SYS = dlss.this_system() or "windows"       # (the job's own system; the commands are checked for both anyway)
RUNS_HERE = dlss.this_system() is not None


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
        for p in (PINS["model"], PINS["model_linux"], dlss.NGX_LIB, dlss.NGX_LIB_LINUX):
            self.assertIn(p, paths)
        self.assertEqual({f.get("system") for f in PINS["files"]}, {None, "windows", "linux"})

    def test_each_system_gets_its_own_library_and_model_and_the_shared_rest(self):
        win = {f["path"] for f in dlss.files_for(PINS, "windows")}
        lin = {f["path"] for f in dlss.files_for(PINS, "linux")}
        self.assertEqual(win & {dlss.NGX_LIB, dlss.NGX_LIB_LINUX, PINS["model"], PINS["model_linux"]},
                         {dlss.NGX_LIB, PINS["model"]})
        self.assertEqual(lin & {dlss.NGX_LIB, dlss.NGX_LIB_LINUX, PINS["model"], PINS["model_linux"]},
                         {dlss.NGX_LIB_LINUX, PINS["model_linux"]})
        for p in ("include/nvsdk_ngx_vk.h", "include/nvsdk_ngx_helpers_vk.h", "include/nvsdk_ngx_defs_dlssg.h",
                  PINS["licence"]):
            self.assertIn(p, win & lin)
        self.assertEqual((dlss.bridge_name("windows"), dlss.model_name(PINS, "windows")),
                         ("des_dlss_bridge.dll", "nvngx_dlss.dll"))
        self.assertEqual((dlss.bridge_name("linux"), dlss.model_name(PINS, "linux")),
                         ("des_dlss_bridge.so", "libnvidia-ngx-dlss.so." + PINS["version"]))

    def test_the_vulkan_headers_are_pinned_at_one_khronos_commit(self):
        v = PINS["vulkan"]
        self.assertRegex(v["commit"], r"\A[0-9a-f]{40}\Z")
        self.assertEqual(v["base"], f"https://raw.githubusercontent.com/KhronosGroup/Vulkan-Headers/{v['commit']}/include/")
        paths = [f["path"] for f in v["files"]]
        self.assertEqual(len(paths), len(set(paths)))
        for p in ("vulkan/vulkan.h", "vulkan/vk_platform.h", "vulkan/vulkan_core.h",
                  "vk_video/vulkan_video_codecs_common.h"):
            self.assertIn(p, paths)
        for f in v["files"]:
            self.assertRegex(f["sha256"], r"\A[0-9a-f]{64}\Z", f["path"])
            self.assertGreater(f["size"], 0, f["path"])
        e = dlss._vulkan_entry(PINS, v["files"][0])
        self.assertEqual(e["url"], v["base"] + v["files"][0]["path"])
        self.assertEqual(dlss.vulkan_dir("D", PINS), Path("D") / "downloads" / f"vulkan-headers-{v['commit'][:12]}")

    def test_one_commit_on_https(self):
        self.assertRegex(PINS["commit"], r"\A[0-9a-f]{40}\Z")
        self.assertEqual(PINS["base"], f"https://raw.githubusercontent.com/NVIDIA/DLSS/{PINS['commit']}/")
        e = dlss._entry(PINS, dlss.pin(PINS, PINS["licence"]))
        self.assertEqual(e["url"], PINS["base"] + "LICENSE.txt")

    def test_the_licence_has_a_name_and_a_page_at_the_pinned_commit(self):
        # (the game's licence screen reads these two, and the licence's sum above, to show a link and key its receipt)
        self.assertTrue(PINS["licence_title"].strip())
        self.assertEqual(PINS["page_base"], f"https://github.com/NVIDIA/DLSS/blob/{PINS['commit']}/")

    def test_nothing_of_nvidias_is_in_the_tree(self):
        here = Path(dlss.__file__).parent
        names = {p.name.lower() for p in here.iterdir()}
        self.assertFalse(names & {"nvngx_dlss.dll", "nvsdk_ngx_d.lib", "libnvsdk_ngx.a", "nvsdk_ngx.h", "license.txt"})

    def test_an_unsafe_path_is_refused(self):
        with tempfile.TemporaryDirectory() as t:
            p = Path(t) / "dlss.json"
            p.write_text(json.dumps({"files": [{"path": "../x", "size": 1, "sha256": "0" * 64}]}), encoding="utf-8")
            with self.assertRaises(ValueError):
                dlss.load_pins(p)
            p.write_text(json.dumps({"files": [], "vulkan": {"files": [{"path": "/etc/x", "size": 1, "sha256": "0" * 64}]}}),
                         encoding="utf-8")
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

    def test_a_system_without_dlss_says_so_after_the_gate_and_fetches_nothing(self):
        with tempfile.TemporaryDirectory() as t, mock.patch.object(dlss, "this_system", lambda: None):
            got = Fetched()
            with self.assertRaises(journal.StepFailed) as ctx:
                dlss.run(t, dlss.licence_sha(PINS), fetch_fn=got)
            self.assertIn("NVIDIA graphics card", ctx.exception.message)
            self.assertEqual(got.asked, [])


def bridge_folder(root, text="int a;\n"):
    b = Path(root) / "bridge"
    (b / "defs").mkdir(parents=True, exist_ok=True)
    (b / "bridge.c").write_bytes(text.encode())
    (b / "bridge_vk.c").write_bytes(b"int v;\n")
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
        (out / dlss.bridge_name(SYS)).write_bytes(b"b")
        for path, name in dlss.models(PINS, SYS):
            (out / name).write_bytes(b"m" * dlss.pin(PINS, path)["size"])
        want = dlss.wanted(PINS, self.bridge, self.cc, self.ld)
        (out / dlss.STAMP).write_text(json.dumps(want), encoding="utf-8")
        return out

    def run_job(self):
        got = Fetched()
        r = dlss.run(self.data, dlss.licence_sha(PINS), bridge=self.bridge, cc=self.cc, ld=self.ld, fetch_fn=got)
        return r, got

    @unittest.skipUnless(RUNS_HERE, "no DLSS on this system")
    def test_built_from_the_same_things_does_nothing(self):
        out = self.built()
        r, got = self.run_job()
        self.assertEqual((r.state, r.path), ("skip", out))
        self.assertEqual(got.asked, [])

    def test_what_changes_the_stamp(self):
        self.built()
        def now():
            return dlss.current(self.data, PINS, dlss.wanted(PINS, self.bridge, self.cc, self.ld), SYS)
        self.assertTrue(now())
        (self.bridge / "bridge.c").write_bytes(b"int b;\n")
        self.assertFalse(now())
        (self.bridge / "bridge.c").write_bytes(b"int a;\n")
        self.assertTrue(now())
        (self.bridge / "bridge_vk.c").write_bytes(b"int w;\n")
        self.assertFalse(now())
        (self.bridge / "bridge_vk.c").write_bytes(b"int v;\n")
        self.assertTrue(now())
        (self.root / "cc.exe").write_bytes(b"another compiler")
        self.assertFalse(now())
        self.assertNotEqual(dlss.wanted(PINS, self.bridge)["nvidia"], "")
        self.assertEqual(dlss.wanted(PINS, self.bridge)["vulkan"], PINS["vulkan"]["commit"])
        self.assertEqual(dlss.wanted(PINS, self.bridge)["recipe"], 2)

    def test_a_missing_or_short_file_is_not_current(self):
        out = self.built()
        want = dlss.wanted(PINS, self.bridge, self.cc, self.ld)
        model = out / dlss.model_name(PINS, SYS)
        model.write_bytes(b"short")
        self.assertFalse(dlss.current(self.data, PINS, want, SYS))
        model.write_bytes(b"m" * dlss.pin(PINS, dlss.model_path(PINS, SYS))["size"])
        self.assertTrue(dlss.current(self.data, PINS, want, SYS))
        fg = out / dlss.fg_model_name(PINS, SYS)   # (frame generation's model: an install from before it is not current)
        fg.unlink()
        self.assertFalse(dlss.current(self.data, PINS, want, SYS))
        fg.write_bytes(b"m" * dlss.pin(PINS, dlss.fg_model_path(PINS, SYS))["size"])
        self.assertTrue(dlss.current(self.data, PINS, want, SYS))
        (out / dlss.bridge_name(SYS)).unlink()
        self.assertFalse(dlss.current(self.data, PINS, want, SYS))

    def test_line_ends_do_not_change_the_source_sum(self):
        a = dlss.source_hash(self.bridge)
        (self.bridge / "bridge.c").write_bytes(b"int a;\r\n")
        self.assertEqual(dlss.source_hash(self.bridge), a)

    def test_the_pinned_compiler_is_known_without_fetching_it(self):
        self.assertRegex(dlss.compiler_id(), r"\Apinned:[0-9a-f]{64}\Z")
        self.assertTrue(dlss.compiler_id(self.cc, self.ld).startswith("local:"))

    @unittest.skipUnless(RUNS_HERE, "no DLSS on this system")
    def test_a_missing_source_stops_it(self):
        with self.assertRaises(journal.StepFailed):
            dlss.run(self.data, dlss.licence_sha(PINS), bridge=self.root / "nowhere", fetch_fn=Fetched())
        (self.bridge / "bridge_vk.c").unlink()                  # (an install from before the Vulkan half)
        got = Fetched()
        with self.assertRaises(journal.StepFailed) as ctx:
            dlss.run(self.data, dlss.licence_sha(PINS), bridge=self.bridge, fetch_fn=got)
        self.assertIn("bridge_vk.c", ctx.exception.message)
        self.assertEqual(got.asked, [])


class Commands(unittest.TestCase):
    def test_the_steps_are_build_bridge_cmakes(self):
        cc, ld = ["clang.exe", "--driver-mode=cl"], ["lld-link.exe"]
        steps = dlss.build_commands(cc, ld, "B", "S", "O", "V")
        self.assertEqual([s for s, _ in steps],
                         [f"lib-{d}" for d in dlss.IMPLIBS] + ["cc-shims", "cc-bridge", "cc-bridge_vk", "link"])
        cmds = dict(steps)
        for d in dlss.IMPLIBS:
            c = cmds[f"lib-{d}"]
            self.assertEqual(c[:1] + c[1:3], ld + ["/lib", "/nologo"])
            self.assertIn(f"/def:{Path('B') / 'defs' / (d + '.def')}", c)
            self.assertIn("/machine:x64", c)
        for n in ("shims", "bridge", "bridge_vk"):
            c = cmds[f"cc-{n}"]
            self.assertEqual(c[:2], cc)
            for flag in ("/nologo", "/c", "/O2", "/GS-", "/X", "/Zl", "/std:c17", "-Wno-everything"):
                self.assertIn(flag, c)
            self.assertIn(f"/I{Path('S') / 'include'}", c)
            self.assertIn(f"/I{Path('V')}", c)
            self.assertEqual(c[-1], str(Path("B") / (n + ".c")))
        link = cmds["link"]
        for flag in ("/dll", "/entry:bridge_main", "/nodefaultlib", "/machine:x64", "/manifest:no",
                     "/merge:.CRT=.rdata", "/opt:ref", "/opt:icf"):
            self.assertIn(flag, link)
        self.assertIn(str(Path("S") / dlss.NGX_LIB), link)
        self.assertEqual(len([x for x in link if x.endswith(".lib")]), len(dlss.IMPLIBS) + 1)
        self.assertEqual([x for x in link if x.endswith(".obj")],
                         [str(Path("O") / (n + ".obj")) for n in ("shims", "bridge", "bridge_vk")])
        self.assertIn(f"/out:{Path('O') / dlss.BRIDGE_DLL}", link)

    def test_on_linux_the_vulkan_half_alone_against_the_systems_libraries(self):
        cc, ld = ["clang"], ["clang"]
        libs = ["/lib/x86_64-linux-gnu/libstdc++.so.6", "/lib/x86_64-linux-gnu/libc.so.6", "/lib64/ld-linux-x86-64.so.2"]
        steps = dlss.build_commands(cc, ld, "B", "S", "O", "V", "linux", libs)
        self.assertEqual([s for s, _ in steps], ["cc-bridge_vk", "link"])
        c, link = dict(steps)["cc-bridge_vk"], dict(steps)["link"]
        self.assertEqual(c[:1], cc)
        for flag in ("-c", "-O2", "-fPIC", "-fvisibility=hidden", "-ffreestanding", "-nostdlibinc", "-std=c17",
                     f"-I{Path('B') / 'inc'}", f"-I{Path('B')}", f"-I{Path('S') / 'include'}", f"-I{Path('V')}"):
            self.assertIn(flag, c)
        self.assertEqual(c[-3:], ["-o", str(Path("O") / "bridge_vk.o"), str(Path("B") / "bridge_vk.c")])
        self.assertEqual(link[:1], ld)
        for flag in ("-shared", "-fuse-ld=lld", "-nostdlib", "-Wl,-soname,des_dlss_bridge.so", "-Wl,-z,defs",
                     "-Wl,-z,now", "-Wl,--exclude-libs,ALL", "-Wl,--gc-sections"):
            self.assertIn(flag, link)
        self.assertEqual(link[link.index("-o") + 1], str(Path("O") / dlss.BRIDGE_SO))
        self.assertEqual(link[-5:], [str(Path("O") / "bridge_vk.o"), str(Path("S") / dlss.NGX_LIB_LINUX)] + libs)

    def test_the_system_libraries_come_from_the_first_folder_that_has_them(self):
        have = {"/usr/lib/x86_64-linux-gnu/libstdc++.so.6", "/lib/x86_64-linux-gnu/libstdc++.so.6",
                "/usr/lib64/libc.so.6", "/lib64/ld-linux-x86-64.so.2"}
        self.assertEqual(dlss.system_libraries(exists=have.__contains__),
                         ["/lib/x86_64-linux-gnu/libstdc++.so.6", "/usr/lib64/libc.so.6", "/lib64/ld-linux-x86-64.so.2"])
        with self.assertRaises(journal.StepFailed) as ctx:
            dlss.system_libraries(exists=(have - {"/usr/lib64/libc.so.6"}).__contains__)
        self.assertIn("libc.so.6", ctx.exception.message)

    def test_it_matches_the_cmake_recipe_when_the_source_is_here(self):
        """The libraries and flags are the ones in build_bridge.cmake (a dev tree with ps3recomp has it)."""
        cmake = dlss.compile_step.SRC / dlss.BRIDGE / "build_bridge.cmake"
        if not cmake.is_file():
            self.skipTest("no ps3recomp with the bridge in this tree")
        text = cmake.read_text(encoding="utf-8")
        self.assertEqual(tuple(re.search(r"foreach\(d ([^)]*)\)", text).group(1).split()), dlss.IMPLIBS)
        self.assertEqual(tuple(re.search(r"foreach\(name ([^)]*)\)", text).group(1).split()), ("shims", "bridge", "bridge_vk"))
        self.assertEqual(tuple(re.search(r"foreach\(lib ([^)]*)\)", text).group(1).split()), dlss.SYSTEM_LIBS)
        self.assertEqual(tuple(re.search(r"foreach\(dir ([^)]*)\)", text).group(1).split()), dlss.LIB_DIRS)
        self.assertIn(dlss.NGX_LIB_LINUX, text)


class FakeCompile:
    """compile.Compile's stand-in: its commands are logged, not run; the link step makes the bridge DLL."""

    ran = []

    def __init__(self, data, jr, cc, ld):
        self.data, self.cc, self.ld = Path(data), list(cc), [str(ld)]   # (command lists, as Compile has them)

    def _log(self, step):
        return self.data / "setup" / "logs" / (step + ".log")

    def _exec(self, step, cmd, cwd, run=None, name=None):
        FakeCompile.ran.append(step)
        if step == "dlss-link":
            Path(cwd, dlss.bridge_name(SYS)).write_bytes(b"bridge")
        return 0, "", None


@unittest.skipUnless(RUNS_HERE, "no DLSS on this system")
class WholeJob(unittest.TestCase):
    """run() after the gate with the downloads and the compiler faked: no network, no tools."""

    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.root = Path(self.tmp.name)
        self.bridge = bridge_folder(self.root)
        self.data = self.root / "data"
        (self.root / "cc.exe").write_bytes(b"cc")
        (self.root / "ld.exe").write_bytes(b"ld")
        self.pins = json.loads(json.dumps(PINS))
        for path, _name in dlss.models(self.pins, SYS):
            dlss.pin(self.pins, path)["size"] = 1                            # (the stand-in's file is one byte)
        FakeCompile.ran = []

    def tearDown(self):
        self.tmp.cleanup()

    def job(self, got):
        return dlss.run(self.data, dlss.licence_sha(self.pins), bridge=self.bridge, cc=str(self.root / "cc.exe"),
                        ld=str(self.root / "ld.exe"), pins=self.pins, fetch_fn=got)

    def test_files_land_by_rename_and_the_stamp_comes_last_and_a_second_run_skips(self):
        out = dlss.out_dir(self.data)
        replaced, stamp_at_put = [], []
        real_replace = os.replace

        def replace(src, dest):
            replaced.append((Path(src).name, Path(dest).name))
            stamp_at_put.append((Path(dest).parent / dlss.STAMP).exists())
            real_replace(src, dest)
        got = Fetched()
        with mock.patch.object(dlss.compile_step, "Compile", FakeCompile), mock.patch.object(dlss.os, "replace", replace):
            r = self.job(got)
        self.assertEqual((r.state, r.path), ("ok", out))
        self.assertEqual(sorted(got.asked), sorted([f["path"] for f in dlss.files_for(self.pins, SYS)]
                                                   + [f["path"] for f in self.pins["vulkan"]["files"]]))
        self.assertTrue((dlss.vulkan_dir(self.data, self.pins) / "vulkan" / "vulkan.h").is_file())
        bridge, model, fg = dlss.bridge_name(SYS), dlss.model_name(self.pins, SYS), dlss.fg_model_name(self.pins, SYS)
        self.assertEqual(replaced, [(bridge + ".part", bridge), (model + ".part", model), (fg + ".part", fg)])
        self.assertEqual(stamp_at_put, [False, False, False])    # (no stamp while the files are being put in place)
        self.assertEqual(sorted(p.name for p in out.iterdir()), sorted([bridge, model, fg, dlss.STAMP]))
        self.assertTrue(FakeCompile.ran and FakeCompile.ran[-1] == "dlss-link")
        stamp = json.loads((out / dlss.STAMP).read_text(encoding="utf-8"))
        self.assertEqual(stamp, dlss.wanted(self.pins, self.bridge, str(self.root / "cc.exe"), str(self.root / "ld.exe")))
        # the second run finds everything current: nothing fetched, nothing compiled
        again, ran = Fetched(), len(FakeCompile.ran)
        with mock.patch.object(dlss.compile_step, "Compile", FakeCompile):
            r2 = self.job(again)
        self.assertEqual(r2.state, "skip")
        self.assertEqual(again.asked, [])
        self.assertEqual(len(FakeCompile.ran), ran)

    def test_a_failed_compile_leaves_no_stamp(self):
        class Failing(FakeCompile):
            def _exec(self, step, cmd, cwd, run=None, name=None):
                return (1, "error: nope", None) if step == "dlss-cc-bridge_vk" else super()._exec(step, cmd, cwd)
        with mock.patch.object(dlss.compile_step, "Compile", Failing):
            with self.assertRaises(journal.StepFailed):
                self.job(Fetched())
        self.assertFalse((dlss.out_dir(self.data) / dlss.STAMP).exists())


class PutWhileLoaded(unittest.TestCase):
    """_put over a file the running game has loaded: Windows refuses the replace but allows the rename."""

    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.root = Path(self.tmp.name)
        self.src = self.root / "src.dll"
        self.src.write_bytes(b"new")
        self.dest = self.root / "out" / dlss.BRIDGE_DLL
        self.dest.parent.mkdir()
        self.dest.write_bytes(b"old")
        self.notes = []

    def tearDown(self):
        self.tmp.cleanup()

    def names(self):
        return sorted(p.name for p in self.dest.parent.iterdir())

    def in_use_once(self):
        real, left = os.replace, [1]

        def replace(src, dest):
            if left and Path(dest) == self.dest:
                left.pop()
                raise PermissionError(5, "Access is denied")
            real(src, dest)
        return mock.patch.object(dlss.os, "replace", replace)

    def test_a_file_in_use_is_renamed_aside_and_the_new_one_lands(self):
        with self.in_use_once():
            dlss._put(self.src, self.dest, self.notes.append)
        self.assertEqual(self.dest.read_bytes(), b"new")
        self.assertEqual((self.dest.parent / (dlss.BRIDGE_DLL + ".old")).read_bytes(), b"old")
        self.assertEqual(self.names(), sorted([dlss.BRIDGE_DLL, dlss.BRIDGE_DLL + ".old"]))     # (no .part left)
        self.assertEqual(len(self.notes), 1)
        self.assertIn("next start", self.notes[0])

    def test_the_next_job_deletes_what_was_left_and_keeps_what_is_still_loaded(self):
        old, old2 = (self.dest.parent / (dlss.BRIDGE_DLL + s) for s in (".old", ".old-2"))
        old.write_bytes(b"older")
        old2.write_bytes(b"oldest")
        real = Path.unlink

        def unlink(p, *a, **k):
            if p == old2:
                raise PermissionError(5, "Access is denied")      # (still loaded by a running game)
            real(p, *a, **k)
        with mock.patch.object(Path, "unlink", unlink):
            dlss._put(self.src, self.dest)
        self.assertEqual(self.dest.read_bytes(), b"new")
        self.assertEqual(self.names(), sorted([dlss.BRIDGE_DLL, dlss.BRIDGE_DLL + ".old-2"]))

    def test_a_second_file_in_use_gets_the_next_free_name(self):
        (self.dest.parent / (dlss.BRIDGE_DLL + ".old")).write_bytes(b"older")
        real = Path.unlink

        def unlink(p, *a, **k):
            if p.name.endswith(".old"):
                raise PermissionError(5, "Access is denied")
            real(p, *a, **k)
        with self.in_use_once(), mock.patch.object(Path, "unlink", unlink):
            dlss._put(self.src, self.dest)
        self.assertEqual(self.dest.read_bytes(), b"new")
        self.assertEqual((self.dest.parent / (dlss.BRIDGE_DLL + ".old-2")).read_bytes(), b"old")

    def test_a_replace_that_keeps_failing_says_why_in_plain_words_and_keeps_the_old_file(self):
        def replace(src, dest):
            raise PermissionError(5, "Access is denied")
        with mock.patch.object(dlss.os, "replace", replace):
            with self.assertRaises(journal.StepFailed) as ctx:
                dlss._put(self.src, self.dest, self.notes.append)
        self.assertIn(dlss.BRIDGE_DLL, ctx.exception.message)
        self.assertIn("Close the game", ctx.exception.message)
        self.assertEqual(self.dest.read_bytes(), b"old")
        self.assertEqual(self.names(), [dlss.BRIDGE_DLL])
        self.assertEqual(self.notes, [])

    def test_a_copy_that_fails_is_a_step_failure_too(self):
        with mock.patch.object(dlss.shutil, "copyfile", side_effect=OSError(28, "No space left on device")):
            with self.assertRaises(journal.StepFailed) as ctx:
                dlss._put(self.src, self.dest)
        self.assertIn("No space left", ctx.exception.message)
        self.assertEqual(self.dest.read_bytes(), b"old")


class NothingOfNvidiasIsTracked(unittest.TestCase):
    def test_no_nvidia_file_is_in_the_repository(self):
        root = Path(__file__).resolve().parents[3]
        try:
            tracked = subprocess.run(["git", "ls-files", "-z"], cwd=root, capture_output=True, check=True).stdout
        except (OSError, subprocess.CalledProcessError):
            self.skipTest("no git, or not a checkout")
        names = [p.decode("utf-8", "replace") for p in tracked.split(b"\0") if p]
        self.assertTrue(names)
        bad = [n for n in names
               if re.fullmatch(r"nvsdk_ngx.*\.(h|lib)|nvngx_.*\.dll", n.rsplit("/", 1)[-1], re.IGNORECASE)]
        self.assertEqual(bad, [])


if __name__ == "__main__":
    unittest.main()
