"""Mods that change the program's code (docs/184 stage 5b): a game module built from a copy of the program with the
mods' code patches in it.

The mods' patch files (patch.yml, RPCS3's format) are read by program_mods.py, the same way the game reads them at
its start (ps3recomp runtime/patch/ppu_patch.cpp). A patch that changes only data needs nothing here: the game
writes it when it starts. A patch that changes the program's code (its .text) needs the code lifted again, so:

  plan     the patches for this disc, each checked: one over an address the port hooks, replaces or reads is left
           out (the clash check), as is one that branches to where there is no code or uses new memory (the "alloc"
           type). The patches that are left make the "patch set"; its name is the sum of their writes and of what the
           module is built from (the game's own module, the lift's tools). New code they write (a code cave) is
           listed for the lifter, which doesn't find it from the program's functions (Plan.extra).
  build    <data>/program_mods/<set>/: the program with the set's writes in it, the PPU steps of the lift on it
           (lift.py's loader, ppu, patches, nids: the code patches go in before the loader, so the steps after it
           read the patched program; the ppu step also gets setup/extra_code.json, the caves), and the compile into
           its own game/des_game.dll. The SPU programs and libsre are the game's own build's (a .text patch doesn't
           change them): the compile reads them from <data>/work.
  check    whether the set's module is built and current: then the game starts with it (PS3_GAME_MODULE), and the
           runtime is told which patches are in it (PS3_PATCHES_BUILT), so it writes their bytes into memory too and
           doesn't refuse them as code it can't lift.

One module per set, kept: turning a mod off and on again doesn't build again. Everything written is game-derived
and stays in the data folder.
"""
import hashlib
import json
import os
import shutil
from pathlib import Path

from . import compile as compile_step
from . import journal
from . import lift
from . import program_mods

ROOT = "program_mods"              # under the data folder
BUILT = "built.json"               # in a set's folder, written last: the set is built
BUILT_LIST = "patches.txt"         # in a set's folder: the patches in its module, for the runtime (PS3_PATCHES_BUILT)
FORMAT = 1


class Plan:
    def __init__(self):
        self.prog = None              # program_mods.Program of the game's own program
        self.patches = []             # every patch for this program, in apply order (program_mods.Patch)
        self.code = []                # the code patches that go in the module
        self.refused = []             # the patches left out, with their reasons (code or data)
        self.set = ""                 # the set's name ("" without code patches)
        self.id = ""                  # the patches' id: the program and the writes alone, the same on every PC
        self.base_module = ""         # the game's own module's sum (ready.txt), part of the set's name
        self.extra = {}               # the lifter's --extra-code (caves(), _extra()): {} without code caves


def read_list(path) -> list:
    """A list of patch files, one path per line (the launcher writes it): [(name, text)], unreadable ones skipped."""
    out = []
    for line in Path(path).read_text(encoding="utf-8").splitlines():
        line = line.strip()
        if not line:
            continue
        try:
            out.append((line, Path(line).read_text(encoding="utf-8", errors="replace")))
        except OSError:
            out.append((line, None))
    return out


# ---- the clash check: addresses the port owns ----

def _des_region(src: Path):
    """scripts/des_region.py of the source tree (the disc's addresses for the US ones)."""
    import importlib.util
    spec = importlib.util.spec_from_file_location("des_region", Path(src) / "scripts" / "des_region.py")
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod


def _hooks(src: Path):
    """[(US address, host function)] from port/insn_hooks.txt."""
    flags = json.loads((src / "scripts" / "lift_ppu.json").read_text(encoding="utf-8"))
    out = []
    for line in lift.hooks_text(src / flags["insn_hooks"]).splitlines():
        line = line.split("#", 1)[0].strip()
        if "=" in line:
            a, f = line.split("=", 1)
            try:
                out.append((int(a.strip(), 16), f.strip()))
            except ValueError:
                pass
    return out, [(int(a, 16), f) for a, f in (o.split("=", 1) for o in flags["override_funcs"])]


