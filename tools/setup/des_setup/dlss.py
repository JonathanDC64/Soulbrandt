"""DLSS on a player's PC: the files NVIDIA's DLSS needs, and the bridge built with them.

The renderer's DLSS / DLAA choice (RSX_AA=5) loads the bridge, and NVIDIA's model beside it, from <data>/dlss:
  Windows  des_dlss_bridge.dll (the D3D12 and the Vulkan renderer) and nvngx_dlss.dll
  Linux    des_dlss_bridge.so (the Vulkan renderer) and libnvidia-ngx-dlss.so.<version>
The Vulkan renderer's DLSS frame generation (RSX_FG=2) loads the same bridge and NVIDIA's frame generation model
beside it (nvngx_dlssg.dll, libnvidia-ngx-dlssg.so.<version>), which every run puts there too, as every FSR download
brings AMD's frame generation file: the player downloads once. (D3D12's DLSS frame generation is Streamline's: dlssg.py.)
There is no Mac version: NVIDIA's DLSS needs an NVIDIA graphics card. The bridge's source is ours
(ps3recomp/libs/video/rsxcore/dlss_bridge, MIT); the bridge built from it also holds NVIDIA's NGX library, which is
under NVIDIA's licence, so it is built here and never shipped. Setup (`dlss`, __main__.py) does, in order:

  1. the licence gate: nothing is downloaded before the player has accepted NVIDIA's licence text, which is the one
     file fetched first (`--licence`) so the screens can show it. Accepting is passing that file's pinned SHA-256 as
     --accept, so what was accepted is what was shown.
  2. the SDK files this system needs (dlss.json: one commit of github.com/NVIDIA/DLSS, each file checked by size and
     SHA-256) into <data>/downloads/nvidia-dlss-<version>, and the Khronos Vulkan headers NGX's Vulkan header needs
     (dlss.json's "vulkan") into <data>/downloads/vulkan-headers-<commit>: caches that are kept and re-checked by sum
     (fetch.fetch, which resumes).
  3. the bridge, built by the pinned LLVM (compile.toolchain) with the commands of the source's build_bridge.cmake,
     which a developer's build runs too. Windows: the six import libraries from defs/*.def, clang-cl for shims.c,
     bridge.c and bridge_vk.c, lld-link for the DLL; no Visual C++ or Windows SDK is needed. Linux: clang for
     bridge_vk.c and for the link (ld.lld), against the system's own libstdc++.so.6, libc.so.6 and
     ld-linux-x86-64.so.2; no compiler package or development files are needed.
  4. <data>/dlss/<bridge> and the two models, each written as .part and renamed, then built.json: what the bridge was
     built from (its source, NVIDIA's commit, the Vulkan headers' commit, the compiler). When it matches and the three
     files are there, the next run does nothing.

None of NVIDIA's files is in the repository or in the player's download: dlss.json holds only their sizes and sums.
"""
import glob
import hashlib
import json
import os
import platform
import re
import shutil
import sys
from pathlib import Path
from typing import NamedTuple

from . import compile as compile_step, fetch, journal

PINS = Path(__file__).with_name("dlss.json")
BRIDGE = "ps3recomp/libs/video/rsxcore/dlss_bridge"     # in the source tree (the player's setup/ has the same layout)
BRIDGE_DLL = "des_dlss_bridge.dll"                      # Windows: the D3D12 and the Vulkan halves
BRIDGE_SO = "des_dlss_bridge.so"                        # Linux: the Vulkan half
MODEL_DLL = "nvngx_dlss.dll"                            # Windows' model; Linux keeps NVIDIA's file name
MODEL_FG_DLL = "nvngx_dlssg.dll"                        # Windows' frame generation model (Linux: NVIDIA's name too)
STAMP = "built.json"
RECIPE = 2                                              # raise it when the commands below change
IMPLIBS = ("kernel32", "user32", "advapi32", "msvcp140", "ucrtbase", "vcruntime140")   # (build_bridge.cmake's)
NGX_LIB = "lib/Windows_x86_64/x64/nvsdk_ngx_d.lib"
NGX_LIB_LINUX = "lib/Linux_x86_64/libnvsdk_ngx.a"
# The system libraries NGX's Linux library calls into, and the folders they are looked for in, in order
# (build_bridge.cmake's).
SYSTEM_LIBS = ("libstdc++.so.6", "libc.so.6", "ld-linux-x86-64.so.2")
LIB_DIRS = ("/lib/x86_64-linux-gnu", "/usr/lib/x86_64-linux-gnu", "/lib64", "/usr/lib64", "/usr/lib", "/lib")
SDK_PART = 0.9      # the SDK's and the compiler's downloads are this much of the progress, the build the rest


