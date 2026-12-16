"""Setup from the command line (the setup screens call the same functions).

  python -m des_setup check [GAME] [--decrypted DIR]... [--firmware FILE] [--rpcs3 PATH [--gamedata DIR]]
  python -m des_setup stage GAME [--decrypted DIR]... [--firmware FILE] [--data DIR]
  python -m des_setup lift GAME [--decrypted DIR]... [--firmware FILE] [--data DIR] [-j N]
  python -m des_setup run [GAME] [--decrypted DIR]... [--firmware FILE] [--rpcs3 PATH] [--data DIR] [-j N]
                          [--app VERSION] [--check-only | --unlock-only] [--cc CLANG-CL --ld LLD-LINK]
                          [--import ITEMS | --no-import] [--gamedata DIR] [--host EXE] [--disc-anyway]
  python -m des_setup compile [--data DIR] [-j N] [--cc CLANG-CL --ld LLD-LINK] [--android]
  python -m des_setup android-shaders [--data DIR] --host EXE [--game DIR]
  python -m des_setup android [--data DIR] --host EXE [--game DIR] [--apk FILE] [-j N] [--cc CLANG --ld LLD]
  python -m des_setup status [--data DIR] [--json [--app VERSION]]
  python -m des_setup tools
  python -m des_setup fetch NAME [--data DIR]
  python -m des_setup update-check --app VERSION [--data DIR]
  python -m des_setup update-apply --app VERSION --to VERSION --install DIR [--data DIR]
  python -m des_setup update-back --app VERSION --install DIR [--data DIR]
  python -m des_setup eboot-mods [MOD]... [--mods DIR] [--game DIR] [--rpcs3 PATH] [--data DIR]
  python -m des_setup dlss [--data DIR] (--licence | --accept SHA256) [--bridge DIR] [--cc CLANG-CL --ld LLD-LINK]
  python -m des_setup dlssg [--data DIR] (--licence | --accept SHA256) [--bridge DIR] [--cc CLANG-CL --ld LLD-LINK]

Run from tools/setup (or with it on PYTHONPATH; the host runs run_setup.py,
docs/88). GAME is the folder of the disc dump that holds PS3_GAME. `run` does
every phase in order with the setup screens' line protocol (pipeline.py,
protocol.py); without GAME it takes the folders the last run used. The data
folder defaults to the one data folder's setup-data in %LOCALAPPDATA% (Linux:
$XDG_DATA_HOME; a Mac: ~/Library/Application Support), or the earlier versions' %LOCALAPPDATA%\\DemonsSoulsRecomp
when it holds a build or a choice (docs/164), or to the build folder the
player chose on setup's screens, which the usual folder's setup-folder.txt
names (docs/88 section 3; the host always passes --data). A developer's compiler (--cc and --ld, or
DES_SETUP_CC and DES_SETUP_LD in the environment, so the setup screens' runs
use it too) replaces the pinned LLVM download, which is then not fetched.

--rpcs3 is the RPCS3 route (docs/90): the folder that holds rpcs3.exe (Linux:
rpcs3 or an AppImage; a Mac: RPCS3.app, or the app), or the program. The
decrypted files the folders lack
are then made by that RPCS3 (`rpcs3 --decrypt`) in the unlock phase, before
the fetch, on copies in <data>/setup/unlock/ and with a folder of setup's own
for RPCS3's files, so neither the dump nor RPCS3's folder is written to (an
install with a `portable` folder is run only while it is closed). Without
GAME the game is the one in RPCS3's library. libsre.prx comes from RPCS3's
PS3 system software the same way when RPCS3 has it (it is optional: the game
does not need it, docs/133). `check --rpcs3` only says what RPCS3 has and
which files it would unlock. `run --unlock-only` does the check and the unlock
(the unlock page's run).

The check also compares every file of the copy with the disc's list, by name
and size (disc.py). Files missing or of another size stop `run` before the
build until --disc-anyway says to go on (kept for that game folder); each build
notes what it found in <data>/setup/disc_check.txt.

--import save,trophies,settings brings those across from that RPCS3 once, at
the end of the build (docs/90 3.5): the save into the game's gamedata folder
(--gamedata, else the one beside --host) after a backup of the port's own,
the trophies merged into the port's trophy file, the settings into
<data>/setup/rpcs3_settings.txt. It stays pending in request.json until it
is done; --no-import drops it.

The update commands (update.py, docs/105) find a newer release, put it in
place of this one in the install folder DIR, and go back to the version kept
before it.
Exit status: 0 done, 1 something to fix (the lines say what), 2 usage.
"""
import argparse
import json
import os
import sys
import tempfile
import time
from pathlib import Path

from . import android, compile as compile_step, dlss, dlssg, eboot_mods, fetch, gamefiles, journal, lift
from . import pipeline, protocol, rpcs3, rpcs3_import, rpcs3_library, update
from .pipeline import stage  # noqa: F401 (the copy step; the tests import it from here)

# The earlier versions' shared folder's name (setup_folder.hpp kFolderName): still the usual folder where it holds a
# build or a choice of folder. And the one data folder's (kOneFolderName, docs/164): a fixed technical name, apart from
# the name people see.
NAME = "DemonsSoulsRecomp"
ONE_NAME = "Soulbrandt"  # (the fixed folder name)


# The folders and files given on the command line, made absolute against this process's folder once, at the start
# (issue #667): the steps start their tools in other folders (the lift in the source tree, the compile in its build
# folder), so a relative --data (from a relative DES_SETUP_DATA) pointed them at the wrong place. --rpcs3 and --host
# stay as given: a program name there may be one to find on the PATH.
PATH_ARGS = ("data", "game", "firmware", "gamedata", "update", "install")


