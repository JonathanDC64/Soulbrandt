"""The Android phone's files, made on this PC (docs/200). Today: the shader pack.

  python -m des_setup android-shaders [--data DIR] --host EXE [--game DIR]

The pack is des_host's shader pass on the Vulkan route (RSX_BACKEND=vulkan, RSX_VF_LEAN=1, as the app runs), once for
a GPU without robustBufferAccess2 (RSX_SPV_FETCH_CLAMP=1, a Mali) and once for one with it (0). The SPIR-V files of
both go into ONE file, <data>/android/spv.zip (bare file names, stored the same way every time): a phone takes one big
file much faster than thousands of small ones. The app unpacks it into its own folder when it changes (PS3_SPV_SEED)
and copies the files its device uses into its cache, so its first start compiles none. The pass keeps a cache of its
own per variant in <data>/build, so its own stamp makes a second run quick. A failed pass leaves no pack: the phone
then prepares its shaders at its first start.
"""
import os
import re
import subprocess
import zipfile
from pathlib import Path

from . import gamefiles, journal, lift

STEP = "android:shaders"
VARIANTS = (1, 0)           # (the fetch clamp: 1 first)
STAMP = re.compile(r"edits=([0-9]+)\.([0-9]+)\.([0-9]+)")
LATER = "the phone prepares its shaders at its first start"


def cache_dir(data: Path, clamp) -> Path:
    return data / "build" / f"spv-android-{clamp}"


def _fingerprint(host: Path, eboot: Path, variants):
    st = host.stat()
    return journal.fingerprint("android-shaders", 2, st.st_size, int(st.st_mtime), gamefiles.sha256_file(eboot),
                               list(variants))


def _pass(prog, host: Path, game, eboot: Path, data: Path, clamp, logs: Path, progress):
    """One variant's run of the host's shader pass. Returns its cache folder."""
    cache = cache_dir(data, clamp)
    cache.mkdir(parents=True, exist_ok=True)
    log = logs / f"android_shaders_{clamp}.log"
    env = dict(os.environ, RSX_BACKEND="vulkan", RSX_VF_LEAN="1", RSX_SPV_FETCH_CLAMP=str(clamp),
               PS3_SHADER_CACHE=str(cache))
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