class Refused(RuntimeError):
    """The licence has not been accepted: nothing was downloaded."""


class Result(NamedTuple):
    state: str      # "licence" (only the licence was fetched), "skip" (already built from these) or "ok"
    path: Path      # the licence's file, or the folder with the bridge and the model


def this_system():
    """"windows", "linux" (x86-64) or None: where DLSS can run."""
    if os.name == "nt":
        return "windows"
    if sys.platform.startswith("linux") and platform.machine().lower() in ("x86_64", "amd64"):
        return "linux"
    return None


def load_pins(path=None) -> dict:
    p = json.loads(Path(path or PINS).read_text(encoding="utf-8"))
    for f in p["files"] + p.get("vulkan", {}).get("files", []):
        parts = f["path"].split("/")
        if ".." in parts or f["path"].startswith("/") or ":" in f["path"]:
            raise ValueError(f"dlss.json: unsafe path {f['path']}")
    return p


def cache_dir(data, pins) -> Path:
    return Path(data) / "downloads" / f"nvidia-dlss-{pins['version']}"


def vulkan_dir(data, pins) -> Path:
    """The Vulkan headers' cache, which is also the include folder (vulkan/, vk_video/)."""
    return Path(data) / "downloads" / f"vulkan-headers-{pins['vulkan']['commit'][:12]}"


def out_dir(data) -> Path:
    return Path(data) / "dlss"


def pin(pins, path) -> dict:
    return next(f for f in pins["files"] if f["path"] == path)


def files_for(pins, system) -> list:
    """NVIDIA's files the system needs: those with no "system" and those with its own."""
    return [f for f in pins["files"] if f.get("system") in (None, system)]


def bridge_name(system) -> str:
    return BRIDGE_DLL if system == "windows" else BRIDGE_SO


def model_path(pins, system) -> str:
    """The model's path in the SDK."""
    return pins["model"] if system == "windows" else pins["model_linux"]


def model_name(pins, system) -> str:
    """The model's name beside the bridge (on Linux NGX looks for NVIDIA's own, version included)."""
    return MODEL_DLL if system == "windows" else Path(pins["model_linux"]).name


def fg_model_path(pins, system) -> str:
    """The frame generation model's path in the SDK."""
    return pins["model_fg"] if system == "windows" else pins["model_fg_linux"]


def fg_model_name(pins, system) -> str:
    """The frame generation model's name beside the bridge (NGX looks for NVIDIA's own on Linux)."""
    return MODEL_FG_DLL if system == "windows" else Path(pins["model_fg_linux"]).name


def models(pins, system) -> list:
    """[(path in the SDK, name beside the bridge)] of the models the bridge loads."""
    return [(model_path(pins, system), model_name(pins, system)),
            (fg_model_path(pins, system), fg_model_name(pins, system))]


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


def _vulkan_entry(pins, f) -> dict:
    v = pins["vulkan"]
    return {"name": f["path"], "version": v["commit"][:8], "url": v["base"] + f["path"], "size": f["size"],
            "sha256": f["sha256"]}


def fetch_files(data, pins, files, progress=None, note=None, fetch_fn=fetch.fetch, vulkan=False) -> dict:
    """Each of `files` (dlss.json's entries; vulkan: its "vulkan" ones) in the cache, fetched if it is not there or
    does not match; {path: file}. progress(bytes_done_in_all, bytes_in_all)."""
    cache = vulkan_dir(data, pins) if vulkan else cache_dir(data, pins)
    entry = _vulkan_entry if vulkan else _entry
    total, before, got = sum(f["size"] for f in files), 0, {}
    for f in files:
        dest = cache / f["path"]
        base = before

        def prog(done, _size, base=base):
            if progress:
                progress(base + done, total)
        got[f["path"]] = fetch_fn(entry(pins, f), cache, progress=prog, note=note, dest=dest)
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
    return {"recipe": RECIPE, "bridge": source_hash(bridge), "nvidia": pins["commit"],
            "vulkan": pins["vulkan"]["commit"], "compiler": compiler_id(cc, ld)}


