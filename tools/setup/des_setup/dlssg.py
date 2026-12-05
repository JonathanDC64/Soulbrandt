"""DLSS frame generation on a player's PC: NVIDIA's Streamline files, and the bridge DLL built with them.

The renderer's frame generation choice (RSX_FG 2-4) loads des_sl_bridge.dll, and NVIDIA's Streamline DLLs and
nvngx_dlssg.dll beside it, from <data>/streamline (RSX_SL_DIR points there). The bridge's source is ours
(ps3recomp/libs/video/rsxcore/sl_bridge, MIT); it is compiled against NVIDIA's Streamline headers, which are under
NVIDIA's licences, so it is built here and never shipped. Setup (`dlssg`, __main__.py) does, in order:

  1. the licence gate: nothing is downloaded before the player has accepted NVIDIA's licence texts. `--licence` fetches
     the three texts and writes them as ONE file (downloads/nvidia-streamline-<version>/licence.txt), which the screens
     show. Accepting is passing that file's pinned SHA-256 as --accept, so what was accepted is what was shown.
  2. the files (dlssg.json: each by size and SHA-256) into <data>/downloads/nvidia-streamline-<version>, a cache that is
     kept and re-checked by sum (fetch.fetch, which resumes): the licences and the 12 headers from NVIDIA-RTX/Streamline's
     tag, nvngx_dlssg.dll from NVIDIA/DLSS's tag, and the five Streamline DLLs, which exist only inside the 276 MB
     release zip. Those five are read out of the zip with HTTP range requests (its end, its directory, then each file's
     bytes: about 3 MB in all); a server that does not answer ranges gets the whole zip fetched instead.
  3. the bridge, built by the pinned LLVM (compile.toolchain) with the commands of the source's build_sl_bridge.cmake,
     which a developer's build runs too: the kernel32 import library from defs/kernel32.def, clang-cl for shims.c and
     bridge_sl.cpp, lld-link for the DLL. No Visual C++ or Windows SDK is needed.
  4. <data>/streamline: des_sl_bridge.dll, nvngx_dlssg.dll, the five sl.*.dll and the three licence files, each written
     as .part and renamed, then built.json: what the bridge was built from (its source, NVIDIA's tags and pins, the
     compiler). When it matches and the files are there, the next run does nothing.

None of NVIDIA's files is in the repository or in the player's download: dlssg.json holds only their sizes and sums.
"""
import hashlib
import json
import os
import re
import shutil
import struct
import urllib.request
import zipfile
import zlib
from pathlib import Path
from typing import NamedTuple

from . import compile as compile_step, dlss, fetch, journal

PINS = Path(__file__).with_name("dlssg.json")
BRIDGE = "ps3recomp/libs/video/rsxcore/sl_bridge"       # in the source tree (the player's setup/ has the same layout)
BRIDGE_DLL = "des_sl_bridge.dll"
MODEL_DLL = "nvngx_dlssg.dll"
STAMP = "built.json"
STEP = "dlssg"
RECIPE = 1                                              # raise it when the commands below change
SDK_PART = 0.9      # the files' and the compiler's downloads are this much of the progress, the build the rest
TAIL = 65536        # the zip's last bytes first: its end-of-central-directory record is in them
LICENCE_FILE = "licence.txt"                            # the three licences as one text, in the cache


class Refused(RuntimeError):
    """The licences have not been accepted: nothing was downloaded."""


class RangeFailed(Exception):
    """The release zip cannot be read by ranges (the server ignored them, or the zip is not as expected): the whole
    zip is fetched instead."""


class Result(NamedTuple):
    state: str      # "licence" (only the licences were fetched), "skip" (already built from these) or "ok"
    path: Path      # the licence's file, or the folder with the DLLs


def load_pins(path=None) -> dict:
    p = json.loads(Path(path or PINS).read_text(encoding="utf-8"))
    paths = [p["model"]["path"]] + [f["path"] for k in ("licences", "headers", "dlls") for f in p[k]]
    names = [f["save_as"] for f in p["licences"]]
    for x in paths + names:
        parts = x.split("/")
        if ".." in parts or x.startswith("/") or ":" in x or "\\" in x or (x in names and len(parts) != 1):
            raise ValueError(f"dlssg.json: unsafe path {x}")
    return p


def cache_dir(data, pins) -> Path:
    return Path(data) / "downloads" / f"nvidia-streamline-{pins['streamline_tag'].lstrip('v')}"


