#!/usr/bin/env bash
# The spike on a phone over USB (docs/200 S2-S4), in one go:
#   tools/android/phone_run.sh [KEY=VALUE ...]
# The one phone on USB (USB debugging on) gets the arm64 app and module from work/android, the prepared inputs,
# the game folder and a save when it has none yet, and the knobs given here. Then the app starts, and the script
# waits for the first area (or the app's end, or 4 minutes) and prints what the log and the frame counter say. The
# logs land in work/android/phone-<time>.
# The game folder is PS3_VFS_ROOT and the save SAVE (default: the regression save), both from the environment or
# from the main checkout's tools/des/local.env and work/tmp. SERIAL picks a device other than the one on USB.
# APK picks another build of the app (default work/android/soulbrandt-arm64.apk), MODULE another game module (default
# work/android/mod-arm64-v8a/des_game.so). SPV=<folder> pushes a PC's SPIR-V
# (spv_make.sh) and points the app at it, so its shader pass copies those files instead of compiling them.
set -euo pipefail
export MSYS_NO_PATHCONV=1
cd "$(dirname "$0")/../.."
SDK="${ANDROID_HOME:-$LOCALAPPDATA/Android/Sdk}"
ADB="$SDK/platform-tools/adb.exe"
MAIN="$(cd "$(git rev-parse --git-common-dir)/.." && pwd)"
[ -n "${PS3_VFS_ROOT:-}" ] || { [ -f "$MAIN/tools/des/local.env" ] && . "$MAIN/tools/des/local.env"; } || true
SAVE="${SAVE:-$MAIN/work/tmp/regress/save}"
APK="${APK:-work/android/soulbrandt-arm64.apk}"   # (APK: another build, such as the one with the menus)
MODULE="${MODULE:-work/android/mod-arm64-v8a/des_game.so}"   # (MODULE: another build of the game module)
PKG=org.soulbrandt.app
SD=/storage/emulated/0
HOME_DIR="$SD/Soulbrandt"   # (the fixed folder name)
LOGS="$HOME_DIR/logs"

serial="${SERIAL:-$("$ADB" -d get-serialno 2>/dev/null || true)}"   # (SERIAL: another device, such as the emulator)
if [ -z "$serial" ] || [ "$serial" = unknown ]; then
  # adb names no device when two or more are on USB: list them, so the message says which to pick.
  usb="$("$ADB" devices -l 2>/dev/null | tr -d '\r' | awk 'NR > 1 && $2 == "device" && $1 !~ /^emulator-|:/ {
    m = ""; for (i = 3; i <= NF; i++) if ($i ~ /^model:/) m = substr($i, 7); print "  " $1 (m != "" ? " (" m ")" : "") }')"
  if [ "$(printf '%s\n' "$usb" | grep -c .)" -gt 1 ]; then
    printf 'More than one device on USB; pick one with SERIAL=<serial> or unplug the others:\n%s\n' "$usb" >&2
  else
    echo "No phone on USB: connect it, unlock it and allow USB debugging." >&2
  fi
  exit 1
fi
adb() { "$ADB" -s "$serial" "$@"; }
abis="$(adb shell getprop ro.product.cpu.abilist | tr -d '\r')"   # (an x86-64 emulator lists arm64-v8a when it translates)
case ",$abis," in *,arm64-v8a,*) ;; *) echo "The device runs $abis; this build is arm64-v8a." >&2; exit 1 ;; esac
[ -f "$APK" ] && [ -f "$MODULE" ] || { echo "Build the arm64 app and module first (docs/200)." >&2; exit 1; }
echo "phone $serial ($(adb shell getprop ro.product.model | tr -d '\r'), Android $(adb shell getprop ro.build.version.release | tr -d '\r'))"
# A locked phone pauses the app before the game starts (and the wait below runs out): wake the screen, and stop here
# while the lock screen shows.
adb shell input keyevent KEYCODE_WAKEUP
locked="$(adb shell "dumpsys window | grep -c 'isKeyguardShowing=true'" | tr -d '\r' || true)"
[ "${locked:-0}" = 0 ] || { echo "The phone is locked: unlock it, then run this again." >&2; exit 1; }

