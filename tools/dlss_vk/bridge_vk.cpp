/*
 * bridge_vk.cpp: the Vulkan DLSS bridge (des_dlss_vk.h). This source is ours (MIT). A built bridge also contains
 * NVIDIA's NGX library, under NVIDIA's licence, so it is built where the SDK is at hand and never shipped.
 * The one file that includes NVIDIA's NGX headers; they and the library are read from the SDK folder at build
 * time (CMakeLists.txt, DLSS_SDK), nothing of NVIDIA's is in the repository.
 *
 * Spike (docs/197 section 5, step 6). No C++ library use beyond the NGX headers' own (the shipped bridge may go
 * back to plain C, as the D3D12 one is, by setting DLSS-G's parameters by hand).
 */
#include <string.h>
#include <wchar.h>

#ifdef _WIN32
#define DES_DLSS_VK_EXPORT __declspec(dllexport)
#else
#define DES_DLSS_VK_EXPORT __attribute__((visibility("default")))
#endif
#define EXPORT extern "C" DES_DLSS_VK_EXPORT

#include "des_dlss_vk.h"

#include <vulkan/vulkan.h>
#include "nvsdk_ngx_vk.h"
#include "nvsdk_ngx_helpers_vk.h"
#include "nvsdk_ngx_helpers_dlssg_vk.h"

/* The same project id as the D3D12 bridge: ours alone. */
#define BRIDGE_PROJECT_ID "836a4d61-640b-4675-9564-f18bf09a241d"
#define BRIDGE_VERSION    "0.2.2"

static int                  g_up;
static VkDevice             g_dev;
static NVSDK_NGX_Handle*    g_sr;
static NVSDK_NGX_Parameter* g_sr_params;
static NVSDK_NGX_Handle*    g_fg;
static NVSDK_NGX_Parameter* g_fg_params;
static char                 g_why[160];
static unsigned             g_avail;

static void why(const char* what, unsigned code)
{
    static const char hex[] = "0123456789ABCDEF";
    size_t n = 0;
    while (what[n] && n < sizeof g_why - 20) { g_why[n] = what[n]; n++; }
    const char* tail = " (NGX 0x";
    for (unsigned i = 0; tail[i]; i++) g_why[n++] = tail[i];
    for (int s = 28; s >= 0; s -= 4) g_why[n++] = hex[(code >> s) & 15];
    g_why[n++] = ')';
    g_why[n] = 0;
}

static void why_only(const char* what)
{
    size_t n = 0;
    while (what[n] && n < sizeof g_why - 1) { g_why[n] = what[n]; n++; }
    g_why[n] = 0;
}

EXPORT int des_dlss_vk_api(void) { return DES_DLSS_VK_API; }
EXPORT const char* des_dlss_vk_why(void) { return g_why; }

static NVSDK_NGX_FeatureCommonInfo g_info;
static const wchar_t*              g_paths[1];

static void discovery(NVSDK_NGX_FeatureDiscoveryInfo* di, NVSDK_NGX_Feature f)
{
    memset(di, 0, sizeof *di);
    di->SDKVersion = NVSDK_NGX_Version_API;
    di->FeatureID = f;
    di->Identifier.IdentifierType = NVSDK_NGX_Application_Identifier_Type_Project_Id;
    di->Identifier.v.ProjectDesc.ProjectId = BRIDGE_PROJECT_ID;
    di->Identifier.v.ProjectDesc.EngineType = NVSDK_NGX_ENGINE_TYPE_CUSTOM;
    di->Identifier.v.ProjectDesc.EngineVersion = BRIDGE_VERSION;
    di->ApplicationDataPath = L".";
    di->FeatureInfo = &g_info;
}

/* Extension names gathered over the features asked, without repeats; kept for the bridge's life. */
static char g_names[64][VK_MAX_EXTENSION_NAME_SIZE];
static int  g_count;

static int add_names(const VkExtensionProperties* p, uint32_t n, const char** names, int cap, int have)
{
    for (uint32_t i = 0; i < n; i++) {
        int dup = 0;
        for (int j = 0; j < have; j++)
            if (!strcmp(names[j], p[i].extensionName)) dup = 1;
        if (dup) continue;
        if (have >= cap || g_count >= 64) return -1;
        strncpy(g_names[g_count], p[i].extensionName, VK_MAX_EXTENSION_NAME_SIZE - 1);
        names[have++] = g_names[g_count++];
    }
    return have;
}

