"""Tests for the build of mods that change the program's code (des_setup/program_build.py): the clash check against
the port's own hooks and addresses, the code-cave check, the launcher's answer, the time estimate and the set's
compile paths. No game data: the clash check reads this tree's tables, the rest made-up values.

  cd tools/setup && python -m unittest tests.test_program_build
"""
import argparse
import collections
import contextlib
import io
import json
import shutil
import sys
import tempfile
import unittest
from pathlib import Path
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
sys.path.insert(0, str(Path(__file__).resolve().parent))
from des_setup import __main__ as cli  # noqa: E402
from des_setup import journal, lift, pipeline, sfo  # noqa: E402
from des_setup import program_build as pb  # noqa: E402
from des_setup import program_mods as pm  # noqa: E402
import test_program_mods as tpm  # noqa: E402 (its made-up program)


def patch(writes, name="p"):
    return pm.Patch("mod.yml", name, [(a, bytes(b)) for a, b in writes], code=True)


def be32(w):
    return w.to_bytes(4, "big")


class Clash(unittest.TestCase):
    """guard(): a write over a port hook, a function the port replaces, or an address the port's code uses."""

    @classmethod
    def setUpClass(cls):
        cls.hooks, cls.overrides = pb._hooks(lift.SRC)
        cls.check = staticmethod(pb.guard(lift.SRC, lift.US))

    def test_tables_read(self):
        self.assertTrue(self.hooks, "port/insn_hooks.txt gave no hooks")
        self.assertTrue(self.overrides, "lift_ppu.json gave no override_funcs")

    def test_hook(self):
        at, fn = self.hooks[0]
        why = self.check(at, 4)
        self.assertIn("where the port hooks the program", why)
        self.assertIn(f"0x{at:08X}", why)
        # A write that only overlaps the hooked instruction's last byte is a clash too.
        self.assertTrue(self.check(at - 3, 4))

    def test_override(self):
        at, fn = self.overrides[0]
        self.assertIn("which the port replaces with its own code", self.check(at, 4))
        self.assertIn(fn, self.check(at, 4))

    def test_override_whole_function(self):
        at, _ = self.overrides[0]
        check = pb.guard(lift.SRC, lift.US, [{"start": f"0x{at:X}", "end": f"0x{at + 0x40:X}"}])
        self.assertIn("replaces with its own code", check(at + 0x20, 4))
        self.assertNotIn("replaces with its own code", check(at + 0x40, 4))   # (past its end)

    def test_free_place(self):
        # Some word of the code is free of the port's addresses, and the check says nothing there.
        a = 0x10200
        while self.check(a, 4) and a < 0x20000:
            a += 4
        self.assertLess(a, 0x20000)
        self.assertEqual(self.check(a, 4), "")


class Cave(unittest.TestCase):
    """cave(): a written branch into the middle of another function (or nowhere) is stage 5c."""

    FUNCS = [(0x1000, 0x1100), (0x2000, 0x2080)]

    def test_no_branch(self):
        self.assertEqual(pb.cave(patch([(0x1010, be32(0x60000000))]), self.FUNCS), "")   # nop

    def test_branch_in_own_function(self):
        # b +0x20 at 0x1010 -> 0x1030
        self.assertEqual(pb.cave(patch([(0x1010, be32(0x48000020))]), self.FUNCS), "")

    def test_call_to_function_start(self):
        # bl 0x2000 from 0x1010: +0xFF0
        self.assertEqual(pb.cave(patch([(0x1010, be32(0x48000FF1))]), self.FUNCS), "")

    def test_branch_into_other_function(self):
        # b 0x2010 from 0x1010: +0x1000
        why = pb.cave(patch([(0x1010, be32(0x48001000))]), self.FUNCS)
        self.assertIn("code cave", why)
        self.assertIn("stage 5c", why)
        self.assertIn("0x00002010", why)

    def test_branch_to_nowhere(self):
        # b 0x1800 from 0x1010 (between the functions): +0x7F0
        self.assertIn("code cave", pb.cave(patch([(0x1010, be32(0x480007F0))]), self.FUNCS))

    def test_backwards_bc(self):
        # bc 12,2,-0x10 at 0x1020 -> 0x1010 (own function): BO=12 BI=2, BD=-16
        w = (16 << 26) | (12 << 21) | (2 << 16) | (0x10000 - 0x10)
        self.assertEqual(pb.cave(patch([(0x1020, be32(w))]), self.FUNCS), "")

    def test_absolute_branch(self):
        # ba 0x2040 (inside the second function, not its start)
        self.assertIn("code cave", pb.cave(patch([(0x1010, be32(0x48002042))]), self.FUNCS))

    def test_no_function_list(self):
        self.assertEqual(pb.cave(patch([(0x1010, be32(0x48001000))]), []), "")

    def test_data_that_looks_like_a_branch(self):
        # a table value 0x48001000 written outside the code ranges is data, not a branch
        code = [(0x1000, 0x3000)]
        self.assertEqual(pb.cave(patch([(0x8010, be32(0x48001000))]), self.FUNCS, code), "")
        self.assertIn("code cave", pb.cave(patch([(0x1010, be32(0x48001000))]), self.FUNCS, code))