def guard(src: Path, title: str, functions=None):
    """The clash check, as a program_mods guard: guard(addr, size) is "" or why the port can't take a write there.
    The addresses: port/regions/ (every address the port's code uses, hooks and data, at this disc's place), the
    instruction hooks (port/insn_hooks.txt) and the functions the port replaces whole (lift_ppu.json's
    override_funcs: their whole span, from the loader's function list when given)."""
    src = Path(src)
    reg = _des_region(src)
    table = reg.load_table(src / "port" / "regions" / "BLES00932.inc")     # every US address is in each table
    if title and title != lift.US:
        table = reg.load_table(reg.table_of(title, src))
        at = lambda us: table.get(us, reg.NOT_ON_DISC)                    # noqa: E731
    else:
        at = lambda us: us                                                # noqa: E731
    hooks, overrides = _hooks(src)
    ends = {}
    if functions:
        for f in functions:
            try:
                ends[int(f["start"], 16)] = int(f["end"], 16)
            except (KeyError, ValueError, TypeError):
                pass
    spans = []                                                            # (start, end, why)
    for us, fn in overrides:
        a = at(us)
        if a != reg.NOT_ON_DISC:
            spans.append((a, ends.get(a, a + 4),
                          f"it changes the function at 0x{a:08X}, which the port replaces with its own code ({fn})"))
    for us, fn in hooks:
        a = at(us)
        if a != reg.NOT_ON_DISC:
            spans.append((a, a + 4,
                          f"it changes the instruction at 0x{a:08X}, where the port hooks the program ({fn})"))
    for us in table:
        a = at(us)
        if a != reg.NOT_ON_DISC:
            spans.append((a, a + 4, f"it writes at 0x{a:08X}, which the port's own code reads or changes (a setting "
                                    f"may already do what this patch does)"))

    def check(addr, size):
        for s, e, why in spans:
            if addr < e and s < addr + size:
                return why
        return ""
    return check


# ---- new code the patches write: a code cave ----

def _starts(functions) -> list:
    """[(start, end)] of the program's functions (the loader's list), sorted."""
    out = []
    for f in functions or ():
        try:
            out.append((int(f["start"], 16), int(f["end"], 16)))
        except (KeyError, ValueError, TypeError):
            pass
    return sorted(out)


def _spans(patch) -> list:
    """[(start, bytes)] the patch writes, as contiguous spans (later writes over earlier ones)."""
    ivs = sorted((a, a + len(b)) for a, b in patch.writes if b)
    merged = []
    for lo, hi in ivs:
        if merged and lo <= merged[-1][1]:
            merged[-1][1] = max(merged[-1][1], hi)
        else:
            merged.append([lo, hi])
    bufs = [(lo, bytearray(hi - lo)) for lo, hi in merged]
    for addr, b in patch.writes:
        for lo, buf in bufs:
            if lo <= addr < lo + len(buf):
                buf[addr - lo:addr - lo + len(b)] = b
                break
    return [(lo, bytes(buf)) for lo, buf in bufs]


def _target(w, at):
    """Where the word at `at` branches to (b, bl, ba, bla, bc), or None."""
    op = w >> 26
    if op == 18:
        d = w & 0x03FFFFFC
        d -= (1 << 26) if d & 0x02000000 else 0
    elif op == 16:
        d = w & 0xFFFC
        d -= (1 << 16) if d & 0x8000 else 0
    else:
        return None
    return (d if w & 2 else at + d) & 0xFFFFFFFF