static const NVSDK_NGX_Feature k_features[2] = {NVSDK_NGX_Feature_SuperSampling, NVSDK_NGX_Feature_FrameGeneration};

EXPORT int des_dlss_vk_instance_extensions(unsigned features, const char** names, int cap)
{
    int have = 0;
    for (int b = 0; b < 2; b++) {
        if (!(features & (1u << b))) continue;
        NVSDK_NGX_FeatureDiscoveryInfo di;
        discovery(&di, k_features[b]);
        uint32_t n = 0;
        VkExtensionProperties* p = 0;
        NVSDK_NGX_Result r = NVSDK_NGX_VULKAN_GetFeatureInstanceExtensionRequirements(&di, &n, &p);
        if (NVSDK_NGX_FAILED(r)) { why("NGX has no instance extension list", (unsigned)r); return -1; }
        have = add_names(p, n, names, cap, have);
        if (have < 0) { why_only("too many extensions"); return -1; }
    }
    return have;
}

EXPORT int des_dlss_vk_device_extensions(void* instance, void* pd, unsigned features, const char** names, int cap)
{
    int have = 0;
    for (int b = 0; b < 2; b++) {
        if (!(features & (1u << b))) continue;
        NVSDK_NGX_FeatureDiscoveryInfo di;
        discovery(&di, k_features[b]);
        uint32_t n = 0;
        VkExtensionProperties* p = 0;
        NVSDK_NGX_Result r =
            NVSDK_NGX_VULKAN_GetFeatureDeviceExtensionRequirements((VkInstance)instance, (VkPhysicalDevice)pd, &di, &n, &p);
        if (NVSDK_NGX_FAILED(r)) { why("NGX has no device extension list", (unsigned)r); return -1; }
        have = add_names(p, n, names, cap, have);
        if (have < 0) { why_only("too many extensions"); return -1; }
    }
    return have;
}

EXPORT unsigned des_dlss_vk_init(void* instance, void* pd, void* device, void* gipa, void* gdpa, const wchar_t* ngx_dir,
                                 const wchar_t* data_dir)
{
    if (g_up) return g_avail;
    g_paths[0] = ngx_dir;
    memset(&g_info, 0, sizeof g_info);
    g_info.PathListInfo.Path = g_paths;
    g_info.PathListInfo.Length = 1;
    NVSDK_NGX_Result r = NVSDK_NGX_VULKAN_Init_with_ProjectID(
        BRIDGE_PROJECT_ID, NVSDK_NGX_ENGINE_TYPE_CUSTOM, BRIDGE_VERSION, data_dir ? data_dir : ngx_dir,
        (VkInstance)instance, (VkPhysicalDevice)pd, (VkDevice)device, (PFN_vkGetInstanceProcAddr)gipa,
        (PFN_vkGetDeviceProcAddr)gdpa, &g_info, NVSDK_NGX_Version_API);
    if (NVSDK_NGX_FAILED(r)) { why("NGX did not start", (unsigned)r); return 0; }
    NVSDK_NGX_Parameter* caps = 0;
    r = NVSDK_NGX_VULKAN_GetCapabilityParameters(&caps);
    if (NVSDK_NGX_FAILED(r) || !caps) {
        why("NGX has no capability list", (unsigned)r);
        NVSDK_NGX_VULKAN_Shutdown1((VkDevice)device);
        return 0;
    }
    int sr = 0, sr_need = 0, sr_init = 0, fg = 0, fg_need = 0, fg_init = 0;
    NVSDK_NGX_Parameter_GetI(caps, NVSDK_NGX_Parameter_SuperSampling_Available, &sr);
    NVSDK_NGX_Parameter_GetI(caps, NVSDK_NGX_Parameter_SuperSampling_NeedsUpdatedDriver, &sr_need);
    NVSDK_NGX_Parameter_GetI(caps, NVSDK_NGX_Parameter_SuperSampling_FeatureInitResult, &sr_init);
    NVSDK_NGX_Parameter_GetI(caps, NVSDK_NGX_Parameter_FrameGeneration_Available, &fg);
    NVSDK_NGX_Parameter_GetI(caps, NVSDK_NGX_Parameter_FrameGeneration_NeedsUpdatedDriver, &fg_need);
    NVSDK_NGX_Parameter_GetI(caps, NVSDK_NGX_Parameter_FrameGeneration_FeatureInitResult, &fg_init);
    NVSDK_NGX_VULKAN_DestroyParameters(caps);
    g_avail = (sr && !sr_need ? DES_DLSS_VK_SR : 0u) | (fg && !fg_need ? DES_DLSS_VK_FG : 0u);
    if (!g_avail) {
        why(sr_need || fg_need ? "the graphics driver is too old for DLSS" : "DLSS is not available",
            (unsigned)(sr_init ? sr_init : fg_init));
        NVSDK_NGX_VULKAN_Shutdown1((VkDevice)device);
        return 0;
    }
    if (!(g_avail & DES_DLSS_VK_FG)) why("DLSS frame generation is not available", (unsigned)fg_init);
    g_up = 1;
    g_dev = (VkDevice)device;
    return g_avail;
}