class BaseModule(unittest.TestCase):
    """_base_module(): ready.txt's sum, else the module file's own."""

    def test_sum_or_file(self):
        import hashlib
        with tempfile.TemporaryDirectory() as d:
            d = Path(d)
            (d / "setup").mkdir()
            (d / "game").mkdir()
            (d / "game" / "m.dll").write_bytes(b"module")
            (d / "setup" / "ready.txt").write_text("module=game/m.dll\n", encoding="utf-8")
            self.assertEqual(pb._base_module(d), hashlib.sha256(b"module").hexdigest())
            (d / "setup" / "ready.txt").write_text("module=game/m.dll\nmodule_sha256=abc\n", encoding="utf-8")
            self.assertEqual(pb._base_module(d), "abc")
            (d / "setup" / "ready.txt").write_text("module=game/none.dll\n", encoding="utf-8")
            self.assertEqual(pb._base_module(d), "")


class Answer(unittest.TestCase):
    """check_lines(): what the launcher reads (port/ui/src/program_mods.cpp)."""

    OUT = {"code": 1, "set": "0123456789abcdef", "id": "fedcba9876543210", "built": False, "module": "C:/d/m.dll",
           "list": "C:/d/patches.txt",
           "patches": [{"file": "C:/mods/a.yml", "patch": "Wide\tview"}],
           "refused": [{"file": "C:/mods/a.yml", "patch": "Cave", "why": "it uses 'alloc',\nthat is stage 5c"}],
           "minutes": [5, 8]}

    def test_lines(self):
        lines = pb.check_lines(self.OUT).splitlines()
        self.assertEqual(lines[:7], ["code=1", "set=0123456789abcdef", "id=fedcba9876543210", "built=0",
                                     "module=C:/d/m.dll", "list=C:/d/patches.txt", "minutes=5 8"])
        self.assertEqual(lines[7], "patch=C:/mods/a.yml\tWide view")
        self.assertEqual(lines[8], "refused=C:/mods/a.yml\tCave\tit uses 'alloc', that is stage 5c")
        self.assertEqual(len(lines), 9)

    def test_error(self):
        self.assertEqual(pb.check_lines({"error": "no\nELF"}), "error=no ELF\n")


class Estimate(unittest.TestCase):
    def test_from_journal(self):
        with tempfile.TemporaryDirectory() as d:
            (Path(d) / "setup").mkdir()
            steps = {"loader": {"start": 0, "end": 10}, "ppu": {"start": 10, "end": 70}, "patches": {"start": 70,
                     "end": 75}, "nids": {"start": 75, "end": 80}, "cc:ppu": {"start": 100, "end": 300},
                     "link": {"start": 300, "end": 340}}
            (Path(d) / "setup" / "journal.json").write_text(json.dumps({"steps": steps}), encoding="utf-8")
            self.assertEqual(pb.estimate(d), (5, 8))     # 80 s + 240 s = 320 s: about 5 minutes

    def test_without_journal(self):
        with tempfile.TemporaryDirectory() as d:
            self.assertEqual(pb.estimate(d), (10, 30))