def caves(patch, funcs, code=None) -> tuple:
    """(seeds, ranges, why) of a code patch's new code: code it writes outside the program's functions, or over one
    nothing calls, and branches to (a code cave). The lifter starts from the functions the loader finds, so it is
    given what it can't find: `ranges`, the written spans that hold code outside every function, and `seeds`, the
    addresses the patch branches to inside its written bytes (the start of a cave). A branch to a function's start,
    within its own function or into the middle of other code the patch leaves as it was needs nothing (the lifter
    makes an entry there, so a cave's jump back is fine). `why`: a branch to where there is no code, neither the
    program's nor the patch's. `code`: the program's code ranges (start, end). Without a function list, nothing."""
    if not funcs:
        return [], [], ""
    import bisect
    starts = [a for a, _ in funcs]

    def in_code(a):
        return not code or any(lo <= a < hi for lo, hi in code)

    # The loader ends its last function at the end of its segment, over the read-only data after the code: a place
    # outside the code sections is in no function.
    def owner(a):
        i = bisect.bisect_right(starts, a) - 1
        return funcs[i] if in_code(a) and i >= 0 and funcs[i][0] <= a < funcs[i][1] else None
    spans = _spans(patch)
    los = [lo for lo, _ in spans]

    def span_of(a):
        i = bisect.bisect_right(los, a) - 1
        return spans[i] if i >= 0 and a < spans[i][0] + len(spans[i][1]) else None
    words = {}
    for lo, data in spans:
        for k in range((-lo) % 4, len(data) - 3, 4):
            words[lo + k] = int.from_bytes(data[k:k + 4], "big")

    def is_seed(at, to):
        here, there = owner(at), owner(to)
        if to not in words or (there is not None and (to == there[0] or there == here)):
            return False
        # within a cave outside every function (a loop in it): the cave's own function
        return not (here is None and there is None and span_of(at) is span_of(to))

    def walk(entry, out):
        """The cave's code from `entry`: each word in turn to an unconditional branch or return, and every place a
        branch in it goes to among the written words. What no walk reaches is the cave's data (a constant such as pi,
        0x40490FDB, reads as a branch)."""
        todo = [entry]
        while todo:
            at = todo.pop()
            while at in words and at not in out:
                out.add(at)
                w = words[at]
                to = _target(w, at)
                if to is not None and to in words:
                    todo.append(to)
                op, bo, lk = w >> 26, (w >> 21) & 31, w & 1
                if not lk and (op == 18 or (op in (16, 19) and bo & 0x14 == 0x14 and
                                            (op == 16 or (w >> 1) & 0x3FF in (16, 528)))):
                    break
                at += 4
    # The code among the written words: in a span no cave starts in, every word in the code sections (changes made
    # in place); in a cave's span, what a walk from its starts reaches, and the branches that started a cave (a hook
    # written next to its cave stays code). A cave's start is a branch from that code into the written words (other
    # than to a function's start or within one function). Again until the starts settle: a hook is never dropped, so
    # they only grow.
    entries, hooks = set(), set()
    while True:
        caves_in = {span_of(e)[0] for e in entries}
        code_words = {at for at in words if in_code(at) and span_of(at)[0] not in caves_in} | hooks
        for e in entries:
            walk(e, code_words)
        found = {}
        for at in code_words:
            to = _target(words[at], at)
            if to is not None and is_seed(at, to):
                found.setdefault(to, at)
        hooks |= set(found.values())
        if set(found) <= entries:
            break
        entries |= set(found)
    for at in sorted(code_words):
        to = _target(words[at], at)
        if to is not None and to not in words and owner(to) is None:
            return [], [], (f"it branches at 0x{at:08X} to 0x{to:08X}, where there is no code: neither the "
                            f"program's nor the patch's")
    seeds = entries
    ranges = set()
    for e in entries:
        if owner(e) is None:
            hit = span_of(e)  # the lifter takes whole words
            ranges.add((hit[0] & ~3, (hit[0] + len(hit[1]) + 3) & ~3))
    return sorted(seeds), sorted(ranges), ""


def _extra(found) -> dict:
    """The lifter's extra code ({"ranges": [{"start", "end"}], "functions": [...]}, hex strings) for the (seeds,
    ranges) of the patches in a set; {} for none."""
    seeds = sorted({a for s, _ in found for a in s})
    ranges = []
    for lo, hi in sorted(r for _, rs in found for r in rs):
        if ranges and lo <= ranges[-1][1]:
            ranges[-1][1] = max(ranges[-1][1], hi)
        else:
            ranges.append([lo, hi])
    if not seeds and not ranges:
        return {}
    return {"ranges": [{"start": "0x%08X" % lo, "end": "0x%08X" % hi} for lo, hi in ranges],
            "functions": ["0x%08X" % a for a in seeds]}


