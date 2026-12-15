"""Tests for --android-app (tools/release/package.py): the app for Android phones in the Windows and Linux downloads.

  python -m unittest discover -s tools/release/tests
"""
import io
import os
import sys
import tempfile
import unittest
import zipfile
from pathlib import Path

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


if __name__ == "__main__":
    unittest.main()
