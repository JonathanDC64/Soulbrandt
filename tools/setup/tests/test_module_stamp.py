"""Tests for the Android game module's stamp (des_setup/module_stamp.py) on small made-up trees: it sums the lifter's
files (the same ones lift.toolset does), the build and the module's code through its #includes, and nothing else; line
ends do not count; a tree on disk and the same tree from an archive agree; release-info.txt's stamp wins; the
coverage check names a file the compile read that the stamp leaves out.

  cd tools/setup && python -m unittest tests.test_module_stamp
"""
import json
import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from des_setup import lift, module_stamp as ms  # noqa: E402

DESC = {
    "objects": [
        {"name": "ppu", "glob": "{work}/recomp/ppu_recomp_*.cpp",
         "args": ["-I{work}/recomp", "-I{src}/inc", "-include{src}/inc/forced.h"]},
        {"name": "glue", "src": "{src}/rt/glue.c", "args": ["-I", "{src}/inc", "-I{src}/rt"]},
    ],
    "headers": ["{src}/inc/lifted_reads.h"],
}

FILES = {
    "tools/setup/des_setup/game_build_android.json": json.dumps(DESC),
    "tools/setup/des_setup/compile.py": "# the build\n",
    "tools/setup/des_setup/update.py": "# not the module's\n",
    "ps3recomp/tools/lifter.py": "# lifter\n",
    "ps3recomp/tools/deep/part.py": "# lifter, deeper\n",
    "ps3recomp/tools/readme.txt": "not a script\n",
    "ps3recomp/tools/__pycache__/lifter.py": "# a cache\n",
    "scripts/lift_ppu.json": "{}\n",
    "scripts/build_spu.py": "# lifter\n",
    "scripts/sub/other.py": "# one level only\n",
    "port/insn_hooks.txt": "hooks\n",
    "port/regions/eu.inc": "eu\n",
    "port/regions/notes.txt": "not a table\n",
    "rt/glue.c": '#include "glue_own.h"\n#include <inc_by_dir.h>\n#include <stdio.h>\n',
    "rt/glue_own.h": "/* the folder of the file */\n",
    "inc/inc_by_dir.h": "/* through -I */\n#ifdef _WIN32\n#  include \"win_only.h\"\n#endif\n",
    "inc/win_only.h": "/* every candidate counts */\n",
    "inc/forced.h": "/* -include */\n",
    "inc/lifted_reads.h": '#include "chained.h"\n',
    "inc/chained.h": "/* through a header */\n",
    "inc/unused.h": "/* nobody includes it */\n",
    "work/recomp/ppu_recomp_000.cpp": '#include "lifted_reads.h"\n',
    "port/ui/src/menu.cpp": "/* the app's, not the module's */\n",
}

WANT = sorted([
    "tools/setup/des_setup/game_build_android.json", "tools/setup/des_setup/compile.py",
    "ps3recomp/tools/lifter.py", "ps3recomp/tools/deep/part.py", "scripts/lift_ppu.json", "scripts/build_spu.py",
    "port/insn_hooks.txt", "port/regions/eu.inc",
    "rt/glue.c", "rt/glue_own.h", "inc/inc_by_dir.h", "inc/win_only.h", "inc/forced.h", "inc/lifted_reads.h",
    "inc/chained.h",
])


def make_tree(root: Path, files: dict, crlf=False):
    for rel, text in files.items():
        p = root / rel
        p.parent.mkdir(parents=True, exist_ok=True)
        p.write_bytes(text.replace("\n", "\r\n" if crlf else "\n").encode("utf-8"))


