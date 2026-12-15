#!/usr/bin/env bash
# A phone's SPIR-V made on this PC (docs/200 A1). Setup makes it now (run_setup.py android-shaders --host <des_host>,
# into <data>/android/spv.zip, one file, which the PC app's send page pushes); this script stays for developers and
# writes a folder (not a zip). It is des_host's
# shader pass on the Vulkan route, once for a GPU without robustBufferAccess2 (RSX_SPV_FETCH_CLAMP=1, a Mali) and once for one with it (0), into
# one folder; the two sets have names of their own. The app reads a folder (PS3_SPV_SEED; spike_push.sh
# spv puts it on the phone) and copies the files its device uses into its cache, so its first start compiles none.
# Use a des_host built from the same ps3recomp as the app: a file's name carries the compiler and the edits, so
# another build's files are only never used. The pass runs with the app's own defaults where they change a text
# (RSX_VF_LEAN=1: the fetch form's vertex shaders as Android makes them; without it the phone compiled 71 itself).
#   tools/android/spv_make.sh <des_host.exe> <out folder> [variants, default "1 0"]
# The game folder is PS3_VFS_ROOT (from the environment or the main checkout's tools/des/local.env); the EBOOT is
# setup's prepared copy in its data folder.
set -euo pipefail
export MSYS_NO_PATHCONV=1
cd "$(dirname "$0")/../.."
MAIN="$(cd "$(git rev-parse --git-common-dir)/.." && pwd)"
[ -n "${PS3_VFS_ROOT:-}" ] || { [ -f "$MAIN/tools/des/local.env" ] && . "$MAIN/tools/des/local.env"; } || true
[ $# -ge 2 ] || { echo "usage: spv_make.sh <des_host.exe> <out folder> [1 0]" >&2; exit 1; }
host="$(cygpath -u "$1")"; out="$(cygpath -u "$2")"; variants="${3:-1 0}"
eboot="$LOCALAPPDATA/Soulbrandt/setup-data/inputs/PS3_GAME/USRDIR/EBOOT.elf"   # (the fixed folder name)
[ -f "$host" ] || { echo "No des_host.exe at $host." >&2; exit 1; }
[ -f "$eboot" ] || { echo "No prepared EBOOT: run setup first." >&2; exit 1; }
[ -n "${PS3_VFS_ROOT:-}" ] && [ -d "$PS3_VFS_ROOT/PS3_GAME" ] || { echo "No game folder: set PS3_VFS_ROOT." >&2; exit 1; }
mkdir -p "$out"
for fc in $variants; do
  cache="$out.cache-$fc"   # (a cache of the pass's own: its stamp and lists stay out of the folder)
  mkdir -p "$cache"
  t0=$(date +%s)
  ( cd "$(dirname "$host")" && RSX_BACKEND=vulkan RSX_SPV_FETCH_CLAMP=$fc RSX_VF_LEAN=1 PS3_SHADER_CACHE="$(cygpath -w "$cache")" \
      "./$(basename "$host")" --shaders "$(cygpath -w "$PS3_VFS_ROOT")" "$(cygpath -w "$eboot")" ) > "$cache.log" 2>&1 \
    || { echo "variant $fc: the pass failed (see $cache.log)" >&2; exit 1; }
  # The stamp's edits: the third is the fetch clamp's (0 without it). A des_host without the knob makes its own GPU's.
  e3=$(grep -o 'edits=[0-9.]*' "$cache/gpu/precompile_spv.stamp" | head -1 | cut -d. -f3)
  if { [ "$fc" = 1 ] && [ "${e3:-0}" = 0 ]; } || { [ "$fc" = 0 ] && [ "${e3:-0}" != 0 ]; }; then
    echo "variant $fc: this des_host ignores RSX_SPV_FETCH_CLAMP (edits ${e3:-?}); build it from the app's ps3recomp" >&2
    exit 1
  fi
  n=$(ls "$cache/gpu/spv" | wc -l)
  find "$cache/gpu/spv" -name '*.spv' -exec mv -t "$out" {} +
  echo "variant $fc: $n files in $(( $(date +%s) - t0 )) s ($(grep -E '^shaders done' "$cache.log" | tail -1))"
  rm -rf "$cache" "$cache.log"
done
echo "$(ls "$out" | wc -l) files, $(du -sh "$out" | cut -f1), in $out"
