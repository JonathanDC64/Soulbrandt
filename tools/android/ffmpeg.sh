#!/bin/bash
# FFmpeg for the Android app (docs/200): the movies, and mods' music. The same release, checks and LGPL configure as
# host.yml's FFmpeg builds for Windows and Linux and mac-native.yml's for the Mac (the opts array is theirs,
# unchanged), cross-built with the NDK's clang. --target-os=android names the libraries without a version
# (libavcodec.so), the only names Android unpacks from an APK; 16 KB pages, as build_apk.py's zipalign -P 16.
#
#   tools/android/ffmpeg.sh [arm64-v8a|x86_64]        -> work/android/ffmpeg-<abi>  (include/, lib/*.so, licences)
#
# Then: FFMPEG=work/android/ffmpeg-<abi> tools/android/configure.sh rt <abi>, and build_apk.py --ffmpeg <that folder>.
# Needs make, curl and a host C compiler (gcc or cc) on PATH; FFmpeg's configure asks for one, though this
# configuration builds nothing for the host. On Windows run it from MSYS2's bash with its make and the mingw64 gcc
# on PATH: Git Bash has no make, and the NDK's make.exe does not read /c/... paths.
#
# Environment:
#   ANDROID_NDK_HOME   the NDK (default: the newest under the SDK's ndk/, as configure.sh)
#   ANDROID_HOME       the SDK (default: %LOCALAPPDATA%/Android/Sdk)
#   HOST_CC            the host compiler (default: configure's own choice)
set -euo pipefail

abi=${1:-arm64-v8a}
case "$abi" in
arm64-v8a) arch=aarch64; triple=aarch64-linux-android; extra=() ;;
x86_64)    arch=x86_64;  triple=x86_64-linux-android;  extra=(--disable-x86asm) ;;   # (the emulator only)
*) echo "usage: ffmpeg.sh [arm64-v8a|x86_64]" >&2; exit 2 ;;
esac
API=33   # (configure.sh's ANDROID_PLATFORM)
VER=8.1.3
SIZE=11732036
SHA=7138d28c96d9d3e3af4ee3d8cad72741f8ffb40da90c1112235dea3ecd3178a3

root=$(cd "$(dirname "$0")/../.." && pwd)
unix() { if command -v cygpath >/dev/null; then cygpath -u "$1"; else printf '%s\n' "$1"; fi; }
sdk=$(unix "${ANDROID_HOME:-${LOCALAPPDATA:-}/Android/Sdk}")
ndk=${ANDROID_NDK_HOME:-}
if [ -z "$ndk" ]; then ndk=$(ls -d "$sdk"/ndk/* 2>/dev/null | sort -V | tail -1 || true); fi
ndk=$(unix "$ndk")
[ -f "$ndk/build/cmake/android.toolchain.cmake" ] || { echo "ffmpeg.sh: no NDK (set ANDROID_NDK_HOME)" >&2; exit 1; }
tc=$(ls -d "$ndk"/toolchains/llvm/prebuilt/*/ | head -1); tc=${tc%/}
bin=$tc/bin
x=; [ -f "$bin/clang.exe" ] && x=.exe
command -v make >/dev/null || { echo "ffmpeg.sh: no make on PATH (on Windows: MSYS2's bash, pacman -S make)" >&2; exit 1; }

work=$root/work/android/ffmpeg
out=$root/work/android/ffmpeg-$abi
mkdir -p "$work"
cd "$work"
tar=ffmpeg-$VER.tar.xz
if [ ! -f "$tar" ]; then
    curl -fsSL --retry 5 --retry-all-errors -o "$tar.part" "https://ffmpeg.org/releases/ffmpeg-$VER.tar.xz"
    mv "$tar.part" "$tar"
