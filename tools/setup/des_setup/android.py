"""The Android phone's files, made on this PC (docs/200, docs/203): the shader pack, and the folder the player copies
onto the phone by hand, with the game in it as a pack.

  python -m des_setup android-shaders [--data DIR] --host EXE [--game DIR]
  python -m des_setup android [--data DIR] --host EXE [--game DIR] [--apk FILE] [-j N]

The pack is des_host's shader pass on the Vulkan route (RSX_BACKEND=vulkan, RSX_VF_LEAN=1, as the app runs), once for
a GPU without robustBufferAccess2 (RSX_SPV_FETCH_CLAMP=1, a Mali) and once for one with it (0). The SPIR-V files of
both go into ONE file, <data>/android/spv.zip (bare file names, stored the same way every time): a phone takes one big
file much faster than thousands of small ones. The app unpacks it into its own folder when it changes (PS3_SPV_SEED)
and copies the files its device uses into its cache, so its first start compiles none. The pass keeps a cache of its
own per variant in <data>/build, so its own stamp makes a second run quick. A failed pass leaves no pack: the phone
then prepares its shaders at its first start.

The folder (fill, docs/203 s11) is <data>/android/copy-to-phone/<FOLDER>, named as the app's folder on the phone and
alone in its parent, so the player drags the one folder they see onto the phone's main storage. It holds the module
(des_game.so, from compile --android) and its stamp, the pack, the pipeline lists, setup's prepared files (inputs/)
and the app (<FOLDER>.apk, which the player taps on the phone to install it; a release's setup downloads the one
of its own version, a private tester zip has it inside). The old stamp goes first and the new
one last: a folder cut off in between has none, and the app refuses the module rather than run another version's
(docs/203 s10). Nothing else is removed (but a pack or an app that this run has not): the copy onto the phone keeps
what is there anyway, and the player may have put a game folder in it. The game goes in as a pack
(android_pack, docs/203 s12: a few big files, the phase before the folder), straight from the player's own folder,
which may be on any drive; the player copies the one folder, nothing else.
"""
import os
import re
import shutil
import subprocess
import zipfile
from pathlib import Path

from . import android_pack, fetch, gamefiles, journal, lift

STEP = "android:shaders"
VARIANTS = (1, 0)           # (the fetch clamp: 1 first)
STAMP = re.compile(r"edits=([0-9]+)\.([0-9]+)\.([0-9]+)")
LATER = "the phone prepares its shaders at its first start"
# This PC's own knobs, which stay out of the pass. Run from the PC's start screen, the engine has the game's
# environment, with the settings rows in it (graphics features and the like), and they would change the shaders the
# pass makes for the phone. The pass gets only the phone's (_pass_env).
PC_KNOBS = ("RSX_", "DES_", "PS3_")

# The folder the player copies (fill): named as the app's folder on the phone (GameActivity's; the PC's Android
# page, android_send, names it too).
FOLDER = "Soulbrandt-Android"   # (the fixed folder name)
COPY = "copy-to-phone"          # (its parent, in <data>/android)
MODULE, MODULE_STAMP, PACK, LISTS = "des_game.so", "des_game.stamp", "spv.zip", "pso_index"
APP = Path("android") / "des_app.apk"      # the release's app, in its setup/ folder (package.py: CI's signed build)
RELEASE_INFO = "release-info.txt"          # beside the source tree's files in a release; names the app's download
APP_STAMP = "assets/module_stamp"          # in the app: the module stamp it was built for (tools/android/build_apk.py)
FOLDER_STEP = "android:folder"
# The android command's phases and their shares of its bar (pipeline.Overall).
PHASES = ("compile", "shaders", "pack", "folder")
WEIGHTS = {"compile": 70, "shaders": 12, "pack": 15, "folder": 3}


def cache_dir(data: Path, clamp) -> Path:
    return data / "build" / f"spv-android-{clamp}"


