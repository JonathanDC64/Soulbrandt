"""Copy the parts of AMD's FidelityFX SDK we build, apply our small patches, and make the shader headers.

  py -3 -I tools/ffx/prepare.py --kit <FidelityFX SDK>/Kits/FidelityFX --out <build>/ffx [--dxc ..] [--spirv-cross ..]

<out>/src: AMD's files (api, backend/vk, upscalers, framegeneration), patched; <out>/gen: *_permutations.h.
AMD's files are never committed: the SDK is fetched at a pinned tag (v2.4.0) and copied here at build time.
Each patch is an exact text replacement and fails loudly when AMD's text is not found (a new SDK version).
"""
import argparse
import hashlib
import os
import re
import shutil
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))

COPY = ["api", "backend/vk", "upscalers", "framegeneration"]

# (file, old text, new text). Keep them few and small; each says why.
PATCHES = [
    # The driver-side provider class is not in the SDK: ours (never valid) goes right after class ffxProvider.
    ("api/internal/ffx_provider.h",
     "struct InternalContextHeader\n",
     "#include \"ffx_provider_external.h\"\n\nstruct InternalContextHeader\n"),
    # The effects' private contexts hold wchar_t names: 4 bytes outside Windows, so they outgrow the
    # opaque context AMD sizes for Windows (static_assert). The size never crosses the library boundary.
    ("api/internal/ffx_internal_types.h",
     "#define FFX_SDK_DEFAULT_CONTEXT_SIZE (1024 * 128)\n",
     "#define FFX_SDK_DEFAULT_CONTEXT_SIZE (1024 * 128 * (sizeof(wchar_t) / 2))\n"),
    # For device-only memory AMD skips host-visible types; a GPU whose every type is host-visible
    # (one memory for both, e.g. Mesa's CPU driver) then gets none. Keep the first such type as a fallback.
    ("backend/vk/ffx_vk.cpp",
     "    uint32_t bestCandidate = UINT32_MAX;\n",
     "    uint32_t bestCandidate = UINT32_MAX;\n"
     "    uint32_t sharedCandidate = UINT32_MAX;\n"),
    ("backend/vk/ffx_vk.cpp",
     "                continue;\n",
     "            {\n"
     "                if (sharedCandidate == UINT32_MAX)\n"
     "                    sharedCandidate = i;\n"
     "                continue;\n"
     "            }\n"),
    ("backend/vk/ffx_vk.cpp",
     "    }\n\n    return bestCandidate;\n",
     "    }\n\n"
     "    if (bestCandidate == UINT32_MAX && sharedCandidate != UINT32_MAX)\n"
     "    {\n"
     "        bestCandidate = sharedCandidate;\n"
     "        outProperties = memProperties.memoryTypes[sharedCandidate].propertyFlags;\n"
     "    }\n"
     "    return bestCandidate;\n"),
    # Frame interpolation with a separate inpainting mask writes 3 components to the 4-component output
    # (RGBA8 or RGBA16F): Vulkan leaves alpha undefined and the validation layer reports every dispatch.
    # Write all four, alpha 1.
    ("framegeneration/fsr3/include/gpu/frameinterpolation/ffx_frameinterpolation_callbacks_hlsl.h",
     "    RWTexture2D<FfxFloat32x3> rw_output          FFX_DECLARE_UAV(FFX_FRAMEINTERPOLATION_BIND_UAV_OUTPUT);\n",
     "    RWTexture2D<FfxFloat32x4> rw_output          FFX_DECLARE_UAV(FFX_FRAMEINTERPOLATION_BIND_UAV_OUTPUT);\n"),
    ("framegeneration/fsr3/include/gpu/frameinterpolation/ffx_frameinterpolation_callbacks_hlsl.h",
     "        return FfxFloat32x4(rw_output[iPxPos], rw_inpainting_mask[iPxPos]);\n",
     "        return FfxFloat32x4(rw_output[iPxPos].rgb, rw_inpainting_mask[iPxPos]);\n"),
    ("framegeneration/fsr3/include/gpu/frameinterpolation/ffx_frameinterpolation_callbacks_hlsl.h",
     "        rw_output[iPxPos] = val.rgb;\n",
     "        rw_output[iPxPos] = FfxFloat32x4(val.rgb, 1.0f);\n"),
]

# MSVC's 64-bit literal suffix (0xF5A5'CA1Eui64): the same value as ull everywhere.
UI64 = re.compile(rb"([0-9A-Fa-f])ui64\b")