static NVSDK_NGX_PerfQuality_Value quality_of(unsigned pct)
{
    static const struct { unsigned pct; NVSDK_NGX_PerfQuality_Value q; } t[] = {
        {100, NVSDK_NGX_PerfQuality_Value_DLAA},
        {67, NVSDK_NGX_PerfQuality_Value_MaxQuality},
        {58, NVSDK_NGX_PerfQuality_Value_Balanced},
        {50, NVSDK_NGX_PerfQuality_Value_MaxPerf},
        {33, NVSDK_NGX_PerfQuality_Value_UltraPerformance},
    };
    unsigned best = 0, bd = ~0u;
    for (unsigned i = 0; i < sizeof t / sizeof t[0]; i++) {
        const unsigned d = pct > t[i].pct ? pct - t[i].pct : t[i].pct - pct;
        if (d < bd) { bd = d; best = i; }
    }
    return t[best].q;
}

EXPORT int des_dlss_vk_create(void* cmd, unsigned w, unsigned h, unsigned out_w, unsigned out_h, unsigned pct,
                              unsigned flags)
{
    if (!(g_avail & DES_DLSS_VK_SR)) { why_only("DLSS is not started"); return 0; }
    if (g_sr) { why_only("a DLSS feature is already there"); return 0; }
    NVSDK_NGX_Result r = NVSDK_NGX_VULKAN_AllocateParameters(&g_sr_params);
    if (NVSDK_NGX_FAILED(r) || !g_sr_params) { why("NGX has no parameter list", (unsigned)r); g_sr_params = 0; return 0; }
    NVSDK_NGX_DLSS_Create_Params cp;
    memset(&cp, 0, sizeof cp);
    cp.Feature.InWidth = w;
    cp.Feature.InHeight = h;
    cp.Feature.InTargetWidth = out_w;
    cp.Feature.InTargetHeight = out_h;
    cp.Feature.InPerfQualityValue = (w == out_w && h == out_h) ? NVSDK_NGX_PerfQuality_Value_DLAA : quality_of(pct);
    int f = NVSDK_NGX_DLSS_Feature_Flags_MVLowRes;
    if (flags & DES_DLSS_VK_HDR) f |= NVSDK_NGX_DLSS_Feature_Flags_IsHDR;
    if (flags & DES_DLSS_VK_AUTO_EXPOSURE) f |= NVSDK_NGX_DLSS_Feature_Flags_AutoExposure;
    if (flags & DES_DLSS_VK_DEPTH_INVERTED) f |= NVSDK_NGX_DLSS_Feature_Flags_DepthInverted;
    if (flags & DES_DLSS_VK_MV_JITTERED) f |= NVSDK_NGX_DLSS_Feature_Flags_MVJittered;
    cp.InFeatureCreateFlags = f;
    const unsigned preset = (flags & DES_DLSS_VK_PRESET_MASK) >> DES_DLSS_VK_PRESET_SHIFT;
    if (preset) {
        NVSDK_NGX_Parameter_SetUI(g_sr_params, NVSDK_NGX_Parameter_DLSS_Hint_Render_Preset_DLAA, preset);
        NVSDK_NGX_Parameter_SetUI(g_sr_params, NVSDK_NGX_Parameter_DLSS_Hint_Render_Preset_Quality, preset);
        NVSDK_NGX_Parameter_SetUI(g_sr_params, NVSDK_NGX_Parameter_DLSS_Hint_Render_Preset_Balanced, preset);
        NVSDK_NGX_Parameter_SetUI(g_sr_params, NVSDK_NGX_Parameter_DLSS_Hint_Render_Preset_Performance, preset);
        NVSDK_NGX_Parameter_SetUI(g_sr_params, NVSDK_NGX_Parameter_DLSS_Hint_Render_Preset_UltraPerformance, preset);
    }
    r = NGX_VULKAN_CREATE_DLSS_EXT1(g_dev, (VkCommandBuffer)cmd, 1, 1, &g_sr, g_sr_params, &cp);
    if (NVSDK_NGX_FAILED(r) || !g_sr) {
        why("the DLSS feature could not be made", (unsigned)r);
        g_sr = 0;
        NVSDK_NGX_VULKAN_DestroyParameters(g_sr_params);
        g_sr_params = 0;
        return 0;
    }
    return 1;
}

