"""Tests for --android-app and --android-app-asset (tools/release/package.py): the app for Android phones, inside the
Windows and Linux downloads (a private tester zip) or as its own file of a release that setup downloads.

  python -m unittest discover -s tools/release/tests
"""
import hashlib
import io
import os
import sys
import tarfile
import tempfile
import unittest
import zipfile
from pathlib import Path
from types import SimpleNamespace
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import package as p  # noqa: E402


def apk_bytes(names=p.ANDROID_APP_NEEDS):
    buf = io.BytesIO()
    with zipfile.ZipFile(buf, "w") as z:
        for n in names:
            z.writestr(n, b"made up")
    return buf.getvalue()


class AndroidApp(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)

    def apk(self, data, name="game-android-arm64-v8a-0123456789ab.apk"):
        path = os.path.join(self.tmp.name, name)
        with open(path, "wb") as f:
            f.write(data)
        return path

    def test_goes_where_setup_takes_it_from(self):
        data = apk_bytes()
        files = p.android_app_files(self.apk(data), "Game/")
        self.assertEqual(files, [("Game/setup/android/des_app.apk", 0o644, data)])
        # des_setup/android.py's APP, under the source tree (setup/ in a download)
        self.assertEqual(p.ANDROID_APP, "setup/android/des_app.apk")

    def test_a_test_signed_app_is_refused(self):
        path = self.apk(apk_bytes(), "game-android-arm64-v8a-0123456789ab-test-signed.apk")
        with self.assertRaisesRegex(p.Error, "test key"):
            p.android_app_files(path, "Game/")

    def test_no_such_file(self):
        with self.assertRaisesRegex(p.Error, "no such file"):
            p.android_app_files(os.path.join(self.tmp.name, "none.apk"), "Game/")

    def test_not_a_zip(self):
        with self.assertRaisesRegex(p.Error, "not an app"):
            p.android_app_files(self.apk(b"not a zip"), "Game/")

    def test_each_needed_entry(self):
        for left_out in p.ANDROID_APP_NEEDS:
            with self.subTest(left_out=left_out):
                names = [n for n in p.ANDROID_APP_NEEDS if n != left_out]
                with self.assertRaisesRegex(p.Error, "has no " + left_out):
                    p.android_app_files(self.apk(apk_bytes(names)), "Game/")


TAG = "v0.2.3-pre.1"
INFO_KEYS = ("android_app=", "android_app_url=", "android_app_size=", "android_app_sha256=")