push=tools/android/spike_push.sh
adb shell am force-stop "$PKG" || true
bash "$push" "$serial" apk "$(cygpath -w "$APK")"
bash "$push" "$serial" module "$(cygpath -w "$MODULE")" | tail -1
bash "$push" "$serial" inputs
bash "$push" "$serial" index "$(cygpath -w port/data/pso_index)" | tail -1
if ! adb shell test -f "$SD/Games/DemonsSouls/PS3_GAME/PARAM.SFO"; then
  [ -n "${PS3_VFS_ROOT:-}" ] && [ -d "$PS3_VFS_ROOT/PS3_GAME" ] || { echo "No game folder: set PS3_VFS_ROOT." >&2; exit 1; }
  echo "copying the game folder (once; a few minutes)"
  bash "$push" "$serial" game "$(cygpath -w "$PS3_VFS_ROOT")"
fi
if [ -z "$(adb shell ls "$HOME_DIR/savedata" 2>/dev/null | tr -d '\r')" ]; then
  [ -d "$SAVE" ] || { echo "No save at $SAVE: set SAVE." >&2; exit 1; }
  bash "$push" "$serial" save "$(cygpath -w "$SAVE")"
fi
if [ -n "${SPV:-}" ]; then
  echo "the PC's SPIR-V: $(bash "$push" "$serial" spv "$SPV" | tail -1 | tr -d '\r') files on the phone"
  set -- "$@" "PS3_SPV_SEED=$SD/Games/DemonsSouls/Android/spv"
fi
bash "$push" "$serial" knobs "$@" "FRAME_LOG=$LOGS/frames.txt" >/dev/null

adb shell rm -f "$LOGS/des.log" "$LOGS/frames.txt"
since="$(adb shell date "'+%m-%d %H:%M:%S.000'" | tr -d '\r')"   # (the crash buffer keeps older crashes: this run's only)
adb shell am start -n "$(adb shell cmd package resolve-activity --brief "$PKG" | tr -d '\r' | tail -1)" >/dev/null   # (the app's launch screen)
echo "started; waiting for the first area (up to 4 minutes)"
reached=""
for _ in $(seq 1 120); do
  adb shell "sleep 2"
  pid="$(adb shell pidof "$PKG" | tr -d '\r' || true)"
  [ -n "$pid" ] || { echo "the app ended"; break; }
  # (with the menus in the build, the log moves from des.log to des.<pid>.log once the app is up)
  if adb shell "grep -qs 'map/mapstudio/m[0-9_]*[.]msb' $LOGS/des.log $LOGS/des.$pid.log" 2>/dev/null; then
    reached=yes
    # The area is drawing once a frame has 200 draws or more (a loading screen has fewer than 100): up to 2 minutes
    # for that, then 10 seconds of it for the frame counter.
    for _ in $(seq 1 60); do
      draws="$(adb shell tail -1 "$LOGS/frames.txt" 2>/dev/null | awk '{ print $7 + 0 }')"
      [ "${draws:-0}" -ge 200 ] && break
      adb shell "sleep 2"
    done
    adb shell "sleep 10"
    break
  fi
done

out="work/android/phone-$(date +%Y%m%d-%H%M%S)"
mkdir -p "$out"
adb pull "$LOGS/des.log" "$out/" >/dev/null 2>&1 || true
[ -z "${pid:-}" ] || adb pull "$LOGS/des.$pid.log" "$out/" >/dev/null 2>&1 || true
adb pull "$LOGS/frames.txt" "$out/" >/dev/null 2>&1 || true
adb logcat -d -b crash -T "$since" > "$out/crash.txt" 2>/dev/null || true
echo "first area: ${reached:-no}   (logs: $out)"
grep -m1 "game-host\] loaded" "$out/des.log" 2>/dev/null || echo "the module did not load: see $out/des.log"
if [ -s "$out/frames.txt" ]; then
  # Columns: t (ms) dt ... draws (7th). The last 10 seconds: frames per second and draws per frame.
  awk '{ t[NR] = $1; d[NR] = $7 } END {
         n = 0; s = 0; for (i = NR; i > 0 && t[NR] - t[i] <= 10000; i--) { n++; s += d[i] }
         if (n > 1) printf "last 10 s: %.1f fps, %d draws per frame\n", (n - 1) * 1000 / (t[NR] - t[NR - n + 1]), s / n }' \
      "$out/frames.txt"
fi
[ -s "$out/crash.txt" ] && echo "a crash is in $out/crash.txt" || true
