#!/bin/bash
# Configures an Android build (docs/200): the runtime, the host (libmain.so) or the game module (des_game.so).
#
#   tools/android/configure.sh rt|host|module <abi>      abi: arm64-v8a, or x86_64 for the emulator only
#
# Build dirs: work/android/rt-<abi>, host-<abi>, mod-<abi>; with UI=1 the host's is host-ui-<abi> (the menus, port/ui);
# DEV=1 adds -dev (host-ui-dev-<abi>): a developer host (DES_DEV=ON: the dev cheats test routes use, DES_WARP and
# DES_KILLALL, docs/55), for test runs only and never shared. Then:
#   ninja -C work/android/rt-<abi> ps3recomp_runtime      (only that target: the rest are PC tests)
#   ninja -C work/android/host-<abi>                      -> libmain.so (strip --strip-debug before the APK)
#   ninja -C work/android/mod-<abi> -j5 des_game          -> des_game.so
# The host needs the runtime built first. The module needs the lift as the PC build has it: RECOMP_DIR below, with
# the SPU, libsre and gen folders where the PC build reads them (ps3recomp/work_spu, work/libsre, port/gen).
#
# Environment:
#   ANDROID_NDK_HOME   the NDK (default: the newest under the SDK's ndk/)
#   ANDROID_HOME       the SDK (default: %LOCALAPPDATA%/Android/Sdk)
#   DES_LIFT           the lift's recomp folder (default: work/recomp, else setup's setup-data/work/recomp)
#   FFMPEG             rt only: an FFmpeg install for this ABI (tools/android/ffmpeg.sh's out folder). The runtime then
#                      plays the movies through it, loaded at run time; build_apk.py --ffmpeg packs its libraries.
#   EXTRA_CMAKE_ARGS   host only: more cmake arguments, split at spaces (CI hands it the UI sources' folders)
set -euo pipefail

what=${1:-}
abi=${2:-}
case "$what" in rt|host|module) ;; *) echo "usage: configure.sh rt|host|module arm64-v8a|x86_64" >&2; exit 2;; esac
case "$abi" in arm64-v8a|x86_64) ;; *) echo "configure.sh: abi is arm64-v8a or x86_64" >&2; exit 2;; esac

root=$(cd "$(dirname "$0")/../.." && pwd)
cd "$root"

sdk=${ANDROID_HOME:-${LOCALAPPDATA:-}/Android/Sdk}
ndk=${ANDROID_NDK_HOME:-}
if [ -z "$ndk" ]; then
    ndk=$(ls -d "$sdk"/ndk/* 2>/dev/null | sort -V | tail -1 || true)
fi
[ -f "$ndk/build/cmake/android.toolchain.cmake" ] || { echo "configure.sh: no NDK (set ANDROID_NDK_HOME)" >&2; exit 1; }

lift=${DES_LIFT:-}
if [ -z "$lift" ]; then
    if [ -d work/recomp ]; then lift="$root/work/recomp"
    else lift="${LOCALAPPDATA:-}/Soulbrandt/setup-data/work/recomp"; fi   # (the fixed folder name)
fi

common=(-G Ninja -DCMAKE_BUILD_TYPE=Release
        "-DCMAKE_TOOLCHAIN_FILE=$ndk/build/cmake/android.toolchain.cmake"
        "-DANDROID_ABI=$abi" -DANDROID_PLATFORM=android-33 -DANDROID_STL=c++_static)
ui=OFF; hostdir="host-$abi"
if [ "${UI:-0}" = 1 ]; then ui=ON; hostdir="host-ui-$abi"; fi
dev=OFF
if [ "${DEV:-0}" = 1 ]; then dev=ON; hostdir="${hostdir%-"$abi"}-dev-$abi"; fi
port_common=(-DDES_SPLIT=ON -DDES_SPLIT_FREESTANDING=ON -DDES_VKD3D=OFF "-DDES_UI=$ui" "-DDES_DEV=$dev")

case "$what" in
rt)
    ff=(-DPS3RECOMP_FFMPEG_RUNTIME=OFF)
    if [ -n "${FFMPEG:-}" ]; then
        [ -f "$FFMPEG/include/libavcodec/avcodec.h" ] || { echo "configure.sh: no FFmpeg headers in $FFMPEG/include" >&2; exit 1; }
        ff=(-DPS3RECOMP_FFMPEG_RUNTIME=ON "-DPS3RECOMP_FFMPEG_INCLUDE_DIR=$(cd "$FFMPEG/include" && pwd)")
    fi
    cmake -S ps3recomp -B "work/android/rt-$abi" "${common[@]}" -DPS3RECOMP_BUILD_TESTS=OFF \
          -DPS3RECOMP_RSX_HAL=ON -DPS3RECOMP_GAME_SPLIT=ON -DPS3RECOMP_NO_DECRYPT=ON "${ff[@]}"
    ;;
host)
    [ -d "$lift" ] || { echo "configure.sh: no lift at $lift (set DES_LIFT)" >&2; exit 1; }
    cmake -S port -B "work/android/$hostdir" "${common[@]}" "${port_common[@]}" -DDES_HOST_ONLY=ON \
          -DDES_REQUIRE_PIN=OFF "-DRECOMP_DIR=$lift" \
          "-DPS3RECOMP_SPLIT_LIB=$root/work/android/rt-$abi/libps3recomp_runtime.a" ${EXTRA_CMAKE_ARGS:-}
    ;;
module)
    [ -d "$lift" ] || { echo "configure.sh: no lift at $lift (set DES_LIFT)" >&2; exit 1; }
    # (The module links no runtime: an empty archive stands in for the one the configure step asks for.)
    mkdir -p work/android/split-stub
    [ -f work/android/split-stub/libps3recomp_runtime.a ] || : > work/android/split-stub/libps3recomp_runtime.a
    cmake -S port -B "work/android/mod-$abi" "${common[@]}" "${port_common[@]}" -DDES_HOST_ONLY=OFF \
          "-DRECOMP_DIR=$lift" "-DPS3RECOMP_SPLIT_LIB=$root/work/android/split-stub/libps3recomp_runtime.a"
    ;;
esac