class ModuleStamp(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        self.root = Path(self.tmp.name) / "a"
        make_tree(self.root, FILES)

    def test_sums_the_lifter_the_build_and_the_included_code(self):
        self.assertEqual(ms.inputs(ms.DiskTree(self.root)), WANT)

    def test_a_change_counts_only_in_a_summed_file(self):
        before = ms.stamp(ms.DiskTree(self.root))
        for rel in ("inc/unused.h", "work/recomp/ppu_recomp_000.cpp", "port/ui/src/menu.cpp",
                    "tools/setup/des_setup/update.py", "scripts/sub/other.py"):
            (self.root / rel).write_text("changed\n", encoding="utf-8")
        self.assertEqual(ms.stamp(ms.DiskTree(self.root)), before)
        for rel in WANT:
            if rel.endswith(".json"):
                continue                                    # (the description must stay readable)
            with self.subTest(rel=rel):
                p = self.root / rel
                old = p.read_bytes()
                p.write_bytes(old + b"/* x */\n")
                self.assertNotEqual(ms.stamp(ms.DiskTree(self.root)), before)
                p.write_bytes(old)

    def test_line_ends_do_not_count(self):
        other = Path(self.tmp.name) / "b"
        make_tree(other, FILES, crlf=True)
        self.assertEqual(ms.stamp(ms.DiskTree(other)), ms.stamp(ms.DiskTree(self.root)))

    def test_an_archive_and_a_checkout_agree(self):
        files = {rel: text.encode("utf-8") for rel, text in FILES.items()}
        self.assertEqual(ms.stamp(ms.FileTree(files)), ms.stamp(ms.DiskTree(self.root)))

    def test_lifter_files_are_lift_toolsets(self):
        """A change to a file changes lift.toolset exactly when the stamp counts it as the lifter's."""
        before = lift.toolset(self.root)
        for rel in FILES:
            with self.subTest(rel=rel):
                p = self.root / rel
                old = p.read_bytes()
                p.write_bytes(old + b"#\n")
                self.assertEqual(lift.toolset(self.root) != before, ms.lifter_file(rel))
                p.write_bytes(old)

    def test_release_info_wins(self):
        mine = ms.for_tree(self.root)
        self.assertEqual(mine, ms.stamp(ms.DiskTree(self.root)))
        given = "ab" * 32
        (self.root / "release-info.txt").write_text(f"# a release\nversion=0.2.3\n{ms.INFO_KEY}={given}\n",
                                                    encoding="utf-8")
        self.assertEqual(ms.for_tree(self.root), given)
        (self.root / "release-info.txt").write_text(f"{ms.INFO_KEY}=not-a-stamp\n", encoding="utf-8")
        self.assertEqual(ms.for_tree(self.root), mine)

    def test_no_description_no_stamp(self):
        (self.root / ms.DESC).unlink()
        with self.assertRaises(FileNotFoundError):
            ms.stamp(ms.DiskTree(self.root))

    def test_write_only_when_changed(self):
        out = Path(self.tmp.name) / ms.STAMP_FILE
        self.assertTrue(ms.write(out, "cd" * 32))
        self.assertFalse(ms.write(out, "cd" * 32))
        self.assertEqual(out.read_bytes(), ("cd" * 32 + "\n").encode())
        self.assertTrue(ms.write(out, "ef" * 32))
        self.assertFalse(out.with_name(out.name + ".part").exists())

    def test_uncovered_names_only_read_files_of_the_tree_left_out(self):
        outside = Path(self.tmp.name) / "elsewhere.h"
        outside.write_text("x\n", encoding="utf-8")
        deps = [str(self.root / "rt" / "glue.c"), str(self.root / "inc" / "unused.h"), "inc/chained.h",
                str(self.root / "gen" / "made_by_the_build.h"), str(outside)]
        self.assertEqual(ms.uncovered(self.root, deps, ms.inputs(ms.DiskTree(self.root))), ["inc/unused.h"])

    def test_parse_depfile(self):
        text = "obj.o: C:/a/b.c \\\n  C:/a/with\\ space.h $$x.h\n"
        self.assertEqual(ms.parse_depfile(text), ["C:/a/b.c", "C:/a/with space.h", "$x.h"])


if __name__ == "__main__":
    unittest.main()
