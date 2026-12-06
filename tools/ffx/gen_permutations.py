"""Make the *_permutations.h headers AMD's FidelityFX source includes, for its Vulkan backend.

AMD's FSR 3.1 upscaler and frame generation code (MIT, FidelityFX SDK) includes one header per compute pass
and variant (plain, wave64, 16-bit, wave64 + 16-bit), made at build time by a tool that is not in the SDK.
Each header holds a PermutationKey union, an indirection table (key.index -> blob) and, per blob, the SPIR-V
and the bound resources (names, bindings, counts, spaces) that FfxShaderBlob carries.

This script makes them with DXC (-spirv) and spirv-cross (--reflect):
  py -3 -I tools/ffx/gen_permutations.py --kit <FidelityFX SDK>/Kits/FidelityFX --out <dir> [--dxc ..] [--spirv-cross ..]

Vulkan has one binding space per set, so the HLSL registers (t0, u0, b0, s0 overlap) are shifted:
b -> 0.., t -> 1000.., u -> 2000.., s -> 320.. (the Vulkan backend puts its static samplers at 320 + n).
Wave64 variants are the same SPIR-V on Vulkan (the backend asks for the subgroup size), so their headers
alias the plain ones.
"""
import argparse
import concurrent.futures as cf
import hashlib
import json
import os
import subprocess
import sys
import tempfile

SHIFT_B, SHIFT_T, SHIFT_U, SHIFT_S = 0, 1000, 2000, 320

# effect: (shader folder, include folders (relative to the kit), key options (field names = HLSL defines),
#          passes (file stems without .hlsl))
EFFECTS = {
    "fsr3upscaler": (
        "upscalers/fsr3/internal/shaders",
        ["upscalers/fsr3/include/gpu", "api/internal/gpu"],
        ["FFX_FSR3UPSCALER_OPTION_REPROJECT_USE_LANCZOS_TYPE", "FFX_FSR3UPSCALER_OPTION_HDR_COLOR_INPUT",
         "FFX_FSR3UPSCALER_OPTION_LOW_RESOLUTION_MOTION_VECTORS", "FFX_FSR3UPSCALER_OPTION_JITTERED_MOTION_VECTORS",
         "FFX_FSR3UPSCALER_OPTION_INVERTED_DEPTH", "FFX_FSR3UPSCALER_OPTION_APPLY_SHARPENING"],
        ["ffx_fsr3upscaler_autogen_reactive_pass", "ffx_fsr3upscaler_accumulate_pass",
         "ffx_fsr3upscaler_luma_pyramid_pass", "ffx_fsr3upscaler_prepare_reactivity_pass",
         "ffx_fsr3upscaler_prepare_inputs_pass", "ffx_fsr3upscaler_shading_change_pass",
         "ffx_fsr3upscaler_rcas_pass", "ffx_fsr3upscaler_shading_change_pyramid_pass",
         "ffx_fsr3upscaler_luma_instability_pass", "ffx_fsr3upscaler_debug_view_pass"],
    ),
    "frameinterpolation": (
        "framegeneration/fsr3/internal/shaders",
        ["framegeneration/fsr3/include/gpu", "api/internal/gpu"],
        ["FFX_FRAMEINTERPOLATION_OPTION_LOW_RES_MOTION_VECTORS", "FFX_FRAMEINTERPOLATION_OPTION_JITTER_MOTION_VECTORS",
         "FFX_FRAMEINTERPOLATION_OPTION_INVERTED_DEPTH"],
        ["ffx_frameinterpolation_reconstruct_and_dilate_pass", "ffx_frameinterpolation_setup_pass",
         "ffx_frameinterpolation_reconstruct_previous_depth_pass", "ffx_frameinterpolation_game_motion_vector_field_pass",
         "ffx_frameinterpolation_optical_flow_vector_field_pass", "ffx_frameinterpolation_disocclusion_mask_pass",
         "ffx_frameinterpolation_pass", "ffx_frameinterpolation_compute_game_vector_field_inpainting_pyramid_pass",
         "ffx_frameinterpolation_compute_inpainting_pyramid_pass", "ffx_frameinterpolation_inpainting_pass",
         "ffx_frameinterpolation_debug_view_pass"],
    ),
    "opticalflow": (
        "framegeneration/fsr3/internal/shaders",
        ["framegeneration/fsr3/include/gpu", "api/internal/gpu"],
        ["FFX_OPTICALFLOW_OPTION_HDR_COLOR_INPUT"],
        ["ffx_opticalflow_prepare_luma_pass", "ffx_opticalflow_compute_luminance_pyramid_pass",
         "ffx_opticalflow_generate_scd_histogram_pass", "ffx_opticalflow_compute_scd_divergence_pass",
         "ffx_opticalflow_compute_optical_flow_advanced_pass_v5", "ffx_opticalflow_filter_optical_flow_pass_v5",
         "ffx_opticalflow_scale_optical_flow_advanced_pass_v5"],
    ),
}