def absolute_paths(a):
    for k in PATH_ARGS:
        v = getattr(a, k, None)
        if v:
            setattr(a, k, os.path.abspath(v))
    if getattr(a, "decrypted", None):
        a.decrypted = [os.path.abspath(d) for d in a.decrypted]
    return a


def system_base() -> Path:
    """The system's folder for a program's files, as the host's system_user_folders (report.cpp) has it: %LOCALAPPDATA%
    on Windows; ~/Library/Application Support on a Mac, where its programs keep theirs; elsewhere $XDG_DATA_HOME, else
    ~/.local/share."""
    if os.name == "nt":
        return Path(os.environ.get("LOCALAPPDATA") or str(Path.home() / "AppData" / "Local"))
    if sys.platform == "darwin":
        return Path.home() / "Library" / "Application Support"
    return Path(os.environ.get("XDG_DATA_HOME") or str(Path.home() / ".local" / "share"))


def usual_data() -> Path:
    """The usual folder, as the host's setup_shared_folder (setup_folder.cpp) finds it: the earlier versions' shared
    folder when setup's work or a choice of folder is in it, else the one data folder's setup-data."""
    base = system_base()
    old = base / NAME
    if any((old / f).is_file() for f in ("setup/" + pipeline.READY, "setup/journal.json", pipeline.CHOICE)):
        return old
    return base / ONE_NAME / "setup-data"


def default_data() -> Path:
    """The usual folder (usual_data), or the build folder the player chose on setup's screens (pipeline.chosen_folder).
    A portable install's folder is the host's to know (setup_engine.cpp data_dir): it always passes --data."""
    usual = usual_data()
    return pipeline.chosen_folder(usual) or usual


def _print_report(rep, unlocks=False):
    """One line per problem, but the many files that share a state (the disc's
    files that match, decrypted files found or missing) on one line each.
    unlocks: the RPCS3 route, where RPCS3 makes the missing decrypted files (and
    libsre.prx, when it has the PS3 system software). An optional file that is
    left out (gamefiles' "unused") is a note."""
    def names(items):
        return ", ".join(i.name.rsplit("/", 1)[-1] for i in items)

    n_orig = [i for i in rep.items if i.kind == "original" and i.state == "ok"]
    unmeasured = [i for i in rep.items if i.state == "unmeasured"]
    missing = [i for i in rep.items if i.kind == "decrypted" and i.state == "missing"]
    for i in rep.items:
        if i in n_orig or i in unmeasured or (len(missing) > 1 and i in missing):
            continue
        mark = ('ok  ' if i.good else 'note' if i.state == 'unused' else
                'next' if unlocks and i.unlock_makes else 'FIX ')
        print(f"{mark} {i.message}")
    if n_orig:
        t = rep.table or {}
        print(f"ok   {len(n_orig)} of the disc's files match {t.get('disc', 'the US disc')}, version "
              f"{t.get('app_ver', '01.00')}.")
    if unmeasured:
        print(f"ok?  {len(unmeasured)} decrypted file(s) found; their sums are not in the table yet, so only their "
              f"first bytes were checked: {names(unmeasured)}.")
    if len(missing) > 1 and unlocks:
        print(f"next {len(missing)} decrypted files are missing: {names(missing)}. Your RPCS3 unlocks them in "
              f"`run --rpcs3`.")
    elif len(missing) > 1:
        srcs = sorted({i.name.rsplit("/", 1)[-1].endswith(".elf") and "EBOOT.BIN" or "the .sdat files"
                       for i in missing})
        print(f"FIX  {len(missing)} decrypted files are missing: {names(missing)}. Decrypt {' and '.join(srcs)} "
              f"first (in RPCS3: Utilities, Decrypt PS3 Binaries).")
    d = rep.disc
    if d is not None and d.state == "complete":
        print(f"ok   {d.sentence()}")
    elif d is not None and d.state == "incomplete":
        print(f"WARN {d.sentence()} The game may crash or stay silent without them: copy it again from your disc or "
              f"dump, or build anyway with `run --disc-anyway`.")
        probs = d.problems()
        for kind, path in probs[:20]:
            print(f"       {kind:8} {path}")
        if len(probs) > 20:
            print(f"       and {len(probs) - 20} more")
    probs = pipeline.blocking(rep, unlocks)
    if probs or rep.root is None:
        print(f"{len(probs)} thing(s) to fix.")
    else:
        print("Ready." if rep.ok else f"Ready once your RPCS3 has unlocked {len(rep.problems())} file(s).")


def cmd_check(a) -> int:
    if not a.rpcs3:
        if not a.game:
            print("FIX  Give the game folder, or --rpcs3 for the game in RPCS3's library.")
            return 2
        rep = gamefiles.check(a.game, a.decrypted, a.firmware)
        _print_report(rep)
        return 0 if rep.ok else 1
    exe = rpcs3.find(a.rpcs3)
    if exe is None:
        print(f"FIX  There is no RPCS3 in {a.rpcs3}.")
        return 1
    t = gamefiles.load_table()
    print(f"ok   RPCS3: {exe}" + (" (a portable install: setup runs it only while it is closed)"
                                  if (exe.parent / "portable").is_dir() else ""))
    found = rpcs3_library.read(exe, t, a.gamedata, title=gamefiles.title_of(a.game) if a.game else None)
    game = a.game or _print_found(found, from_library=not a.game)
    if not game:
        return 1
    if a.game:
        _print_found(found, from_library=False)
    also = {lift.EBOOT: [p for tid in gamefiles.titles(t) for p in rpcs3.ppu_debug_eboots(exe, tid)]}
    with tempfile.TemporaryDirectory() as tmp:   # (a disc game kept in dev_hdd0/game: read through a link, as `run` does)
        if gamefiles.installed_disc(game):
            game = gamefiles.disc_view(game, Path(tmp) / "view")
        rep = gamefiles.check(game, a.decrypted, a.firmware, table=t, unlocks=True, also=also,
                              firmware_unlock=found.firmware is not None)
        _print_report(rep, unlocks=True)
    return 1 if pipeline.blocking(rep, True) or rep.root is None else 0


