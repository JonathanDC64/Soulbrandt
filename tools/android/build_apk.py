"""Build the Android APK without Gradle (spike).

py -3 -I tools/android/build_apk.py --abi x86_64 --lib <libmain.so> --sdl-src <SDL source folder> --out <apk>
"""
import argparse
import glob
import importlib.util
import os
import shutil
import subprocess
import sys
import zipfile

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__)))).replace("\\", "/")
WIN = os.name == "nt"
EXE = ".exe" if WIN else ""
BAT = ".bat" if WIN else ""
SDK = os.environ.get("ANDROID_HOME") or os.path.join(os.environ.get("LOCALAPPDATA", ""), "Android", "Sdk")
JDK = os.environ.get("JAVA_HOME") or os.path.join(os.environ.get("LOCALAPPDATA", ""), "Android", "jdk-17")
BT = os.path.join(SDK, "build-tools", "35.0.0")
ANDROID_JAR = os.path.join(SDK, "platforms", "android-35", "android.jar")
APP = os.path.join(ROOT, "port", "android")


def module_stamp():
    """The game module's stamp this app runs with (tools/setup/des_setup/module_stamp.py, docs/203 s10): the APK
    carries it in assets/module_stamp, and the app runs only a module whose des_game.stamp is the same."""
    path = os.path.join(ROOT, "tools", "setup", "des_setup", "module_stamp.py")
    spec = importlib.util.spec_from_file_location("module_stamp", path)
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod.for_tree(ROOT)


