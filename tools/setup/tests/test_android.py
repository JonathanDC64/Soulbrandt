"""Tests for the Android shader pack (des_setup/android.py) with a fake host: both variants run with their env, the
pack is one zip with both variants' files, a host that ignores the clamp is refused, a second run is skipped, and a
failed pass leaves no pack and no done step.

  cd tools/setup && python -m unittest tests.test_android
"""
import os
import sys
import tempfile
import unittest
import zipfile
from pathlib import Path
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from des_setup import android, journal, lift  # noqa: E402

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


if __name__ == "__main__":
    unittest.main()