class SetPaths(unittest.TestCase):
    """_SetCompile: the set's own lift and objects, the game's build's SPU programs and libsre."""

    def test_expand(self):
        with tempfile.TemporaryDirectory() as d:
            base, s = Path(d) / "base", Path(d) / "base" / "program_mods" / "x[1]"
            jr = journal.Journal(Path(d) / "j.json")
            c = pb._SetCompile(s, base, jr, "cc", "ld")
            self.assertEqual(c.expand("{work}/recomp/a.cpp"), (s / "work" / "recomp").as_posix() + "/a.cpp")
            self.assertIn("x[[]1]", c.expand("{work}/recomp/*.cpp", pattern=True))
            self.assertEqual(Path(c.expand("{work}/spu/a.cpp")), base / "work" / "spu" / "a.cpp")
            self.assertEqual(c.objdir, s / "build" / "obj")
            self.assertEqual(c.out, s / "game")


# ---- a data folder with a made-up program ----

def yml(*patches):
    """A patch file for tpm's program on the US disc: patches = (name, [(address, word)]). Addresses at 0x10000-0x107FF
    are code (the program's .text), 0x20000 and up data."""
    out = "Version: 1.2\n" + tpm.PROG.key + ":\n"
    for name, rows in patches:
        out += (f'  "{name}":\n    Games:\n      "Test":\n        {lift.US}: [ 01.00 ]\n    Patch:\n'
                + "".join(f"      - [ be32, 0x{a:X}, 0x{v:X} ]\n" for a, v in rows))
    return out


CODE = ("Code", [(0x10100, 0x38600001)])
DATA = ("Data", [(0x20010, 7)])
BOTH = ("Both", [(0x10104, 0x60000001), (0x20014, 8)])


class Folder(unittest.TestCase):
    """self.data: a data folder with the program, and ready.txt naming a game folder (its PARAM.SFO the US disc's)."""

    def setUp(self):
        self.tmp = Path(tempfile.mkdtemp(prefix="program_build_"))
        self.addCleanup(shutil.rmtree, self.tmp, ignore_errors=True)
        self.data = self.tmp / "data"
        elf = self.data / "inputs" / lift.EBOOT
        elf.parent.mkdir(parents=True)
        elf.write_bytes(tpm.ELF)
        self.game(self.data / "game", lift.US)
        (self.data / "setup").mkdir()
        (self.data / "setup" / "ready.txt").write_text("game=game\n", encoding="utf-8")

    @staticmethod
    def game(folder, title, ver="01.00"):
        (folder / "PS3_GAME").mkdir(parents=True, exist_ok=True)
        (folder / "PS3_GAME" / "PARAM.SFO").write_bytes(sfo.build({"TITLE_ID": title, "APP_VER": ver, "CATEGORY": "DG"}))

    def files(self, *patches, name="mod.yml"):
        return [(name, yml(*patches))]