# --trace: every error AMD's code returns prints its file:line (FFX_TRACE_ERR, ffx_portable_compat.h).
TRACE = [
    (re.compile(rb"return\s+(\(?FFX_(?:API_RETURN_)?ERROR_[A-Z0-9_]+\)?)\s*;"), rb"return FFX_TRACE_ERR(\1);"),
    (re.compile(rb"return \(y\);"), rb"return FFX_TRACE_ERR(y);"),
    (re.compile(rb"return FFX_API_RETURN_ERROR_RUNTIME_ERROR\s*$", re.M), rb"return FFX_TRACE_ERR(FFX_API_RETURN_ERROR_RUNTIME_ERROR)"),
    (re.compile(rb"return _rc\s*$", re.M), rb"return FFX_TRACE_ERR(_rc)"),
]


def patch(root):
    for rel, old, new in PATCHES:
        path = os.path.join(root, rel)
        with open(path, "rb") as f:
            text = f.read().decode("utf-8")
        crlf = "\r\n" in text
        t = text.replace("\r\n", "\n")
        if old not in t:
            raise SystemExit("patch: text not found in %s: %r" % (rel, old[:60]))
        t = t.replace(old, new, 1)
        if crlf:
            t = t.replace("\n", "\r\n")
        with open(path, "wb") as f:
            f.write(t.encode("utf-8"))


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--kit", required=True)
    ap.add_argument("--out", required=True)
    ap.add_argument("--dxc", default="dxc")
    ap.add_argument("--spirv-cross", default="spirv-cross")
    ap.add_argument("--gen", default="", help="copy shader headers already made from this folder")
    ap.add_argument("--trace", action="store_true", help="print the file:line of every error AMD's code returns")
    a = ap.parse_args()
    src = os.path.join(a.out, "src")
    if os.path.isdir(src):
        shutil.rmtree(src)
    for d in COPY:
        shutil.copytree(os.path.join(a.kit, d), os.path.join(src, d))
    # Backslash include paths (the swap chain sources) only work on Windows.
    vk = os.path.join(src, "framegeneration/fsr3/vk")
    for name in os.listdir(vk):
        p = os.path.join(vk, name)
        with open(p, "rb") as f:
            b = f.read()
        lines = b.split(b"\n")
        changed = False
        for i, ln in enumerate(lines):
            if ln.lstrip().startswith(b"#include") and b"\\" in ln:
                lines[i] = ln.replace(b"\\", b"/")
                changed = True
        if changed:
            with open(p, "wb") as f:
                f.write(b"\n".join(lines))
    for dirpath, _, names in os.walk(src):
        if is_shader_dir(dirpath):
            continue
        for name in names:
            if name.endswith((".cpp", ".h")):
                p = os.path.join(dirpath, name)
                with open(p, "rb") as f:
                    b = f.read()
                nb = UI64.sub(rb"\1ull", b)
                if a.trace:
                    for rx, rep in TRACE:
                        nb = rx.sub(rep, nb)
                if nb != b:
                    with open(p, "wb") as f:
                        f.write(nb)
    patch(src)
    # The shaders are compiled from the patched copy. The stamp names what the headers were made
    # from (shader sources + generator), so stale or foreign headers are remade or refused.
    gen = os.path.join(a.out, "gen")
    stamp = os.path.join(gen, "ffx_gen.stamp")
    want = shader_hash(src)
    if a.gen:
        if os.path.isdir(gen):
            shutil.rmtree(gen)
        shutil.copytree(a.gen, gen)
        if read_text(stamp) != want:
            raise SystemExit("the shader headers in %s were made from other sources: make them again" % a.gen)
    elif read_text(stamp) != want:
        r = subprocess.run([sys.executable, "-I", os.path.join(HERE, "gen_permutations.py"), "--kit", src,
                            "--out", gen, "--dxc", a.dxc, "--spirv-cross", a.spirv_cross], check=False)
        if r.returncode:
            return r.returncode
        with open(stamp, "w", encoding="ascii") as f:
            f.write(want)
    return 0


def is_shader_dir(path):
    return "gpu" in os.path.normpath(path).split(os.sep)


def shader_hash(src):
    h = hashlib.sha256()
    with open(os.path.join(HERE, "gen_permutations.py"), "rb") as f:
        h.update(f.read())
    for dirpath, dirs, names in os.walk(src):
        dirs.sort()
        if not is_shader_dir(dirpath):
            continue
        for name in sorted(names):
            p = os.path.join(dirpath, name)
            h.update(os.path.relpath(p, src).replace(os.sep, "/").encode())
            with open(p, "rb") as f:
                h.update(f.read().replace(b"\r\n", b"\n"))
    return h.hexdigest()


def read_text(path):
    try:
        with open(path, encoding="ascii") as f:
            return f.read()
    except OSError:
        return ""


if __name__ == "__main__":
    sys.exit(main())
