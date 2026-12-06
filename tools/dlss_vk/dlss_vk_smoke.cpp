// dlss_vk_smoke: loads the Vulkan DLSS bridge (des_dlss_vk_bridge) by path and runs DLSS upscaling and DLSS frame
// generation on made-up frames (docs/197 section 5, step 6). Ours (MIT); includes no NVIDIA header.
//
//   dlss_vk_smoke <bridge .dll/.so> <folder with NVIDIA's model files> [<folder NGX may write to>]
//
// DLSS_SMOKE_VALIDATE=1: the Vulkan validation layer; its errors are counted and printed (NGX's own included).
// DLSS_SMOKE_LOAD_ONLY=1: load the bridge and check its calls, nothing else (a PC without an NVIDIA GPU).
#include "des_dlss_vk.h"

#include <vulkan/vulkan.h>

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cwchar>
#include <vector>

#ifdef _WIN32
#include <windows.h>
static void* lib_open(const char* p) { return (void*)LoadLibraryA(p); }
static void* lib_sym(void* h, const char* n) { return (void*)GetProcAddress((HMODULE)h, n); }
static const char* lib_err() { return "LoadLibrary failed"; }
#else
#include <dlfcn.h>
static void* lib_open(const char* p) { return dlopen(p, RTLD_NOW | RTLD_LOCAL); }
static void* lib_sym(void* h, const char* n) { return dlsym(h, n); }
static const char* lib_err() { return dlerror(); }
#endif

struct Bridge {
    int (*api)(void);
    const char* (*why)(void);
    int (*iext)(unsigned, const char**, int);
    int (*dext)(void*, void*, unsigned, const char**, int);
    unsigned (*init)(void*, void*, void*, void*, void*, const wchar_t*, const wchar_t*);
    int (*create)(void*, unsigned, unsigned, unsigned, unsigned, unsigned, unsigned);
    int (*eval)(const DesDlssVkEval*);
    void (*release)(void);
    int (*g_create)(void*, unsigned, unsigned, unsigned);
    int (*g_eval)(const DesDlssgVkEval*);
    void (*g_release)(void);
    void (*shutdown)(void*);
};

static int g_vk_errors = 0;
#define CHECK(cond, ...) do { if (!(cond)) { printf("FAIL: " __VA_ARGS__); printf("\n"); return false; } } while (0)
#define VKC(x) do { VkResult r_ = (x); if (r_ != VK_SUCCESS) { printf("FAIL: %s = %d\n", #x, (int)r_); return false; } } while (0)

static VKAPI_ATTR VkBool32 VKAPI_CALL vk_msg(VkDebugUtilsMessageSeverityFlagBitsEXT sev, VkDebugUtilsMessageTypeFlagsEXT,
                                             const VkDebugUtilsMessengerCallbackDataEXT* d, void*)
{
    if (sev & VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT) {
        if (g_vk_errors < 10) printf("  vk error: %.400s\n", d->pMessage);
        g_vk_errors++;
    }
    return VK_FALSE;
}

struct Vk {
    VkInstance inst = VK_NULL_HANDLE;
    VkPhysicalDevice phys = VK_NULL_HANDLE;
    VkDevice dev = VK_NULL_HANDLE;
    VkQueue queue = VK_NULL_HANDLE;
    uint32_t family = 0;
    VkCommandPool pool = VK_NULL_HANDLE;
    VkPhysicalDeviceMemoryProperties mem{};
};

struct Img {
    VkImage image = VK_NULL_HANDLE;
    VkImageView view = VK_NULL_HANDLE;
    VkDeviceMemory memory = VK_NULL_HANDLE;
    VkFormat format = VK_FORMAT_UNDEFINED;
    uint32_t w = 0, h = 0;
    DesVkImage des() const { return DesVkImage{(uint64_t)(uintptr_t)image, (uint64_t)(uintptr_t)view, (uint32_t)format, w, h}; }
};

static bool has_ext(const std::vector<VkExtensionProperties>& v, const char* n)
{
    for (auto& e : v) if (!strcmp(e.extensionName, n)) return true;
    return false;
}