class Plan(Folder):
    def test_code_patches_make_the_set_and_data_ones_stay_out_of_it(self):
        p = pb.plan(self.data, self.files(CODE, DATA, BOTH))
        self.assertEqual([x.name for x in p.code], ["Code", "Both"])
        self.assertEqual(p.refused, [])
        self.assertRegex(p.set, r"^[0-9a-f]{16}$")
        self.assertRegex(p.id, r"^[0-9a-f]{16}$")
        # a patch with data and code goes in whole: its data write is in the set's writes too
        self.assertEqual(len(p.code[1].writes), 2)
        again = pb.plan(self.data, self.files(CODE, DATA, BOTH, name="renamed.yml"))
        self.assertEqual((again.set, again.id), (p.set, p.id))               # (the set is its writes)
        other = pb.plan(self.data, self.files(("Code", [(0x10100, 0x38600002)])))
        self.assertNotEqual(other.set, p.set)

    def test_no_code_patch_no_set(self):
        p = pb.plan(self.data, self.files(DATA))
        self.assertEqual((p.set, p.id, p.code, p.refused), ("", "", [], []))
        with self.assertRaises(journal.StepFailed):
            pb.build(self.data, p, lift.US)

    def test_a_refused_patch_with_data_and_code_says_its_data_goes_too(self):
        outside = [(0x10104, 0x60000001), (0x20014, 8), (0x2FFF0, 1)]
        data_only = [(0x20014, 8), (0x2FFF0, 1)]
        p = pb.plan(self.data, self.files(("Mixed", outside), ("Only data", data_only), CODE))
        self.assertEqual([x.name for x in p.code], ["Code"])
        why = {x.name: x.why for x in p.refused}
        self.assertEqual(why["Mixed"], "it writes at 0x0002FFF0, outside the program (its data changes are left out "
                                       "with it)")
        self.assertEqual(why["Only data"], "it writes at 0x0002FFF0, outside the program")
        # (the launcher's line carries the same words)
        out = pb.check_lines({"code": 1, "set": p.set, "id": p.id, "built": False, "module": "", "list": "",
                              "patches": [], "refused": [{"file": x.file, "patch": x.name, "why": x.why}
                                                          for x in p.refused], "minutes": [1, 2]})
        self.assertIn("\tMixed\tit writes at 0x0002FFF0, outside the program (its data changes are left out with it)",
                      out)

    def test_an_unreadable_file_and_an_empty_title(self):
        p = pb.plan(self.data, [("gone.yml", None)] + self.files(CODE))
        self.assertEqual([(x.file, x.why) for x in p.refused], [("gone.yml", "the file can't be read")])
        with self.assertRaises(pb.Stop):
            pb.plan(self.data, self.files(CODE), "")                          # (never the US disc by default)


class Stubs(Folder):
    """The lift's steps and the compile stood in for: build() runs on them."""

    class Lift:
        calls, fail = [], False

        def __init__(self, d, jr, src=None, workers=0, progress=None):
            self.d = d

        def _ppu_steps(self, eboot, sha, title):
            Stubs.Lift.calls.append((self.d, eboot.read_bytes(), sha, title))
            if Stubs.Lift.fail:
                raise journal.StepFailed("ppu", "the lift stopped")

    class Compile:
        def __init__(self, d, base, jr, cc, ld, **kw):
            self.d = d

        def run_all(self):
            out = self.d / "game" / pb._module_name()
            out.parent.mkdir(parents=True, exist_ok=True)
            out.write_bytes(b"MZ the set's module")
            return out

    def build(self, p):
        with mock.patch.object(pb.lift, "Lift", self.Lift), mock.patch.object(pb, "_SetCompile", self.Compile), \
                mock.patch.object(pb.compile_step, "toolchain", lambda *a, **k: ("cc", "ld")):
            return pb.build(self.data, p, lift.US)

    def setUp(self):
        super().setUp()
        Stubs.Lift.calls, Stubs.Lift.fail = [], False



class Build(Stubs):
    """build(): the program copy with the writes in it, the lift's steps and the compile, resumed after a stop."""

    def test_failure_leaves_it_unbuilt_and_the_next_run_goes_on(self):
        p = pb.plan(self.data, self.files(CODE, BOTH))
        d = pb.folder(self.data, p.set)
        Stubs.Lift.fail = True
        with self.assertRaises(journal.StepFailed):
            self.build(p)
        self.assertFalse(pb.built(self.data, p))
        self.assertFalse((d / pb.BUILT).exists())
        # the copy of the program has the writes (data and code), in the set's own folder
        elf = (d / "inputs" / lift.EBOOT).read_bytes()
        self.assertEqual(elf[0x200 + 0x100:0x200 + 0x104], b"\x38\x60\x00\x01")
        self.assertNotEqual(elf, tpm.ELF)
        self.assertEqual((self.data / "inputs" / lift.EBOOT).read_bytes(), tpm.ELF)      # (the game's own: untouched)
        Stubs.Lift.fail = False
        module = self.build(p)
        self.assertEqual(len(Stubs.Lift.calls), 2)                  # (the same folder and journal: it goes on there)
        self.assertEqual({c[0] for c in Stubs.Lift.calls}, {d})
        self.assertEqual(Stubs.Lift.calls[0][1:], Stubs.Lift.calls[1][1:])
        self.assertEqual(Stubs.Lift.calls[0][3], lift.US)
        self.assertEqual(module, d / "game" / pb._module_name())
        self.assertTrue(pb.built(self.data, p))
        self.assertEqual((d / pb.BUILT_LIST).read_text(encoding="utf-8"), "mod.yml\tCode\nmod.yml\tBoth\n")
        rec = json.loads((d / pb.BUILT).read_text(encoding="utf-8"))
        self.assertEqual((rec["set"], rec["size"], [x["writes"] for x in rec["patches"]]),
                         (p.set, len(b"MZ the set's module"), [1, 2]))

    def test_built_asks_for_the_module_the_record_and_this_set(self):
        p = pb.plan(self.data, self.files(CODE))
        self.assertFalse(pb.built(self.data, p))
        module = self.build(p)
        self.assertTrue(pb.built(self.data, p))
        module.write_bytes(b"cut")                                                       # (another size)
        self.assertFalse(pb.built(self.data, p))
        module.write_bytes(b"MZ the set's module")
        self.assertTrue(pb.built(self.data, p))
        module.unlink()
        self.assertFalse(pb.built(self.data, p))
        self.assertFalse(pb.built(self.data, pb.plan(self.data, self.files(DATA))))      # (no set)

    def test_empty_title_is_refused(self):
        p = pb.plan(self.data, self.files(CODE))
        with self.assertRaises(pb.Stop):
            pb.build(self.data, p, "")