def _when(t) -> str:
    return time.strftime("%Y-%m-%d %H:%M", time.localtime(t)) if t else "an unknown time"


def _print_found(found, from_library) -> str:
    """What `check --rpcs3` found in RPCS3, one line each. Returns the library's game folder ('' when the game cannot
    come from the library; from_library: say so as a problem)."""
    n = len(found.users)
    print(f"ok   RPCS3 user: {found.user_name or '-'} ({found.user}); RPCS3 has {n} user{'s' if n != 1 else ''}.")
    lib, game = found.library, ""
    if lib.kind == "folder":
        print(f"ok   Demon's Souls is in RPCS3's library: {lib.path}")
        game = str(lib.path)
    else:
        mark = "FIX " if from_library else "    "
        print(mark + " " + {"iso": f"Demon's Souls is in RPCS3's library as an ISO file, which setup cannot use yet: "
                                   f"{lib.path}",
                            "store": f"RPCS3 has a PlayStation Store version the port cannot use yet "
                                     f"({Path(str(lib.path)).name}): {lib.path}"}.get(lib.kind,
                                     "Demon's Souls is not in RPCS3's library yet."))
    s = found.save
    print({"ok": f"ok   Save: last saved {_when(s.saved)}; the number of characters is not known. {s.folder}",
           "busy": "     Save: RPCS3 is saving the game right now.",
           "other-user": "     Save: this RPCS3 user has no Demon's Souls save; another user has one.",
           "none": "     Save: this RPCS3 user has no Demon's Souls save."}[s.state])
    c = found.current
    print(f"     The port's own save: last saved {_when(c.saved)}, {c.folder}" if c.state == "ok" else
          "     The port's own save: none" + ("" if c.folder else " looked for (no --gamedata)"))
    tr = found.trophies
    print(f"ok   Trophies: {tr.earned} of {tr.total} unlocked." if tr.state == "ok" else
          "     Trophies: none unlocked yet for this RPCS3 user.")
    print("ok   Settings that come across: " + ", ".join(f"{k}={v}" for k, v in found.settings.items())
          if found.settings else "     Settings: none differ from the game's own.")
    print(f"ok   PS3 system software: {found.firmware}" if found.firmware else
          "     PS3 system software: not installed in RPCS3 (the game does not need it).")
    return game


def cmd_stage(a) -> int:
    rep = gamefiles.check(a.game, a.decrypted, a.firmware)
    if not rep.ok:
        _print_report(rep)
        return 1
    data = Path(a.data)
    jr = journal.Journal(data / "setup" / "journal.json")
    try:
        dest = stage(rep, data, jr)
    except journal.StepFailed as e:
        print(f"FIX  {e.message}")
        return 1
    print(f"ok   {len(rep.inputs())} files in {dest}")
    return 0


def lift_blockers(rep) -> list:
    """The problems that stop the lift. The decrypted .sdat files are only the
    game's run-time inputs (docs/52), so the lift goes on without them."""
    return [i for i in rep.problems() if not (i.kind == "decrypted" and i.name != lift.EBOOT)]


def cmd_lift(a) -> int:
    """Check, stage, then the lift steps (lift.py), each skipped when done."""
    rep = gamefiles.check(a.game, a.decrypted, a.firmware)
    if lift_blockers(rep):
        _print_report(rep)
        return 1
    if not rep.ok:
        _print_report(rep)
        print("     The lift needs only EBOOT.elf; the game needs the rest to run. Lifting now.")
    data = Path(a.data)
    jr = journal.Journal(data / "setup" / "journal.json")
    shown = {}

    def prog(step, done, total):
        pct = done * 100 // max(1, total)
        if shown.get(step) != pct:
            shown[step] = pct
            print(f"@progress {step} {done}/{total}", flush=True)

    sums = {i.name: i.sha256 for i in rep.inputs()}
    try:
        stage(rep, data, jr)
        lift.Lift(data, jr, workers=a.jobs, progress=prog).run_all(sums.get(lift.EBOOT), sums.get("libsre.prx"))
    except journal.StepFailed as e:
        print(f"FIX  {e}" + (f" (log: {e.log})" if e.log else ""))
        return 1
    print(f"ok   the lift is in {data / 'work'}")
    return 0


def cmd_run(a) -> int:
    """Every phase in order, with the setup screens' protocol (pipeline.py, docs/88). On the RPCS3 route without
    GAME, the game in RPCS3's library."""
    from_library = bool(a.rpcs3) and not a.game
    req = pipeline.make_request(a.game, a.decrypted, a.firmware, a.rpcs3, a.update) if a.game or from_library else None
    return pipeline.run(Path(a.data), req, app=a.app, jobs=a.jobs, check_only=a.check_only, cc=a.cc, ld=a.ld,
                        unlock_only=a.unlock_only, rpcs3_path=a.rpcs3, host=a.host, imports=a.imports,
                        no_import=a.no_import, gamedata=a.gamedata, from_library=from_library,
                        disc_anyway=a.disc_anyway, no_pc=a.no_pc)


