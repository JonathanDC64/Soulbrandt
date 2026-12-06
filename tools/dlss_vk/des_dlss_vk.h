/*
 * des_dlss_vk.h: the calls between a Vulkan renderer and the Vulkan DLSS bridge (des_dlss_vk_bridge,
 * bridge_vk.cpp). This source is ours (MIT). A built bridge also contains NVIDIA's NGX library, under NVIDIA's
 * licence, so it is built on the player's PC and never shipped, like the D3D12 bridge (des_dlss_bridge.h).
 *
 * Spike (docs/197 section 5, step 6): DLSS upscaling / DLAA and DLSS frame generation on Vulkan, through NGX
 * directly. The header names nothing of NVIDIA's: Vulkan objects travel as void* / uint64_t, so a renderer
 * builds without any NVIDIA header and loads the bridge at run time by name.
 *
 * Order: des_dlss_vk_api; des_dlss_vk_instance_extensions before the instance is made and
 * des_dlss_vk_device_extensions before the device is made (NGX needs some turned on); des_dlss_vk_init once;
 * then per feature: create (recorded on a command buffer, executed and waited for), eval per frame, release
 * after the GPU is idle. One feature of each kind at a time; all calls from one thread.
 */
#ifndef DES_DLSS_VK_H
#define DES_DLSS_VK_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define DES_DLSS_VK_API 1

/* The bridge defines this to export its calls; for a renderer it is empty. */
#ifndef DES_DLSS_VK_EXPORT
#define DES_DLSS_VK_EXPORT
#endif

/* Features, as a mask (extension lists, des_dlss_vk_init's answer). */
#define DES_DLSS_VK_SR 1u   /* DLSS upscaling / DLAA */
#define DES_DLSS_VK_FG 2u   /* DLSS frame generation */

/* des_dlss_vk_create's flags: the D3D12 bridge's (des_dlss_bridge.h), same values. */
#define DES_DLSS_VK_HDR            1u
#define DES_DLSS_VK_AUTO_EXPOSURE  2u
#define DES_DLSS_VK_DEPTH_INVERTED 4u
#define DES_DLSS_VK_MV_JITTERED    8u
#define DES_DLSS_VK_PRESET_SHIFT   8u
#define DES_DLSS_VK_PRESET_MASK    0xFF00u

/* An image NGX reads or writes: a 2D colour image, one mip, one layer, in VK_IMAGE_LAYOUT_GENERAL. */
typedef struct DesVkImage {
    uint64_t image;     /* VkImage */
    uint64_t view;      /* VkImageView */
    uint32_t format;    /* VkFormat */
    uint32_t w, h;
} DesVkImage;

typedef struct DesDlssVkEval {
    uint32_t   size;    /* sizeof(DesDlssVkEval) as the caller knows it */
    void*      cmd;     /* VkCommandBuffer the work is recorded on */
    DesVkImage color, depth, motion;   /* render size */
    DesVkImage out;                    /* output size, a storage image */
    uint32_t   w, h;                   /* render size */
    float      jit_x, jit_y;           /* jitter, render pixels */
    float      mv_x, mv_y;             /* motion vectors' scale to pixels */
    float      frame_ms;
    int32_t    reset;
} DesDlssVkEval;

typedef struct DesDlssgVkEval {
    uint32_t   size;    /* sizeof(DesDlssgVkEval) */
    void*      cmd;     /* VkCommandBuffer */
    DesVkImage backbuffer;   /* the finished frame (with the HUD), output size */
    DesVkImage depth, motion;
    DesVkImage out;          /* the made frame, output size, a storage image */
    float      mv_x, mv_y;   /* motion vectors' scale to [-1, 1] (1 / size for pixel vectors) */
    float      jit_x, jit_y;
    float      view_to_clip[16], clip_to_view[16], clip_to_prev_clip[16], prev_clip_to_clip[16];  /* row major */
    float      near_z, far_z, fov_y, aspect;
    int32_t    depth_inverted, hdr, reset;
} DesDlssgVkEval;

DES_DLSS_VK_EXPORT int des_dlss_vk_api(void);
DES_DLSS_VK_EXPORT const char* des_dlss_vk_why(void);

/* The instance / device extensions NGX needs for the features asked (DES_DLSS_VK_*): up to cap names into
 * names (they stay valid while the bridge is loaded); the count, or -1 (des_dlss_vk_why). */
DES_DLSS_VK_EXPORT int des_dlss_vk_instance_extensions(unsigned features, const char** names, int cap);
DES_DLSS_VK_EXPORT int des_dlss_vk_device_extensions(void* instance, void* physical_device, unsigned features, const char** names,
                                  int cap);

/* Starts NGX on the device. gipa / gdpa: vkGetInstanceProcAddr / vkGetDeviceProcAddr. ngx_dir: the folder with
 * NVIDIA's model files; data_dir: where NGX may write. The features that can run here (DES_DLSS_VK_*), 0: none. */
DES_DLSS_VK_EXPORT unsigned des_dlss_vk_init(void* instance, void* physical_device, void* device, void* gipa, void* gdpa,
                          const wchar_t* ngx_dir, const wchar_t* data_dir);

DES_DLSS_VK_EXPORT int des_dlss_vk_create(void* cmd, unsigned w, unsigned h, unsigned out_w, unsigned out_h, unsigned pct,
                       unsigned flags);
DES_DLSS_VK_EXPORT int des_dlss_vk_eval(const DesDlssVkEval* e);
DES_DLSS_VK_EXPORT void des_dlss_vk_release(void);

/* Frame generation for the output size, backbuffer_format a VkFormat. Each eval makes one frame between the
 * last backbuffer and this one; presenting and pacing are the caller's. */
DES_DLSS_VK_EXPORT int des_dlssg_vk_create(void* cmd, unsigned w, unsigned h, unsigned backbuffer_format);
DES_DLSS_VK_EXPORT int des_dlssg_vk_eval(const DesDlssgVkEval* e);
DES_DLSS_VK_EXPORT void des_dlssg_vk_release(void);

DES_DLSS_VK_EXPORT void des_dlss_vk_shutdown(void* device);

#ifdef __cplusplus
}
#endif

#endif