def out_dir(data) -> Path:
    return Path(data) / "streamline"


def licence_path(data, pins) -> Path:
    return cache_dir(data, pins) / LICENCE_FILE


def licence_sha(pins) -> str:
    return pins["licence_sha256"]


def check_accept(pins, accept):
    """The combined licence's pinned SHA-256 as --accept, or Refused."""
    if not accept or str(accept).strip().lower() != licence_sha(pins):
        raise Refused("NVIDIA's licences for DLSS frame generation have not been accepted: the files are not "
                      f"downloaded until they are (--accept {licence_sha(pins)} after reading them; --licence "
                      "fetches them)")


# ---- what is fetched, and where it lands in the cache ----

def _item(pins, f, kind) -> tuple:
    """(fetch entry, path in the cache) for one pinned file."""
    if kind == "model":
        base, version, rel = pins["dlss_base"], pins["dlss_tag"], f["path"]
    else:
        base, version = pins["streamline_base"], pins["streamline_tag"]
        rel = f"licences/{f['save_as']}" if kind == "licence" else f["path"]
    return ({"name": f["path"], "version": version, "url": base + f["path"], "size": f["size"], "sha256": f["sha256"]},
            rel)


def items(pins, kind) -> list:
    files = [pins["model"]] if kind == "model" else pins[{"licence": "licences", "header": "headers"}[kind]]
    return [_item(pins, f, kind) for f in files]


def fetch_items(data, pins, its, progress=None, note=None, fetch_fn=fetch.fetch) -> dict:
    """Each of `its` ((entry, path in the cache) pairs) in the cache, fetched if it is not there or does not match;
    {entry name: file}. progress(bytes_done_in_all, bytes_in_all)."""
    cache = cache_dir(data, pins)
    total, before, got = sum(e["size"] for e, _ in its), 0, {}
    for e, rel in its:
        base = before

        def prog(done, _size, base=base):
            if progress:
                progress(base + done, total)
        got[e["name"]] = fetch_fn(e, cache, progress=prog, note=note, dest=cache / rel)
        before += e["size"]
        if progress:
            progress(before, total)
    return got


# ---- the licences, as one text ----

def licence_text(pins, files) -> bytes:
    """The three licence files as one text: for each, its title line, an empty line and its text (LF line ends, each
    line right-stripped, no trailing blank lines), sections an empty line apart, one LF at the end. files: {path:
    file or bytes}, as fetch_items has them."""
    sections = []
    for f in pins["licences"]:
        raw = files[f["path"]]
        raw = raw if isinstance(raw, bytes) else Path(raw).read_bytes()
        try:
            text = raw.decode("utf-8")
        except UnicodeDecodeError:                  # (the Reflex licence has a Windows-1252 quote)
            text = raw.decode("cp1252", "replace")
        lines = [x.rstrip() for x in text.lstrip("\ufeff").replace("\r\n", "\n")
                 .replace("\r", "\n").split("\n")]
        while lines and not lines[-1]:
            lines.pop()
        sections.append(f["title"] + "\n\n" + "\n".join(lines))
    return ("\n\n".join(sections) + "\n").encode("utf-8")


def fetch_licence(data, pins, progress=None, note=None, fetch_fn=fetch.fetch) -> Path:
    """The three licences fetched, put together in the cache's licence.txt and checked against the pinned sum (the
    text the player is shown is the text that is accepted). Its path."""
    got = fetch_items(data, pins, items(pins, "licence"), progress, note, fetch_fn)
    text = licence_text(pins, got)
    sha = hashlib.sha256(text).hexdigest()
    if sha != licence_sha(pins):
        raise journal.StepFailed(STEP, f"the licence texts are not the ones pinned (SHA-256 {sha}, not "
                                 f"{licence_sha(pins)})")
    dest = licence_path(data, pins)
    part = dest.with_name(dest.name + ".part")
    part.write_bytes(text)
    os.replace(part, dest)
    return dest


# ---- the five DLLs inside the release zip ----

def _verify(name, data, size, sha):
    if len(data) != size:
        raise fetch.FetchError(f"{name}: it is {len(data)} bytes in the release zip, not the pinned {size}")
    got = hashlib.sha256(data).hexdigest()
    if got != sha:
        raise fetch.FetchError(f"{name}: it does not match its pinned SHA-256 (got {got})")