def _fingerprint(host: Path, eboot: Path, variants):
    st = host.stat()
    return journal.fingerprint("android-shaders", 2, st.st_size, int(st.st_mtime), gamefiles.sha256_file(eboot),
                               list(variants))


def _pass_env(clamp, cache: Path) -> dict:
    """The pass's environment: this one without this PC's own knobs (PC_KNOBS), then the phone's."""
    env = {k: v for k, v in os.environ.items() if not k.upper().startswith(PC_KNOBS)}
    env.update(RSX_BACKEND="vulkan", RSX_VF_LEAN="1", RSX_SPV_FETCH_CLAMP=str(clamp), PS3_SHADER_CACHE=str(cache))
    return env


def _pass(prog, host: Path, game, eboot: Path, data: Path, clamp, logs: Path, progress):
    """One variant's run of the host's shader pass. Returns its cache folder."""
    cache = cache_dir(data, clamp)
    cache.mkdir(parents=True, exist_ok=True)
    log = logs / f"android_shaders_{clamp}.log"
    env = _pass_env(clamp, cache)
    cmd = prog + ["--shaders", str(game), str(eboot)]
    rc = None
    try:
        with open(log, "w", encoding="utf-8", errors="replace") as lf:
            lf.write("+ " + subprocess.list2cmdline(cmd) + "\n")
            lf.flush()
            with subprocess.Popen(cmd, cwd=str(host.parent), env=env, stdin=subprocess.DEVNULL,
                                  stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, encoding="utf-8",
                                  errors="replace", creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0)) as p:
                for line in p.stdout:
                    lf.write(line)
                    w = line.split()
                    if len(w) == 3 and w[0] == "shaders" and w[1].isdigit() and w[2].isdigit():
                        progress(int(w[1]), int(w[2]))
                rc = p.wait()
    except OSError as e:
        raise journal.StepFailed(STEP, f"the host did not start ({e}); {LATER}", log) from e
    if rc != 0:
        raise journal.StepFailed(STEP, f"the shader pass failed (clamp {clamp}, exit {rc}); {LATER}", log)
    # The stamp's edits: the third is the fetch clamp's (0 without it). A host without the knob makes its own GPU's.
    try:
        m = STAMP.search((cache / "gpu" / "precompile_spv.stamp").read_text(encoding="utf-8", errors="replace"))
    except OSError:
        m = None
    if not m:
        raise journal.StepFailed(STEP, f"the shader pass (clamp {clamp}) wrote no stamp; {LATER}", log)
    if (int(m.group(3)) != 0) != (clamp == 1):
        raise journal.StepFailed(STEP, "this des_host ignores RSX_SPV_FETCH_CLAMP: use one built from the same "
                                       f"version as the app; {LATER}", log)
    return cache