class Asset(unittest.TestCase):
    """cmd_build with the source tree and the hosts stood in for: only the app's part is under test."""

    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        self.root = Path(self.tmp.name)
        self.out = self.root / "dist"
        self.data = apk_bytes()
        self.apk = self.root / "game-android-arm64-v8a-0123456789ab.apk"
        self.apk.write_bytes(self.data)
        for target, value in (
                ("git", lambda args, **kw: "a" * 40 if "rev-parse" in args else "1700000000"),
                ("try_git", lambda args, **kw: "0.2.3-pre.1"),
                ("tree_files", lambda *a: [("Soulbrandt-0.2.3-pre.1/README.md", 0o644, b"hi")]),
                ("read_pin", lambda rev: (None, "")),
                ("program_name", lambda rev: "Prog"),
                ("player_tree", lambda *a: []),
                ("host_files", lambda exe, top, program: [(f"{top}{program}", 0o755, b"exe")]),
                ("linux_host_files", lambda folder, top, program, flag: [(f"{top}{program}", 0o755, b"x")])):
            patch = mock.patch.object(p, target, side_effect=value)
            patch.start()
            self.addCleanup(patch.stop)

    def build(self, rev=TAG, host=True, linux=True, mac=True, apk=None, **kw):
        args = SimpleNamespace(rev=rev, ps3recomp=None, host="h.exe" if host else None,
                               linux_host="l" if linux else None, macos_host="m" if mac else None,
                               android_app=None, android_app_asset=str(apk or self.apk), out=str(self.out),
                               dry_run=True)
        args.__dict__.update(kw)
        return p.cmd_build(args)

    def info(self, archive):
        path = self.out / archive
        if archive.endswith(".zip"):
            with zipfile.ZipFile(path) as z:
                names = [n for n in z.namelist() if n.endswith("release-info.txt")]
                return {n: z.read(n).decode() for n in names}, z.namelist()
        with tarfile.open(path) as t:
            names = [n for n in t.getnames() if n.endswith("release-info.txt")]
            return {n: t.extractfile(n).read().decode() for n in names}, t.getnames()

    def test_the_app_is_its_own_file(self):
        self.build()
        asset = self.out / "Soulbrandt-0.2.3-pre.1-android.apk"
        self.assertEqual(asset.read_bytes(), self.data)
        digest = hashlib.sha256(self.data).hexdigest()
        self.assertIn(f"{digest}  {asset.name}\n", (self.out / "SHA256SUMS").read_text().splitlines(True))

    def test_windows_and_linux_say_where_it_is(self):
        self.build()
        digest = hashlib.sha256(self.data).hexdigest()
        want = ["android_app=Soulbrandt-0.2.3-pre.1-android.apk",
                "android_app_url=https://github.com/JonathanDC64/Soulbrandt/releases/download/"
                f"{TAG}/Soulbrandt-0.2.3-pre.1-android.apk",
                f"android_app_size={len(self.data)}", f"android_app_sha256={digest}"]
        for archive in ("Soulbrandt-0.2.3-pre.1-windows.zip", "Soulbrandt-0.2.3-pre.1-linux.tar.xz"):
            infos, _ = self.info(archive)
            text = infos["Soulbrandt-0.2.3-pre.1/setup/release-info.txt"]
            self.assertEqual([l for l in text.splitlines() if l.startswith(INFO_KEYS)], want, archive)

    def test_nowhere_else(self):
        self.build()
        infos, _ = self.info("Soulbrandt-0.2.3-pre.1-source.zip")
        self.assertEqual(list(infos), ["Soulbrandt-0.2.3-pre.1/release-info.txt"])
        self.assertFalse(any(k in infos["Soulbrandt-0.2.3-pre.1/release-info.txt"] for k in INFO_KEYS))
        infos, _ = self.info("Soulbrandt-0.2.3-pre.1-macos.tar.xz")
        self.assertFalse(any(k in t for t in infos.values() for k in INFO_KEYS))

    def test_the_app_is_in_no_archive(self):
        self.build()
        for archive in ("source.zip", "windows.zip", "symbols.zip", "linux.tar.xz", "macos.tar.xz"):
            if (self.out / f"Soulbrandt-0.2.3-pre.1-{archive}").exists():
                _, names = self.info(f"Soulbrandt-0.2.3-pre.1-{archive}")
                self.assertFalse([n for n in names if n.endswith(".apk")], archive)

    def test_with_android_app_too(self):
        with self.assertRaisesRegex(p.Error, "give one"):
            self.build(android_app=str(self.apk))

    def test_without_a_host(self):
        with self.assertRaisesRegex(p.Error, "--host or --linux-host"):
            self.build(host=False, linux=False)

    def test_one_host_is_enough(self):
        self.build(host=False, mac=False)
        self.assertTrue((self.out / "Soulbrandt-0.2.3-pre.1-android.apk").is_file())

    def test_a_commit_is_not_a_tag(self):
        with self.assertRaisesRegex(p.Error, "release tag"):
            self.build(rev="HEAD")
        self.assertFalse((self.out / "SHA256SUMS").exists())

    def test_a_test_signed_app(self):
        path = self.root / "game-android-arm64-v8a-0123456789ab-test-signed.apk"
        path.write_bytes(self.data)
        with self.assertRaisesRegex(p.Error, "test key"):
            self.build(apk=path)

    def test_without_the_option_nothing_changes(self):
        self.build(android_app_asset=None)
        self.assertFalse(list(self.out.glob("*.apk")))
        infos, _ = self.info("Soulbrandt-0.2.3-pre.1-windows.zip")
        self.assertFalse(any(k in t for t in infos.values() for k in INFO_KEYS))


if __name__ == "__main__":
    unittest.main()