class Check(Stubs):
    def test_answer_and_the_list_file_follow_the_patches(self):
        files = self.files(CODE, BOTH, DATA)
        out = pb.check(self.data, files)
        self.assertEqual((out["code"], out["built"], out["refused"]), (2, False, []))
        self.assertEqual(out["patches"], [{"file": "mod.yml", "patch": "Code"}, {"file": "mod.yml", "patch": "Both"}])
        p = pb.plan(self.data, files)
        self.assertEqual((out["set"], out["id"]), (p.set, p.id))
        self.assertEqual(out["minutes"], [10, 30])                                       # (no journal yet)
        self.assertFalse((pb.folder(self.data, p.set) / pb.BUILT_LIST).exists())         # (only a built set's)
        self.build(p)
        out = pb.check(self.data, files)
        self.assertTrue(out["built"])
        listed = pb.folder(self.data, p.set) / pb.BUILT_LIST
        self.assertEqual(out["list"], str(listed))
        self.assertEqual(out["module"], str(pb.folder(self.data, p.set) / "game" / pb._module_name()))
        # the list is rewritten when it isn't what the patches are now (a file moved, a patch renamed)
        listed.write_text("old.yml\tOld\n", encoding="utf-8")
        pb.check(self.data, files)
        self.assertEqual(listed.read_text(encoding="utf-8"), "mod.yml\tCode\nmod.yml\tBoth\n")
        renamed = [("moved/mod.yml", yml(CODE, BOTH))]
        out = pb.check(self.data, renamed)
        self.assertTrue(out["built"])                                                    # (the same writes: the same set)
        self.assertEqual(listed.read_text(encoding="utf-8"), "moved/mod.yml\tCode\nmoved/mod.yml\tBoth\n")
        self.assertEqual(listed.read_bytes().count(b"\r"), 0)

    def test_lines_keep_a_path_as_it_is(self):
        out = {"code": 1, "set": "a" * 16, "id": "b" * 16, "built": True, "module": "m", "list": "l", "minutes": [1, 2],
               "patches": [{"file": "C:/my  mods/ a.yml ", "patch": "Two  spaces"}],
               "refused": [{"file": "C:/my  mods/b.yml", "patch": "Odd  name", "why": "it  is\tnot  fine"}]}
        lines = pb.check_lines(out).splitlines()
        self.assertIn("patch=C:/my  mods/ a.yml \tTwo  spaces", lines)
        self.assertIn("refused=C:/my  mods/b.yml\tOdd  name\tit is not fine", lines)