# ---- the plan ----

def _ready(data: Path) -> dict:
    p = data / "setup" / "ready.txt"
    out = {}
    if p.is_file():
        for line in p.read_text(encoding="utf-8").splitlines():
            if "=" in line and not line.startswith("#"):
                k, v = line.split("=", 1)
                out[k.strip()] = v.strip()
    return out


def title_of(data, sfo) -> tuple:
    """(title ID, app version) of the game set up in `data`, as the game gives them to the patch reader at its start
    (the PARAM.SFO's TITLE_ID and APP_VER; an update's, when the disc has one)."""
    data = Path(data)
    r = _ready(data)
    title, ver = lift.US, "01.00"
    for key in ("game", "update"):
        if not r.get(key):
            continue
        base = Path(r[key]) if Path(r[key]).is_absolute() else data / r[key]
        for f in (base / "PS3_GAME" / "PARAM.SFO", base / "PARAM.SFO"):
            try:
                v = sfo.parse(f.read_bytes())
            except Exception:                            # (missing, or not an SFO: the next place)
                continue
            title = v.get("TITLE_ID") or title
            ver = v.get("APP_VER") or ver
            break
    return title, ver


def _base_module(data: Path) -> str:
    """The game's own module's SHA-256: ready.txt's, else the file's own (a ready.txt from before it had the sum),
    so that a new build of the game always names a new set."""
    r = _ready(data)
    if r.get("module_sha256"):
        return r["module_sha256"]
    f = data / r.get("module", "game/" + _module_name())
    h = hashlib.sha256()
    try:
        with open(f, "rb") as fh:
            for block in iter(lambda: fh.read(1 << 20), b""):
                h.update(block)
    except OSError:
        return ""
    return h.hexdigest()


def plan(data, files, title=lift.US, app_ver="01.00", src=lift.SRC) -> Plan:
    """The patch set for these patch files ([(name, text)], lowest mod first) on the game set up in `data`."""
    data, src = Path(data), Path(src)
    p = Plan()
    elf = (data / "inputs" / lift.EBOOT).read_bytes()
    p.prog = program_mods.read_program(elf)
    functions = None
    fj = data / "work" / "loader" / "EBOOT.functions.json"
    if fj.is_file():
        functions = json.loads(fj.read_text(encoding="utf-8"))
    g = guard(src, title, functions)
    readable = [(n, t) for n, t in files if t is not None]
    p.patches = program_mods.pick(readable, p.prog, title or lift.US, app_ver, guard=g)
    for n, t in files:
        if t is None:
            p.refused.append(program_mods.Patch(n, "", [], "the file can't be read", False))
    funcs = _starts(functions)
    found = {}                                                            # patch -> (seeds, ranges)
    for x in p.patches:
        if not x.why and x.code:
            seeds, ranges, x.why = caves(x, funcs, p.prog.code)
            found[id(x)] = (seeds, ranges)
    # The writes the copy can't take (past a segment's file bytes) leave their patch out here, before the set is
    # named, so that the set and its list are what is built.
    program_mods.patched_copy(elf, p.prog, [x for x in p.patches if x.code and not x.why])
    for x in p.patches:
        if x.why:
            p.refused.append(x)
        elif x.code:
            p.code.append(x)
    p.extra = _extra([found[id(x)] for x in p.code])
    p.base_module = _base_module(data) if p.code else ""
    if p.code:
        writes = "".join(f"{addr:08x}:{b.hex()}\n" for x in p.code for addr, b in x.writes)
        # The id: the program and the writes alone, the same on every PC (the co-op mods warning shows it). The set:
        # the id and this PC's build of the game and setup's tools too, so a new version builds again.
        p.id = hashlib.sha256(f"{p.prog.key}\n{writes}".encode()).hexdigest()[:16]
        p.set = hashlib.sha256(f"format {FORMAT}\n{p.prog.key}\n{p.base_module}\n{lift.toolset(src)}\n{writes}"
                               .encode()).hexdigest()[:16]
    return p


def folder(data, name) -> Path:
    return Path(data) / ROOT / name