FIELDS = [  # (FfxShaderBlob group, prefix in the info struct)
    ("cb", "constantBuffer"), ("srvTex", "srvTexture"), ("uavTex", "uavTexture"),
    ("srvBuf", "srvBuffer"), ("uavBuf", "uavBuffer"), ("sampler", "sampler"), ("rt", "rtAccelerationStructure"),
]

INFO_HEADER = """// Made by tools/ffx/gen_permutations.py. Do not edit.
#pragma once
#include <stdint.h>
typedef struct FfxSpvPermutationInfo {
    const uint8_t* blobData; uint32_t blobSize; const char* entryName;
    uint32_t numConstantBuffers, numSRVTextures, numUAVTextures, numSRVBuffers, numUAVBuffers, numSamplers,
             numRTAccelerationStructures;
%s} FfxSpvPermutationInfo;
"""


def compile_one(job):
    dxc, kit, shader_dir, incs, path_stem, defines, half, out = job
    args = [dxc, "-spirv", "-T", "cs_6_2", "-E", "CS", "-fspv-target-env=vulkan1.1", "-O3",
            "-DFFX_GPU=1", "-DFFX_HLSL=1", "-DFFX_HLSL_SM=62", "-DFFX_PREFER_WAVE64=",
            "-fvk-b-shift", str(SHIFT_B), "0", "-fvk-t-shift", str(SHIFT_T), "0",
            "-fvk-u-shift", str(SHIFT_U), "0", "-fvk-s-shift", str(SHIFT_S), "0"]
    if half:
        args += ["-DFFX_HALF=1", "-enable-16bit-types"]
    for d, v in defines:
        args.append("-D%s=%d" % (d, v))
    for i in incs:
        args += ["-I", os.path.join(kit, i)]
    args += [os.path.join(kit, shader_dir, path_stem + ".hlsl"), "-Fo", out]
    r = subprocess.run(args, capture_output=True, text=True)
    if r.returncode != 0:
        raise RuntimeError("dxc failed: %s %s\n%s" % (path_stem, defines, r.stderr[-2000:]))
    with open(out, "rb") as f:
        return f.read()


def reflect(spirv_cross, spv_path):
    r = subprocess.run([spirv_cross, spv_path, "--reflect"], capture_output=True, text=True)
    if r.returncode != 0:
        raise RuntimeError("spirv-cross failed on %s: %s" % (spv_path, r.stderr))
    d = json.loads(r.stdout)
    groups = {k: [] for k, _ in FIELDS}

    def count(res):
        a = res.get("array") or [1]
        n = 1
        for x in a:
            n *= max(int(x), 1)
        return n

    def name(res):
        n = res["name"]
        return n[5:] if n.startswith("type.") else n

    for res in d.get("ubos", []):
        groups["cb"].append(res)
    for res in d.get("separate_images", []):
        if "Buffer" in res.get("type", "") or res["type"].startswith("samplerBuffer"):
            raise RuntimeError("typed buffer SRV not handled: %s" % res)
        groups["srvTex"].append(res)
    for res in d.get("images", []):
        if "Buffer" in res.get("type", "") or res["type"].startswith("imageBuffer"):
            raise RuntimeError("typed buffer UAV not handled: %s" % res)
        groups["uavTex"].append(res)
    for res in d.get("ssbos", []):
        b = res["binding"]
        groups["srvBuf" if SHIFT_T <= b < SHIFT_U else "uavBuf"].append(res)
    for res in d.get("separate_samplers", []):
        groups["sampler"].append(res)
    for res in d.get("acceleration_structures", []):
        groups["rt"].append(res)
    for k in ("textures", "storage_buffers_physical"):  # combined image samplers etc.: not expected
        if d.get(k):
            raise RuntimeError("unexpected %s in %s" % (k, spv_path))
    out = {}
    for k, _ in FIELDS:
        rs = sorted(groups[k], key=lambda r: r["binding"])
        # The ssbo name from spirv-cross is the block type for DXC output; the variable name sits in "name"
        # only when present. Use the variable name.
        out[k] = [(name(r), r["binding"], count(r), r.get("set", 0)) for r in rs]
    return out


def c_bytes(data):
    lines = []
    for i in range(0, len(data), 32):
        lines.append(",".join("0x%02x" % b for b in data[i:i + 32]))
    return ",\n".join(lines)


