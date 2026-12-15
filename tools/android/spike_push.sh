#!/usr/bin/env bash
# The Android spike's files on a device or the emulator, by adb (docs/200 S2):
#   spike_push.sh <serial> game <game folder>      the game folder as is, to /sdcard/Games/DemonsSouls
#   spike_push.sh <serial> inputs [<folder>]       setup's prepared copies (default: setup's data folder's inputs/)
#   spike_push.sh <serial> module <des_game.so>    the module into the app's private folder, read-only, with its stamp
#   spike_push.sh <serial> index <folder>          the pipeline indexes (port/data/pso_index) into the app's folder
#   spike_push.sh <serial> knobs [KEY=VALUE ...]   knobs.txt in the app's data folder: where the files are, plus developer knobs
#   spike_push.sh <serial> save <folder>           a save folder's contents to the data folder's savedata
#   spike_push.sh <serial> apk <apk>               install (or reinstall) the app and grant all-files access
#   spike_push.sh <serial> spv <folder>            a PC's SPIR-V (spv_make.sh) to the game folder's Android/spv
# Re-running a push copies only what changed (adb push --sync). The app must be installed before `module`.
set -euo pipefail
export MSYS_NO_PATHCONV=1   # (Git Bash would turn the device's /storage/... paths into Windows ones)
SDK="${ANDROID_HOME:-$LOCALAPPDATA/Android/Sdk}"
ADB="$SDK/platform-tools/adb.exe"
PKG=org.soulbrandt.app
serial="$1"; what="$2"; shift 2
adb() { "$ADB" -s "$serial" "$@"; }
SD=/storage/emulated/0
GAME="$SD/Games/DemonsSouls"
HOME_DIR="$SD/Soulbrandt"   # (the fixed folder name)

case "$what" in
game)
  # Each top entry on its own and without --sync: `push --sync <folder>/.` sat reading nothing on the game's
  # 13,000 files.
  adb shell mkdir -p "$GAME"
  for e in "$1"/*; do adb push "$e" "$GAME/" | tail -1; done
  ;;
inputs)
  src="${1:-$LOCALAPPDATA/Soulbrandt/setup-data/inputs}"   # (the fixed folder name)
  adb shell mkdir -p "$HOME_DIR/inputs"
  adb push --sync "$src/." "$HOME_DIR/inputs/" | tail -1
  ;;
module)
  # adb can't write the app's private folder: stage in /data/local/tmp, copy in as the app (a debuggable build).
  # (files/ exists only once the app has run: a fresh install has none.) Its stamp goes with it, which the app checks
  # (docs/203 s10): setup's des_game.stamp beside the module, else this tree's own (a CMake build of the module).
  stamp="$(dirname "$(cygpath -u "$1")")/des_game.stamp"
  if [ -f "$stamp" ]; then
    value="$(tr -d '\r\n' < "$stamp")"
  else
    value="$(python -I "$(cygpath -m "$(dirname "$0")/../setup/des_setup/module_stamp.py")" | tr -d '\r')"
  fi
  [[ "$value" =~ ^[0-9a-f]{64}$ ]] || { echo "no module stamp (docs/203 s10)" >&2; exit 1; }
  adb push "$1" /data/local/tmp/des_game.so | tail -1
  adb shell run-as "$PKG" sh -c "'mkdir -p files && rm -f files/des_game.so && cp /data/local/tmp/des_game.so files/des_game.so && chmod 0500 files/des_game.so && echo $value > files/des_game.stamp && ls -l files/des_game.so'"
  adb shell rm -f /data/local/tmp/des_game.so
  ;;
index)
  # The pipeline indexes (port/data/pso_index/*.tsv) where a release keeps them, under the app's folder: the start
  # builds their pipelines before play, as on the PC (des_prework.cpp read_index).
  adb shell rm -rf /data/local/tmp/pso_index
  adb push "$1" /data/local/tmp/pso_index | tail -1
  adb shell run-as "$PKG" sh -c "'mkdir -p files/setup/port/data/pso_index && cp /data/local/tmp/pso_index/*.tsv files/setup/port/data/pso_index/ && ls files/setup/port/data/pso_index'"
  adb shell rm -rf /data/local/tmp/pso_index
  ;;
knobs)
  tmp="$(mktemp)"
  {
    echo "# Written by tools/android/spike_push.sh"
    echo "PS3_VFS_ROOT=$GAME"
    echo "PS3_EDAT_PLAIN=$HOME_DIR/inputs"
    echo "DES_ANDROID_ELF=$HOME_DIR/inputs/PS3_GAME/USRDIR/EBOOT.elf"
    for kv in "$@"; do echo "$kv"; done
  } > "$tmp"
  adb shell mkdir -p "$HOME_DIR"
  adb push "$(cygpath -w "$tmp")" "$HOME_DIR/knobs.txt" | tail -1
  rm -f "$tmp"
  adb shell cat "$HOME_DIR/knobs.txt"
  ;;
save)
  # A save folder (the one holding BLUS30443DEMONSS005 and its kin) to the app's saves; the PC's copy is untouched.
  adb shell mkdir -p "$HOME_DIR/savedata"
  adb push "$1/." "$HOME_DIR/savedata/" | tail -1
  ;;
apk)
  adb install -r -g "$1" | tail -1
  adb shell appops set --uid "$PKG" MANAGE_EXTERNAL_STORAGE allow
  ;;
spv)
  # The app reads them in place with the knob PS3_SPV_SEED=$GAME/Android/spv (phone_run.sh SPV= sets it) and copies
  # the ones its device uses into its cache. One tar, unpacked on the device: thousands of small pushes take longer.
  tmp="$(mktemp -d)"
  tar -C "$(cygpath -u "$1")" -cf "$tmp/spv.tar" .
  adb push "$(cygpath -w "$tmp/spv.tar")" /data/local/tmp/spv.tar | tail -1
  rm -rf "$tmp"
  adb shell "mkdir -p '$GAME/Android/spv' && tar -xf /data/local/tmp/spv.tar -C '$GAME/Android/spv'; rm -f /data/local/tmp/spv.tar; ls '$GAME/Android/spv' | wc -l"
  ;;
*)
  echo "usage: spike_push.sh <serial> game|inputs|module|knobs|save|apk|spv ..." >&2; exit 1
  ;;
esac