def current(data, pins, want, system=None) -> bool:
    """The bridge and the models are there and were built from `want`."""
    system = system or this_system()
    out = out_dir(data)
    try:
        have = json.loads((out / STAMP).read_text(encoding="utf-8"))
        return (have == want and (out / bridge_name(system)).is_file()
                and all((out / name).stat().st_size == pin(pins, path)["size"] for path, name in models(pins, system)))
    except (OSError, ValueError):
        return False


def system_libraries(dirs=LIB_DIRS, names=SYSTEM_LIBS, exists=os.path.isfile) -> list:
    """The Linux link's system libraries by path, each from the first of `dirs` that has it (build_bridge.cmake's
    search). Raises journal.StepFailed, in plain words, when one is missing."""
    found = []
    for name in names:
        hit = next((f"{d}/{name}" for d in dirs if exists(f"{d}/{name}")), None)
        if hit is None:
            raise journal.StepFailed("dlss", f"this system has no {name} in {', '.join(dirs)}: the DLSS bridge "
                                             f"needs it (it comes with every desktop Linux)")
        found.append(hit)
    return found


def build_commands(cc, ld, bridge, sdk, obj, vulkan, system="windows", libs=()) -> list:
    """[(step, command)] of build_bridge.cmake, in order, for the system. cc, ld: command lists (Windows: clang-cl,
    lld-link; Linux: clang, clang). vulkan: the Vulkan headers' include folder. libs: the Linux link's system
    libraries (system_libraries)."""
    bridge, sdk, obj, vulkan = Path(bridge), Path(sdk), Path(obj), Path(vulkan)
    if system != "windows":
        cf = ["-c", "-O2", "-fPIC", "-fvisibility=hidden", "-ffreestanding", "-nostdlibinc", "-std=c17", "-w",
              f"-I{bridge / 'inc'}", f"-I{bridge}", f"-I{sdk / 'include'}", f"-I{vulkan}"]
        return [("cc-bridge_vk", cc + cf + ["-o", str(obj / "bridge_vk.o"), str(bridge / "bridge_vk.c")]),
                ("link", ld + ["-shared", "-fuse-ld=lld", "-nostdlib", f"-Wl,-soname,{BRIDGE_SO}", "-Wl,-z,defs",
                               "-Wl,-z,now", "-Wl,--exclude-libs,ALL", "-Wl,--gc-sections", "-o", str(obj / BRIDGE_SO),
                               str(obj / "bridge_vk.o"), str(sdk / NGX_LIB_LINUX)] + [str(x) for x in libs])]
    steps = [(f"lib-{d}", ld + ["/lib", "/nologo", f"/def:{bridge / 'defs' / (d + '.def')}",
                                f"/out:{obj / (d + '.lib')}", "/machine:x64"]) for d in IMPLIBS]
    cf = ["/nologo", "/c", "/O2", "/GS-", "/X", "/Zl", "/std:c17", f"/I{bridge / 'inc'}", f"/I{bridge}",
          f"/I{sdk / 'include'}", f"/I{vulkan}", "-Wno-everything"]
    for name in ("shims", "bridge", "bridge_vk"):
        steps.append((f"cc-{name}", cc + cf + [f"/Fo{obj / (name + '.obj')}", str(bridge / (name + '.c'))]))
    steps.append(("link", ld + ["/nologo", "/dll", f"/out:{obj / BRIDGE_DLL}", "/entry:bridge_main", "/nodefaultlib",
                                "/machine:x64", "/manifest:no", "/merge:.CRT=.rdata", "/opt:ref", "/opt:icf",
                                str(obj / "shims.obj"), str(obj / "bridge.obj"), str(obj / "bridge_vk.obj"),
                                str(sdk / NGX_LIB)]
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


def build(data, pins, sdk, bridge, cc, ld, progress=None, note=None, system=None, vulkan=None):
    """Compile and link the bridge in <data>/setup/dlss_obj, then put it and the models in <data>/dlss. cc, ld: the
    commands (compile.toolchain). vulkan: the Vulkan headers' folder (vulkan_dir). progress(fraction of the build),
    note(line)."""
    system = system or this_system()
    data, obj = Path(data), Path(data) / "setup" / "dlss_obj"
    vulkan = Path(vulkan) if vulkan else vulkan_dir(data, pins)
    shutil.rmtree(obj, ignore_errors=True)
    obj.mkdir(parents=True)
    (data / "setup" / "logs").mkdir(parents=True, exist_ok=True)
    runner = compile_step.Compile(data, None, cc, ld)          # (its _exec, which logs each tool to setup/logs)
    libs = system_libraries() if system == "linux" else ()
    steps = build_commands(runner.cc, runner.ld, bridge, sdk, obj, vulkan, system, libs)
    for i, (step, cmd) in enumerate(steps):
        name = "dlss-" + step
        runner._log(name).write_text("", encoding="utf-8")
        rc, out, _ = runner._exec(name, cmd, obj)
        if rc != 0:
            tail = " | ".join(out.strip().splitlines()[-5:])
            raise journal.StepFailed(name, f"the bridge's {step} failed (exit {rc}): {tail}", runner._log(name))
        if progress:
            progress((i + 1) / len(steps))
    made = obj / bridge_name(system)
    if not made.is_file():
        raise journal.StepFailed("dlss-link", "the linker made no bridge", runner._log("dlss-link"))
    out = out_dir(data)
    out.mkdir(parents=True, exist_ok=True)
    (out / STAMP).unlink(missing_ok=True)                      # (a run that stops from here on leaves no stamp)
    _put(made, out / bridge_name(system), note)
    for path, name in models(pins, system):
        _put(Path(sdk) / path, out / name, note)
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
    system = this_system()
    if system is None:
        raise journal.StepFailed("dlss", "DLSS runs on Windows and on Linux on an x86-64 PC, with an NVIDIA "
                                         "graphics card")
    bridge = Path(bridge) if bridge else Path(src) / BRIDGE
    for name in (("bridge.c", "bridge_vk.c") if system == "windows" else ("bridge_vk.c",)):
        if not (bridge / name).is_file():
            raise journal.StepFailed("dlss", f"the install has no DLSS bridge source ({bridge / name})")
    want = wanted(pins, bridge, cc, ld)
    if current(data, pins, want, system):
        return Result("skip", out_dir(data))
    # The downloads, the compiler's too when the pinned one is not unpacked yet, as one bar.
    llvm = None
    if not any(compile_step.local_toolchain(cc, ld)):
        e = next((t for t in fetch.load_manifest()["tools"] if t["name"] == compile_step.LLVM_ENTRY), None)
        if e is not None and not fetch.unpacked(e, data / "tools"):
            llvm = e
    files, headers = files_for(pins, system), pins["vulkan"]["files"]
    sdk_total = sum(f["size"] for f in files)
    vk_total = sum(f["size"] for f in headers)
    all_bytes = sdk_total + vk_total + (llvm["size"] if llvm else 0)

    def down(base):
        return lambda done, total: tell(SDK_PART * (base + done) / all_bytes)
    fetch_files(data, pins, files, progress=down(0), note=note, fetch_fn=fetch_fn)
    fetch_files(data, pins, headers, progress=down(sdk_total), note=note, fetch_fn=fetch_fn, vulkan=True)
    if llvm:
        fetch.ensure(llvm, data / "downloads", data / "tools", down(sdk_total + vk_total), note=note)
    tell(SDK_PART)
    cc_cmd, ld_cmd = compile_step.toolchain(data, cc, ld)
    sdk = cache_dir(data, pins)
    out = build(data, pins, sdk, bridge, cc_cmd, ld_cmd, lambda f: tell(SDK_PART + (1 - SDK_PART) * f), note,
                system, vulkan_dir(data, pins))
    (out / STAMP).write_text(json.dumps(want, indent=1, sort_keys=True) + "\n", encoding="utf-8")
    tell(1.0)
    return Result("ok", out)
