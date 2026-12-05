"""DLAA on a player's PC: the files NVIDIA's DLSS needs, and the bridge DLL built with them.

The renderer's DLAA choice (RSX_AA=5) loads des_dlss_bridge.dll, and nvngx_dlss.dll (NVIDIA's model) beside it, from
<data>/dlss. The bridge's source is ours (ps3recomp/libs/video/rsxcore/dlss_bridge, MIT); the DLL built from it also
holds NVIDIA's NGX library, which is under NVIDIA's licence, so it is built here and never shipped. Setup
(`dlss`, __main__.py) does, in order:

  1. the licence gate: nothing is downloaded before the player has accepted NVIDIA's licence text, which is the one
     file fetched first (`--licence`) so the screens can show it. Accepting is passing that file's pinned SHA-256 as
     --accept, so what was accepted is what was shown.
  2. the SDK files (dlss.json: one commit of github.com/NVIDIA/DLSS, each file checked by size and SHA-256) into
     <data>/downloads/nvidia-dlss-<version>, a cache that is kept and re-checked by sum (fetch.fetch, which resumes).
  3. the bridge, built by the pinned LLVM (compile.toolchain) with the commands of the source's build_bridge.cmake,
     which a developer's build runs too: the six import libraries from defs/*.def, clang-cl for shims.c and bridge.c,
     lld-link for the DLL. No Visual C++ or Windows SDK is needed.
  4. <data>/dlss/des_dlss_bridge.dll and nvngx_dlss.dll, each written as .part and renamed, then built.json: what
     the bridge was built from (its source, NVIDIA's commit, the compiler). When it matches and both files are there,
     the next run does nothing.

None of NVIDIA's files is in the repository or in the player's download: dlss.json holds only their sizes and sums.
"""
import glob
import hashlib
import json
import os
import re
import shutil
from pathlib import Path
from typing import NamedTuple

from . import compile as compile_step, fetch, journal

PINS = Path(__file__).with_name("dlss.json")
BRIDGE = "ps3recomp/libs/video/rsxcore/dlss_bridge"     # in the source tree (the player's setup/ has the same layout)
BRIDGE_DLL = "des_dlss_bridge.dll"
MODEL_DLL = "nvngx_dlss.dll"
STAMP = "built.json"
RECIPE = 1                                              # raise it when the commands below change
IMPLIBS = ("kernel32", "user32", "advapi32", "msvcp140", "ucrtbase", "vcruntime140")   # (build_bridge.cmake's)
NGX_LIB = "lib/Windows_x86_64/x64/nvsdk_ngx_d.lib"
SDK_PART = 0.9      # the SDK's and the compiler's downloads are this much of the progress, the build the rest


class Refused(RuntimeError):
    """The licence has not been accepted: nothing was downloaded."""


class Result(NamedTuple):
    state: str      # "licence" (only the licence was fetched), "skip" (already built from these) or "ok"
    path: Path      # the licence's file, or the folder with the two DLLs


def load_pins(path=None) -> dict:
    p = json.loads(Path(path or PINS).read_text(encoding="utf-8"))
    for f in p["files"]:
        parts = f["path"].split("/")
        if ".." in parts or f["path"].startswith("/") or ":" in f["path"]:
            raise ValueError(f"dlss.json: unsafe path {f['path']}")
    return p


def cache_dir(data, pins) -> Path:
    return Path(data) / "downloads" / f"nvidia-dlss-{pins['version']}"


def out_dir(data) -> Path:
    return Path(data) / "dlss"


def pin(pins, path) -> dict:
    return next(f for f in pins["files"] if f["path"] == path)


def licence_sha(pins) -> str:
    return pin(pins, pins["licence"])["sha256"]


def check_accept(pins, accept):
    """The licence's pinned SHA-256 as --accept, or Refused."""
    if not accept or str(accept).strip().lower() != licence_sha(pins):
        raise Refused("NVIDIA's DLSS licence has not been accepted: the files are not downloaded until it is "
                      f"(--accept {licence_sha(pins)} after reading it; --licence fetches it)")


def _entry(pins, f) -> dict:
    return {"name": f["path"], "version": pins["commit"][:8], "url": pins["base"] + f["path"], "size": f["size"],
            "sha256": f["sha256"]}


def fetch_files(data, pins, files, progress=None, note=None, fetch_fn=fetch.fetch) -> dict:
    """Each of `files` (dlss.json's entries) in the cache, fetched if it is not there or does not match; {path: file}.
    progress(bytes_done_in_all, bytes_in_all)."""
    cache = cache_dir(data, pins)
    total, before, got = sum(f["size"] for f in files), 0, {}
    for f in files:
        dest = cache / f["path"]
        base = before

        def prog(done, _size, base=base):
            if progress:
                progress(base + done, total)
        got[f["path"]] = fetch_fn(_entry(pins, f), cache, progress=prog, note=note, dest=dest)
        before += f["size"]
        if progress:
            progress(before, total)
    return got