def cmd_program_mods(a) -> int:
    """Mods that change the program's code (program_build.py, docs/184 stage 5b). --check: one JSON line, what the
    launcher needs (is the patch set's module built, where, what was left out and why). Without it: build the set's
    module, with the setup screens' protocol (one phase, "program-mods")."""
    import json
    from . import program_build, sfo
    data = Path(a.data)
    files = program_build.read_list(a.patches)
    if a.check:
        try:
            title, app_ver = program_build.title_of(data, sfo)
            out = program_build.check(data, files, title, app_ver)
        except program_build.Stop as e:
            out = {"error": e.message}
        except (OSError, ValueError) as e:
            out = {"error": str(e)}
        if a.json:
            print(json.dumps(out), flush=True)
        else:
            print(program_build.check_lines(out), end="", flush=True)
        return 0 if "error" not in out else 1
    emit = protocol.Emitter()
    held = pipeline.lock(data / "setup" / "run.lock")
    if held is None:
        emit.setup()
        emit.error("busy", "-", "Setup is already running.")
        emit.done("failed")
        return 1
    try:
        emit.open_log(data / "setup" / "logs" / "program-mods.log")
        emit.setup()
        pipeline.quiet_and_awake(emit)              # (as a setup run does: below-normal priority, the PC kept awake)
        emit.plan(["program-mods"])
        emit.step("program-mods", "start")
        title, app_ver = program_build.title_of(data, sfo)
        p = program_build.plan(data, files, title, app_ver)
        for x in p.refused:
            emit.text(f"note {Path(x.file).name}: \"{x.name}\" left out: {x.why}")
        if not p.set:
            emit.text("ok   no patch changes the program's code: nothing to build")
            emit.step("program-mods", "skip")
            emit.overall(1.0)
            emit.done("ok")
            return 0
        # The lift's PPU steps are about a fifth of the time, the compile the rest.
        parts = {"ppu": (0.0, 0.2), "compile": (0.2, 1.0)}

        def prog(step, done, total):
            lo, hi = parts.get(step, (None, None))
            if lo is None or not total:
                return
            f = lo + (hi - lo) * done / total
            emit.progress("program-mods", round(f * 1000), 1000)
            emit.overall(f)
        program_build.check_space(data, p.set)
        emit.text(f"note building the game with {len(p.code)} patch(es) that change its program (set {p.set})")
        module = program_build.build(data, p, title, jobs=a.jobs, progress=prog, memory=emit.memory, cc=a.cc,
                                     ld=a.ld)
        emit.step("program-mods", "done")
        emit.overall(1.0)
        emit.text(f"ok   the game with the mods' program changes: {module}")
        emit.done("ok")
        return 0
    except fetch.FetchError as e:
        emit.error("download", "program-mods", str(e))
    except program_build.Stop as e:                      # (its words are the player's as they are)
        emit.text(f"FIX  {e.message}")
        emit.error(e.code, "program-mods", e.message)
    except journal.StepFailed as e:
        emit.text(f"FIX  {e}")
        if e.log:
            emit.log_path(e.log)
        emit.error("step", "program-mods", str(e))
    except Exception:                                    # (the engine's own)
        import traceback
        emit.text(traceback.format_exc())
        emit.error("internal", "program-mods", "Setup stopped on an unexpected error.")
    finally:
        emit.close()
        held.close()
    emit.done("failed")
    return 1


def cmd_dlss(a) -> int:
    """DLAA's files on this PC (dlss.py): with --licence, only NVIDIA's licence text is fetched (its path is the @file
    line, its SHA-256 what --accept takes). With --accept: NVIDIA's pinned SDK files are fetched, the bridge DLL is
    built with the pinned LLVM and both DLLs go to <data>/dlss. The setup screens' protocol, one phase ("dlss")."""
    data = Path(a.data)
    emit = protocol.Emitter()
    held = pipeline.lock(data / "setup" / "run.lock")
    if held is None:
        emit.setup()
        emit.error("busy", "-", "Setup is already running.")
        emit.done("failed")
        return 1
    try:
        emit.open_log(data / "setup" / "logs" / "dlss.log")
        emit.setup()
        pipeline.quiet_and_awake(emit)
        emit.plan(["dlss"])
        emit.step("dlss", "start")

        def prog(f):
            emit.progress("dlss", round(f * 1000), 1000)
            emit.overall(f)
        bridge = os.path.abspath(a.bridge) if a.bridge else None
        res = dlss.run(data, a.accept, a.licence, bridge, a.cc, a.ld, progress=prog, note=emit.text)
        if res.state == "licence":
            emit.file("licence", res.path)
            emit.text(f"ok   NVIDIA's DLSS licence: {res.path} (SHA-256 {dlss.licence_sha(dlss.load_pins())}: "
                      "pass it as --accept once the player has accepted it)")
            emit.step("dlss", "done")
        elif res.state == "skip":
            emit.text(f"ok   the DLSS files are up to date: {res.path}")
            emit.step("dlss", "skip")
        else:
            emit.text(f"ok   the DLSS files: {res.path}")
            emit.step("dlss", "done")
        emit.overall(1.0)
        emit.done("ok")
        return 0
    except dlss.Refused as e:
        emit.text(f"FIX  {e}")
        emit.error("step", "dlss", str(e))
    except fetch.FetchError as e:
        emit.text(f"FIX  {e}")
        emit.error("download", "dlss", str(e))
    except journal.StepFailed as e:
        emit.text(f"FIX  {e}")
        if e.log:
            emit.log_path(e.log)
        emit.error("step", "dlss", str(e))
    except Exception:                                    # (the engine's own)
        import traceback
        emit.text(traceback.format_exc())
        emit.error("internal", "dlss", "Setup stopped on an unexpected error.")
    finally:
        emit.close()
        held.close()
    emit.done("failed")
    return 1