static NVSDK_NGX_Resource_VK res(const DesVkImage& i, bool rw)
{
    VkImageSubresourceRange sr = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    return NVSDK_NGX_Create_ImageView_Resource_VK((VkImageView)(uintptr_t)i.view, (VkImage)(uintptr_t)i.image, sr,
                                                  (VkFormat)i.format, i.w, i.h, rw);
}

EXPORT int des_dlss_vk_eval(const DesDlssVkEval* e)
{
    if (!g_sr) { why_only("no DLSS feature"); return 0; }
    if (e->size < sizeof(DesDlssVkEval)) { why_only("DesDlssVkEval is the wrong size"); return 0; }
    NVSDK_NGX_Resource_VK color = res(e->color, false), depth = res(e->depth, false), mv = res(e->motion, false),
                          out = res(e->out, true);
    NVSDK_NGX_VK_DLSS_Eval_Params ep;
    memset(&ep, 0, sizeof ep);
    ep.Feature.pInColor = &color;
    ep.Feature.pInOutput = &out;
    ep.pInDepth = &depth;
    ep.pInMotionVectors = &mv;
    ep.InJitterOffsetX = e->jit_x;
    ep.InJitterOffsetY = e->jit_y;
    ep.InRenderSubrectDimensions.Width = e->w;
    ep.InRenderSubrectDimensions.Height = e->h;
    ep.InReset = e->reset ? 1 : 0;
    ep.InMVScaleX = e->mv_x;
    ep.InMVScaleY = e->mv_y;
    ep.InPreExposure = 1.0f;
    ep.InExposureScale = 1.0f;
    ep.InFrameTimeDeltaInMsec = e->frame_ms;
    const NVSDK_NGX_Result r = NGX_VULKAN_EVALUATE_DLSS_EXT((VkCommandBuffer)e->cmd, g_sr, g_sr_params, &ep);
    if (NVSDK_NGX_FAILED(r)) { why("DLSS did not run", (unsigned)r); return 0; }
    return 1;
}

EXPORT void des_dlss_vk_release(void)
{
    if (g_sr) NVSDK_NGX_VULKAN_ReleaseFeature(g_sr);
    g_sr = 0;
    if (g_sr_params) NVSDK_NGX_VULKAN_DestroyParameters(g_sr_params);
    g_sr_params = 0;
}

EXPORT int des_dlssg_vk_create(void* cmd, unsigned w, unsigned h, unsigned backbuffer_format)
{
    if (!(g_avail & DES_DLSS_VK_FG)) { why_only("DLSS frame generation is not started"); return 0; }
    if (g_fg) { why_only("a frame generation feature is already there"); return 0; }
    NVSDK_NGX_Result r = NVSDK_NGX_VULKAN_AllocateParameters(&g_fg_params);
    if (NVSDK_NGX_FAILED(r) || !g_fg_params) { why("NGX has no parameter list", (unsigned)r); g_fg_params = 0; return 0; }
    NVSDK_NGX_DLSSG_Create_Params cp;
    memset(&cp, 0, sizeof cp);
    cp.Width = w;
    cp.Height = h;
    cp.NativeBackbufferFormat = backbuffer_format;
    cp.RenderWidth = w;
    cp.RenderHeight = h;
    r = NGX_VK_CREATE_DLSSG((VkCommandBuffer)cmd, 1, 1, &g_fg, g_fg_params, &cp);
    if (NVSDK_NGX_FAILED(r) || !g_fg) {
        why("the frame generation feature could not be made", (unsigned)r);
        g_fg = 0;
        NVSDK_NGX_VULKAN_DestroyParameters(g_fg_params);
        g_fg_params = 0;
        return 0;
    }
    return 1;
}