def source_hash(bridge) -> str:
    """The bridge source's files by name and content (line ends as LF, so a checkout's and the download's agree)."""
    bridge, h = Path(bridge), hashlib.sha256()
    for p in sorted(x for x in bridge.rglob("*") if x.is_file()):
        h.update(p.relative_to(bridge).as_posix().encode("utf-8") + b"\0")
        h.update(p.read_bytes().replace(b"\r\n", b"\n") + b"\0")
    return h.hexdigest()


def compiler_id(cc=None, ld=None) -> str:
    """What compiled it, known without fetching it: a developer's compiler by its files' sums, else the pinned
    download's SHA-256."""
    lcc, lld = compile_step.local_toolchain(cc, ld)
    if lcc or lld:
        return "local:" + ",".join(compile_step.sha_file(x) if os.path.isfile(str(x)) else str(x)
                                   for x in (lcc, lld))
    e = next((t for t in fetch.load_manifest()["tools"] if t["name"] == compile_step.LLVM_ENTRY), None)
    return "pinned:" + (e["sha256"] if e else "none")


def wanted(pins, bridge, cc=None, ld=None) -> dict:
    return {"recipe": RECIPE, "bridge": source_hash(bridge), "nvidia": pins["commit"], "compiler": compiler_id(cc, ld)}


def current(data, pins, want) -> bool:
    """Both DLLs are there and were built from `want`."""
    out = out_dir(data)
    try:
        have = json.loads((out / STAMP).read_text(encoding="utf-8"))
        return (have == want and (out / BRIDGE_DLL).is_file()
                and (out / MODEL_DLL).stat().st_size == pin(pins, pins["model"])["size"])
    except (OSError, ValueError):
        return False


def build_commands(cc, ld, bridge, sdk, obj) -> list:
    """[(step, command)] of build_bridge.cmake, in order. cc, ld: command lists (clang-cl, lld-link)."""
    bridge, sdk, obj = Path(bridge), Path(sdk), Path(obj)
    steps = [(f"lib-{d}", ld + ["/lib", "/nologo", f"/def:{bridge / 'defs' / (d + '.def')}",
                                f"/out:{obj / (d + '.lib')}", "/machine:x64"]) for d in IMPLIBS]
    cf = ["/nologo", "/c", "/O2", "/GS-", "/X", "/Zl", "/std:c17", f"/I{bridge / 'inc'}", f"/I{bridge}",
          f"/I{sdk / 'include'}", "-Wno-everything"]
    for name in ("shims", "bridge"):
        steps.append((f"cc-{name}", cc + cf + [f"/Fo{obj / (name + '.obj')}", str(bridge / (name + '.c'))]))
    steps.append(("link", ld + ["/nologo", "/dll", f"/out:{obj / BRIDGE_DLL}", "/entry:bridge_main", "/nodefaultlib",
                                "/machine:x64", "/manifest:no", "/merge:.CRT=.rdata", "/opt:ref", "/opt:icf",
                                str(obj / "shims.obj"), str(obj / "bridge.obj"), str(sdk / NGX_LIB)]
                 + [str(obj / (d + ".lib")) for d in IMPLIBS]))
    return steps


def _old_names(dest) -> list:
    """The files a replaced dest was moved to (`<name>.old`, `<name>.old-2`, ...)."""
    dest = Path(dest)
    mine = re.compile(re.escape(dest.name) + r"\.old(-\d+)?")
    return [p for p in dest.parent.glob(glob.escape(dest.name) + ".old*") if mine.fullmatch(p.name)]


def _put(src, dest, note=None, step="dlss"):
    """Copy src to dest as dest.part, then rename it over dest. A dest that a running game has loaded cannot be
    replaced on Windows, but it can be renamed: it is moved to `<name>.old` (`.old-2`, ...), and the next job
    deletes it. note(line) is told when that happened. Raises journal.StepFailed, in plain words."""
    dest = Path(dest)
    part = dest.with_name(dest.name + ".part")
    for p in _old_names(dest):                                  # (what an earlier job left; one still loaded stays)
        try:
            p.unlink()
        except OSError:
            pass
    try:
        shutil.copyfile(src, part)
        try:
            os.replace(part, dest)
        except PermissionError:
            if not dest.exists():
                raise
            n, aside = 1, dest.with_name(dest.name + ".old")
            while aside.exists():
                n += 1
                aside = dest.with_name(f"{dest.name}.old-{n}")
            os.rename(dest, aside)
            try:
                os.replace(part, dest)
            except OSError:
                try:
                    os.rename(aside, dest)                      # (leave the old file in place)
                except OSError:
                    pass
                raise
            if note:
                note(f"{dest.name} is in use (the game is running): the new one is in place and is used from the "
                     f"next start.")
    except OSError as e:
        try:
            part.unlink()
        except OSError:
            pass
        why = "it is in use. Close the game and try again" if isinstance(e, PermissionError) else e.strerror or e
        raise journal.StepFailed(step, f"could not put {dest.name} in {dest.parent.name}: {why}.") from e