def shaders(host, game, data, jr: journal.Journal, progress=None, note=None, variants=VARIANTS):
    """The shader pack in <data>/android/spv.zip, skipped when it is done with the same host, EBOOT and variants. Raises
    journal.StepFailed when a pass fails (no pack is left, the step is not done). Returns True when it ran."""
    prog = [str(c) for c in host] if isinstance(host, (list, tuple)) else [str(host)]   # (a command list ends in it)
    host, data = Path(prog[-1]).absolute(), Path(data)
    prog[-1] = str(host)
    progress = progress or (lambda done, total: None)
    note = note or (lambda s: None)
    eboot = data / "inputs" / lift.EBOOT
    if not host.is_file():
        raise journal.StepFailed(STEP, f"no host program at {host}; {LATER}")
    if not eboot.is_file():
        raise journal.StepFailed(STEP, f"no prepared EBOOT ({eboot}): run setup first; {LATER}")
    if not game or not Path(game).is_dir():
        raise journal.StepFailed(STEP, f"no game folder; {LATER}")
    logs = data / "setup" / "logs"
    logs.mkdir(parents=True, exist_ok=True)
    out = data / "android" / "spv.zip"
    part = data / "android" / "spv.zip.part"

    def run():
        part.unlink(missing_ok=True)
        part.parent.mkdir(parents=True, exist_ok=True)
        found = {}                                     # (name -> file: a later variant's same name replaces)
        n = len(variants)
        for i, clamp in enumerate(variants):
            cache = _pass(prog, host, game, eboot, data, clamp, logs,
                          lambda d, t, i=i: progress(i * 1000 + (d * 1000 // max(1, t)), n * 1000))
            for f in (cache / "gpu" / "spv").glob("*.spv"):
                found[f.name] = f                      # (read from the cache, which stays whole for the next run)
            note(f"ok   shaders for the phone, clamp {clamp}: {len(found)} files so far")
        if not found:
            raise journal.StepFailed(STEP, f"the passes made no shader files; {LATER}", logs / "android_shaders_1.log")
        with zipfile.ZipFile(part, "w", zipfile.ZIP_DEFLATED, compresslevel=6) as z:
            for name in sorted(found):                 # (sorted, one date and mode: the same inputs, the same bytes)
                zi = zipfile.ZipInfo(name, (1980, 1, 1, 0, 0, 0))
                zi.compress_type = zipfile.ZIP_DEFLATED
                zi.external_attr = 0o644 << 16
                z.writestr(zi, found[name].read_bytes(), compresslevel=6)
        os.replace(part, out)
        note(f"ok   shaders for the phone: {len(found)} files in one {out.stat().st_size // 1024} KB file")
        return {"files": len(found), "bytes": out.stat().st_size}

    try:
        ran, _ = jr.run(STEP, _fingerprint(host, eboot, variants), run, outputs=[out], log=logs)
    except journal.StepFailed:
        part.unlink(missing_ok=True)
        out.unlink(missing_ok=True)
        raise
    return ran


def pack_game(game, data, progress=None, note=None, limit=None) -> bool:
    """The game folder as the pack in the folder the player copies (android_pack). The module's stamp goes first when
    the pack is written (fill puts it back last), so a folder cut off in between is never ready. Returns True when
    the parts were written. Raises journal.StepFailed."""
    kw = {} if limit is None else {"limit": limit}
    return android_pack.pack(game, copy_folder(data), progress=progress, note=note, clear_first=(MODULE_STAMP,), **kw)


def copy_folder(data) -> Path:
    """The folder the player copies onto the phone (the docstring)."""
    return Path(data) / "android" / COPY / FOLDER


def app_stamp(apk):
    """The module stamp the app was built for (its assets/module_stamp); None for an app without one (an older app)
    or a file that is not an app."""
    try:
        with zipfile.ZipFile(apk) as z:
            return z.read(APP_STAMP).decode("ascii", "replace").strip()
    except (OSError, KeyError, zipfile.BadZipFile):
        return None


def release_app(src):
    """The app a release's setup downloads, from src's release-info.txt (package.py's android_app* lines): the fetch
    entry and the asset's file name, or None when a line is missing or malformed (no download then)."""
    try:
        text = (Path(src) / RELEASE_INFO).read_text(encoding="utf-8", errors="replace")
    except OSError:
        return None
    info = {}
    for line in text.splitlines():
        key, _, value = line.partition("=")
        info[key.strip()] = value.strip()
    name, url, size, digest = (info.get(k, "") for k in ("android_app", "android_app_url", "android_app_size",
                                                         "android_app_sha256"))
    if (not info.get("version") or not name or "/" in name or "\\" in name or not url.startswith("https://")
            or not re.fullmatch(r"[0-9]+", size) or not int(size) or not re.fullmatch(r"[0-9a-f]{64}", digest)):
        return None
    return {"name": "android-app", "version": info["version"], "url": url, "size": int(size), "sha256": digest}, name


def _same(a: Path, b: Path) -> bool:
    """b is a copy of a: the same size and date (as the app's own copy checks; FAT keeps dates to 2 s)."""
    try:
        sa, sb = a.stat(), b.stat()
    except OSError:
        return False
    return sa.st_size == sb.st_size and abs(sa.st_mtime - sb.st_mtime) < 2


def _put(src: Path, dst: Path) -> int:
    """dst as a copy of src, its date too, through a .part file (a stopped copy leaves no half file under the name);
    nothing when it is one already. Returns the bytes copied."""
    if _same(src, dst):
        return 0
    dst.parent.mkdir(parents=True, exist_ok=True)
    part = dst.with_name(dst.name + ".part")
    shutil.copy2(src, part)
    os.replace(part, dst)
    return dst.stat().st_size


def fill(data, src, apk=None, note=None, progress=None) -> Path:
    """The folder the player copies onto the phone (the docstring), from setup's android/ folder (the module, its
    stamp, the pack), src's pipeline lists (port/data/pso_index), setup's prepared files and the app: apk when given,
    else the one bundled under src (APP) when it is for this module, else the release's own, downloaded (release_app;
    the download is resumable and checked, into <data>/downloads), else a bundled one for another module (refused),
    else none (a source tree has none: the app is installed another way). Raises journal.StepFailed, its message a
    sentence for the player, when the module or the prepared files are missing or the app is for another module, and
    fetch.FetchError when the download fails; nothing in the folder is changed then. progress(done, total) is the
    download's. Returns the folder."""
    data, src = Path(data), Path(src)
    note = note or (lambda s: None)
    built, inputs = data / "android", data / "inputs"
    stamp = built / MODULE_STAMP
    if not (built / MODULE).is_file() or not stamp.is_file():
        note(f"FIX  {built / MODULE} or its stamp is missing: build it first (compile --android)")
        raise journal.StepFailed(FOLDER_STEP, "The game's code for phones is not built yet.")
    if not (inputs / lift.EBOOT).is_file():
        note(f"FIX  {inputs / lift.EBOOT} is missing: run setup first")
        raise journal.StepFailed(FOLDER_STEP, "Set up the game on this PC first.")
    want = stamp.read_text(encoding="ascii", errors="replace").strip()
    bundled = src / APP if (src / APP).is_file() else None
    app = Path(apk) if apk else bundled
    if not apk and (bundled is None or app_stamp(bundled) != want) and release_app(src):
        entry, asset = release_app(src)
        app = fetch.fetch(entry, data / "downloads", progress, note=note, dest=data / "downloads" / asset)
        note(f"ok   the app: downloaded {asset}")
    if app is not None and not app.is_file():
        note(f"FIX  no app at {app}")
        raise journal.StepFailed(FOLDER_STEP, "The app's file is missing.")
    if app is not None and app_stamp(app) != want:
        note(f"FIX  the app {app} was built for the module stamp {app_stamp(app) or '(none)'}; this module's is {want}")
        raise journal.StepFailed(FOLDER_STEP, "The app is for another version of the game's code.")
    out = copy_folder(data)
    out.mkdir(parents=True, exist_ok=True)
    (out / MODULE_STAMP).unlink(missing_ok=True)          # (first out, last in: the docstring)
    n = _put(built / MODULE, out / MODULE)
    if (built / PACK).is_file():
        n += _put(built / PACK, out / PACK)
    else:
        (out / PACK).unlink(missing_ok=True)               # (another build's: the phone prepares its own instead)
        note(f"note no shader pack in the folder: {LATER}")
    for f in sorted((src / "port" / "data" / LISTS).glob("*.tsv")):
        n += _put(f, out / LISTS / f.name)
    for root, dirs, files in os.walk(inputs):
        dirs.sort()
        for name in sorted(files):
            f = Path(root) / name
            n += _put(f, out / "inputs" / f.relative_to(inputs))
    shown = out / (FOLDER + ".apk")
    if app is not None:
        n += _put(app, shown)
    else:
        shown.unlink(missing_ok=True)
        note("note no app in the folder (a source tree has none: pass --apk); install it another way")
    n += _put(stamp, out / MODULE_STAMP)
    note(f"ok   the folder for the phone: {out} ({n // (1 << 20)} MB copied)")
    return out