fi
[ "$(wc -c < "$tar" | tr -d ' ')" = "$SIZE" ] || { echo "ffmpeg.sh: $tar has the wrong size" >&2; exit 1; }
echo "$SHA  $tar" | sha256sum -c - >/dev/null || { echo "ffmpeg.sh: $tar has the wrong SHA-256" >&2; exit 1; }
[ -d "ffmpeg-$VER" ] || tar xf "$tar"

rm -rf "build-$abi"
mkdir -p "build-$abi/tmp"
cd "build-$abi"
export TMPDIR="$PWD/tmp"   # (configure's test files; Windows shells may hand down a TMP with backslashes)
opts=(--enable-shared --disable-static --disable-programs --disable-doc --disable-autodetect
      --disable-network --disable-everything --disable-avdevice --disable-avfilter --disable-swscale
      --enable-decoder=mpeg2video,vp8,vp9,opus,vorbis,flac,pcm_s16le,pcm_s24le,pcm_f32le
      --enable-parser=mpegvideo,vp8,vp9,opus,vorbis,flac
      --enable-demuxer=matroska,ogg,flac,wav --enable-protocol=file)
cross=(--enable-cross-compile --target-os=android "--arch=$arch" "${extra[@]}"
       "--cc=$bin/clang$x" "--cxx=$bin/clang++$x" "--ar=$bin/llvm-ar$x" "--nm=$bin/llvm-nm$x"
       "--ranlib=$bin/llvm-ranlib$x" "--strip=$bin/llvm-strip$x" "--sysroot=$tc/sysroot"
       "--extra-cflags=--target=$triple$API -fPIC"
       "--extra-ldflags=--target=$triple$API -Wl,-z,max-page-size=16384")
[ -n "${HOST_CC:-}" ] && cross+=("--host-cc=$HOST_CC")
"../ffmpeg-$VER/configure" --prefix="$out" "${opts[@]}" "${cross[@]}" > configure.txt 2>&1 \
    || { tail -20 configure.txt; tail -20 ffbuild/config.log; exit 1; }
grep -qx 'License: LGPL version 2.1 or later' configure.txt \
    || { echo "ffmpeg.sh: FFmpeg is not configured as LGPL 2.1 or later" >&2; exit 1; }
make -s -j"$(nproc)" > make.txt 2>&1 || { grep -iE "error" make.txt | head -20; exit 1; }
rm -rf "$out"
make -s install > install.txt 2>&1 || { tail -20 install.txt; exit 1; }
lic=$out/share/licenses/ffmpeg
mkdir -p "$lic"
cp "../ffmpeg-$VER/COPYING.LGPLv2.1" "../ffmpeg-$VER/LICENSE.md" "../ffmpeg-$VER/CREDITS" "$lic/"
{
    echo "FFmpeg $VER, unchanged: libavcodec, libavformat, libswresample and libavutil, LGPL 2.1 or later."
    echo "Source: https://ffmpeg.org/releases/ffmpeg-$VER.tar.xz (SHA-256 $SHA)."
    echo "Configured with: ./configure ${opts[*]} --enable-cross-compile --target-os=android --arch=$arch (the NDK's clang, API $API)"
    echo "You may replace these libraries with your own build of the same major versions."
} > "$lic/README.txt"

# Each library must be named without a version and ask for the others so (the APK holds only lib*.so).
for l in avutil swresample avcodec avformat; do
    f=$out/lib/lib$l.so
    [ -f "$f" ] && [ ! -L "$f" ] || { echo "ffmpeg.sh: no lib$l.so file in $out/lib" >&2; exit 1; }
    names=$("$bin/llvm-readelf$x" -d "$f" | sed -nE 's/.*(SONAME|NEEDED).*\[(.*)\].*/\2/p' | tr '\n' ' ')
    echo "lib$l.so: $names"
    case " $names" in *.so.[0-9]*) echo "ffmpeg.sh: lib$l.so names a versioned library" >&2; exit 1 ;; esac
done
echo "ffmpeg.sh: done, $out"
