#!/usr/bin/env bash
# Headless Android emulator for the spike: emu.sh create | start | stop
# Env: EMU_GPU (default: try host, then swiftshader_indirect), EMU_PORT (default 5584)
set -u
SDK="${ANDROID_HOME:-$LOCALAPPDATA/Android/Sdk}"
AVD=soulbrandt_x86_64
PORT="${EMU_PORT:-5584}"
SERIAL="emulator-$PORT"
ADB="$SDK/platform-tools/adb.exe"
EMU="$SDK/emulator/emulator.exe"
AVDM="$SDK/cmdline-tools/latest/bin/android.exe"
PIDFILE="$(dirname "$0")/../../work/android/emu.pid"

case "${1:-}" in
create)
  if "$EMU" -list-avds | tr -d '\r' | grep -qx "$AVD"; then echo "$AVD exists"; exit 0; fi
  # The SDK's avdmanager is a wrapper without 'create', so the AVD files are written here
  dir="$HOME/.android/avd/$AVD.avd"
  mkdir -p "$dir"
  winpath=$(cygpath -w "$dir")
  printf 'avd.ini.encoding=UTF-8\r\npath=%s\r\npath.rel=avd/%s.avd\r\ntarget=android-35\r\n' "$winpath" "$AVD" > "$HOME/.android/avd/$AVD.ini"
  printf '%s\r\n' \
    "AvdId=$AVD" "PlayStore.enabled=false" "abi.type=x86_64" "avd.ini.displayname=$AVD" \
    "hw.cpu.arch=x86_64" "hw.cpu.ncore=6" "hw.ramSize=6144" "vm.heapSize=512" \
    "image.sysdir.1=system-images/android-35/google_apis/x86_64/" "tag.id=google_apis" "tag.display=Google APIs" \
    "disk.dataPartition.size=20G" "hw.lcd.width=2400" "hw.lcd.height=1080" "hw.lcd.density=420" \
    "hw.keyboard=yes" "hw.gpu.enabled=yes" "hw.gpu.mode=auto" "hw.gps=no" "hw.sensors.orientation=yes" \
    "hw.initialOrientation=landscape" "showDeviceFrame=no" "skin.dynamic=yes" "fastboot.forceColdBoot=yes" \
    "hw.device.name=pixel_6" "hw.device.manufacturer=Google" > "$dir/config.ini"
  echo "created $AVD"
  ;;
start)
  mkdir -p "$(dirname "$PIDFILE")"
  modes="${EMU_GPU:-host swiftshader_indirect}"
  t0=$(date +%s)
  for mode in $modes; do
    "$EMU" -avd "$AVD" -port "$PORT" -no-window -no-audio -no-boot-anim -no-snapshot-save -no-snapshot-load -gpu "$mode" >"$(dirname "$PIDFILE")/emu-$mode.log" 2>&1 &
    echo $! > "$PIDFILE"
    ok=0
    for i in $(seq 1 120); do
      if "$ADB" -s "$SERIAL" shell getprop sys.boot_completed 2>/dev/null | tr -d '\r' | grep -qx 1; then ok=1; break; fi
      kill -0 "$(cat "$PIDFILE")" 2>/dev/null || break
      timeout 3 "$ADB" -s "$SERIAL" wait-for-device >/dev/null 2>&1
      sleep 2
    done
    if [ $ok = 1 ]; then echo "gpu=$mode boot=$(( $(date +%s) - t0 ))s serial=$SERIAL"; exit 0; fi
    echo "mode $mode failed"; "$ADB" -s "$SERIAL" emu kill >/dev/null 2>&1; sleep 3
  done
  exit 1
  ;;
stop)
  "$ADB" -s "$SERIAL" emu kill
  ;;
*)
  echo "usage: emu.sh create|start|stop"; exit 1
  ;;
esac