static void mat(float dst[4][4], const float* src) { memcpy(dst, src, sizeof(float) * 16); }

EXPORT int des_dlssg_vk_eval(const DesDlssgVkEval* e)
{
    if (!g_fg) { why_only("no frame generation feature"); return 0; }
    if (e->size < sizeof(DesDlssgVkEval)) { why_only("DesDlssgVkEval is the wrong size"); return 0; }
    NVSDK_NGX_Resource_VK bb = res(e->backbuffer, false), depth = res(e->depth, false), mv = res(e->motion, false),
                          out = res(e->out, true);
    NVSDK_NGX_VK_DLSSG_Eval_Params ep;
    memset(&ep, 0, sizeof ep);
    ep.pBackbuffer = &bb;
    ep.pDepth = &depth;
    ep.pMVecs = &mv;
    ep.pOutputInterpFrame = &out;
    NVSDK_NGX_DLSSG_Opt_Eval_Params op{};   /* NVIDIA's defaults (the rest zero), then ours */
    op.multiFrameCount = 1;
    op.multiFrameIndex = 1;
    mat(op.cameraViewToClip, e->view_to_clip);
    mat(op.clipToCameraView, e->clip_to_view);
    mat(op.clipToPrevClip, e->clip_to_prev_clip);
    mat(op.prevClipToClip, e->prev_clip_to_clip);
    static const float ident[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
    mat(op.clipToLensClip, ident);
    op.jitterOffset[0] = e->jit_x;
    op.jitterOffset[1] = e->jit_y;
    op.mvecScale[0] = e->mv_x;
    op.mvecScale[1] = e->mv_y;
    op.cameraPinholeOffset[0] = op.cameraPinholeOffset[1] = 0.0f;
    const float pos[3] = {0, 0, 0}, up[3] = {0, 1, 0}, right[3] = {1, 0, 0}, fwd[3] = {0, 0, 1};
    memcpy(op.cameraPos, pos, sizeof pos);
    memcpy(op.cameraUp, up, sizeof up);
    memcpy(op.cameraRight, right, sizeof right);
    memcpy(op.cameraFwd, fwd, sizeof fwd);
    op.cameraNear = e->near_z;
    op.cameraFar = e->far_z;
    op.cameraFOV = e->fov_y;
    op.cameraAspectRatio = e->aspect;
    op.colorBuffersHDR = e->hdr ? 1 : 0;
    op.depthInverted = e->depth_inverted ? 1 : 0;
    op.cameraMotionIncluded = 1;
    op.reset = e->reset ? 1 : 0;
    op.mvecsSubrectSize.Width = e->motion.w;
    op.mvecsSubrectSize.Height = e->motion.h;
    op.depthSubrectSize.Width = e->depth.w;
    op.depthSubrectSize.Height = e->depth.h;
    op.backbufferSubrectSize.Width = e->backbuffer.w;
    op.backbufferSubrectSize.Height = e->backbuffer.h;
    op.outputInterpSubrectSize.Width = e->out.w;
    op.outputInterpSubrectSize.Height = e->out.h;
    const NVSDK_NGX_Result r = NGX_VK_EVALUATE_DLSSG((VkCommandBuffer)e->cmd, g_fg, g_fg_params, &ep, &op);
    if (NVSDK_NGX_FAILED(r)) { why("frame generation did not run", (unsigned)r); return 0; }
    return 1;
}

EXPORT void des_dlssg_vk_release(void)
{
    if (g_fg) NVSDK_NGX_VULKAN_ReleaseFeature(g_fg);
    g_fg = 0;
    if (g_fg_params) NVSDK_NGX_VULKAN_DestroyParameters(g_fg_params);
    g_fg_params = 0;
}

EXPORT void des_dlss_vk_shutdown(void* device)
{
    des_dlss_vk_release();
    des_dlssg_vk_release();
    if (g_up) NVSDK_NGX_VULKAN_Shutdown1((VkDevice)device);
    g_up = 0;
    g_avail = 0;
}
