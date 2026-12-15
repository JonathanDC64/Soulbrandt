"""Tests for the Android game module's stamp in release-info.txt (tools/release/package.py's module_stamp), on a
made-up tree: summed from the two archives by the revision's own module_stamp.py, it is the stamp the same tree gives
on disk (what setup and the APK build sum in a checkout); a revision without the description has none.

  python -m unittest discover -s tools/release/tests -p test_package_module_stamp.py
"""
import importlib.util
import io
import json
import sys
import tarfile
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import package as p  # noqa: E402

ROOT = Path(__file__).resolve().parents[3]
STAMP_PY = ROOT / "tools" / "setup" / "des_setup" / "module_stamp.py"

DESC = {"objects": [{"name": "glue", "src": "{src}/ps3recomp/rt/glue.c", "args": ["-I{src}/ps3recomp/inc"]}],
        "headers": ["{src}/ps3recomp/inc/lifted_reads.h"]}
PORT = {
    "tools/setup/des_setup/game_build_android.json": json.dumps(DESC),
    "tools/setup/des_setup/compile.py": "# the build\n",
    "tools/setup/des_setup/module_stamp.py": STAMP_PY.read_text(encoding="utf-8"),
    "scripts/build_spu.py": "# lifter\n",
    "port/insn_hooks.txt": "hooks\n",
}
FORK = {
    "tools/lifter.py": "# lifter\n",
    "tools/pkg_extract.py": "# not in a download, still summed\n",
    "rt/glue.c": "#include <by_dir.h>\n",
    "inc/by_dir.h": "/* x */\n",
    "inc/lifted_reads.h": "/* y */\n",
}


def tar_of(files):
    buf = io.BytesIO()
    with tarfile.open(fileobj=buf, mode="w") as tar:
        for name, text in sorted(files.items()):
            data = text.encode("utf-8")
            info = tarfile.TarInfo(name)
            info.size = len(data)
            tar.addfile(info, io.BytesIO(data))
    return buf.getvalue()


def load_module_stamp():
    spec = importlib.util.spec_from_file_location("module_stamp_for_test", STAMP_PY)
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod


class PackageModuleStamp(unittest.TestCase):
    def test_archives_give_the_checkouts_stamp(self):
        ms = load_module_stamp()
        with tempfile.TemporaryDirectory() as tmp:
            for rel, text in list(PORT.items()) + [("ps3recomp/" + k, v) for k, v in FORK.items()]:
                path = Path(tmp) / rel
                path.parent.mkdir(parents=True, exist_ok=True)
                path.write_bytes(text.replace("\n", "\r\n").encode("utf-8"))      # (a Windows checkout)
            want = ms.stamp(ms.DiskTree(tmp))
            self.assertIn("ps3recomp/tools/pkg_extract.py", ms.inputs(ms.DiskTree(tmp)))
        self.assertEqual(p.module_stamp(tar_of(PORT), tar_of(FORK)), want)

    def test_no_description_no_stamp(self):
        port = {k: v for k, v in PORT.items() if not k.endswith(".json")}
        self.assertIsNone(p.module_stamp(tar_of(port), tar_of(FORK)))
        port = {k: v for k, v in PORT.items() if not k.endswith("module_stamp.py")}
        self.assertIsNone(p.module_stamp(tar_of(port), tar_of(FORK)))


if __name__ == "__main__":
    unittest.main()