def built(data, p: Plan) -> bool:
    """The set's module is there, and from these patches on this build of the game."""
    if not p.set:
        return False
    d = folder(data, p.set)
    try:
        b = json.loads((d / BUILT).read_text(encoding="utf-8"))
    except (OSError, ValueError):
        return False
    m = d / b.get("module", "")
    return b.get("format") == FORMAT and b.get("set") == p.set and m.is_file() and m.stat().st_size == b.get("size")


def check(data, files, title=lift.US, app_ver="01.00", src=lift.SRC) -> dict:
    """What the launcher needs: {"code": n code patches, "set", "built", "module", "list" (PS3_PATCHES_BUILT),
    "refused": [{"file", "patch", "why"}], "minutes": [low, high]}."""
    data = Path(data)
    p = plan(data, files, title, app_ver, src)
    d = folder(data, p.set) if p.set else None
    out = {"code": len(p.code), "set": p.set, "id": p.id, "built": built(data, p),
           "module": str(d / "game" / _module_name()) if d else "", "list": str(d / BUILT_LIST) if d else "",
           "patches": [{"file": x.file, "patch": x.name} for x in p.code],
           "refused": [{"file": x.file, "patch": x.name, "why": x.why} for x in p.refused],
           "minutes": list(estimate(data))}
    if d and out["built"]:
        b = json.loads((d / BUILT).read_text(encoding="utf-8"))
        out["module"] = str(d / b["module"])
        # The set is its writes: the same writes from a file moved or renamed, or a patch renamed, use the same build,
        # and the runtime's list (PS3_PATCHES_BUILT) names them as they are now.
        listed = _list_text(p)
        try:
            same = (d / BUILT_LIST).read_text(encoding="utf-8") == listed
        except OSError:
            same = False
        if not same:
            try:
                (d / BUILT_LIST).write_text(listed, encoding="utf-8", newline="\n")
            except OSError:
                pass                                     # (the runtime then leaves the code's bytes as they were)
    return out


def _module_name() -> str:
    """The game module's file name on this system (the build description's, as compile.py names it)."""
    try:
        return json.loads(Path(compile_step.DESC).read_text(encoding="utf-8")).get("dll", "des_game.dll")
    except (OSError, ValueError):
        return "des_game.dll"


def _list_text(p: Plan) -> str:
    """The runtime's list of the code patches in a set's module: "<file>TAB<patch name>" a line."""
    return "".join(f"{x.file}\t{x.name}\n" for x in p.code)


def check_lines(out: dict) -> str:
    """check()'s answer as the launcher reads it (port/ui/src/program_mods.cpp): one "key=value" a line; a patch
    built in as "patch=<file>TAB<name>", one left out as "refused=<file>TAB<name>TAB<why>"; "error=..." alone when
    the check itself failed."""
    if "error" in out:
        return "error=%s\n" % " ".join(str(out["error"]).split())
    clean = lambda v: " ".join(str(v).replace("\t", " ").split())  # noqa: E731
    lines = ["code=%d" % out["code"], "set=" + (out["set"] or ""), "id=" + (out.get("id") or ""),
             "built=%d" % (1 if out["built"] else 0),
             "module=" + out["module"], "list=" + out["list"], "minutes=%d %d" % tuple(out["minutes"])]
    lines += ["patch=%s\t%s" % (clean(x["file"]), clean(x["patch"])) for x in out["patches"]]
    lines += ["refused=%s\t%s\t%s" % (clean(x["file"]), clean(x["patch"]), clean(x["why"])) for x in out["refused"]]
    return "\n".join(lines) + "\n"


def estimate(data) -> tuple:
    """Minutes the build takes on this PC, low and high, from the game's own setup run (its journal's times): the PPU
    steps of the lift and the compile, which a set does again; else a figure for a slow PC."""
    try:
        steps = json.loads((Path(data) / "setup" / "journal.json").read_text(encoding="utf-8"))["steps"]
        span = lambda names: max(steps[n]["end"] for n in names) - min(steps[n]["start"] for n in names)  # noqa
        secs = span(["loader", "ppu", "patches", "nids"])
        secs += span([n for n in steps if n.startswith("cc:")] + ["link"])
    except (OSError, ValueError, KeyError, TypeError):
        secs = 0
    if secs <= 0:
        return (10, 30)
    m = max(1, round(secs / 60))
    return (m, max(m + 2, round(m * 1.5)))


