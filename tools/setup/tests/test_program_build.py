"""Tests for the build of mods that change the program's code (des_setup/program_build.py): the clash check against
the port's own hooks and addresses, the code-cave check (the lifter's extra code), the launcher's answer, the time estimate and the set's
compile paths. No game data: the clash check reads this tree's tables, the rest made-up values.

  cd tools/setup && python -m unittest tests.test_program_build
"""
import json
import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from des_setup import journal, lift  # noqa: E402
from des_setup import program_build as pb  # noqa: E402
from des_setup import program_mods as pm  # noqa: E402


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
    """caves(): the new code a patch writes (seeds and ranges for the lifter), or why it can't be followed."""

    FUNCS = [(0x1000, 0x1100), (0x2000, 0x2080)]

    def caves(self, writes, funcs=None, code=None):
        return pb.caves(patch(writes), self.FUNCS if funcs is None else funcs, code)

    def test_no_branch(self):
        self.assertEqual(self.caves([(0x1010, be32(0x60000000))]), ([], [], ""))   # nop

    def test_branch_in_own_function(self):
        # b +0x20 at 0x1010 -> 0x1030
        self.assertEqual(self.caves([(0x1010, be32(0x48000020))]), ([], [], ""))

    def test_call_to_function_start(self):
        # bl 0x2000 from 0x1010: +0xFF0
        self.assertEqual(self.caves([(0x1010, be32(0x48000FF1))]), ([], [], ""))

    def test_branch_into_other_function(self):
        # b 0x2010 from 0x1010: +0x1000, into the middle of code the patch leaves as it was: the lifter makes an entry
        self.assertEqual(self.caves([(0x1010, be32(0x48001000))]), ([], [], ""))

    def test_absolute_branch_into_other_function(self):
        # ba 0x2040 (inside the second function, not its start)
        self.assertEqual(self.caves([(0x1010, be32(0x48002042))]), ([], [], ""))

    def test_branch_to_nowhere(self):
        # b 0x1800 from 0x1010 (between the functions, no bytes written there): +0x7F0
        a, b, why = self.caves([(0x1010, be32(0x480007F0))])
        self.assertEqual((a, b), ([], []))
        self.assertEqual(why, "it branches at 0x00001010 to 0x00001800, where there is no code: neither the "
                              "program's nor the patch's")

    def test_backwards_bc(self):
        # bc 12,2,-0x10 at 0x1020 -> 0x1010 (own function): BO=12 BI=2, BD=-16
        w = (16 << 26) | (12 << 21) | (2 << 16) | (0x10000 - 0x10)
        self.assertEqual(self.caves([(0x1020, be32(w))]), ([], [], ""))

    def test_no_function_list(self):
        self.assertEqual(self.caves([(0x1010, be32(0x48001000))], []), ([], [], ""))

    def test_data_that_looks_like_a_branch(self):
        # a table value branching to nowhere, written outside the code ranges, is data, not a branch
        code = [(0x1000, 0x3000)]
        self.assertEqual(self.caves([(0x8010, be32(0x48000FF0))], None, code), ([], [], ""))
        self.assertIn("no code", self.caves([(0x1010, be32(0x480007F0))], None, code)[2])

    def test_cave_outside_functions(self):
        # b 0x1800 at 0x1010, and the cave at 0x1800: nop, b back to 0x1050 (the middle of the first function)
        cave = be32(0x60000000) + be32(0x48000000 | ((0x1050 - 0x1804) & 0x03FFFFFC))
        seeds, ranges, why = self.caves([(0x1010, be32(0x480007F0)), (0x1800, cave)], None, [(0x1000, 0x3000)])
        self.assertEqual((seeds, ranges, why), ([0x1800], [(0x1800, 0x1808)], ""))

    def test_cave_in_unwritten_bytes_is_refused(self):
        # the same jump back, but the branch into the cave goes to 0x1900, which the patch doesn't write
        cave = be32(0x48000000 | ((0x1050 - 0x1800) & 0x03FFFFFC))
        why = self.caves([(0x1010, be32(0x48000000 | (0x1900 - 0x1010))), (0x1800, cave)])[2]
        self.assertIn("0x00001900", why)
        self.assertIn("where there is no code", why)

    def test_cave_over_dead_code(self):
        # the cave is written inside the second function (nothing calls it), and the first function branches to it:
        # a seed at that address, no range (the function holds it)
        cave = be32(0x60000000) * 2
        seeds, ranges, why = self.caves([(0x1010, be32(0x48000000 | (0x2040 - 0x1010))), (0x2040, cave)])
        self.assertEqual((seeds, ranges, why), ([0x2040], [], ""))

    def test_cave_chain(self):
        # a cave that branches to another cave (outside every function): both are ranges and seeds
        w1 = be32(0x48000000 | (0x1900 - 0x1800))
        seeds, ranges, why = self.caves([(0x1010, be32(0x48000000 | (0x1800 - 0x1010))), (0x1800, w1),
                                         (0x1900, be32(0x60000000))])
        self.assertEqual((seeds, ranges, why), ([0x1800, 0x1900], [(0x1800, 0x1804), (0x1900, 0x1904)], ""))

    def test_cave_in_read_only_data(self):
        # The US program's shape: the loader's last function runs to the end of the segment, over the read-only data
        # after the code section. A cave there (b 0x5800 from 0x1010; the cave: nop, b back to 0x1050) is outside the
        # code, so in no function: a seed and a range. A write in that data nothing branches to stays data.
        funcs = [(0x1000, 0x1100), (0x2000, 0x8000)]
        code = [(0x1000, 0x3000)]
        cave = be32(0x60000000) + be32(0x48000000 | ((0x1050 - 0x5804) & 0x03FFFFFC))
        writes = [(0x1010, be32(0x48000000 | (0x5800 - 0x1010))), (0x5800, cave), (0x6000, be32(0x48000FF0))]
        self.assertEqual(self.caves(writes, funcs, code), ([0x5800], [(0x5800, 0x5808)], ""))

    def test_cave_in_read_only_data_branching_to_nowhere(self):
        # the cave's own branch, to read-only data the patch doesn't write, is refused
        funcs, code = [(0x1000, 0x1100), (0x2000, 0x8000)], [(0x1000, 0x3000)]
        cave = be32(0x48000000 | (0x5900 - 0x5800))
        why = self.caves([(0x1010, be32(0x48000000 | (0x5800 - 0x1010))), (0x5800, cave)], funcs, code)[2]
        self.assertIn("0x00005800 to 0x00005900", why)

    def test_constants_after_a_cave_are_data(self):
        # A real mod's shape: a cave over a dead function (the second), ending in blr, then its constants. pi
        # (0x40490FDB) reads as "bc ... to 0x0FD8", nowhere; no walk from the cave's start reaches it, so it's data.
        cave = be32(0x60000000) + be32(0x4E800020) + be32(0x40490FDB) + be32(0x3E99999A)
        writes = [(0x1010, be32(0x48000000 | (0x2040 - 0x1010) | 1)), (0x2040, cave)]   # bl 0x2040
        self.assertEqual(self.caves(writes), ([0x2040], [], ""))
        # the same word where the cave's code runs into it is a branch to nowhere
        cave = be32(0x60000000) + be32(0x40490FDB)
        self.assertIn("to 0x00000FD8", self.caves([writes[0], (0x2040, cave)])[2])

    def test_hook_next_to_its_cave(self):
        # the hook (b 0x1100, the first function's last word) and its cave (nop; b 0x1010) are one span: the hook stays
        # code once the span holds a cave, so the cave's start isn't lost
        code = [(0x1000, 0x3000)]
        writes = [(0x10FC, be32(0x48000004) + be32(0x60000000) + be32(0x48000000 | ((0x1010 - 0x1104) & 0x03FFFFFC)))]
        self.assertEqual(self.caves(writes, None, code), ([0x1100], [(0x10FC, 0x1108)], ""))

    def test_loop_in_a_cave(self):
        # a cave in read-only data with a loop (bdnz back to 0x5804): one function, the loop head is no seed
        funcs, code = [(0x1000, 0x1100), (0x2000, 0x8000)], [(0x1000, 0x3000)]
        bdnz = (16 << 26) | (16 << 21) | 0xFFFC
        cave = (be32(0x60000000) + be32(0x60000000) + be32(bdnz) +
                be32(0x48000000 | ((0x1014 - 0x580C) & 0x03FFFFFC)))
        writes = [(0x1010, be32(0x48000000 | (0x5800 - 0x1010))), (0x5800, cave)]
        self.assertEqual(self.caves(writes, funcs, code), ([0x5800], [(0x5800, 0x5810)], ""))

    def test_cave_range_is_whole_words(self):
        # a byte written just after the cave: the range still ends on a word boundary
        funcs, code = [(0x1000, 0x1100), (0x2000, 0x8000)], [(0x1000, 0x3000)]
        cave = be32(0x60000000) + be32(0x48000000 | ((0x1050 - 0x5804) & 0x03FFFFFC))
        writes = [(0x1010, be32(0x48000000 | (0x5800 - 0x1010))), (0x5800, cave), (0x5808, b"")]
        self.assertEqual(self.caves(writes, funcs, code), ([0x5800], [(0x5800, 0x580C)], ""))

    def test_adjacent_writes_are_one_span(self):
        seeds, ranges, why = self.caves([(0x1010, be32(0x48000000 | (0x1800 - 0x1010))),
                                         (0x1800, be32(0x60000000)), (0x1804, be32(0x60000000))])
        self.assertEqual((seeds, ranges, why), ([0x1800], [(0x1800, 0x1808)], ""))


