"""Tests for the Android shader pack (des_setup/android.py) with a fake host: both variants run with their env (and
none of this PC's own knobs), the pack is one zip with both variants' files, a host that ignores the clamp is refused, a second run is skipped, and a
failed pass leaves no pack and no done step. Then the folder the player copies onto the phone (android.fill) and the
android command that makes it (its phases and lines, with the compile and the pass stood in for).

  cd tools/setup && python -m unittest tests.test_android
"""
import contextlib
import io
import os
import sys
import tempfile
import unittest
import zipfile
from pathlib import Path
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from des_setup import __main__ as cli, android, journal, lift  # noqa: E402

FAKE = Path(__file__).resolve().parent / "fake_shader_host.py"


class AndroidShaders(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        root = Path(self.tmp.name)
        self.data, self.game = root / "data", root / "game"
        self.game.mkdir()
        eboot = self.data / "inputs" / lift.EBOOT
        eboot.parent.mkdir(parents=True, exist_ok=True)
        eboot.write_bytes(b"elf")
        self.host = root / "host" / "des_host"
        self.host.parent.mkdir()
        self.host.write_bytes(b"x")                 # (the fake runs by its script: the host is the command's last item)
        self.log = root / "host.log"
        self.jr = journal.Journal(self.data / "setup" / "journal.json")
        env = mock.patch.dict(os.environ, {"FAKE_HOST_LOG": str(self.log), "FAKE_HOST_MODE": "ok"})
        env.start()
        self.addCleanup(env.stop)

    def cmd(self):
        return [sys.executable, str(FAKE), str(self.host)]

    def run_pass(self, **kw):
        return android.shaders(self.cmd(), self.game, self.data, self.jr, **kw)

    def runs(self):
        return self.log.read_text(encoding="utf-8").splitlines() if self.log.is_file() else []

    def test_both_variants_run_with_their_env(self):
        self.assertTrue(self.run_pass())
        runs = self.runs()
        self.assertEqual(len(runs), 2)
        self.assertTrue(runs[0].startswith("1 vulkan 1 "))
        self.assertTrue(runs[1].startswith("0 vulkan 1 "))
        self.assertIn("--shaders", runs[0])
        self.assertTrue((self.data / "build" / "spv-android-1" / "gpu" / "precompile_spv.stamp").is_file())
        self.assertTrue((self.data / "build" / "spv-android-0" / "gpu" / "precompile_spv.stamp").is_file())
        self.assertTrue((self.data / "setup" / "logs" / "android_shaders_1.log").is_file())
        self.assertTrue((self.data / "setup" / "logs" / "android_shaders_0.log").is_file())

    def test_this_pcs_own_knobs_stay_out_of_the_pass(self):
        # (run from the PC's start screen: the engine has the game's environment, with its settings rows in it)
        pc = {"RSX_AO": "1", "RSX_BACKEND": "d3d12", "RSX_VF_LEAN": "0", "DES_UI_OPEN": "android-prepare",
              "PS3_VFS_ROOT": "x"}
        with mock.patch.dict(os.environ, pc):
            self.assertTrue(self.run_pass())
        runs = self.runs()
        self.assertEqual(len(runs), 2)
        self.assertTrue(runs[0].startswith("1 vulkan 1 "), runs[0])
        self.assertTrue(runs[1].startswith("0 vulkan 1 "), runs[1])
        for run in runs:                        # (FAKE_HOST_LOG and FAKE_HOST_MODE got through: the log is there)
            self.assertTrue(run.endswith(" PS3_SHADER_CACHE,RSX_BACKEND,RSX_SPV_FETCH_CLAMP,RSX_VF_LEAN"), run)

    def test_the_pack_holds_both_variants_and_the_caches_stay_whole(self):
        seen = []
        self.run_pass(progress=lambda d, t: seen.append((d, t)))
        pack = self.data / "android" / "spv.zip"
        with zipfile.ZipFile(pack) as z:
            names = z.namelist()
            self.assertEqual(names, ["c0_0.spv", "c0_1.spv", "c1_0.spv", "c1_1.spv"])
            self.assertEqual(names, sorted(names))
            self.assertTrue(all(n.endswith(".spv") and "/" not in n for n in names))
            self.assertTrue(all(i.date_time == (1980, 1, 1, 0, 0, 0) for i in z.infolist()))
            self.assertEqual(z.read("c1_0.spv"), b"spv\x00")
        self.assertFalse((self.data / "android" / "spv.zip.part").exists())
        self.assertTrue((self.data / "build" / "spv-android-1" / "gpu" / "spv" / "c1_0.spv").is_file())
        self.assertTrue(seen and seen[-1][0] == seen[-1][1] == 2000)

    def test_a_host_that_ignores_the_clamp_is_refused(self):
        with mock.patch.dict(os.environ, {"FAKE_HOST_MODE": "ignore"}):
            with self.assertRaises(journal.StepFailed) as ctx:
                self.run_pass()
        self.assertIn("ignores RSX_SPV_FETCH_CLAMP", str(ctx.exception))
        self.assertIn("first start", str(ctx.exception))
        self.assertFalse((self.data / "android" / "spv.zip").exists())

    def test_a_second_run_is_skipped(self):
        self.assertTrue(self.run_pass())
        self.assertFalse(self.run_pass())
        self.assertEqual(len(self.runs()), 2)
        self.assertEqual(self.jr.state(android.STEP)["state"], "done")

    def test_another_host_runs_again(self):
        self.run_pass()
        self.host.write_bytes(b"a longer host")
        self.assertTrue(self.run_pass())
        self.assertEqual(len(self.runs()), 4)

    def test_a_failed_pass_leaves_no_pack_and_no_done_step(self):
        with mock.patch.dict(os.environ, {"FAKE_HOST_MODE": "fail"}):
            with self.assertRaises(journal.StepFailed) as ctx:
                self.run_pass()
        self.assertIn("first start", str(ctx.exception))
        self.assertFalse((self.data / "android" / "spv.zip").exists())
        self.assertFalse((self.data / "android" / "spv.zip.part").exists())
        self.assertNotEqual(self.jr.state(android.STEP).get("state"), "done")

    def test_an_older_pack_is_replaced(self):
        old = self.data / "android" / "spv.zip"
        old.parent.mkdir(parents=True)
        with zipfile.ZipFile(old, "w") as z:
            z.writestr("old.spv", b"x")
        self.run_pass()
        with zipfile.ZipFile(old) as z:
            self.assertNotIn("old.spv", z.namelist())
            self.assertIn("c1_0.spv", z.namelist())

    def test_the_same_inputs_make_the_same_bytes(self):
        self.run_pass()
        pack = self.data / "android" / "spv.zip"
        first = pack.read_bytes()
        pack.unlink()
        self.jr = journal.Journal(self.data / "setup" / "journal2.json")
        self.run_pass()
        self.assertEqual(pack.read_bytes(), first)


STAMP = "ab" * 32


def _app(path: Path, stamp):
    """A stand-in app: a zip with the module stamp it was built for (None: an older app, without one)."""
    path.parent.mkdir(parents=True, exist_ok=True)
    with zipfile.ZipFile(path, "w") as z:
        z.writestr("classes.dex", b"dex")
        if stamp is not None:
            z.writestr(android.APP_STAMP, stamp + "\n")
    return path


class CopyFolder(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        root = Path(self.tmp.name)
        self.data, self.src = root / "data", root / "src"
        built = self.data / "android"
        built.mkdir(parents=True)
        (built / android.MODULE).write_bytes(b"module")
        (built / android.MODULE_STAMP).write_text(STAMP + "\n", encoding="ascii")
        (built / android.PACK).write_bytes(b"pack")
        (built / "des_game.map").write_text("map", encoding="ascii")
        eboot = self.data / "inputs" / lift.EBOOT
        eboot.parent.mkdir(parents=True)
        eboot.write_bytes(b"elf")
        (self.data / "inputs" / "a.edat").write_bytes(b"edat")
        lists = self.src / "port" / "data" / android.LISTS
        lists.mkdir(parents=True)
        (lists / "BLUS30443-01.00.tsv").write_text("x\n", encoding="ascii")
        (lists / "readme.txt").write_text("not a list\n", encoding="ascii")
        self.app = _app(self.src / android.APP, STAMP)
        self.out = android.copy_folder(self.data)
        self.notes = []

    def fill(self, **kw):
        return android.fill(self.data, self.src, note=self.notes.append, **kw)

    def files(self):
        return sorted(p.relative_to(self.out).as_posix() for p in self.out.rglob("*") if p.is_file())

    def copies(self):
        """The .part names shutil.copy2 is asked for, with whether the folder had a stamp at that moment."""
        seen, real = [], android.shutil.copy2

        def copy(s, d):
            seen.append((Path(d).name, (self.out / android.MODULE_STAMP).exists()))
            return real(s, d)
        return seen, mock.patch.object(android.shutil, "copy2", copy)

    def test_the_folder_holds_what_the_phone_reads_and_is_alone_in_its_parent(self):
        self.assertEqual(self.fill(), self.out)
        self.assertEqual([p.name for p in self.out.parent.iterdir()], [android.FOLDER])
        self.assertEqual(self.files(), sorted([android.FOLDER + ".apk", android.MODULE, android.MODULE_STAMP,
                                               android.PACK, "inputs/" + lift.EBOOT, "inputs/a.edat",
                                               "pso_index/BLUS30443-01.00.tsv"]))
        self.assertEqual((self.out / android.MODULE_STAMP).read_text(encoding="ascii").strip(), STAMP)
        self.assertEqual((self.out / (android.FOLDER + ".apk")).read_bytes(), self.app.read_bytes())

    def test_the_name_is_the_apps_folder_on_the_phone(self):
        root = Path(__file__).resolve().parents[3]
        for f in (root / "port" / "android" / "java" / "org" / "soulbrandt" / "app" / "GameActivity.java",
                  root / "port" / "ui" / "src" / "android_send.hpp"):
            self.assertIn(android.FOLDER + '"', f.read_text(encoding="utf-8"), f.name)

    def test_a_second_fill_copies_only_the_stamp(self):
        self.fill()
        seen, patch = self.copies()
        with patch:
            self.fill()
        self.assertEqual(seen, [(android.MODULE_STAMP + ".part", False)])

    def test_the_old_stamp_goes_first_and_the_new_one_last(self):
        self.fill()
        (self.data / "android" / android.MODULE).write_bytes(b"module 2")
        seen, patch = self.copies()
        with patch:
            self.fill()
        self.assertEqual(seen, [(android.MODULE + ".part", False), (android.MODULE_STAMP + ".part", False)])
        self.assertEqual((self.out / android.MODULE).read_bytes(), b"module 2")
        self.assertTrue((self.out / android.MODULE_STAMP).is_file())
        self.assertEqual(list(self.out.rglob("*.part")), [])

    def test_an_app_for_another_module_or_an_older_app_is_refused_and_nothing_changes(self):
        for stamp in ("cd" * 32, None):
            with self.subTest(stamp=stamp):
                _app(self.app, stamp)
                with self.assertRaises(journal.StepFailed) as ctx:
                    self.fill()
                self.assertIn("another version", ctx.exception.message)
                self.assertFalse(self.out.exists())

    def test_the_given_app_comes_before_the_releases(self):
        mine = _app(Path(self.tmp.name) / "mine.apk", STAMP)
        with zipfile.ZipFile(mine, "a") as z:
            z.writestr("mine", b"1")
        self.fill(apk=mine)
        self.assertEqual((self.out / (android.FOLDER + ".apk")).read_bytes(), mine.read_bytes())

    def test_a_given_app_that_is_not_there_is_refused(self):
        with self.assertRaises(journal.StepFailed):
            self.fill(apk=Path(self.tmp.name) / "none.apk")
        self.assertFalse(self.out.exists())

    def test_without_an_app_the_folder_has_none_and_says_so(self):
        self.fill()
        self.app.unlink()
        self.fill()
        self.assertNotIn(android.FOLDER + ".apk", self.files())
        self.assertTrue(any("--apk" in n for n in self.notes), self.notes)

    def test_without_a_pack_an_older_one_goes(self):
        self.fill()
        (self.data / "android" / android.PACK).unlink()
        self.fill()
        self.assertNotIn(android.PACK, self.files())
        self.assertTrue(any(android.LATER in n for n in self.notes), self.notes)

    def test_what_the_player_put_in_it_stays(self):
        game = self.out / "My game" / "PS3_GAME" / "PARAM.SFO"
        game.parent.mkdir(parents=True)
        game.write_bytes(b"sfo")
        (self.out / "inputs").mkdir()
        (self.out / "inputs" / "old.edat").write_bytes(b"old")
        self.fill()
        self.assertTrue(game.is_file())
        self.assertTrue((self.out / "inputs" / "old.edat").is_file())

    def test_no_module_stamp_or_prepared_files_is_refused(self):
        for gone in (self.data / "android" / android.MODULE, self.data / "android" / android.MODULE_STAMP,
                     self.data / "inputs" / lift.EBOOT):
            with self.subTest(gone=gone.name):
                kept = gone.read_bytes()
                gone.unlink()
                with self.assertRaises(journal.StepFailed):
                    self.fill()
                self.assertFalse(self.out.exists())
                gone.write_bytes(kept)


    # The release's own app (a release-info.txt that names it), downloaded when the folder has no bundled one for this
    # module.
    ASSET = "Soulbrandt-0.2.3-pre.1-android.apk"
    URL = "https://github.com/JonathanDC64/Soulbrandt/releases/download/v0.2.3-pre.1/" + ASSET

    def release_info(self, **change):
        lines = {"version": "0.2.3-pre.1", "android_app": self.ASSET, "android_app_url": self.URL,
                 "android_app_size": "1234", "android_app_sha256": "cd" * 32}
        lines.update(change)
        (self.src / "release-info.txt").write_text("".join(f"{k}={v}\n" for k, v in lines.items() if v is not None),
                                                   encoding="ascii")

    def downloads(self, stamp=STAMP, error=None):
        """Stands in for fetch.fetch: writes an app with `stamp` to dest. Returns the entries it was asked for."""
        asked = []

        def fetch(entry, cache, progress=None, note=None, dest=None):
            asked.append((entry, Path(cache), dest))
            if error:
                raise error
            return _app(Path(dest), stamp)
        return asked, mock.patch.object(android.fetch, "fetch", fetch)

    def test_the_release_app_is_downloaded_when_none_is_bundled(self):
        self.app.unlink()
        self.release_info()
        asked, patch = self.downloads()
        with patch:
            self.assertEqual(self.fill(), self.out)
        want = {"name": "android-app", "version": "0.2.3-pre.1", "url": self.URL, "size": 1234, "sha256": "cd" * 32}
        self.assertEqual(asked, [(want, self.data / "downloads", self.data / "downloads" / self.ASSET)])
        self.assertEqual((self.out / (android.FOLDER + ".apk")).read_bytes(),
                         (self.data / "downloads" / self.ASSET).read_bytes())
        self.assertTrue(any("downloaded " + self.ASSET in n for n in self.notes), self.notes)

    def test_a_bundled_app_for_this_module_is_not_downloaded(self):
        self.release_info()
        asked, patch = self.downloads()
        with patch:
            self.fill()
        self.assertEqual(asked, [])
        self.assertEqual((self.out / (android.FOLDER + ".apk")).read_bytes(), self.app.read_bytes())

    def test_a_stale_bundled_app_gives_way_to_the_download(self):
        _app(self.app, "cd" * 32)
        self.release_info()
        asked, patch = self.downloads()
        with patch:
            self.fill()
        self.assertEqual(len(asked), 1)
        self.assertEqual(android.app_stamp(self.out / (android.FOLDER + ".apk")), STAMP)

    def test_a_downloaded_app_for_another_module_is_refused(self):
        self.app.unlink()
        self.release_info()
        asked, patch = self.downloads(stamp="ef" * 32)
        with patch, self.assertRaises(journal.StepFailed) as ctx:
            self.fill()
        self.assertIn("another version", ctx.exception.message)
        self.assertFalse(self.out.exists())

    def test_a_failed_download_leaves_the_folder_as_it_was(self):
        self.fill()
        before = {f: (self.out / f).read_bytes() for f in self.files()}
        (self.data / "android" / android.MODULE).write_bytes(b"module 2")
        self.app.unlink()
        self.release_info()
        asked, patch = self.downloads(error=android.fetch.FetchError("the download stopped"))
        with patch, self.assertRaises(android.fetch.FetchError):
            self.fill()
        self.assertEqual({f: (self.out / f).read_bytes() for f in self.files()}, before)

    def test_a_failed_download_without_a_folder_makes_none(self):
        self.app.unlink()
        self.release_info()
        asked, patch = self.downloads(error=android.fetch.FetchError("the download stopped"))
        with patch, self.assertRaises(android.fetch.FetchError):
            self.fill()
        self.assertFalse(self.out.exists())

    def test_the_given_app_is_never_downloaded_over(self):
        self.release_info()
        mine = _app(Path(self.tmp.name) / "mine.apk", STAMP)
        asked, patch = self.downloads()
        with patch:
            self.fill(apk=mine)
        self.assertEqual(asked, [])

    def test_release_info_that_does_not_name_the_app_properly_gives_no_download(self):
        bad = ({"android_app": None}, {"android_app_url": None}, {"android_app_size": None},
               {"android_app_sha256": None}, {"android_app_size": "big"}, {"android_app_size": "0"},
               {"android_app_sha256": "CD" * 32}, {"android_app_sha256": "cd" * 31},
               {"android_app_url": "http://example.org/a.apk"}, {"android_app": "../a.apk"}, {"version": None})
        for change in bad:
            with self.subTest(change=change):
                self.release_info(**change)
                self.assertIsNone(android.release_app(self.src))
                self.app.unlink(missing_ok=True)
                asked, patch = self.downloads()
                with patch:
                    self.fill()
                self.assertEqual(asked, [])
                self.assertNotIn(android.FOLDER + ".apk", self.files())
                _app(self.app, STAMP)
        (self.src / "release-info.txt").unlink()
        self.assertIsNone(android.release_app(self.src))

    def test_a_release_info_with_the_app_gives_its_entry(self):
        self.release_info()
        entry, name = android.release_app(self.src)
        self.assertEqual((entry["size"], entry["sha256"], name), (1234, "cd" * 32, self.ASSET))


class FakeCompile:
    """compile.Compile's stand-in: run_all writes the module and its stamp, or fails as `fail` says."""
    fail = None

    def __init__(self, data, jr, cc, ld, desc=None, jobs=0, progress=None, memory=None):
        self.data, self.progress, self.desc = Path(data), progress, desc

    def run_all(self):
        if FakeCompile.fail:
            raise journal.StepFailed(FakeCompile.fail, "boom")
        out = self.data / "android"
        out.mkdir(parents=True, exist_ok=True)
        (out / android.MODULE).write_bytes(b"module")
        (out / android.MODULE_STAMP).write_text(STAMP + "\n", encoding="ascii")
        self.progress("compile", 1, 1)
        return out / android.MODULE


class AndroidCommand(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        root = Path(self.tmp.name)
        self.data, self.src, self.game = root / "data", root / "src", root / "game"
        (self.game / "PS3_GAME").mkdir(parents=True)
        eboot = self.data / "inputs" / lift.EBOOT
        eboot.parent.mkdir(parents=True)
        eboot.write_bytes(b"elf")
        (self.src / "port" / "data" / android.LISTS).mkdir(parents=True)
        _app(self.src / android.APP, STAMP)
        FakeCompile.fail = None
        self.shader_failure = False
        self.passes = []
        for p in (mock.patch.object(cli.compile_step, "Compile", FakeCompile),
                  mock.patch.object(cli.compile_step, "android_toolchain", lambda data, cc, ld: (["cc"], ["ld"])),
                  mock.patch.object(cli.compile_step, "SRC", self.src),
                  mock.patch.object(cli.pipeline, "quiet_and_awake", lambda emit: None),
                  mock.patch.object(cli.pipeline, "_short_of_space", lambda data, phase: None),
                  mock.patch.object(cli.android, "shaders", self.fake_shaders)):
            p.start()
            self.addCleanup(p.stop)

    def fake_shaders(self, host, game, data, jr, progress=None, note=None):
        self.passes.append(Path(game))
        if self.shader_failure:
            raise journal.StepFailed(android.STEP, f"the shader pass failed; {android.LATER}")
        (Path(data) / "android" / android.PACK).write_bytes(b"pack")
        progress(1, 1)
        return True

    def run_cmd(self):
        out = io.StringIO()
        with contextlib.redirect_stdout(out):
            rc = cli.main(["android", "--data", str(self.data), "--host", "des_host", "--game", str(self.game)])
        return rc, out.getvalue().splitlines()

    def test_the_four_phases_and_the_folder(self):
        rc, lines = self.run_cmd()
        self.assertEqual(rc, 0, lines)
        self.assertIn("@plan compile shaders pack folder", lines)
        for phase in android.PHASES:
            self.assertIn(f"@step {phase} start", lines)
        self.assertIn("@step shaders done", lines)
        self.assertIn("@step pack done", lines)
        self.assertIn("@step folder done", lines)
        self.assertTrue(any(l.startswith("@progress pack ") for l in lines), lines)
        folder = android.copy_folder(self.data)
        self.assertTrue((folder / "game-1.pack").is_file())
        self.assertIn(f"@file folder {folder}", lines)
        self.assertIn("@overall 1000/1000", lines)
        self.assertEqual(lines[-1], "@done ok")
        self.assertEqual(self.passes, [self.game])
        self.assertTrue((folder / android.PACK).is_file())
        self.assertTrue((self.data / "setup" / "logs" / "android.log").is_file())
        rc, lines = self.run_cmd()                      # (again: the pack is up to date)
        self.assertEqual(rc, 0, lines)
        self.assertIn("@step pack skip", lines)

    def test_a_game_folder_with_names_that_collide_fails_the_pack_with_its_sentence(self):
        from unittest import mock
        with mock.patch.object(cli.android, "pack_game",
                               mock.Mock(side_effect=journal.StepFailed("android:pack", "Two files are the same."))):
            rc, lines = self.run_cmd()
        self.assertEqual(rc, 1, lines)
        self.assertTrue(any("Two files are the same." in l and l.startswith("@error") for l in lines), lines)
        self.assertEqual(lines[-1], "@done failed")

    def test_a_failed_shader_pass_still_makes_the_folder_without_a_pack(self):
        self.shader_failure = True
        rc, lines = self.run_cmd()
        self.assertEqual(rc, 0, lines)
        self.assertIn("@step shaders skip", lines)
        self.assertEqual(lines[-1], "@done ok")
        folder = android.copy_folder(self.data)
        self.assertTrue((folder / android.MODULE_STAMP).is_file())
        self.assertFalse((folder / android.PACK).exists())

    def test_without_setup_it_says_so_and_builds_nothing(self):
        (self.data / "inputs" / lift.EBOOT).unlink()
        rc, lines = self.run_cmd()
        self.assertEqual(rc, 1)
        self.assertIn("@error game compile Set up the game on this PC first.", lines)
        self.assertEqual(lines[-1], "@done failed")
        self.assertFalse((self.data / "android").exists())

    def test_a_failed_compile_fails_the_run_before_the_pass(self):
        FakeCompile.fail = "cc:ppu_000"
        rc, lines = self.run_cmd()
        self.assertEqual(rc, 1)
        self.assertIn("@error step cc:ppu_000 Building the game failed on ppu_000.", lines)
        self.assertEqual(lines[-1], "@done failed")
        self.assertEqual(self.passes, [])

    def test_an_app_for_another_module_fails_the_folder_with_its_sentence(self):
        _app(self.src / android.APP, "cd" * 32)
        rc, lines = self.run_cmd()
        self.assertEqual(rc, 1)
        self.assertIn("@error step folder The app is for another version of the game's code.", lines)
        self.assertEqual(lines[-1], "@done failed")

    def test_a_running_setup_is_left_alone(self):
        held = cli.pipeline.lock(self.data / "setup" / "run.lock")
        self.addCleanup(held.close)
        rc, lines = self.run_cmd()
        self.assertEqual(rc, 1)
        self.assertIn("@error busy - Setup is already running.", lines)
        self.assertFalse((self.data / "android").exists())


if __name__ == "__main__":
    unittest.main()