class ReadList(unittest.TestCase):
    def test_paths_as_written(self):
        with tempfile.TemporaryDirectory() as d:
            d = Path(d)
            (d / "two  spaces").mkdir()
            (d / "two  spaces" / "a.yml").write_text("A: 1\n", encoding="utf-8")
            (d / "b.yml").write_text("B: 2\n", encoding="utf-8")
            a, b = str(d / "two  spaces" / "a.yml"), str(d / "b.yml")
            lst = d / "list.txt"
            lst.write_bytes(("\ufeff" + a + "\r\n\r\n   \r\n" + b + "\r\n" + str(d / "gone.yml") + " \n")
                            .encode("utf-8"))
            got = pb.read_list(lst)
            self.assertEqual([n for n, _ in got], [a, b, str(d / "gone.yml") + " "])   # (a BOM and line endings go)
            self.assertEqual([t for _, t in got[:2]], ["A: 1\n", "B: 2\n"])
            self.assertIsNone(got[2][1])                                               # (unreadable: kept, no text)


class Title(Folder):
    def test_from_the_game_folder_and_its_update(self):
        shutil.rmtree(self.data / "game")
        self.game(self.data / "game", "BLES00932", "01.02")
        self.assertEqual(pb.title_of(self.data, sfo), ("BLES00932", "01.02"))
        self.game(self.data / "update", "BLES00932", "01.03")
        (self.data / "setup" / "ready.txt").write_text("game=game\nupdate=update\n", encoding="utf-8")
        self.assertEqual(pb.title_of(self.data, sfo), ("BLES00932", "01.03"))

    def test_a_moved_data_folder_finds_the_game_where_it_is_now(self):
        # ready.txt from before the folder moved: full paths in the old place (issue #364)
        old = self.tmp / "old"
        (self.data / "setup" / "ready.txt").write_text(
            f"game={old / 'game'}\neboot={old / 'inputs' / lift.EBOOT}\n", encoding="utf-8")
        shutil.rmtree(self.data / "game")
        self.game(self.data / "game", "BLES00932", "01.02")
        self.assertFalse(old.exists())
        self.assertEqual(pb.title_of(self.data, sfo), ("BLES00932", "01.02"))

    def test_the_recorded_title_when_the_folder_cant_be_read(self):
        shutil.rmtree(self.data / "game")
        (self.data / "setup" / "disc_check.txt").write_text("format=1\ntitle=BLES00932\nstate=complete\n",
                                                            encoding="utf-8")
        self.assertEqual(pb.title_of(self.data, sfo), ("BLES00932", "01.00"))

    def test_no_title_is_an_error_not_the_us_disc(self):
        shutil.rmtree(self.data / "game")
        for text in (None, "format=1\ntitle=-\n", "format=1\n"):
            with self.subTest(disc_check=text):
                rec = self.data / "setup" / "disc_check.txt"
                rec.unlink(missing_ok=True)
                if text:
                    rec.write_text(text, encoding="utf-8")
                with self.assertRaises(pb.Stop) as c:
                    pb.title_of(self.data, sfo)
                self.assertIn("can't tell which version of the game you have", c.exception.message)
                self.assertNotIn(lift.US, c.exception.message)
        (self.data / "setup" / "ready.txt").unlink()                                      # (no ready.txt at all)
        with self.assertRaises(pb.Stop):
            pb.title_of(self.data, sfo)


class Space(Folder):
    FREE = collections.namedtuple("Usage", "total used free")

    def test_under_the_room_a_build_needs(self):
        with self.assertRaises(pb.Stop) as c:
            pb.check_space(self.data, "", free=700 << 20)
        self.assertEqual(c.exception.code, "disk")
        self.assertRegex(c.exception.message, r"^The build needs about 1\.5 GB free on .+; it has 700 MB\. Free some "
                                              r"space, then try again\.$")
        pb.check_space(self.data, "", free=pb.NEED_FREE)
        self.assertGreaterEqual(pb.NEED_FREE, 3 << 29)

    def test_a_build_that_goes_on_counts_what_its_folder_holds(self):
        with mock.patch.object(pb, "NEED_FREE", 1000):
            d = pb.folder(self.data, "0123456789abcdef")
            d.mkdir(parents=True)
            (d / "part.bin").write_bytes(bytes(600))
            pb.check_space(self.data, "0123456789abcdef", free=500)
            with self.assertRaises(pb.Stop):
                pb.check_space(self.data, "fedcba9876543210", free=500)

    def test_the_drive_is_asked(self):
        with mock.patch("shutil.disk_usage", return_value=self.FREE(10 << 30, 9 << 30, 300 << 20)):
            with self.assertRaisesRegex(pb.Stop, "it has 300 MB"):
                pb.check_space(self.data, "")
        with mock.patch("shutil.disk_usage", return_value=self.FREE(10 << 30, 1 << 30, 9 << 30)):
            pb.check_space(self.data, "")