def cmd_dlssg(a) -> int:
    """DLSS frame generation's files on this PC (dlssg.py): with --licence, only NVIDIA's licence texts are fetched and
    put together (the one file's path is the @file line, its SHA-256 what --accept takes). With --accept: NVIDIA's
    pinned Streamline files are fetched, the bridge DLL is built with the pinned LLVM and all go to <data>/streamline.
    The setup screens' protocol, one phase ("dlssg")."""
    data = Path(a.data)
    emit = protocol.Emitter()
    held = pipeline.lock(data / "setup" / "run.lock")
    if held is None:
        emit.setup()
        emit.error("busy", "-", "Setup is already running.")
        emit.done("failed")
        return 1
    try:
        emit.open_log(data / "setup" / "logs" / "dlssg.log")
        emit.setup()
        pipeline.quiet_and_awake(emit)
        emit.plan(["dlssg"])
        emit.step("dlssg", "start")

        def prog(f):
            emit.progress("dlssg", round(f * 1000), 1000)
            emit.overall(f)
        bridge = os.path.abspath(a.bridge) if a.bridge else None
        res = dlssg.run(data, a.accept, a.licence, bridge, a.cc, a.ld, progress=prog, note=emit.text)
        if res.state == "licence":
            emit.file("licence", res.path)
            emit.text(f"ok   NVIDIA's licences for DLSS frame generation: {res.path} "
                      f"(SHA-256 {dlssg.licence_sha(dlssg.load_pins())}: pass it as --accept once the player has "
                      "accepted it)")
            emit.step("dlssg", "done")
        elif res.state == "skip":
            emit.text(f"ok   the DLSS frame generation files are up to date: {res.path}")
            emit.step("dlssg", "skip")
        else:
            emit.text(f"ok   the DLSS frame generation files: {res.path}")
            emit.step("dlssg", "done")
        emit.overall(1.0)
        emit.done("ok")
        return 0
    except dlssg.Refused as e:
        emit.text(f"FIX  {e}")
        emit.error("step", "dlssg", str(e))
    except fetch.FetchError as e:
        emit.text(f"FIX  {e}")
        emit.error("download", "dlssg", str(e))
    except journal.StepFailed as e:
        emit.text(f"FIX  {e}")
        if e.log:
            emit.log_path(e.log)
        emit.error("step", "dlssg", str(e))
    except Exception:                                    # (the engine's own)
        import traceback
        emit.text(traceback.format_exc())
        emit.error("internal", "dlssg", "Setup stopped on an unexpected error.")
    finally:
        emit.close()
        held.close()
    emit.done("failed")
    return 1


def import_items(text) -> list:
    """--import's comma list: save, trophies and/or settings."""
    items = [w.strip() for w in str(text).split(",") if w.strip()]
    bad = [w for w in items if w not in rpcs3_import.ITEMS]
    if bad or not items:
        raise argparse.ArgumentTypeError(f"not one of {', '.join(rpcs3_import.ITEMS)}: {', '.join(bad) or repr(text)}")
    return items


def _check_run_args(p, a):
    """--import needs --rpcs3, and a gamedata folder for the save and the trophies (--gamedata, else the one beside
    --host, where a player's start keeps its saves)."""
    if a.gamedata is None and a.host:
        a.gamedata = str(Path(a.host).absolute().parent / "gamedata")
    if a.imports and not a.rpcs3:
        p.error("--import needs --rpcs3 (it brings things across from that RPCS3)")
    if a.imports and set(a.imports) & {"save", "trophies"} and not a.gamedata:
        p.error("--import save or trophies needs --gamedata (the game's gamedata folder)")


def cmd_compile(a) -> int:
    """The lift compiled and linked into des_game.dll (compile.py), each object
    skipped when done. The lift must have run. --android: the Android module, data/android/des_game.so, with the
    same pinned LLVM and no NDK (compile.py)."""
    data = Path(a.data)
    jr = journal.Journal(data / "setup" / "journal.json")
    shown = {}

    def prog(step, done, total):
        if shown.get(step) != done:
            shown[step] = done
            print(f"@progress {step} {done}/{total}", flush=True)

    try:
        if a.android:
            cc, ld = compile_step.android_toolchain(data, a.cc, a.ld)
            comp = compile_step.Compile(data, jr, cc, ld, desc=compile_step.ANDROID_DESC, jobs=a.jobs, progress=prog)
        else:
            cc, ld = compile_step.toolchain(data, a.cc, a.ld)
            comp = compile_step.Compile(data, jr, cc, ld, jobs=a.jobs, progress=prog)
        dll = comp.run_all()
    except fetch.FetchError as e:
        print(f"FIX  {e}")
        return 1
    except journal.StepFailed as e:
        print(f"FIX  {e}" + (f" (log: {e.log})" if e.log else ""))
        return 1
    print(f"ok   {dll}")
    return 0


def cmd_android_shaders(a) -> int:
    """The Android phone's shader pack (android.py): the host's shader pass once per variant, into
    <data>/android/spv.zip. The game folder is --game, else the one the last run used."""
    data = Path(a.data)
    game = a.game or (pipeline.load_request(data) or {}).get("game")
    if not game:
        print("FIX  no game folder: pass --game, or run setup first")
        return 1
    jr = journal.Journal(data / "setup" / "journal.json")
    shown = {}

    def prog(done, total):
        pct = done * 100 // max(1, total)
        if shown.get("p") != pct:
            shown["p"] = pct
            print(f"shaders {done} {total}", flush=True)

    try:
        ran = android.shaders(a.host, game, data, jr, progress=prog, note=print)
    except journal.StepFailed as e:
        print(f"FIX  {e}" + (f" (log: {e.log})" if e.log else ""))
        return 1
    print(f"ok   {data / 'android' / 'spv.zip'}" + ("" if ran else " (up to date)"))
    return 0


