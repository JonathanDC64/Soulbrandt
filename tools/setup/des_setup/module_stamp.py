"""The Android game module's stamp (docs/203 s10): one sum over what in this tree the module is built from. The app
carries the stamp it was built with and runs only a module with the same one, so a module that does not fit the app is
never run, and a new version of the app that changes nothing the module is built from needs no new module.

What the stamp sums:
  - the lifter: lift.toolset's files (ps3recomp's tools, scripts/*.py and *.json, the instruction hooks, the regions'
    addresses);
  - the build: compile.py and game_build_android.json (its commands, its sources, its headers);
  - the module's code from this tree: the description's sources and headers, and every file they #include, followed
    through the include folders the description gives. Every candidate file counts, whatever #if is around the line,
    so the stamp may change for a file the module did not read, never the other way.
Not the game and not the compiler: a module built from the same tree with another copy of the game or another clang
fits the same app. Each file is summed with its line ends as LF, so a Windows checkout and a Linux one agree.

Where it is made:
  - tools/android/build_apk.py puts it in the APK (assets/module_stamp);
  - setup writes it next to the module it builds (data/android/des_game.stamp, compile.py);
  - tools/release/package.py sums the full trees it packages and writes the result to release-info.txt
    (module_stamp=). A player's download holds only part of the scripts, so setup takes the stamp from there and sums
    the tree only in a checkout (for_tree).

Standard library only, and no imports from des_setup: package.py loads this file by itself.

  python tools/setup/des_setup/module_stamp.py [--src DIR] [--out FILE] [--list] [--check-compile CLANG]
"""
import argparse
import hashlib
import json
import os
import posixpath
import re
import sys
from pathlib import Path

VERSION = 1                                         # this file's way of summing; a change here changes every stamp
DESC = "tools/setup/des_setup/game_build_android.json"
BUILD = ("tools/setup/des_setup/compile.py", DESC)
STAMP_FILE = "des_game.stamp"                       # next to des_game.so (setup, the PC's send, the app)
INFO_KEY = "module_stamp"                           # its line in release-info.txt
_INCLUDE = re.compile(rb'^[ \t]*#[ \t]*include[ \t]*([<"])([^">\r\n]+)[">]', re.M)
_DIR_FLAGS = ("-I", "-isystem", "-iquote", "-idirafter")
_SRC = "{src}/"


def lifter_file(rel: str) -> bool:
    """lift.toolset's choice of files, by their path in the tree (test_module_stamp holds the two together)."""
    if "__pycache__" in rel.split("/"):
        return False
    if rel.startswith("ps3recomp/tools/"):
        return rel.endswith(".py")
    folder, name = posixpath.split(rel)
    return ((folder == "scripts" and name.endswith((".py", ".json"))) or rel == "port/insn_hooks.txt"
            or (folder == "port/regions" and name.endswith(".inc")))


class DiskTree:
    """A source tree on disk."""

    def __init__(self, root):
        self.root = Path(root)

    def has(self, rel):
        return (self.root / rel).is_file()

    def read(self, rel):
        return (self.root / rel).read_bytes()

    def lifter_files(self):
        r = self.root
        found = (list((r / "ps3recomp" / "tools").rglob("*.py")) + list((r / "scripts").glob("*.py"))
                 + list((r / "scripts").glob("*.json")) + [r / "port" / "insn_hooks.txt"]
                 + list((r / "port" / "regions").glob("*.inc")))
        rels = (p.relative_to(r).as_posix() for p in found if p.is_file())
        return sorted({rel for rel in rels if lifter_file(rel)})


class FileTree:
    """A source tree as {path in the tree: bytes} (package.py's archives)."""

    def __init__(self, files):
        self.files = files

    def has(self, rel):
        return rel in self.files

    def read(self, rel):
        return self.files[rel]

    def lifter_files(self):
        return sorted(rel for rel in self.files if lifter_file(rel))


def _under_src(value):
    return value[len(_SRC):] if value.startswith(_SRC) else None


def _roots_and_dirs(desc):
    """The description's files from this tree (sources, forced includes, headers) and its include folders in it."""
    roots, dirs = [], []
    for o in desc.get("objects", []):
        src = _under_src(o.get("src") or "")
        if src:
            roots.append(src)
        args = o.get("args", [])
        for i, a in enumerate(args):
            nxt = args[i + 1] if i + 1 < len(args) else ""
            for flag in _DIR_FLAGS + ("-include",):
                if a == flag:
                    value = _under_src(nxt)
                elif a.startswith(flag):
                    value = _under_src(a[len(flag):])
                else:
                    continue
                if value:
                    (roots if flag == "-include" else dirs).append(value.rstrip("/"))
                break
    roots += [p for p in (_under_src(h) for h in desc.get("headers", [])) if p]
    return roots, list(dict.fromkeys(dirs))


def _closure(tree, roots, dirs):
    """The roots and every file of the tree they #include, through their own folder ("...") and the include folders."""
    seen, todo = set(), [r for r in roots if tree.has(r)]
    while todo:
        f = todo.pop()
        if f in seen:
            continue
        seen.add(f)
        for m in _INCLUDE.finditer(tree.read(f)):
            name = m.group(2).decode("utf-8", "replace").strip()
            places = ([posixpath.dirname(f)] if m.group(1) == b'"' else []) + dirs
            for place in places:
                cand = posixpath.normpath(posixpath.join(place, name))
                if not cand.startswith("../") and cand not in seen and tree.has(cand):
                    todo.append(cand)
    return seen


def inputs(tree):
    """The tree's files the stamp sums, sorted."""
    if not tree.has(DESC):
        raise FileNotFoundError(f"{DESC} is not in the tree")
    roots, dirs = _roots_and_dirs(json.loads(tree.read(DESC)))
    files = set(tree.lifter_files()) | {b for b in BUILD if tree.has(b)} | _closure(tree, roots, dirs)
    return sorted(files)