class Command(Folder):
    """cmd_program_mods: --check's answer, and the build's protocol lines."""

    FREE = Space.FREE

    def args(self, *patches, check=False, as_json=False):
        lst = self.tmp / "list.txt"
        names = []
        for i, pt in enumerate(patches):
            f = self.tmp / f"m{i}.yml"
            f.write_text(yml(pt), encoding="utf-8")
            names.append(str(f))
        lst.write_text("\n".join(names) + "\n", encoding="utf-8")
        return argparse.Namespace(data=str(self.data), patches=str(lst), check=check, json=as_json, jobs=0, cc=None,
                                  ld=None)

    def run_cmd(self, a):
        out = io.StringIO()
        with contextlib.redirect_stdout(out):
            rc = cli.cmd_program_mods(a)
        return rc, out.getvalue()

    def test_check_with_and_without_a_known_title(self):
        rc, out = self.run_cmd(self.args(CODE, DATA, check=True))
        self.assertEqual(rc, 0, out)
        self.assertIn("code=1\n", out)
        self.assertEqual(len([ln for ln in out.splitlines() if ln.startswith("patch=")]), 1)
        shutil.rmtree(self.data / "game")
        rc, out = self.run_cmd(self.args(CODE, check=True, as_json=True))
        self.assertEqual(rc, 1)
        self.assertIn("can't tell which version of the game you have", json.loads(out)["error"])
        rc, out = self.run_cmd(self.args(CODE, check=True))
        self.assertTrue(out.startswith("error=Setup can't tell which version"), out)

    def test_nothing_to_build_and_the_run_is_made_quiet(self):
        with mock.patch.object(pipeline, "quiet_and_awake") as quiet:
            rc, out = self.run_cmd(self.args(DATA))
        self.assertEqual(rc, 0, out)
        quiet.assert_called_once()
        self.assertIn("nothing to build", out)
        self.assertIn("@done ok", out)

    def test_not_enough_room_stops_before_the_build(self):
        with mock.patch.object(pipeline, "quiet_and_awake"), mock.patch.object(pb, "build") as build, \
                mock.patch("shutil.disk_usage", return_value=self.FREE(10 << 30, 9 << 30, 500 << 20)):
            rc, out = self.run_cmd(self.args(CODE))
        self.assertEqual(rc, 1, out)
        build.assert_not_called()
        err = [ln for ln in out.splitlines() if ln.startswith("@error ")]
        self.assertEqual(len(err), 1, out)
        self.assertRegex(err[0], r"^@error disk program-mods The build needs about 1\.5 GB free on .+; it has 500 MB\. "
                                 r"Free some space, then try again\.$")
        self.assertIn("@done failed", out)

    def test_room_enough_builds(self):
        module = self.tmp / "des_game.dll"
        with mock.patch.object(pipeline, "quiet_and_awake"), mock.patch.object(pb, "build", return_value=module) as b, \
                mock.patch("shutil.disk_usage", return_value=self.FREE(10 << 30, 1 << 30, 9 << 30)):
            rc, out = self.run_cmd(self.args(CODE))
        self.assertEqual(rc, 0, out)
        b.assert_called_once()
        self.assertEqual(b.call_args.args[2], lift.US)                          # (the disc's title: read, not guessed)
        self.assertIn("@done ok", out)

    def test_an_unknown_title_stops_the_build_with_the_sentence(self):
        shutil.rmtree(self.data / "game")
        with mock.patch.object(pipeline, "quiet_and_awake"), mock.patch.object(pb, "build") as build:
            rc, out = self.run_cmd(self.args(CODE))
        self.assertEqual(rc, 1, out)
        build.assert_not_called()
        self.assertRegex(out, r"@error step program-mods Setup can't tell which version of the game you have")
        self.assertIn("@done failed", out)


if __name__ == "__main__":
    unittest.main()