def cmd_android(a) -> int:
    """Everything the phone needs, in one folder the player copies onto it by hand (android.py, docs/203 s11): the
    Android module and its stamp (as compile --android), the shader pack (as android-shaders; a failed pass leaves
    none and the rest goes on, since the phone then prepares its shaders itself), the game pack (android.pack_game),
    then the folder (android.fill).
    Setup must have run here (its prepared files and the lift); the game folder is --game, else the one setup last
    used. The setup screens' protocol: the phases compile, shaders, pack and folder; @file folder <path> names the folder."""
    import errno
    import traceback
    data = Path(a.data)
    emit = protocol.Emitter()
    held = pipeline.lock(data / "setup" / "run.lock")
    if held is None:
        emit.setup()
        emit.error("busy", "-", "Setup is already running.")
        emit.done("failed")
        return 1
    phase = android.PHASES[0]
    try:
        emit.open_log(data / "setup" / "logs" / "android.log")
        emit.setup()
        pipeline.quiet_and_awake(emit)
        emit.plan(list(android.PHASES))
        game = a.game or (pipeline.load_request(data) or {}).get("game")
        if not game or not (data / "inputs" / lift.EBOOT).is_file():
            emit.text("FIX  setup has not run here yet: the phone's files are made from what it prepares")
            emit.error("game", phase, "Set up the game on this PC first.")
            emit.done("failed")
            return 1
        short = pipeline._short_of_space(data, "compile")
        if short:
            emit.error("disk", phase, short)
            emit.done("failed")
            return 1
        jr = journal.Journal(data / "setup" / "journal.json")
        total = pipeline.Overall(android.PHASES, emit, android.WEIGHTS)

        total.start(phase)
        emit.step(phase, "start")
        before = pipeline._ends(jr)
        cc, ld = compile_step.android_toolchain(data, a.cc, a.ld)
        module = compile_step.Compile(data, jr, cc, ld, desc=compile_step.ANDROID_DESC, jobs=a.jobs,
                                      progress=total.step, memory=emit.memory).run_all()
        emit.text(f"ok   {module}")
        total.part(1.0)
        emit.step(phase, "skip" if pipeline._ends(jr) == before else "done")

        phase = "shaders"
        total.start(phase)
        emit.step(phase, "start")
        try:
            ran = android.shaders(a.host, game, data, jr, progress=lambda d, t: total.step("shaders", d, t),
                                  note=emit.text)
            emit.step(phase, "done" if ran else "skip")
        except journal.StepFailed as e:                 # (not the end: the phone prepares its shaders itself)
            emit.text(f"note {e}" + (f" (log: {e.log})" if e.log else ""))
            emit.step(phase, "skip")
        total.part(1.0)

        phase = "pack"
        total.start(phase)
        emit.step(phase, "start")
        ran = android.pack_game(game, data, progress=lambda d, t: total.step("pack", d, t), note=emit.text)
        emit.step(phase, "done" if ran else "skip")
        total.part(1.0)

        phase = "folder"
        total.start(phase)
        emit.step(phase, "start")
        out = android.fill(data, compile_step.SRC, apk=os.path.abspath(a.apk) if a.apk else None, note=emit.text,
                           progress=lambda d, t: total.step("folder", d, t))
        emit.file(phase, out)
        emit.text(f"ok   next: copy {out.name} onto the phone's main storage")
        total.part(1.0)
        emit.step(phase, "done")
        emit.overall(1.0)
        emit.done("ok")
        return 0
    except fetch.FetchError as e:
        emit.error("download", phase, pipeline._download_failed(e, emit))
    except journal.StepFailed as e:
        emit.text(f"FIX  {e}")
        if e.log:
            emit.log_path(e.log)
        if phase in ("pack", "folder"):                 # (their own sentences are the player's)
            emit.error("step", phase, e.message)
        else:
            emit.error(*pipeline._classify(phase, e))
    except OSError as e:
        emit.text(traceback.format_exc())
        if e.errno == errno.ENOSPC:
            emit.error("disk", phase, "The disk is full.")
        else:
            emit.error("internal", phase, "Setup stopped on an unexpected error.")
    except Exception:                                    # (the engine's own)
        emit.text(traceback.format_exc())
        emit.error("internal", phase, "Setup stopped on an unexpected error.")
    finally:
        emit.close()
        held.close()
    emit.done("failed")
    return 1


def cmd_status(a) -> int:
    if a.json:
        print(json.dumps(pipeline.status(Path(a.data), a.app), indent=1, sort_keys=True))
        return 0
    jr = journal.Journal(Path(a.data) / "setup" / "journal.json")
    steps = jr.data["steps"]
    if not steps:
        print("No setup step has run yet.")
    for name, s in steps.items():
        line = f"{name:12s} {s.get('state')}"
        if s.get("message"):
            line += f": {s['message']}"
        print(line)
    return 0


def cmd_tools(a) -> int:
    m = fetch.load_manifest()
    for e in m["tools"]:
        pinned = "pinned" if e.get("sha256") else "NOT PINNED (no SHA-256 yet)"
        size = f"{e['size']:,} bytes" if e.get("size") else "size not set"
        print(f"{e['name']} {e['version']} ({size}): {pinned}")
    return 0


def cmd_fetch(a) -> int:
    m = fetch.load_manifest()
    e = next((t for t in m["tools"] if t["name"] == a.name), None)
    if e is None:
        print(f"FIX  no tool named {a.name} in the manifest")
        return 2
    data = Path(a.data)

    def prog(done, total):
        print(f"\r{a.name}: {done * 100 // total}%", end="", flush=True)

    try:
        p = fetch.ensure(e, data / "downloads", data / "tools", prog, note=lambda line: print("\n" + line))
    except fetch.FetchError as err:
        print(f"\nFIX  {err}")
        return 1
    print(f"\nok   {p}")
    return 0