def emit_variant(f, sym, blobs, table):
    """sym: g_<pass>[_16bit]; blobs: list of (bytes, reflection)."""
    for bi, (data, refl) in enumerate(blobs):
        f.write("alignas(4) static const uint8_t %s_b%d_data[] = {\n%s};\n" % (sym, bi, c_bytes(data)))
        for k, _ in FIELDS:
            rs = refl[k]
            if not rs:
                continue
            f.write("static const char* %s_b%d_%s_names[] = {%s};\n" % (sym, bi, k, ",".join('"%s"' % r[0] for r in rs)))
            for j, part in ((1, "bindings"), (2, "counts"), (3, "spaces")):
                f.write("static const uint32_t %s_b%d_%s_%s[] = {%s};\n" % (sym, bi, k, part, ",".join(str(r[j]) for r in rs)))
    f.write("static const FfxSpvPermutationInfo %s_PermutationInfo[] = {\n" % sym)
    for bi, (data, refl) in enumerate(blobs):
        cnt = ",".join(str(len(refl[k])) for k, _ in FIELDS)
        ptrs = []
        for k, _ in FIELDS:
            if refl[k]:
                ptrs += ["%s_b%d_%s_%s" % (sym, bi, k, p) for p in ("names", "bindings", "counts", "spaces")]
            else:
                ptrs += ["nullptr"] * 4
        f.write("  { %s_b%d_data, %d, \"CS\", %s,\n    %s },\n" % (sym, bi, len(data), cnt, ", ".join(ptrs)))
    f.write("};\n")
    f.write("static const int32_t %s_IndirectionTable[] = {%s};\n" % (sym, ",".join(str(t) for t in table)))


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--kit", required=True, help="the FidelityFX SDK's Kits/FidelityFX folder")
    ap.add_argument("--out", required=True)
    ap.add_argument("--dxc", default="dxc")
    ap.add_argument("--spirv-cross", default="spirv-cross")
    ap.add_argument("--jobs", type=int, default=os.cpu_count() or 4)
    ap.add_argument("--only", default="", help="comma list of effects")
    a = ap.parse_args()
    os.makedirs(a.out, exist_ok=True)

    info_fields = ""
    for _, p in FIELDS:
        info_fields += "    const char** %sNames; const uint32_t* %sBindings; const uint32_t* %sCounts; const uint32_t* %sSpaces;\n" % (p, p, p, p)
    with open(os.path.join(a.out, "ffx_spv_permutation_info.h"), "w", newline="\n") as f:
        f.write(INFO_HEADER % info_fields)

    tmp = tempfile.mkdtemp(prefix="ffxspv_")
    effects = [e for e in EFFECTS if not a.only or e in a.only.split(",")]
    jobs, meta = [], []
    for eff in effects:
        shader_dir, incs, opts, passes = EFFECTS[eff]
        for p in passes:
            for half in (0, 1):
                for idx in range(1 << len(opts)):
                    defines = [(o, (idx >> j) & 1) for j, o in enumerate(opts)]
                    out = os.path.join(tmp, "%s_%d_%d.spv" % (p, half, idx))
                    jobs.append((a.dxc, a.kit, shader_dir, incs, p, defines, half, out))
                    meta.append((eff, p, half, idx, out))
    print("compiling %d permutations with %d jobs" % (len(jobs), a.jobs), flush=True)
    with cf.ThreadPoolExecutor(a.jobs) as ex:
        results = list(ex.map(compile_one, jobs))

    total_unique = 0
    total_bytes = 0
    by_variant = {}
    for (eff, p, half, idx, out), data in zip(meta, results):
        by_variant.setdefault((eff, p, half), []).append((idx, data, out))
    for (eff, p, half), items in by_variant.items():
        opts = EFFECTS[eff][2]
        uniq, table, blobs = {}, [], []
        for idx, data, out in sorted(items):
            h = hashlib.sha256(data).hexdigest()
            if h not in uniq:
                uniq[h] = len(blobs)
                blobs.append((data, reflect(a.spirv_cross, out)))
            table.append(uniq[h])
        total_unique += len(blobs)
        total_bytes += sum(len(b[0]) for b in blobs)
        suffix = "_16bit" if half else ""
        sym = "g_%s%s" % (p, suffix)
        with open(os.path.join(a.out, "%s%s_permutations.h" % (p, suffix)), "w", newline="\n") as f:
            f.write("// Made by tools/ffx/gen_permutations.py from AMD's FidelityFX SDK HLSL (MIT). Do not edit.\n")
            f.write("#pragma once\n#include \"ffx_spv_permutation_info.h\"\n")
            f.write("#ifndef FFX_SPV_KEY_%s\n#define FFX_SPV_KEY_%s\n" % (p, p))
            f.write("typedef union %s_PermutationKey {\n    struct {\n" % p)
            for o in opts:
                f.write("        uint32_t %s : 1;\n" % o)
            f.write("    };\n    uint32_t index;\n} %s_PermutationKey;\n#endif\n" % p)
            emit_variant(f, sym, blobs, table)
        wsym = "g_%s_wave64%s" % (p, suffix)
        with open(os.path.join(a.out, "%s_wave64%s_permutations.h" % (p, suffix)), "w", newline="\n") as f:
            f.write("// Made by tools/ffx/gen_permutations.py. On Vulkan the wave64 variant is the same SPIR-V.\n")
            f.write("#pragma once\n#include \"%s%s_permutations.h\"\n" % (p, suffix))
            f.write("#define %s_IndirectionTable %s_IndirectionTable\n" % (wsym, sym))
            f.write("#define %s_PermutationInfo %s_PermutationInfo\n" % (wsym, sym))
    print("%d passes x 2 variants, %d unique blobs, %.1f MB SPIR-V" % (
        len(by_variant) // 2, total_unique, total_bytes / 1e6))


if __name__ == "__main__":
    sys.exit(main())