static uint32_t mem_type(const Vk& vk, uint32_t bits, VkMemoryPropertyFlags want)
{
    for (uint32_t i = 0; i < vk.mem.memoryTypeCount; i++)
        if ((bits & (1u << i)) && (vk.mem.memoryTypes[i].propertyFlags & want) == want) return i;
    return UINT32_MAX;
}

static bool vk_init(Vk& vk, const Bridge& b)
{
    const bool validate = getenv("DLSS_SMOKE_VALIDATE") && atoi(getenv("DLSS_SMOKE_VALIDATE"));
    const char* ngx_iext[32];
    int ni = b.iext(DES_DLSS_VK_SR | DES_DLSS_VK_FG, ngx_iext, 32);
    CHECK(ni >= 0, "instance extensions: %s", b.why());
    std::vector<const char*> exts(ngx_iext, ngx_iext + ni);
    printf("NGX instance extensions:");
    for (int i = 0; i < ni; i++) printf(" %s", ngx_iext[i]);
    printf("\n");
    std::vector<const char*> layers;
    if (validate) {
        exts.push_back(VK_EXT_DEBUG_UTILS_EXTENSION_NAME);
        layers.push_back("VK_LAYER_KHRONOS_validation");
    }
    VkApplicationInfo app{VK_STRUCTURE_TYPE_APPLICATION_INFO};
    app.pApplicationName = "dlss_vk_smoke";
    app.apiVersion = VK_API_VERSION_1_3;
    VkInstanceCreateInfo ici{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
    ici.pApplicationInfo = &app;
    ici.enabledExtensionCount = (uint32_t)exts.size();
    ici.ppEnabledExtensionNames = exts.data();
    ici.enabledLayerCount = (uint32_t)layers.size();
    ici.ppEnabledLayerNames = layers.data();
    VKC(vkCreateInstance(&ici, nullptr, &vk.inst));
    if (validate) {
        auto mk = (PFN_vkCreateDebugUtilsMessengerEXT)vkGetInstanceProcAddr(vk.inst, "vkCreateDebugUtilsMessengerEXT");
        VkDebugUtilsMessengerCreateInfoEXT m{VK_STRUCTURE_TYPE_DEBUG_UTILS_MESSENGER_CREATE_INFO_EXT};
        m.messageSeverity = VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT;
        m.messageType = VK_DEBUG_UTILS_MESSAGE_TYPE_VALIDATION_BIT_EXT | VK_DEBUG_UTILS_MESSAGE_TYPE_GENERAL_BIT_EXT;
        m.pfnUserCallback = vk_msg;
        VkDebugUtilsMessengerEXT msgr;
        if (mk) mk(vk.inst, &m, nullptr, &msgr);
    }
    uint32_t n = 0;
    vkEnumeratePhysicalDevices(vk.inst, &n, nullptr);
    std::vector<VkPhysicalDevice> devs(n);
    vkEnumeratePhysicalDevices(vk.inst, &n, devs.data());
    for (auto d : devs) {
        VkPhysicalDeviceProperties p;
        vkGetPhysicalDeviceProperties(d, &p);
        if (p.vendorID == 0x10DE && !vk.phys) vk.phys = d;
    }
    CHECK(vk.phys, "no NVIDIA Vulkan device");
    VkPhysicalDeviceProperties props;
    vkGetPhysicalDeviceProperties(vk.phys, &props);
    printf("device: %s (Vulkan %u.%u.%u, driver %u.%u)\n", props.deviceName, VK_API_VERSION_MAJOR(props.apiVersion),
           VK_API_VERSION_MINOR(props.apiVersion), VK_API_VERSION_PATCH(props.apiVersion),
           props.driverVersion >> 22, (props.driverVersion >> 14) & 0xFF);
    vkGetPhysicalDeviceMemoryProperties(vk.phys, &vk.mem);

    vkGetPhysicalDeviceQueueFamilyProperties(vk.phys, &n, nullptr);
    std::vector<VkQueueFamilyProperties> fams(n);
    vkGetPhysicalDeviceQueueFamilyProperties(vk.phys, &n, fams.data());
    vk.family = UINT32_MAX;
    for (uint32_t i = 0; i < n; i++)
        if ((fams[i].queueFlags & (VK_QUEUE_GRAPHICS_BIT | VK_QUEUE_COMPUTE_BIT)) == (VK_QUEUE_GRAPHICS_BIT | VK_QUEUE_COMPUTE_BIT)) {
            vk.family = i;
            break;
        }
    CHECK(vk.family != UINT32_MAX, "no graphics + compute queue");

    const char* ngx_dext[32];
    int nd = b.dext(vk.inst, vk.phys, DES_DLSS_VK_SR | DES_DLSS_VK_FG, ngx_dext, 32);
    CHECK(nd >= 0, "device extensions: %s", b.why());
    printf("NGX device extensions:");
    for (int i = 0; i < nd; i++) printf(" %s", ngx_dext[i]);
    printf("\n");
    vkEnumerateDeviceExtensionProperties(vk.phys, nullptr, &n, nullptr);
    std::vector<VkExtensionProperties> dext(n);
    vkEnumerateDeviceExtensionProperties(vk.phys, nullptr, &n, dext.data());
    std::vector<const char*> dexts;
    for (int i = 0; i < nd; i++) {
        CHECK(has_ext(dext, ngx_dext[i]), "the device lacks %s", ngx_dext[i]);
        dexts.push_back(ngx_dext[i]);
    }
    // Every core feature the device has, and optical flow (frame generation's) when NGX asks for it.
    VkPhysicalDeviceVulkan13Features f13{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES};
    VkPhysicalDeviceVulkan12Features f12{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES};
    VkPhysicalDeviceVulkan11Features f11{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_FEATURES};
    VkPhysicalDeviceOpticalFlowFeaturesNV fof{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_OPTICAL_FLOW_FEATURES_NV};
    VkPhysicalDeviceFeatures2 f2{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2};
    f2.pNext = &f11;
    f11.pNext = &f12;
    f12.pNext = &f13;
    for (auto e : dexts)
        if (!strcmp(e, VK_NV_OPTICAL_FLOW_EXTENSION_NAME)) f13.pNext = &fof;
    vkGetPhysicalDeviceFeatures2(vk.phys, &f2);
    float prio = 1.0f;
    VkDeviceQueueCreateInfo q{VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO};
    q.queueFamilyIndex = vk.family;
    q.queueCount = 1;
    q.pQueuePriorities = &prio;
    VkDeviceCreateInfo dci{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO};
    dci.pNext = &f2;
    dci.queueCreateInfoCount = 1;
    dci.pQueueCreateInfos = &q;
    dci.enabledExtensionCount = (uint32_t)dexts.size();
    dci.ppEnabledExtensionNames = dexts.data();
    VKC(vkCreateDevice(vk.phys, &dci, nullptr, &vk.dev));
    vkGetDeviceQueue(vk.dev, vk.family, 0, &vk.queue);
    VkCommandPoolCreateInfo pci{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
    pci.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
    pci.queueFamilyIndex = vk.family;
    VKC(vkCreateCommandPool(vk.dev, &pci, nullptr, &vk.pool));
    return true;
}

static bool make_image(const Vk& vk, Img& img, VkFormat fmt, uint32_t w, uint32_t h)
{
    VkImageCreateInfo info{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    info.imageType = VK_IMAGE_TYPE_2D;
    info.format = fmt;
    info.extent = {w, h, 1};
    info.mipLevels = 1;
    info.arrayLayers = 1;
    info.samples = VK_SAMPLE_COUNT_1_BIT;
    info.tiling = VK_IMAGE_TILING_OPTIMAL;
    info.usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_SAMPLED_BIT |
                 VK_IMAGE_USAGE_STORAGE_BIT;
    info.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    VKC(vkCreateImage(vk.dev, &info, nullptr, &img.image));
    VkMemoryRequirements req;
    vkGetImageMemoryRequirements(vk.dev, img.image, &req);
    VkMemoryAllocateInfo ai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
    ai.allocationSize = req.size;
    ai.memoryTypeIndex = mem_type(vk, req.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    VKC(vkAllocateMemory(vk.dev, &ai, nullptr, &img.memory));
    VKC(vkBindImageMemory(vk.dev, img.image, img.memory, 0));
    VkImageViewCreateInfo vi{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
    vi.image = img.image;
    vi.viewType = VK_IMAGE_VIEW_TYPE_2D;
    vi.format = fmt;
    vi.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    VKC(vkCreateImageView(vk.dev, &vi, nullptr, &img.view));
    img.format = fmt;
    img.w = w;
    img.h = h;
    return true;
}

static void barrier(VkCommandBuffer cb, VkImage im, VkImageLayout from, VkImageLayout to)
{
    VkImageMemoryBarrier b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
    b.srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT;
    b.dstAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
    b.oldLayout = from;
    b.newLayout = to;
    b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    b.image = im;
    b.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, nullptr, 0, nullptr, 1, &b);
}

// Clear to v and leave in GENERAL (what the bridge expects).
static void clear(VkCommandBuffer cb, const Img& img, float v)
{
    barrier(cb, img.image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
    VkClearColorValue c{};
    c.float32[0] = c.float32[1] = c.float32[2] = v;
    c.float32[3] = 1.0f;
    VkImageSubresourceRange r{VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    vkCmdClearColorImage(cb, img.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &c, 1, &r);
    barrier(cb, img.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_GENERAL);
}

static VkCommandBuffer begin(const Vk& vk)
{
    VkCommandBufferAllocateInfo ai{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
    ai.commandPool = vk.pool;
    ai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    ai.commandBufferCount = 1;
    VkCommandBuffer cb;
    vkAllocateCommandBuffers(vk.dev, &ai, &cb);
    VkCommandBufferBeginInfo bi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    vkBeginCommandBuffer(cb, &bi);
    return cb;
}

static bool submit(const Vk& vk, VkCommandBuffer cb)
{
    VKC(vkEndCommandBuffer(cb));
    VkSubmitInfo si{VK_STRUCTURE_TYPE_SUBMIT_INFO};
    si.commandBufferCount = 1;
    si.pCommandBuffers = &cb;
    VKC(vkQueueSubmit(vk.queue, 1, &si, VK_NULL_HANDLE));
    VKC(vkQueueWaitIdle(vk.queue));
    vkFreeCommandBuffers(vk.dev, vk.pool, 1, &cb);
    return true;
}

// RGBA16F or RGBA8 image in GENERAL to the host: channel 0..2 average, count of NaN/Inf.
static bool read_back(const Vk& vk, const Img& img, double& avg, int& bad)
{
    const bool f16 = img.format == VK_FORMAT_R16G16B16A16_SFLOAT;
    VkDeviceSize size = (VkDeviceSize)img.w * img.h * (f16 ? 8 : 4);
    VkBufferCreateInfo bci{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
    bci.size = size;
    bci.usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT;
    VkBuffer buf;
    VKC(vkCreateBuffer(vk.dev, &bci, nullptr, &buf));
    VkMemoryRequirements req;
    vkGetBufferMemoryRequirements(vk.dev, buf, &req);
    VkMemoryAllocateInfo ai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
    ai.allocationSize = req.size;
    ai.memoryTypeIndex = mem_type(vk, req.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
    VkDeviceMemory mem;
    VKC(vkAllocateMemory(vk.dev, &ai, nullptr, &mem));
    VKC(vkBindBufferMemory(vk.dev, buf, mem, 0));
    VkCommandBuffer cb = begin(vk);
    VkBufferImageCopy c{};
    c.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    c.imageExtent = {img.w, img.h, 1};
    barrier(cb, img.image, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL);
    vkCmdCopyImageToBuffer(cb, img.image, VK_IMAGE_LAYOUT_GENERAL, buf, 1, &c);
    if (!submit(vk, cb)) return false;
    void* p;
    VKC(vkMapMemory(vk.dev, mem, 0, size, 0, &p));
    double sum = 0;
    bad = 0;
    for (uint32_t i = 0; i < img.w * img.h; i++)
        for (int ch = 0; ch < 3; ch++) {
            float v;
            if (f16) {
                uint16_t hb = ((const uint16_t*)p)[i * 4 + ch];
                uint32_t e = (hb >> 10) & 31, m = hb & 1023;
                if (e == 31) { bad++; continue; }
                v = e ? std::ldexp(1.0f + m / 1024.0f, (int)e - 15) : std::ldexp(m / 1024.0f, -14);
                if (hb & 0x8000) v = -v;
            } else {
                v = ((const uint8_t*)p)[i * 4 + ch] / 255.0f;
            }
            sum += v;
        }
    avg = sum / (img.w * img.h * 3.0);
    vkUnmapMemory(vk.dev, mem);
    vkDestroyBuffer(vk.dev, buf, nullptr);
    vkFreeMemory(vk.dev, mem, nullptr);
    return true;
}

template <typename T>
static bool sym(void* h, const char* n, T& f)
{
    f = (T)lib_sym(h, n);
    if (!f) printf("FAIL: the bridge has no %s\n", n);
    return f != nullptr;
}

static bool load(const char* path, Bridge& b)
{
    void* h = lib_open(path);
    CHECK(h, "cannot load %s: %s", path, lib_err());
    bool ok = sym(h, "des_dlss_vk_api", b.api) & sym(h, "des_dlss_vk_why", b.why) &
              sym(h, "des_dlss_vk_instance_extensions", b.iext) & sym(h, "des_dlss_vk_device_extensions", b.dext) &
              sym(h, "des_dlss_vk_init", b.init) & sym(h, "des_dlss_vk_create", b.create) &
              sym(h, "des_dlss_vk_eval", b.eval) & sym(h, "des_dlss_vk_release", b.release) &
              sym(h, "des_dlssg_vk_create", b.g_create) & sym(h, "des_dlssg_vk_eval", b.g_eval) &
              sym(h, "des_dlssg_vk_release", b.g_release) & sym(h, "des_dlss_vk_shutdown", b.shutdown);
    CHECK(ok, "missing calls");
    CHECK(b.api() == DES_DLSS_VK_API, "bridge API %d, want %d", b.api(), DES_DLSS_VK_API);
    printf("loaded %s: API %d, all 12 calls\n", path, b.api());
    return true;
}

static bool run_sr(const Vk& vk, const Bridge& b)
{
    const uint32_t rw = 960, rh = 540, ow = 1920, oh = 1080;
    Img color, depth, motion, out;
    if (!make_image(vk, color, VK_FORMAT_R16G16B16A16_SFLOAT, rw, rh) || !make_image(vk, depth, VK_FORMAT_R32_SFLOAT, rw, rh) ||
        !make_image(vk, motion, VK_FORMAT_R16G16_SFLOAT, rw, rh) || !make_image(vk, out, VK_FORMAT_R16G16B16A16_SFLOAT, ow, oh))
        return false;
    VkCommandBuffer cb = begin(vk);
    clear(cb, color, 0.5f);
    clear(cb, depth, 0.5f);
    clear(cb, motion, 0.0f);
    clear(cb, out, 0.0f);
    int ok = b.create(cb, rw, rh, ow, oh, 50, DES_DLSS_VK_AUTO_EXPOSURE);
    if (!submit(vk, cb)) return false;
    CHECK(ok, "DLSS create: %s", b.why());
    printf("DLSS feature created (960x540 to 1920x1080)\n");
    for (int f = 0; f < 4; f++) {
        cb = begin(vk);
        DesDlssVkEval e{};
        e.size = sizeof e;
        e.cmd = cb;
        e.color = color.des();
        e.depth = depth.des();
        e.motion = motion.des();
        e.out = out.des();
        e.w = rw;
        e.h = rh;
        e.jit_x = (f & 1) ? 0.25f : -0.25f;
        e.jit_y = (f & 2) ? 0.25f : -0.25f;
        e.mv_x = e.mv_y = 1.0f;
        e.frame_ms = 16.7f;
        e.reset = f == 0;
        ok = b.eval(&e);
        if (!submit(vk, cb)) return false;
        CHECK(ok, "DLSS eval %d: %s", f, b.why());
    }
    double avg;
    int bad;
    if (!read_back(vk, out, avg, bad)) return false;
    printf("DLSS: 4 frames, output 1920x1080 average %.3f (input 0.5), %d NaN/Inf\n", avg, bad);
    b.release();
    CHECK(bad == 0 && avg > 0.4 && avg < 0.6, "DLSS output is wrong");
    printf("DLSS: PASS\n");
    return true;
}

static void ident(float* m)
{
    for (int i = 0; i < 16; i++) m[i] = (i % 5) ? 0.0f : 1.0f;
}

static bool run_fg(const Vk& vk, const Bridge& b)
{
    const uint32_t w = 1920, h = 1080;
    Img bb, depth, motion, out;
    if (!make_image(vk, bb, VK_FORMAT_R8G8B8A8_UNORM, w, h) || !make_image(vk, depth, VK_FORMAT_R32_SFLOAT, w, h) ||
        !make_image(vk, motion, VK_FORMAT_R16G16_SFLOAT, w, h) || !make_image(vk, out, VK_FORMAT_R8G8B8A8_UNORM, w, h))
        return false;
    VkCommandBuffer cb = begin(vk);
    clear(cb, bb, 0.5f);
    clear(cb, depth, 0.5f);
    clear(cb, motion, 0.0f);
    clear(cb, out, 0.0f);
    int ok = b.g_create(cb, w, h, VK_FORMAT_R8G8B8A8_UNORM);
    if (!submit(vk, cb)) return false;
    CHECK(ok, "frame generation create: %s", b.why());
    printf("DLSS frame generation feature created (1920x1080)\n");
    for (int f = 0; f < 4; f++) {
        cb = begin(vk);
        DesDlssgVkEval e{};
        e.size = sizeof e;
        e.cmd = cb;
        e.backbuffer = bb.des();
        e.depth = depth.des();
        e.motion = motion.des();
        e.out = out.des();
        e.mv_x = 1.0f / w;
        e.mv_y = 1.0f / h;
        ident(e.view_to_clip);
        ident(e.clip_to_view);
        ident(e.clip_to_prev_clip);
        ident(e.prev_clip_to_clip);
        e.near_z = 0.1f;
        e.far_z = 1000.0f;
        e.fov_y = 1.0f;
        e.aspect = (float)w / h;
        e.reset = f == 0;
        ok = b.g_eval(&e);
        if (!submit(vk, cb)) return false;
        CHECK(ok, "frame generation eval %d: %s", f, b.why());
    }
    double avg;
    int bad;
    if (!read_back(vk, out, avg, bad)) return false;
    printf("DLSS frame generation: 4 frames, made frame 1920x1080 average %.3f (input 0.5)\n", avg);
    b.g_release();
    CHECK(avg > 0.4 && avg < 0.6, "the made frame is wrong");
    printf("DLSS frame generation: PASS\n");
    return true;
}

int main(int argc, char** argv)
{
    if (argc < 3) {
        printf("usage: dlss_vk_smoke <bridge> <folder with NVIDIA's model files> [<folder NGX may write to>]\n");
        return 2;
    }
    Bridge b{};
    if (!load(argv[1], b)) { printf("RESULT: FAIL\n"); return 1; }
    if (getenv("DLSS_SMOKE_LOAD_ONLY") && atoi(getenv("DLSS_SMOKE_LOAD_ONLY"))) { printf("RESULT: PASS (load only)\n"); return 0; }
    static wchar_t ngx_dir[1024], data_dir[1024];
    mbstowcs(ngx_dir, argv[2], 1023);
    mbstowcs(data_dir, argc > 3 ? argv[3] : argv[2], 1023);
    Vk vk;
    bool pass = vk_init(vk, b);
    unsigned feats = 0;
    if (pass) {
        feats = b.init(vk.inst, vk.phys, vk.dev, (void*)vkGetInstanceProcAddr, (void*)vkGetDeviceProcAddr, ngx_dir, data_dir);
        printf("NGX started: DLSS %s, frame generation %s%s%s\n", (feats & DES_DLSS_VK_SR) ? "yes" : "no",
               (feats & DES_DLSS_VK_FG) ? "yes" : "no", *b.why() ? "; " : "", b.why());
        pass = feats != 0;
    }
    if (pass && (feats & DES_DLSS_VK_SR)) pass = run_sr(vk, b);
    if (pass) {
        if (feats & DES_DLSS_VK_FG) pass = run_fg(vk, b);
        else { printf("FAIL: frame generation not available\n"); pass = false; }
    }
    if (vk.dev) {
        vkDeviceWaitIdle(vk.dev);
        b.shutdown(vk.dev);
    }
    if (g_vk_errors) printf("%d Vulkan validation errors (not counted as a failure; see above)\n", g_vk_errors);
    printf("RESULT: %s\n", pass ? "PASS" : "FAIL");
    return pass ? 0 : 1;
}