def _zip64_extra(extra, want) -> list:
    """The values of a zip64 extra field (id 1), one for each name in `want`, in order."""
    pos = 0
    while pos + 4 <= len(extra):
        fid, n = struct.unpack_from("<HH", extra, pos)
        if fid == 1:
            body = extra[pos + 4:pos + 4 + n]
            return list(struct.unpack_from("<" + "Q" * (len(body) // 8), body))[:len(want)]
        pos += 4 + n
    return []


def read_zip_entries(read_range, wanted, progress=None) -> dict:
    """The entries `wanted` ({name: (size, sha256)}) of a zip read by ranges: {name: bytes}. read_range(start, end)
    returns (bytes start..end inclusive, the zip's size); read_range(None, n) the last n bytes. It is its end-of-
    directory record first (zip64's too), then the directory, then each entry's local header and data (stored or
    deflated). RangeFailed: it cannot be read this way. fetch.FetchError: an entry is missing, or is not what is pinned.
    progress(entry bytes done, in all)."""
    tail, total = read_range(None, TAIL)
    base = total - len(tail)

    def get(start, end):
        if end < start:
            return b""
        if start >= base and end < total:
            return tail[start - base:end - base + 1]
        data, _ = read_range(start, end)
        if len(data) != end - start + 1:
            raise RangeFailed(f"asked for bytes {start}-{end}, got {len(data)}")
        return data

    i = tail.rfind(b"PK\x05\x06")
    if i < 0 or i + 22 > len(tail):
        raise RangeFailed("no end-of-directory record")
    _, _, _, n_dir, n_total, cd_size, cd_off, _ = struct.unpack_from("<4s4H2LH", tail, i)
    if 0xFFFF in (n_dir, n_total) or 0xFFFFFFFF in (cd_size, cd_off):
        if i < 20 or tail[i - 20:i - 16] != b"PK\x06\x07":
            raise RangeFailed("no zip64 locator")
        z64 = struct.unpack_from("<4sLQL", tail, i - 20)[2]
        head = get(z64, z64 + 55)
        if head[:4] != b"PK\x06\x06":
            raise RangeFailed("no zip64 end-of-directory record")
        n_total, cd_size, cd_off = struct.unpack_from("<QQQ", head, 32)
    cd = get(cd_off, cd_off + cd_size - 1)
    found, pos = {}, 0
    for _ in range(n_total):
        if cd[pos:pos + 4] != b"PK\x01\x02":
            raise RangeFailed("the zip's directory is damaged")
        (_, _, _, flags, method, _, _, _, csize, usize, nlen, elen, clen, _, _, _, off) = \
            struct.unpack_from("<4s6H3L5H2L", cd, pos)
        raw_name = cd[pos + 46:pos + 46 + nlen]
        extra = cd[pos + 46 + nlen:pos + 46 + nlen + elen]
        pos += 46 + nlen + elen + clen
        try:
            name = raw_name.decode("utf-8" if flags & 0x800 else "cp437")
        except UnicodeDecodeError:
            continue
        if name not in wanted:
            continue
        need = [n for n, v in (("usize", usize), ("csize", csize), ("off", off)) if v == 0xFFFFFFFF]
        vals = dict(zip(need, _zip64_extra(extra, need)))
        found[name] = (method, flags, vals.get("csize", csize), vals.get("usize", usize), vals.get("off", off))
    got, done, all_bytes = {}, 0, sum(s for s, _ in wanted.values())
    for name, (size, sha) in wanted.items():
        if name not in found:
            raise fetch.FetchError(f"{name}: it is not in the release zip")
        method, flags, csize, usize, off = found[name]
        if flags & 1 or method not in (0, 8):
            raise fetch.FetchError(f"{name}: it is stored in a way setup does not read (method {method})")
        if usize != size:
            raise fetch.FetchError(f"{name}: it is {usize} bytes in the release zip, not the pinned {size}")
        lh = get(off, off + 29)
        if lh[:4] != b"PK\x03\x04":
            raise RangeFailed(f"{name}: no local header where the directory says")
        lname, lextra = struct.unpack_from("<2H", lh, 26)
        raw = get(off + 30 + lname + lextra, off + 30 + lname + lextra + csize - 1)
        try:
            if method == 0:
                data = raw
            else:
                d = zlib.decompressobj(-15)
                data = d.decompress(raw) + d.flush()
                if not d.eof:
                    raise zlib.error("the data stops early")
        except zlib.error as err:
            raise fetch.FetchError(f"{name}: it is damaged in the release zip ({err})") from err
        _verify(name, data, size, sha)
        got[name] = data
        done += size
        if progress:
            progress(done, all_bytes)
    return got


class HttpRanges:
    """read_range over HTTP for the release zip: Range requests, Python's TLS first, Windows' own curl when Python's
    check of the certificate fails (as fetch.fetch does). Counts what it asks for."""

    def __init__(self, url, size, note=None, timeout=60):
        self.url, self.size, self.note, self.timeout = url, size, note, timeout
        self.requests = self.bytes = 0

    def __call__(self, start, end):
        if start is None:
            # The last `end` bytes. GitHub's download servers answer a suffix range ("bytes=-n") with 501, so the
            # size comes from the first byte's answer and the range is then an ordinary one.
            size = self._get("bytes=0-0")[1]
            start, end = max(0, size - end), size - 1
        return self._get(f"bytes={start}-{end}")

    def _get(self, rng):
        try:
            req = urllib.request.Request(self.url, headers={"User-Agent": "des-setup", "Range": rng})
            with urllib.request.urlopen(req, timeout=self.timeout) as r:
                status, head = r.status, {k.lower(): v for k, v in r.getheaders()}
                body = r.read() if status == 206 else b""      # (a 200 would be the whole zip: not read)
        except OSError as err:
            if not fetch.cert_failed(err):
                raise
            if self.note:
                self.note("note the release zip: Python's check did not accept the server's certificate; reading it "
                          "through Windows' own curl, which checks it as Windows does")
            status, body, head = fetch.curl_get(self.url, {"Range": rng}, self.timeout)
        self.requests += 1
        if status != 206:
            raise RangeFailed(f"the server answered {status}, not 206, to a range request")
        m = re.fullmatch(r"bytes (\d+)-(\d+)/(\d+)", head.get("content-range", ""))
        if not m or len(body) != int(m.group(2)) - int(m.group(1)) + 1:
            raise RangeFailed("the server's answer to a range request is not what was asked for")
        self.bytes += len(body)
        if int(m.group(3)) != self.size:
            raise RangeFailed(f"the release zip is {m.group(3)} bytes, not the pinned {self.size}")
        return body, int(m.group(3))


def _wanted(pins) -> dict:
    return {f["path"]: (f["size"], f["sha256"]) for f in pins["dlls"]}


def _have(path, size, sha) -> bool:
    return path.is_file() and path.stat().st_size == size and fetch._sha256(path) == sha


def _store(path, data):
    path.parent.mkdir(parents=True, exist_ok=True)
    part = path.with_name(path.name + ".part")
    part.write_bytes(data)
    os.replace(part, path)


def fetch_dlls(data, pins, progress=None, note=None, fetch_fn=fetch.fetch, ranges=None) -> dict:
    """The five Streamline DLLs in the cache ({zip entry name: file}), the ones missing or not matching read out of
    the release zip by ranges, else out of the whole zip fetched. ranges: a read_range for the zip (default: HTTP).
    progress(bytes_done_in_all, bytes_in_all) of the DLLs' own bytes."""
    cache, note = cache_dir(data, pins), note or (lambda line: None)
    wanted = _wanted(pins)
    got = {n: cache / n for n in wanted}
    need = {n: v for n, v in wanted.items() if not _have(got[n], *v)}
    total = sum(s for s, _ in wanted.values())
    present = total - sum(s for s, _ in need.values())
    if progress:
        progress(present, total)
    if not need:
        return got
    z = pins["zip"]
    rd = ranges or HttpRanges(z["url"], z["size"], note)
    try:
        blobs = read_zip_entries(rd, need, lambda d, _a: progress and progress(present + d, total))
        if isinstance(rd, HttpRanges):
            note(f"note the Streamline DLLs were read out of the release zip with {rd.requests} range requests "
                 f"({rd.bytes} bytes)")
    except (RangeFailed, OSError) as err:
        note(f"note the release zip cannot be read by ranges ({err}); fetching all of it")
        e = {"name": "streamline-sdk", "version": pins["streamline_tag"], "url": z["url"], "size": z["size"],
             "sha256": z["sha256"]}
        zpath = fetch_fn(e, cache, note=note, dest=cache / f"streamline-sdk-{pins['streamline_tag']}.zip",
                         progress=lambda d, s: progress and progress(present + (total - present) * d // s, total))
        blobs = {}
        try:
            with zipfile.ZipFile(zpath) as zf:
                for n, (size, sha) in need.items():
                    try:
                        data = zf.read(n)
                    except KeyError:
                        raise fetch.FetchError(f"{n}: it is not in the release zip") from None
                    _verify(n, data, size, sha)
                    blobs[n] = data
        except (zipfile.BadZipFile, zlib.error, OSError) as err2:
            raise fetch.FetchError(f"the release zip cannot be read ({err2})") from err2
        Path(zpath).unlink(missing_ok=True)
    for n, data in blobs.items():
        _store(got[n], data)
    if progress:
        progress(total, total)
    return got


# ---- the stamp, the build ----

def identity(pins) -> str:
    """The two tags and a hash of the whole pin table: what the DLLs and the headers are."""
    table = {k: v for k, v in pins.items() if k != "comment"}
    h = hashlib.sha256(json.dumps(table, sort_keys=True).encode("utf-8")).hexdigest()
    return f"{pins['dlss_tag']}+{pins['streamline_tag']}+{h}"


def wanted(pins, bridge, cc=None, ld=None) -> dict:
    return {"recipe": RECIPE, "bridge": dlss.source_hash(bridge), "streamline": identity(pins),
            "compiler": dlss.compiler_id(cc, ld)}


def out_files(pins) -> list:
    """[(file name in <data>/streamline, pinned size)] of NVIDIA's files that go there."""
    return ([(MODEL_DLL, pins["model"]["size"])] + [(Path(f["path"]).name, f["size"]) for f in pins["dlls"]]
            + [(f["save_as"], f["size"]) for f in pins["licences"]])


def current(data, pins, want) -> bool:
    """The bridge and NVIDIA's files are there (at their pinned sizes) and were built from `want`."""
    out = out_dir(data)
    try:
        have = json.loads((out / STAMP).read_text(encoding="utf-8"))
        return (have == want and (out / BRIDGE_DLL).is_file()
                and all((out / n).stat().st_size == s for n, s in out_files(pins)))
    except (OSError, ValueError):
        return False


def build_commands(cc, ld, bridge, sdk, obj) -> list:
    """[(step, command)] of build_sl_bridge.cmake, in order. cc, ld: command lists (clang-cl, lld-link)."""
    bridge, sdk, obj = Path(bridge), Path(sdk), Path(obj)
    common = ["/nologo", "/c", "/O2", "/GS-", "/X", "/Zl", f"/I{bridge / 'inc'}", f"/I{bridge}",
              f"/I{sdk / 'include'}", "-Wno-everything"]
    return [
        ("lib-kernel32", ld + ["/lib", "/nologo", f"/def:{bridge / 'defs' / 'kernel32.def'}",
                               f"/out:{obj / 'kernel32.lib'}", "/machine:x64"]),
        ("cc-shims", cc + common + ["/std:c17", "/clang:-fno-builtin", f"/Fo{obj / 'shims.obj'}",
                                    str(bridge / "shims.c")]),
        ("cc-bridge", cc + common + ["/std:c++17", "/GR-", "/Zc:threadSafeInit-", f"/Fo{obj / 'bridge_sl.obj'}",
                                     str(bridge / "bridge_sl.cpp")]),
        ("link", ld + ["/nologo", "/dll", f"/out:{obj / BRIDGE_DLL}", "/entry:bridge_main", "/nodefaultlib",
                       "/machine:x64", "/manifest:no", "/merge:.CRT=.rdata", "/opt:ref", "/opt:icf",
                       str(obj / "shims.obj"), str(obj / "bridge_sl.obj"), str(obj / "kernel32.lib")]),
    ]


def build(data, pins, sdk, bridge, cc, ld, progress=None, note=None):
    """Compile and link the bridge in <data>/setup/dlssg_obj, then put it and NVIDIA's files in <data>/streamline.
    cc, ld: the commands (compile.toolchain). progress(fraction of the build), note(line)."""
    data, obj, sdk = Path(data), Path(data) / "setup" / "dlssg_obj", Path(sdk)
    shutil.rmtree(obj, ignore_errors=True)
    obj.mkdir(parents=True)
    (data / "setup" / "logs").mkdir(parents=True, exist_ok=True)
    runner = compile_step.Compile(data, None, cc, ld)          # (its _exec, which logs each tool to setup/logs)
    steps = build_commands(runner.cc, runner.ld, bridge, sdk, obj)
    for i, (step, cmd) in enumerate(steps):
        name = "dlssg-" + step
        runner._log(name).write_text("", encoding="utf-8")
        rc, out, _ = runner._exec(name, cmd, obj)
        if rc != 0:
            tail = " | ".join(out.strip().splitlines()[-5:])
            raise journal.StepFailed(name, f"the bridge's {step} failed (exit {rc}): {tail}", runner._log(name))
        if progress:
            progress((i + 1) / len(steps))
    dll = obj / BRIDGE_DLL
    if not dll.is_file():
        raise journal.StepFailed("dlssg-link", "the linker made no bridge DLL", runner._log("dlssg-link"))
    out = out_dir(data)
    out.mkdir(parents=True, exist_ok=True)
    (out / STAMP).unlink(missing_ok=True)                      # (a run that stops from here on leaves no stamp)
    dlss._put(dll, out / BRIDGE_DLL, note, step="dlssg")         # (a running game has these loaded: renamed aside)
    dlss._put(sdk / pins["model"]["path"], out / MODEL_DLL, note, step="dlssg")
    for f in pins["dlls"]:
        dlss._put(sdk / f["path"], out / Path(f["path"]).name, note, step="dlssg")
    for f in pins["licences"]:
        dlss._put(sdk / "licences" / f["save_as"], out / f["save_as"], note, step="dlssg")
    shutil.rmtree(obj, ignore_errors=True)
    return out


def run(data, accept=None, licence_only=False, bridge=None, cc=None, ld=None, src=compile_step.SRC, pins=None,
        fetch_fn=fetch.fetch, progress=None, note=None, dll_fn=None) -> Result:
    """The job (`des_setup dlssg`). licence_only: fetch NVIDIA's licence texts, put them together and stop. Else
    accept must be the pinned SHA-256 of that text. bridge: the bridge's source folder instead of the tree's.
    progress(fraction 0..1), note(line). dll_fn: fetch_dlls' stand-in (tests). Raises Refused, fetch.FetchError,
    journal.StepFailed."""
    data, pins = Path(data), pins or load_pins()
    note = note or (lambda line: None)
    tell = progress or (lambda f: None)
    dll_fn = dll_fn or fetch_dlls
    if licence_only:
        return Result("licence", fetch_licence(data, pins, note=note, fetch_fn=fetch_fn))
    check_accept(pins, accept)
    if os.name != "nt":
        raise journal.StepFailed(STEP, "DLSS frame generation is for Windows only")
    bridge = Path(bridge) if bridge else Path(src) / BRIDGE
    if not all((bridge / n).is_file() for n in ("bridge_sl.cpp", "shims.c", "defs/kernel32.def")):
        raise journal.StepFailed(STEP, f"the install has no DLSS frame generation bridge source ({bridge})")
    want = wanted(pins, bridge, cc, ld)
    if current(data, pins, want):
        return Result("skip", out_dir(data))
    # The downloads, the compiler's too when the pinned one is not unpacked yet, as one bar.
    llvm = None
    if not any(compile_step.local_toolchain(cc, ld)):
        e = next((t for t in fetch.load_manifest()["tools"] if t["name"] == compile_step.LLVM_ENTRY), None)
        if e is not None and not fetch.unpacked(e, data / "tools"):
            llvm = e
    parts = [("licence", sum(f["size"] for f in pins["licences"])), ("header", sum(f["size"] for f in pins["headers"])),
             ("model", pins["model"]["size"]), ("dlls", sum(f["size"] for f in pins["dlls"]))]
    all_bytes = sum(s for _, s in parts) + (llvm["size"] if llvm else 0)
    before, base = {}, 0
    for k, s in parts:
        before[k], base = base, base + s

    def down(base):
        return lambda done, total: tell(SDK_PART * (base + done) / all_bytes)
    fetch_licence(data, pins, down(before["licence"]), note, fetch_fn)
    fetch_items(data, pins, items(pins, "header"), down(before["header"]), note, fetch_fn)
    fetch_items(data, pins, items(pins, "model"), down(before["model"]), note, fetch_fn)
    dll_fn(data, pins, down(before["dlls"]), note, fetch_fn)
    if llvm:
        fetch.ensure(llvm, data / "downloads", data / "tools", down(base), note=note)
    tell(SDK_PART)
    cc_cmd, ld_cmd = compile_step.toolchain(data, cc, ld)
    out = build(data, pins, cache_dir(data, pins), bridge, cc_cmd, ld_cmd, lambda f: tell(SDK_PART + (1 - SDK_PART) * f),
                note)
    (out / STAMP).write_text(json.dumps(want, indent=1, sort_keys=True) + "\n", encoding="utf-8")
    tell(1.0)
    return Result("ok", out)
