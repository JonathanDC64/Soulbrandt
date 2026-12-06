"""The FSR downloads' notice and JSON (.github/workflows/ffx-archive.yml).

  describe.py notice <SDK source file> <out file>
      AMD's MIT notice, from the comment at the top of one of the source files the libraries are built from (all
      of them are on the MIT list of the SDK's docs/license.md).
  describe.py json --target linux --dir out [--tag T --repo R --sdk S --sdk-commit C --built-from G]
      name, size, SHA-256 and release URL of every file in the folder (port/ui/src/ffx_files.cpp pins these),
      printed as JSON.
"""
import argparse
import hashlib
import json
import os
import sys


def notice(src, out):
    lines = []
    with open(src, encoding="utf-8") as f:
        for ln in f:
            if not ln.startswith("//"):
                break
            s = ln[2:].rstrip("\r\n")
            lines.append(s[1:] if s.startswith(" ") else s)
    start = next((i for i, ln in enumerate(lines) if ln.startswith("Copyright")), None)
    end = next((i for i, ln in enumerate(lines) if ln.rstrip().endswith("THE SOFTWARE.")), None)
    if start is None or end is None or end < start:
        raise SystemExit("%s: no MIT notice at the top" % src)
    text = "\n".join(lines[start:end + 1]) + "\n"
    if "Permission is hereby granted, free of charge" not in text:
        raise SystemExit("%s: the notice at the top is not MIT's" % src)
    with open(out, "w", encoding="utf-8", newline="\n") as f:
        f.write(text)


def describe(a):
    files = []
    for n in sorted(os.listdir(a.dir)):
        if n.endswith(".json"):
            continue
        h = hashlib.sha256()
        size = 0
        with open(os.path.join(a.dir, n), "rb") as f:
            for b in iter(lambda: f.read(1 << 20), b""):
                h.update(b)
                size += len(b)
        url = "https://github.com/%s/releases/download/%s/%s" % (a.repo, a.tag, n) if a.tag and a.repo else ""
        files.append({"name": n, "size": size, "sha256": h.hexdigest(), "url": url})
    print(json.dumps({"target": a.target, "sdk": a.sdk, "sdk_commit": a.sdk_commit, "built_from": a.built_from,
                      "files": files}, indent=1))


def main():
    ap = argparse.ArgumentParser()
    sub = ap.add_subparsers(dest="cmd", required=True)
    n = sub.add_parser("notice")
    n.add_argument("src")
    n.add_argument("out")
    j = sub.add_parser("json")
    j.add_argument("--target", required=True)
    j.add_argument("--dir", required=True)
    for k in ("--tag", "--repo", "--sdk", "--sdk-commit", "--built-from"):
        j.add_argument(k, default="")
    a = ap.parse_args()
    if a.cmd == "notice":
        notice(a.src, a.out)
    else:
        describe(a)
    return 0


if __name__ == "__main__":
    sys.exit(main())