# ---- the build ----

class _SetCompile(compile_step.Compile):
    """The compile of a set: its own lift of the PPU code ({work}/recomp) and its own objects and module, with the
    game's own build's SPU programs and libsre ({work}/spu, {work}/libsre, {work}/gen)."""

    def __init__(self, set_dir: Path, base: Path, jr, cc, ld, **kw):
        self.recomp = Path(set_dir) / "work" / "recomp"
        super().__init__(set_dir, jr, cc, ld, **kw)
        self.work = Path(base) / "work"

    def expand(self, s: str, pattern: bool = False) -> str:
        if "{work}/recomp" in s:
            q = __import__("glob").escape if pattern else (lambda x: x)
            s = s.replace("{work}/recomp", q(self.recomp.as_posix()))
        return super().expand(s, pattern)


def build(data, p: Plan, title=lift.US, src=lift.SRC, jobs=0, progress=None, memory=None, cc=None, ld=None) -> Path:
    """Build the set's module (the module's docstring); returns its path. Resumes where it stopped (its own
    journal)."""
    data, src = Path(data), Path(src)
    if not p.set:
        raise journal.StepFailed("program-mods", "no patch changes the program's code")
    d = folder(data, p.set)
    (d / "setup").mkdir(parents=True, exist_ok=True)
    (d / BUILT).unlink(missing_ok=True)
    elf = (data / "inputs" / lift.EBOOT).read_bytes()
    out = program_mods.patched_copy(elf, p.prog, p.code)
    eboot = d / "inputs" / lift.EBOOT
    eboot.parent.mkdir(parents=True, exist_ok=True)
    if not eboot.is_file() or eboot.read_bytes() != out:
        tmp = eboot.with_name(eboot.name + ".tmp")
        tmp.write_bytes(out)
        os.replace(tmp, eboot)
    sha = hashlib.sha256(out).hexdigest()
    jr = journal.Journal(d / "setup" / "journal.json")
    lf = lift.Lift(d, jr, src=src, workers=jobs, progress=progress)
    extra = None
    if p.extra:
        extra = d / "setup" / "extra_code.json"
        extra.write_text(json.dumps(p.extra, sort_keys=True, indent=1), encoding="utf-8", newline="\n")
    lf._ppu_steps(eboot, sha, title or lift.US, extra_code=extra)
    # libsre's image, which the module reads at its start from beside it (lift.py: "@module/../work/libsre/...")
    img = data / "work" / "libsre" / "libsre_image.bin"
    libsre = (data / "work" / "libsre" / "lifted" / "ppu_recomp.c").is_file() and img.is_file()
    if libsre:
        dst = d / "work" / "libsre" / "libsre_image.bin"
        dst.parent.mkdir(parents=True, exist_ok=True)
        if not dst.is_file() or dst.stat().st_size != img.stat().st_size:
            shutil.copyfile(img, dst)
    cc_, ld_ = compile_step.toolchain(data, cc, ld)
    module = _SetCompile(d, data, jr, cc_, ld_, src=src, jobs=jobs, progress=progress, memory=memory,
                         libsre=libsre).run_all()
    (d / BUILT_LIST).write_text(_list_text(p), encoding="utf-8", newline="\n")
    rec = {"format": FORMAT, "set": p.set, "program": p.prog.key, "base_module": p.base_module,
           "module": Path(os.path.relpath(module, d)).as_posix(), "size": Path(module).stat().st_size,
           "patches": [{"file": x.file, "patch": x.name, "writes": len(x.writes)} for x in p.code]}
    tmp = d / (BUILT + ".tmp")
    tmp.write_text(json.dumps(rec, indent=1), encoding="utf-8")
    os.replace(tmp, d / BUILT)
    return Path(module)