def build(data, pins, sdk, bridge, cc, ld, progress=None, note=None):
    """Compile and link the bridge in <data>/setup/dlss_obj, then put it and the model in <data>/dlss. cc, ld: the
    commands (compile.toolchain). progress(fraction of the build), note(line)."""
    data, obj = Path(data), Path(data) / "setup" / "dlss_obj"
    shutil.rmtree(obj, ignore_errors=True)
    obj.mkdir(parents=True)
    (data / "setup" / "logs").mkdir(parents=True, exist_ok=True)
    runner = compile_step.Compile(data, None, cc, ld)          # (its _exec, which logs each tool to setup/logs)
    steps = build_commands(runner.cc, runner.ld, bridge, sdk, obj)
    for i, (step, cmd) in enumerate(steps):
        name = "dlss-" + step
        runner._log(name).write_text("", encoding="utf-8")
        rc, out, _ = runner._exec(name, cmd, obj)
        if rc != 0:
            tail = " | ".join(out.strip().splitlines()[-5:])
            raise journal.StepFailed(name, f"the bridge's {step} failed (exit {rc}): {tail}", runner._log(name))
        if progress:
            progress((i + 1) / len(steps))
    dll = obj / BRIDGE_DLL
    if not dll.is_file():
        raise journal.StepFailed("dlss-link", "the linker made no bridge DLL", runner._log("dlss-link"))
    out = out_dir(data)
    out.mkdir(parents=True, exist_ok=True)
    (out / STAMP).unlink(missing_ok=True)                      # (a run that stops from here on leaves no stamp)
    _put(dll, out / BRIDGE_DLL, note)
    _put(Path(sdk) / pins["model"], out / MODEL_DLL, note)
    shutil.rmtree(obj, ignore_errors=True)
    return out


def run(data, accept=None, licence_only=False, bridge=None, cc=None, ld=None, src=compile_step.SRC, pins=None,
        fetch_fn=fetch.fetch, progress=None, note=None) -> Result:
    """The job (`des_setup dlss`). licence_only: fetch NVIDIA's licence text and stop. Else accept must be its
    pinned SHA-256. bridge: the bridge's source folder instead of the tree's. progress(fraction 0..1), note(line).
    Raises Refused, fetch.FetchError, journal.StepFailed."""
    data, pins = Path(data), pins or load_pins()
    note = note or (lambda line: None)
    tell = progress or (lambda f: None)
    if licence_only:
        got = fetch_files(data, pins, [pin(pins, pins["licence"])], note=note, fetch_fn=fetch_fn)
        return Result("licence", got[pins["licence"]])
    check_accept(pins, accept)
    if os.name != "nt":
        raise journal.StepFailed("dlss", "DLSS is for Windows only")
    bridge = Path(bridge) if bridge else Path(src) / BRIDGE
    if not (bridge / "bridge.c").is_file():
        raise journal.StepFailed("dlss", f"the install has no DLSS bridge source ({bridge})")
    want = wanted(pins, bridge, cc, ld)
    if current(data, pins, want):
        return Result("skip", out_dir(data))
    # The downloads, the compiler's too when the pinned one is not unpacked yet, as one bar.
    llvm = None
    if not any(compile_step.local_toolchain(cc, ld)):
        e = next((t for t in fetch.load_manifest()["tools"] if t["name"] == compile_step.LLVM_ENTRY), None)
        if e is not None and not fetch.unpacked(e, data / "tools"):
            llvm = e
    sdk_total = sum(f["size"] for f in pins["files"])
    all_bytes = sdk_total + (llvm["size"] if llvm else 0)

    def down(base):
        return lambda done, total: tell(SDK_PART * (base + done) / all_bytes)
    fetch_files(data, pins, pins["files"], progress=down(0), note=note, fetch_fn=fetch_fn)
    if llvm:
        fetch.ensure(llvm, data / "downloads", data / "tools", down(sdk_total), note=note)
    tell(SDK_PART)
    cc_cmd, ld_cmd = compile_step.toolchain(data, cc, ld)
    sdk = cache_dir(data, pins)
    out = build(data, pins, sdk, bridge, cc_cmd, ld_cmd, lambda f: tell(SDK_PART + (1 - SDK_PART) * f), note)
    (out / STAMP).write_text(json.dumps(want, indent=1, sort_keys=True) + "\n", encoding="utf-8")
    tell(1.0)
    return Result("ok", out)