def _eboot_mods(a) -> int:
    data = Path(a.data)
    req = pipeline.load_request(data) or {}
    game = a.game or req.get("game")
    return 1 if eboot_mods.run(a.targets, data, lift.SRC, game, a.mods, emit=protocol.Emitter(),
                               rpcs3_path=a.rpcs3 or req.get("rpcs3")) else 0


def main(argv=None) -> int:
    p = argparse.ArgumentParser(prog="des_setup", description=__doc__.split("\n\n")[0])
    sub = p.add_subparsers(dest="cmd", required=True)

    def game_args(sp, optional=False):
        if optional:                    # (left out with --rpcs3: the game in RPCS3's library)
            sp.add_argument("game", nargs="?", help="the folder of the disc dump that holds PS3_GAME (with --rpcs3, "
                            "default: the game in RPCS3's library)")
        else:
            sp.add_argument("game", help="the folder of the disc dump that holds PS3_GAME")
        sp.add_argument("--decrypted", action="append", default=[], metavar="DIR",
                        help="also look here for the decrypted files, by name (repeatable)")
        sp.add_argument("--firmware", metavar="FILE", help="the decrypted libsre.prx (optional)")

    def rpcs3_arg(sp):
        sp.add_argument("--rpcs3", metavar="PATH", help="the RPCS3 route: this RPCS3 (its folder or program) unlocks "
                        "the decrypted files the folders lack (docs/90)")

    def data_arg(sp):
        sp.add_argument("--data", default=str(default_data()), help="setup's data folder")

    def toolchain_args(sp):
        sp.add_argument("--cc", metavar="CLANG-CL", help="this clang-cl instead of the pinned download "
                        "(default: DES_SETUP_CC)")
        sp.add_argument("--ld", metavar="LLD-LINK", help="this lld-link instead of the pinned download "
                        "(default: DES_SETUP_LD)")

    def gamedata_arg(sp):
        sp.add_argument("--gamedata", metavar="DIR", help="the RPCS3 route: the game's gamedata folder, where the "
                        "port keeps its save (the import puts RPCS3's there)")

    sp = sub.add_parser("check", help="check the game folder")
    game_args(sp, optional=True)
    rpcs3_arg(sp)
    gamedata_arg(sp)
    sp.set_defaults(fn=cmd_check)
    sp = sub.add_parser("stage", help="check, then copy the decrypted files into the data folder")
    game_args(sp)
    data_arg(sp)
    sp.set_defaults(fn=cmd_stage)
    sp = sub.add_parser("lift", help="check, stage, then convert the game's code (resumes where it stopped)")
    game_args(sp)
    data_arg(sp)
    sp.add_argument("-j", "--jobs", type=int, default=0, help="lifter workers (default: up to 16)")
    sp.set_defaults(fn=cmd_lift)
    sp = sub.add_parser("run", help="every phase in order, for the setup screens (resumes where it stopped)")
    sp.add_argument("game", nargs="?", help="the folder of the disc dump (default: the last run's)")
    sp.add_argument("--decrypted", action="append", default=[], metavar="DIR",
                    help="also look here for the decrypted files, by name (repeatable)")
    sp.add_argument("--firmware", metavar="FILE", help="the decrypted libsre.prx (optional)")
    sp.add_argument("--update", metavar="PATH", help="the Japanese or Asian disc's 1.04 update: its .pkg file, or the "
                    "folder a PS3 or RPCS3 installed it to (default: looked for beside the disc copy)")
    rpcs3_arg(sp)
    data_arg(sp)
    sp.add_argument("-j", "--jobs", type=int, default=0, help="workers for the lift and the compile (default: auto)")
    sp.add_argument("--app", default="", metavar="VERSION", help="the host's version, kept in ready.txt")
    sp.add_argument("--host", metavar="EXE", help="the host program: the shaders phase runs it with --shaders "
                    "(without it, the game prepares its shaders at its first start)")
    only = sp.add_mutually_exclusive_group()
    only.add_argument("--check-only", action="store_true", help="only check the game files")
    only.add_argument("--unlock-only", action="store_true", help="check, then unlock with RPCS3 (the unlock page)")
    toolchain_args(sp)
    imp = sp.add_mutually_exclusive_group()
    imp.add_argument("--import", dest="imports", type=import_items, metavar="ITEMS",
                     help="with --rpcs3: save, trophies and/or settings (comma-separated), brought across once at "
                          "the end of the build")
    imp.add_argument("--no-import", action="store_true", help="drop an import that is still pending")
    gamedata_arg(sp)
    sp.add_argument("--disc-anyway", action="store_true",
                    help="build although files of the disc copy are missing or of another size (kept for that folder)")
    only.add_argument("--no-pc", action="store_true", help="build only what the phone needs too: no PC module, no PC "
                      "shader pass (for \"Android only\", docs/203)")
    sp.set_defaults(fn=cmd_run)
    sp = sub.add_parser("compile", help="compile and link the lift into des_game.dll (resumes where it stopped)")
    data_arg(sp)
    sp.add_argument("-j", "--jobs", type=int, default=0,
                    help="compiler jobs at a time, whatever the memory (default: as many as the memory holds)")
    toolchain_args(sp)
    sp.add_argument("--android", action="store_true", help="build the Android module (data/android/des_game.so) "
                    "instead of the PC's; --ld is then an ld.lld, or an lld-link run as one")
    sp.set_defaults(fn=cmd_compile)
    sp = sub.add_parser("program-mods", help="build the game with the mods' changes to its program's code "
                        "(docs/184 stage 5b; resumes where it stopped)")
    data_arg(sp)
    sp.add_argument("--patches", required=True, metavar="FILE",
                    help="a file listing the enabled mods' patch files, one path a line, lowest mod first")
    sp.add_argument("--check", action="store_true",
                    help="only say whether that build is there (key=value lines, what the launcher reads)")
    sp.add_argument("--json", action="store_true", help="with --check: one JSON line instead")
    sp.add_argument("-j", "--jobs", type=int, default=0, help="workers for the lift and the compile (default: auto)")
    toolchain_args(sp)
    sp.set_defaults(fn=cmd_program_mods)
    sp = sub.add_parser("dlss", help="DLSS's files: NVIDIA's DLSS SDK (after its licence is accepted) and our bridge "
                        "DLL built from it, into <data>/dlss (resumes; does nothing when up to date)")
    data_arg(sp)
    what = sp.add_mutually_exclusive_group(required=True)
    what.add_argument("--licence", action="store_true", help="only fetch NVIDIA's licence text (to show the player)")
    what.add_argument("--accept", metavar="SHA256", help="the SHA-256 of that licence text, which the player accepted")
    sp.add_argument("--bridge", metavar="DIR", help="the bridge's source folder instead of the source tree's "
                    "(developers)")
    toolchain_args(sp)
    sp.set_defaults(fn=cmd_dlss)
    sp = sub.add_parser("dlssg", help="DLSS frame generation's files: NVIDIA's Streamline files (after their licences "
                        "are accepted) and our bridge DLL built from them, into <data>/streamline (resumes; does "
                        "nothing when up to date)")
    data_arg(sp)
    what = sp.add_mutually_exclusive_group(required=True)
    what.add_argument("--licence", action="store_true", help="only fetch NVIDIA's licence texts (to show the player)")
    what.add_argument("--accept", metavar="SHA256", help="the SHA-256 of those texts as one file, which the player "
                      "accepted")
    sp.add_argument("--bridge", metavar="DIR", help="the bridge's source folder instead of the source tree's "
                    "(developers)")
    toolchain_args(sp)
    sp.set_defaults(fn=cmd_dlssg)
    sp = sub.add_parser("android-shaders", help="the Android phone's shader pack, into <data>/android/spv.zip (the "
                        "host's shader pass once per variant; resumes, does nothing when up to date)")
    data_arg(sp)
    sp.add_argument("--host", required=True, metavar="EXE", help="the host program (des_host)")
    sp.add_argument("--game", metavar="DIR", help="the game folder (default: the one the last run used)")
    sp.set_defaults(fn=cmd_android_shaders)
    sp = sub.add_parser("android", help="everything the Android phone needs, in one folder to copy onto it by hand: "
                        "the module and its stamp, the shader pack, the app (setup must have run here; resumes, "
                        "quick when up to date)")
    data_arg(sp)
    sp.add_argument("--host", required=True, metavar="EXE", help="the host program (des_host), for the shader pass")
    sp.add_argument("--game", metavar="DIR", help="the game folder (default: the one setup last used)")
    sp.add_argument("--apk", metavar="FILE", help="the app to put in the folder (default: the release's; a source "
                    "tree has none)")
    sp.add_argument("-j", "--jobs", type=int, default=0, help="workers for the compile (default: auto)")
    toolchain_args(sp)
    sp.set_defaults(fn=cmd_android)
    sp = sub.add_parser("status", help="show the journal")
    data_arg(sp)
    sp.add_argument("--json", action="store_true", help="the state and the journal as JSON (docs/88)")
    sp.add_argument("--app", default=None, metavar="VERSION", help="with --json: the host's version")
    sp.set_defaults(fn=cmd_status)
    sp = sub.add_parser("tools", help="list the pinned tools")
    sp.set_defaults(fn=cmd_tools)
    sp = sub.add_parser("fetch", help="download and unpack one pinned tool")
    sp.add_argument("name")
    data_arg(sp)
    sp.set_defaults(fn=cmd_fetch)
    sp = sub.add_parser("update-check", help="look for a newer release (docs/105)")
    sp.add_argument("--app", required=True, metavar="VERSION", help="the host's version")
    data_arg(sp)
    sp.set_defaults(fn=update.main_check)
    sp = sub.add_parser("update-apply", help="download a newer release and put it in place of this one")
    sp.add_argument("--app", required=True, metavar="VERSION", help="the host's version, kept to go back to")
    sp.add_argument("--to", required=True, metavar="VERSION", help="the release to put in place")
    sp.add_argument("--install", required=True, metavar="DIR", help="the folder the player's zip was unpacked in")
    data_arg(sp)
    sp.set_defaults(fn=update.main_apply)
    sp = sub.add_parser("update-back", help="put the version kept by the last update back in place")
    sp.add_argument("--app", required=True, metavar="VERSION", help="the host's version, kept in its place")
    sp.add_argument("--install", required=True, metavar="DIR", help="the folder the player's zip was unpacked in")
    data_arg(sp)
    sp.set_defaults(fn=update.main_back)
    sp = sub.add_parser("eboot-mods", help="turn mods' patched programs (EBOOT.BIN, .xdelta, .bsdiff) into patch "
                        "files (docs/184 stage 5d)")
    sp.add_argument("targets", nargs="*", metavar="MOD", help="a mod's folder or file (default: every mod in --mods)")
    sp.add_argument("--mods", default=str(system_base() / ONE_NAME / "mods"), help="the mods folder")
    sp.add_argument("--game", help="the disc dump that holds PS3_GAME (default: the one setup last used)")
    sp.add_argument("--rpcs3", help="the RPCS3 that decrypts an encrypted program (default: the one setup last used)")
    data_arg(sp)
    sp.set_defaults(fn=_eboot_mods)
    a = absolute_paths(p.parse_args(argv))
    if a.cmd == "run":
        _check_run_args(p, a)
    return a.fn(a)


if __name__ == "__main__":
    pipeline.die_with_parent()   # (POSIX: ends with the host that started it)
    sys.exit(main())