def run(cmd):
    r = subprocess.run(cmd, capture_output=True, text=True)
    if r.returncode != 0:
        sys.exit("failed: %s\n%s%s" % (" ".join(cmd), r.stdout, r.stderr))
    return r.stdout


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--abi", required=True, choices=["arm64-v8a", "x86_64"])
    ap.add_argument("--lib", required=True)
    ap.add_argument("--sdl-src", required=True)
    ap.add_argument("--out", required=True)
    ap.add_argument("--keystore", default=ROOT + "/work/android/debug.keystore")
    # An FFmpeg install for this ABI (tools/android/ffmpeg.sh's out folder): its four libraries go beside libmain.so,
    # where the runtime opens them for the movies (ffmpeg_runtime.c), and its licence files into the app's assets.
    ap.add_argument("--ffmpeg")
    # Another key: --keystore with the names of the environment variables that hold its passwords (--ks-pass-env,
    # and --key-pass-env, the key's own, which is the keystore's when not given) and the key's alias.
    ap.add_argument("--ks-pass-env")
    ap.add_argument("--key-pass-env")
    ap.add_argument("--key-alias", default="debug")
    a = ap.parse_args()
    ff_libs = []
    if a.ffmpeg:
        ff_libs = [os.path.join(a.ffmpeg, "lib", "lib%s.so" % n) for n in ("avutil", "avcodec", "swresample", "avformat")]
        missing = [p for p in ff_libs if not os.path.isfile(p)]
        if missing:
            sys.exit("not in the FFmpeg folder: " + ", ".join(missing))

    stamp = module_stamp()   # (first: a tree without the module's description stops here, before the build)

    tmp = os.path.join(ROOT, "work", "android", "apk-build")
    shutil.rmtree(tmp, ignore_errors=True)
    classes = os.path.join(tmp, "classes")
    os.makedirs(classes)

    # Java: SDL's glue (read from the SDL source folder) plus ours
    sdl_java = glob.glob(os.path.join(a.sdl_src, "android-project", "app", "src", "main", "java", "org", "libsdl", "app", "*.java"))
    if not sdl_java:
        sys.exit("no SDL java files under " + a.sdl_src)
    srcs = sdl_java + glob.glob(os.path.join(APP, "java", "org", "soulbrandt", "app", "*.java"))
    run([os.path.join(JDK, "bin", "javac" + EXE), "--release", "17", "-nowarn", "-cp", ANDROID_JAR, "-d", classes] + srcs)
    class_files = glob.glob(os.path.join(classes, "**", "*.class"), recursive=True)
    run([os.path.join(BT, "d8" + BAT), "--min-api", "33", "--lib", ANDROID_JAR, "--output", tmp] + class_files)

    # Manifest and resources. The app's shown name (app_name) is PRODUCT_NAME's, written here (docs/130).
    res = os.path.join(tmp, "res")
    shutil.copytree(os.path.join(APP, "res"), res)
    with open(os.path.join(ROOT, "PRODUCT_NAME"), encoding="utf-8") as f:
        name = f.readline().strip()
    label = name.replace("\\", "\\\\").replace("'", "\\'").replace("&", "&amp;").replace("<", "&lt;")
    with open(os.path.join(res, "values", "strings.xml"), "w", encoding="utf-8", newline="\n") as f:
        f.write('<?xml version="1.0" encoding="utf-8"?>\n<resources>\n'
                '    <string name="app_name">%s</string>\n</resources>\n' % label)
    res_zip = os.path.join(tmp, "res.zip")
    run([os.path.join(BT, "aapt2" + EXE), "compile", "--dir", res, "-o", res_zip])
    base = os.path.join(tmp, "base.apk")
    run([os.path.join(BT, "aapt2" + EXE), "link", "-o", base, "-I", ANDROID_JAR,
         "--manifest", os.path.join(APP, "AndroidManifest.xml"), "--min-sdk-version", "33",
         "--target-sdk-version", "35", res_zip])

    # classes.dex and the native library, stored uncompressed
    unaligned = os.path.join(tmp, "unaligned.apk")
    with zipfile.ZipFile(base) as zin, zipfile.ZipFile(unaligned, "w", zipfile.ZIP_DEFLATED) as z:
        for item in zin.infolist():
            z.writestr(item, zin.read(item.filename))
        z.write(os.path.join(tmp, "classes.dex"), "classes.dex", zipfile.ZIP_STORED)
        z.write(a.lib, "lib/%s/libmain.so" % a.abi, zipfile.ZIP_STORED)
        for p in ff_libs:
            z.write(p, "lib/%s/%s" % (a.abi, os.path.basename(p)), zipfile.ZIP_STORED)
        if ff_libs:
            lic = os.path.join(a.ffmpeg, "share", "licenses", "ffmpeg")
            for p in sorted(glob.glob(os.path.join(lic, "*"))):
                z.write(p, "assets/licenses/ffmpeg/" + os.path.basename(p))
        z.writestr("assets/module_stamp", stamp + "\n")

    aligned = os.path.join(tmp, "aligned.apk")
    run([os.path.join(BT, "zipalign" + EXE), "-f", "-P", "16", "4", unaligned, aligned])

    ks_pass = "env:" + a.ks_pass_env if a.ks_pass_env else "pass:android"
    key_pass = "env:" + a.key_pass_env if a.key_pass_env else ks_pass
    if not os.path.isfile(a.keystore):
        os.makedirs(os.path.dirname(a.keystore), exist_ok=True)
        run([os.path.join(JDK, "bin", "keytool" + EXE), "-genkeypair", "-keystore", a.keystore,
             "-storepass", "android", "-keypass", "android", "-alias", "debug", "-keyalg", "RSA",
             "-keysize", "2048", "-validity", "10000", "-dname", "CN=Android Debug"])
    jar = os.path.join(BT, "lib", "apksigner.jar")
    java = os.path.join(JDK, "bin", "java" + EXE)
    os.makedirs(os.path.dirname(os.path.abspath(a.out)), exist_ok=True)
    run([java, "-jar", jar, "sign", "--ks", a.keystore, "--ks-pass", ks_pass,
         "--key-pass", key_pass, "--ks-key-alias", a.key_alias, "--out", a.out, aligned])
    run([java, "-jar", jar, "verify", a.out])
    print("%s  %d bytes" % (a.out, os.path.getsize(a.out)))


main()