def _sum(data: bytes) -> str:
    return hashlib.sha256(data.replace(b"\r\n", b"\n")).hexdigest()


def stamp(tree) -> str:
    """The tree's stamp: 64 hex digits."""
    parts = [[rel, _sum(tree.read(rel))] for rel in inputs(tree)]
    blob = json.dumps(["soulbrandt module stamp", VERSION, parts], separators=(",", ":"))
    return hashlib.sha256(blob.encode("utf-8")).hexdigest()


def released(src):
    """The stamp release-info.txt gives (a release's tree, or a player's setup folder), or None."""
    try:
        text = (Path(src) / "release-info.txt").read_text(encoding="utf-8", errors="replace")
    except OSError:
        return None
    for line in text.splitlines():
        key, _, value = line.partition("=")
        if key.strip() == INFO_KEY and re.fullmatch(r"[0-9a-f]{64}", value.strip()):
            return value.strip()
    return None


def for_tree(src) -> str:
    """The stamp of the source tree setup or the APK build runs from: release-info.txt's, else the tree's own sum."""
    return released(src) or stamp(DiskTree(src))


def write(path, value):
    """Writes the stamp file, only when it is not already that stamp (its date then says when it changed)."""
    path = Path(path)
    text = value + "\n"
    try:
        if path.read_text(encoding="ascii", errors="replace") == text:
            return False
    except OSError:
        pass
    part = path.with_name(path.name + ".part")
    part.write_text(text, encoding="ascii", newline="\n")
    os.replace(part, path)
    return True


def parse_depfile(text: str) -> list:
    """The prerequisites of a make-style dependency file, as clang writes it (as compile.py's parse_depfile)."""
    text = text.replace("\\\r\n", " ").replace("\\\n", " ")
    m = re.search(r":(?:\s|$)", text)
    if not m:
        return []
    body, deps, cur, i = text[m.end():], [], [], 0
    while i < len(body):
        c = body[i]
        if c == "\\" and i + 1 < len(body) and body[i + 1] in " #":
            cur.append(body[i + 1])
            i += 2
            continue
        if c == "$" and body[i + 1:i + 2] == "$":
            cur.append("$")
            i += 2
            continue
        if c.isspace():
            if cur:
                deps.append("".join(cur))
                cur = []
        else:
            cur.append(c)
        i += 1
    if cur:
        deps.append("".join(cur))
    return deps


def uncovered(src, deps, covered):
    """The files of the tree among deps (paths a compile read; a missing one, made by the build, does not count) that
    covered (inputs()) leaves out, sorted."""
    root = os.path.normcase(os.path.abspath(src))
    have = {os.path.normcase(rel) for rel in covered}
    out = set()
    for d in deps:
        full = os.path.abspath(os.path.join(src, d))
        if not os.path.isfile(full) or os.path.commonpath([root, os.path.normcase(full)]) != root:
            continue
        rel = os.path.relpath(full, src).replace("\\", "/")
        if os.path.normcase(rel) not in have:
            out.add(rel)
    return sorted(out)


def check_compile(src, clang):
    """Preprocesses each of the description's sources from this tree with its own arguments (clang -M -MG, so the
    lift and the generated headers need not be there) and returns the files of the tree they read that the stamp
    leaves out. The lifted sources' reads come from the description's headers list, written from a real build."""
    import subprocess
    import tempfile
    tree = DiskTree(src)
    covered = inputs(tree)
    desc = json.loads(tree.read(DESC))
    missing = set()
    with tempfile.TemporaryDirectory() as tmp:
        dirs = {"{src}": Path(src).resolve().as_posix(), "{work}": f"{tmp}/work", "{gen}": f"{tmp}/gen"}
        for o in desc.get("objects", []):
            rel = _under_src(o.get("src") or "")
            if not rel:
                continue
            args = []
            for a in o.get("args", []):
                for key, value in dirs.items():
                    a = a.replace(key, value)
                args.append(a)
            dep = os.path.join(tmp, o["name"] + ".d")
            p = subprocess.run([clang] + args + ["-M", "-MG", "-MF", dep, str(Path(src) / rel)],
                               capture_output=True, text=True)
            if p.returncode != 0:
                raise RuntimeError(f"{o['name']}: clang -M failed (exit {p.returncode}): {p.stderr.strip()[-400:]}")
            missing.update(uncovered(src, parse_depfile(Path(dep).read_text(encoding="utf-8")), covered))
    return sorted(missing)


def main(argv=None):
    ap = argparse.ArgumentParser(description="The Android game module's stamp (docs/203 s10).")
    ap.add_argument("--src", default=str(Path(__file__).resolve().parents[3]),
                    help="the source tree (default: this one)")
    ap.add_argument("--out", help="write the stamp to this file (only when it changed)")
    ap.add_argument("--list", action="store_true", help="print the files the stamp sums")
    ap.add_argument("--check-compile", metavar="CLANG",
                    help="exit 1 when the description's own sources read a file of the tree the stamp leaves out")
    a = ap.parse_args(argv)
    tree = DiskTree(a.src)
    if a.list:
        print("\n".join(inputs(tree)))
        return 0
    if a.check_compile:
        missing = check_compile(a.src, a.check_compile)
        for rel in missing:
            print(f"not in the module stamp: {rel} (write {DESC} again with scripts/game_build_desc.py, docs/200)",
                  file=sys.stderr)
        if not missing:
            print("the module stamp covers every file the description's sources read")
        return 1 if missing else 0
    value = for_tree(a.src)
    if a.out:
        write(a.out, value)
    print(value)
    return 0


if __name__ == "__main__":
    sys.exit(main())