class Extra(unittest.TestCase):
    """_extra(): the lifter's extra code, for a set; {} without caves."""

    def test_none(self):
        self.assertEqual(pb._extra([]), {})
        self.assertEqual(pb._extra([([], [])]), {})

    def test_union(self):
        found = [([0x1800], [(0x1800, 0x1808)]), ([0x1804, 0x3000], [(0x1804, 0x180C), (0x3000, 0x3004)])]
        self.assertEqual(pb._extra(found),
                         {"ranges": [{"start": "0x00001800", "end": "0x0000180C"},
                                     {"start": "0x00003000", "end": "0x00003004"}],
                          "functions": ["0x00001800", "0x00001804", "0x00003000"]})


class LifterArgs(unittest.TestCase):
    """lift.lifter_args(): the extra-code file is on the command line only when given."""

    def args(self, extra=None):
        return lift.lifter_args(Path("ps3"), Path("EBOOT.ELF"), Path("ld"), ["a=b"], Path("hooks.txt"),
                                {"shadow_stack": True}, Path("raw"), 4, extra)

    def test_without(self):
        a = self.args()
        self.assertNotIn("--extra-code", a)
        self.assertEqual(a[-3:], [Path("raw"), "-j", 4])
        self.assertEqual(a[-5], "--shadow-stack")

    def test_with(self):
        a = self.args(Path("x.json"))
        i = a.index("--extra-code")
        self.assertEqual(a[i + 1], "@x.json")
        self.assertEqual(a[i + 2], "--output")
        self.assertEqual(a[-2:], ["-j", 4])
        self.assertEqual([x for x in a if x not in ("--extra-code", "@x.json")], self.args())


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


if __name__ == "__main__":
    unittest.main()
