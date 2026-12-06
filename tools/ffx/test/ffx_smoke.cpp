// Smoke test for the FidelityFX Vulkan libraries built by tools/ffx (or AMD's own *_vk.dll, to compare):
// load the library at run time as the game would, make a Vulkan device, create an FSR 3.1 upscaler context,
// upscale two frames of made-up input, and check the output; then the same for frame generation (no swap
// chain: prepare + one generated frame into our own image).
//
//   ffx_smoke <upscaler library> [<frame generation library>]
//   FFX_SMOKE_DEVICE=<part of the GPU name>  pick a GPU (lavapipe: "llvmpipe")
//   FFX_SMOKE_VALIDATE=1                     Vulkan validation layer on, errors fail the test
//
// Prints one line per step; exit code 0 = everything passed.
#include <ffx_api.h>
#include <vk/ffx_api_vk.h>
#include <ffx_upscale.h>
#include <ffx_framegeneration.h>

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#ifdef _WIN32
#include <windows.h>
static void* lib_open(const char* p) { return (void*)LoadLibraryA(p); }
static void* lib_sym(void* h, const char* n) { return (void*)GetProcAddress((HMODULE)h, n); }
#else
#include <dlfcn.h>
static void* lib_open(const char* p) { return dlopen(p, RTLD_NOW | RTLD_LOCAL); }
static void* lib_sym(void* h, const char* n) { return dlsym(h, n); }
#endif

// Vulkan headers before 1.3.300 only have the NV form (same struct, same structure type value).
#ifndef VK_KHR_compute_shader_derivatives
#define VK_KHR_COMPUTE_SHADER_DERIVATIVES_EXTENSION_NAME "VK_KHR_compute_shader_derivatives"
#define VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_COMPUTE_SHADER_DERIVATIVES_FEATURES_KHR \
    VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_COMPUTE_SHADER_DERIVATIVES_FEATURES_NV
typedef VkPhysicalDeviceComputeShaderDerivativesFeaturesNV VkPhysicalDeviceComputeShaderDerivativesFeaturesKHR;
#endif

typedef ffxReturnCode_t (*PfnCreate)(ffxContext*, ffxCreateContextDescHeader*, const ffxAllocationCallbacks*);
typedef ffxReturnCode_t (*PfnDestroy)(ffxContext*, const ffxAllocationCallbacks*);
typedef ffxReturnCode_t (*PfnConfigure)(ffxContext*, const ffxConfigureDescHeader*);
typedef ffxReturnCode_t (*PfnQuery)(ffxContext*, ffxQueryDescHeader*);
typedef ffxReturnCode_t (*PfnDispatch)(ffxContext*, const ffxDispatchDescHeader*);

struct Ffx {
    PfnCreate create; PfnDestroy destroy; PfnConfigure configure; PfnQuery query; PfnDispatch dispatch;
};

static int g_fail = 0;
static int g_vk_errors = 0;
#define CHECK(cond, ...) do { if (!(cond)) { printf("FAIL: " __VA_ARGS__); printf("\n"); g_fail = 1; return false; } } while (0)
#define VKC(x) do { VkResult r_ = (x); if (r_ != VK_SUCCESS) { printf("FAIL: %s = %d\n", #x, (int)r_); g_fail = 1; return false; } } while (0)

static void ffx_msg(uint32_t type, const wchar_t* m)
{
    printf("  ffx message (%u): %ls\n", type, m);
}

static VKAPI_ATTR VkBool32 VKAPI_CALL vk_msg(VkDebugUtilsMessageSeverityFlagBitsEXT sev, VkDebugUtilsMessageTypeFlagsEXT,
                                             const VkDebugUtilsMessengerCallbackDataEXT* d, void*)
{
    if (sev & VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT) {
        if (g_vk_errors < 20) printf("  vk error: %s\n", d->pMessage);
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
    VkDeviceMemory memory = VK_NULL_HANDLE;
    VkImageCreateInfo info{};
};

static uint32_t mem_type(const Vk& vk, uint32_t bits, VkMemoryPropertyFlags want)
{
    for (uint32_t i = 0; i < vk.mem.memoryTypeCount; i++)
        if ((bits & (1u << i)) && (vk.mem.memoryTypes[i].propertyFlags & want) == want) return i;
    return UINT32_MAX;
}

static bool has_ext(const std::vector<VkExtensionProperties>& v, const char* n)
{
    for (auto& e : v) if (!strcmp(e.extensionName, n)) return true;
    return false;
}

static bool vk_init(Vk& vk)
{
    bool validate = getenv("FFX_SMOKE_VALIDATE") && atoi(getenv("FFX_SMOKE_VALIDATE"));
    uint32_t n = 0;
    vkEnumerateInstanceExtensionProperties(nullptr, &n, nullptr);
    std::vector<VkExtensionProperties> iext(n);
    vkEnumerateInstanceExtensionProperties(nullptr, &n, iext.data());
    std::vector<const char*> exts;
    VkInstanceCreateFlags iflags = 0;
    if (has_ext(iext, VK_KHR_PORTABILITY_ENUMERATION_EXTENSION_NAME)) {  // MoltenVK
        exts.push_back(VK_KHR_PORTABILITY_ENUMERATION_EXTENSION_NAME);
        iflags |= VK_INSTANCE_CREATE_ENUMERATE_PORTABILITY_BIT_KHR;
    }
    if (has_ext(iext, VK_KHR_GET_PHYSICAL_DEVICE_PROPERTIES_2_EXTENSION_NAME))
        exts.push_back(VK_KHR_GET_PHYSICAL_DEVICE_PROPERTIES_2_EXTENSION_NAME);
    std::vector<const char*> layers;
    if (validate) {
        exts.push_back(VK_EXT_DEBUG_UTILS_EXTENSION_NAME);
        layers.push_back("VK_LAYER_KHRONOS_validation");
    }
    VkApplicationInfo app{VK_STRUCTURE_TYPE_APPLICATION_INFO};
    app.pApplicationName = "ffx_smoke";
    app.apiVersion = VK_API_VERSION_1_2;
    VkInstanceCreateInfo ici{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
    ici.flags = iflags;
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

    vkEnumeratePhysicalDevices(vk.inst, &n, nullptr);
    std::vector<VkPhysicalDevice> devs(n);
    vkEnumeratePhysicalDevices(vk.inst, &n, devs.data());
    CHECK(n > 0, "no Vulkan device");
    const char* want = getenv("FFX_SMOKE_DEVICE");
    for (auto d : devs) {
        VkPhysicalDeviceProperties p;
        vkGetPhysicalDeviceProperties(d, &p);
        bool pick = want ? strstr(p.deviceName, want) != nullptr
                         : (!vk.phys || p.deviceType == VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU);
        if (pick && (!vk.phys || want || p.deviceType == VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU)) vk.phys = d;
    }
    CHECK(vk.phys, "no device matches FFX_SMOKE_DEVICE");
    VkPhysicalDeviceProperties props;
    vkGetPhysicalDeviceProperties(vk.phys, &props);
    printf("device: %s (Vulkan %u.%u.%u)\n", props.deviceName, VK_API_VERSION_MAJOR(props.apiVersion),
           VK_API_VERSION_MINOR(props.apiVersion), VK_API_VERSION_PATCH(props.apiVersion));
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

    // Every feature the device has, as a game would turn on what it uses.
    VkPhysicalDeviceVulkan12Features f12{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES};
    VkPhysicalDeviceVulkan11Features f11{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_FEATURES};
    VkPhysicalDeviceSubgroupSizeControlFeaturesEXT fsub{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SUBGROUP_SIZE_CONTROL_FEATURES_EXT};
    f11.pNext = &f12;
    VkPhysicalDeviceFeatures2 f2{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2};
    f2.pNext = &f11;
    vkEnumerateDeviceExtensionProperties(vk.phys, nullptr, &n, nullptr);
    std::vector<VkExtensionProperties> dext(n);
    vkEnumerateDeviceExtensionProperties(vk.phys, nullptr, &n, dext.data());
    std::vector<const char*> dexts;
    // AMD's own SPIR-V uses compute shader derivatives (Sample in compute shaders).
    VkPhysicalDeviceComputeShaderDerivativesFeaturesKHR fder{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_COMPUTE_SHADER_DERIVATIVES_FEATURES_KHR};
    for (const char* e : {VK_EXT_SUBGROUP_SIZE_CONTROL_EXTENSION_NAME, VK_KHR_COMPUTE_SHADER_DERIVATIVES_EXTENSION_NAME,
                          "VK_KHR_portability_subset"})
        if (has_ext(dext, e)) dexts.push_back(e);
    void** tail = &f12.pNext;
    if (has_ext(dext, VK_EXT_SUBGROUP_SIZE_CONTROL_EXTENSION_NAME)) { *tail = &fsub; tail = &fsub.pNext; }
    if (has_ext(dext, VK_KHR_COMPUTE_SHADER_DERIVATIVES_EXTENSION_NAME)) { *tail = &fder; tail = &fder.pNext; }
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

static bool make_image(const Vk& vk, Img& img, VkFormat fmt, uint32_t w, uint32_t h, VkImageUsageFlags usage)
{
    img.info = {VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    img.info.imageType = VK_IMAGE_TYPE_2D;
    img.info.format = fmt;
    img.info.extent = {w, h, 1};
    img.info.mipLevels = 1;
    img.info.arrayLayers = 1;
    img.info.samples = VK_SAMPLE_COUNT_1_BIT;
    img.info.tiling = VK_IMAGE_TILING_OPTIMAL;
    img.info.usage = usage | VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
    img.info.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    VKC(vkCreateImage(vk.dev, &img.info, nullptr, &img.image));
    VkMemoryRequirements req;
    vkGetImageMemoryRequirements(vk.dev, img.image, &req);
    VkMemoryAllocateInfo ai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
    ai.allocationSize = req.size;
    ai.memoryTypeIndex = mem_type(vk, req.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    VKC(vkAllocateMemory(vk.dev, &ai, nullptr, &img.memory));
    VKC(vkBindImageMemory(vk.dev, img.image, img.memory, 0));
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

// Clear to a value and leave in `layout`.
static void clear(VkCommandBuffer cb, const Img& img, float v, VkImageLayout layout)
{
    barrier(cb, img.image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
    VkClearColorValue c{};
    c.float32[0] = c.float32[1] = c.float32[2] = v;
    c.float32[3] = 1.0f;
    VkImageSubresourceRange r{VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    vkCmdClearColorImage(cb, img.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &c, 1, &r);
    barrier(cb, img.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, layout);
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

// Copies an RGBA16F or RGBA8 image (in GENERAL layout) to the host; returns channel 0..2 average and NaN count.
static bool read_back(const Vk& vk, const Img& img, double& avg, int& bad)
{
    uint32_t w = img.info.extent.width, h = img.info.extent.height;
    bool f16 = img.info.format == VK_FORMAT_R16G16B16A16_SFLOAT;
    VkDeviceSize size = (VkDeviceSize)w * h * (f16 ? 8 : 4);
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
    c.imageExtent = {w, h, 1};
    barrier(cb, img.image, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL);
    vkCmdCopyImageToBuffer(cb, img.image, VK_IMAGE_LAYOUT_GENERAL, buf, 1, &c);
    if (!submit(vk, cb)) return false;
    void* p;
    VKC(vkMapMemory(vk.dev, mem, 0, size, 0, &p));
    double sum = 0;
    bad = 0;
    for (uint32_t i = 0; i < w * h; i++)
        for (int ch = 0; ch < 3; ch++) {
            float v;
            if (f16) {
                uint16_t hbits = ((const uint16_t*)p)[i * 4 + ch];
                uint32_t e = (hbits >> 10) & 31, m = hbits & 1023;
                if (e == 31) { bad++; continue; }
                v = e ? std::ldexp(1.0f + m / 1024.0f, (int)e - 15) : std::ldexp(m / 1024.0f, -14);
                if (hbits & 0x8000) v = -v;
            } else {
                v = ((const uint8_t*)p)[i * 4 + ch] / 255.0f;
            }
            sum += v;
        }
    avg = sum / (w * h * 3.0);
    vkUnmapMemory(vk.dev, mem);
    vkDestroyBuffer(vk.dev, buf, nullptr);
    vkFreeMemory(vk.dev, mem, nullptr);
    return true;
}

static bool load(const char* path, Ffx& f)
{
    void* h = lib_open(path);
    CHECK(h, "cannot load %s", path);
    f.create = (PfnCreate)lib_sym(h, "ffxCreateContext");
    f.destroy = (PfnDestroy)lib_sym(h, "ffxDestroyContext");
    f.configure = (PfnConfigure)lib_sym(h, "ffxConfigure");
    f.query = (PfnQuery)lib_sym(h, "ffxQuery");
    f.dispatch = (PfnDispatch)lib_sym(h, "ffxDispatch");
    CHECK(f.create && f.destroy && f.configure && f.query && f.dispatch, "missing exports in %s", path);
    printf("loaded %s: 5 entry points\n", path);
    return true;
}

static FfxApiResource res(const Img& img, uint32_t state)
{
    return ffxApiGetResourceVK((void*)img.image, ffxApiGetImageResourceDescriptionVK(img.image, img.info, 0), state);
}

static void print_versions(const Ffx& f, uint64_t createType, VkDeviceContext* dc)
{
    uint64_t count = 0;
    ffxQueryDescGetVersions q{};
    q.header.type = FFX_API_QUERY_DESC_TYPE_GET_VERSIONS;
    q.createDescType = createType;
    q.device = dc;
    q.outputCount = &count;
    f.query(nullptr, &q.header);
    std::vector<uint64_t> ids(count);
    std::vector<const char*> names(count);
    q.versionIds = ids.data();
    q.versionNames = names.data();
    f.query(nullptr, &q.header);
    for (uint64_t i = 0; i < count; i++) printf("  version %s (id 0x%llx)\n", names[i], (unsigned long long)ids[i]);
}

static const uint32_t RW = 960, RH = 540, DW = 1920, DH = 1080;

static bool test_upscaler(const Vk& vk, const char* path)
{
    Ffx f{};
    if (!load(path, f)) return false;
    VkDeviceContext dc{vk.dev, vk.phys, vkGetDeviceProcAddr};
    print_versions(f, FFX_API_CREATE_CONTEXT_DESC_TYPE_UPSCALE, &dc);

    ffxCreateBackendVKDesc be{};
    be.header.type = FFX_API_CREATE_CONTEXT_DESC_TYPE_BACKEND_VK;
    be.deviceContext = dc;
    ffxCreateContextDescUpscale cd{};
    cd.header.type = FFX_API_CREATE_CONTEXT_DESC_TYPE_UPSCALE;
    cd.header.pNext = &be.header;
    cd.flags = FFX_UPSCALE_ENABLE_AUTO_EXPOSURE;
    cd.maxRenderSize = {RW, RH};
    cd.maxUpscaleSize = {DW, DH};
    cd.fpMessage = ffx_msg;
    ffxContext ctx = nullptr;
    ffxReturnCode_t rc = f.create(&ctx, &cd.header, nullptr);
    CHECK(rc == FFX_API_RETURN_OK, "upscaler ffxCreateContext = %u", rc);
    printf("upscaler context created\n");

    Img color, depth, mv, out;
    if (!make_image(vk, color, VK_FORMAT_R16G16B16A16_SFLOAT, RW, RH, 0) ||
        !make_image(vk, depth, VK_FORMAT_R32_SFLOAT, RW, RH, 0) ||
        !make_image(vk, mv, VK_FORMAT_R16G16_SFLOAT, RW, RH, 0) ||
        !make_image(vk, out, VK_FORMAT_R16G16B16A16_SFLOAT, DW, DH, VK_IMAGE_USAGE_STORAGE_BIT))
        return false;
    VkCommandBuffer cb = begin(vk);
    clear(cb, color, 0.5f, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    clear(cb, depth, 0.5f, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    clear(cb, mv, 0.0f, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    clear(cb, out, 0.0f, VK_IMAGE_LAYOUT_GENERAL);
    if (!submit(vk, cb)) return false;

    for (int frame = 0; frame < 4; frame++) {
        cb = begin(vk);
        ffxDispatchDescUpscale d{};
        d.header.type = FFX_API_DISPATCH_DESC_TYPE_UPSCALE;
        d.commandList = cb;
        d.color = res(color, FFX_API_RESOURCE_STATE_COMPUTE_READ);
        d.depth = res(depth, FFX_API_RESOURCE_STATE_COMPUTE_READ);
        d.motionVectors = res(mv, FFX_API_RESOURCE_STATE_COMPUTE_READ);
        d.output = res(out, FFX_API_RESOURCE_STATE_UNORDERED_ACCESS);
        d.jitterOffset = {frame * 0.25f - 0.375f, 0.125f};
        d.motionVectorScale = {(float)RW, (float)RH};
        d.renderSize = {RW, RH};
        d.upscaleSize = {DW, DH};
        d.frameTimeDelta = 33.3f;
        d.preExposure = 1.0f;
        d.reset = frame == 0;
        d.cameraNear = 0.1f;
        d.cameraFar = 1000.0f;
        d.cameraFovAngleVertical = 1.0f;
        d.viewSpaceToMetersFactor = 1.0f;
        rc = f.dispatch(&ctx, &d.header);
        CHECK(rc == FFX_API_RETURN_OK, "upscaler ffxDispatch = %u (frame %d)", rc, frame);
        if (!submit(vk, cb)) return false;
    }
    double avg;
    int bad;
    if (!read_back(vk, out, avg, bad)) return false;
    printf("upscaler: 4 frames dispatched, output %ux%u average %.3f (input 0.5), %d NaN/Inf\n", DW, DH, avg, bad);
    CHECK(bad == 0 && avg > 0.4 && avg < 0.6, "upscaler output is wrong");
    rc = f.destroy(&ctx, nullptr);
    CHECK(rc == FFX_API_RETURN_OK, "upscaler ffxDestroyContext = %u", rc);
    printf("upscaler: PASS\n");
    return true;
}

static bool test_framegen(const Vk& vk, const char* path)
{
    Ffx f{};
    if (!load(path, f)) return false;
    VkDeviceContext dc{vk.dev, vk.phys, vkGetDeviceProcAddr};
    print_versions(f, FFX_API_CREATE_CONTEXT_DESC_TYPE_FRAMEGENERATION, &dc);

    ffxCreateBackendVKDesc be{};
    be.header.type = FFX_API_CREATE_CONTEXT_DESC_TYPE_BACKEND_VK;
    be.deviceContext = dc;
    ffxCreateContextDescFrameGeneration cd{};
    cd.header.type = FFX_API_CREATE_CONTEXT_DESC_TYPE_FRAMEGENERATION;
    cd.header.pNext = &be.header;
    cd.flags = 0;
    cd.displaySize = {DW, DH};
    cd.maxRenderSize = {RW, RH};
    cd.backBufferFormat = FFX_API_SURFACE_FORMAT_R8G8B8A8_UNORM;
    ffxContext ctx = nullptr;
    ffxReturnCode_t rc = f.create(&ctx, &cd.header, nullptr);
    CHECK(rc == FFX_API_RETURN_OK, "frame generation ffxCreateContext = %u", rc);
    printf("frame generation context created\n");

    Img present, depth, mv, out;
    if (!make_image(vk, present, VK_FORMAT_R8G8B8A8_UNORM, DW, DH, 0) ||
        !make_image(vk, depth, VK_FORMAT_R32_SFLOAT, RW, RH, 0) ||
        !make_image(vk, mv, VK_FORMAT_R16G16_SFLOAT, RW, RH, 0) ||
        !make_image(vk, out, VK_FORMAT_R8G8B8A8_UNORM, DW, DH, VK_IMAGE_USAGE_STORAGE_BIT))
        return false;
    VkCommandBuffer cb = begin(vk);
    clear(cb, present, 0.5f, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    clear(cb, depth, 0.5f, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    clear(cb, mv, 0.0f, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    clear(cb, out, 0.0f, VK_IMAGE_LAYOUT_GENERAL);
    if (!submit(vk, cb)) return false;

    for (uint64_t frame = 0; frame < 4; frame++) {
        ffxConfigureDescFrameGeneration c{};
        c.header.type = FFX_API_CONFIGURE_DESC_TYPE_FRAMEGENERATION;
        c.frameGenerationEnabled = true;
        c.generationRect = {0, 0, (int)DW, (int)DH};
        c.frameID = frame;
        c.flags = FFX_FRAMEGENERATION_FLAG_NO_SWAPCHAIN_CONTEXT_NOTIFY;  // no swap chain: we dispatch ourselves
        rc = f.configure(&ctx, &c.header);
        CHECK(rc == FFX_API_RETURN_OK, "frame generation ffxConfigure = %u", rc);

        cb = begin(vk);
        ffxDispatchDescFrameGenerationPrepare p{};
        p.header.type = FFX_API_DISPATCH_DESC_TYPE_FRAMEGENERATION_PREPARE;
        p.frameID = frame;
        p.commandList = cb;
        p.renderSize = {RW, RH};
        p.motionVectorScale = {(float)RW, (float)RH};
        p.frameTimeDelta = 33.3f;
        p.cameraNear = 0.1f;
        p.cameraFar = 1000.0f;
        p.cameraFovAngleVertical = 1.0f;
        p.viewSpaceToMetersFactor = 1.0f;
        p.depth = res(depth, FFX_API_RESOURCE_STATE_COMPUTE_READ);
        p.motionVectors = res(mv, FFX_API_RESOURCE_STATE_COMPUTE_READ);
        rc = f.dispatch(&ctx, &p.header);
        CHECK(rc == FFX_API_RETURN_OK, "frame generation prepare ffxDispatch = %u (frame %d)", rc, (int)frame);

        ffxDispatchDescFrameGeneration g{};
        g.header.type = FFX_API_DISPATCH_DESC_TYPE_FRAMEGENERATION;
        g.commandList = cb;
        g.presentColor = res(present, FFX_API_RESOURCE_STATE_COMPUTE_READ);
        g.outputs[0] = res(out, FFX_API_RESOURCE_STATE_UNORDERED_ACCESS);
        g.numGeneratedFrames = 1;
        g.reset = frame == 0;
        g.backbufferTransferFunction = FFX_API_BACKBUFFER_TRANSFER_FUNCTION_SRGB;
        g.minMaxLuminance[0] = 0.0f;
        g.minMaxLuminance[1] = 1000.0f;
        g.generationRect = {0, 0, (int)DW, (int)DH};
        g.frameID = frame;
        rc = f.dispatch(&ctx, &g.header);
        CHECK(rc == FFX_API_RETURN_OK, "frame generation ffxDispatch = %u (frame %d)", rc, (int)frame);
        if (!submit(vk, cb)) return false;
    }
    double avg;
    int bad;
    if (!read_back(vk, out, avg, bad)) return false;
    printf("frame generation: 4 frames, generated frame %ux%u average %.3f (input 0.5)\n", DW, DH, avg);
    CHECK(avg > 0.4 && avg < 0.6, "generated frame is wrong");
    ffxConfigureDescFrameGeneration off{};
    off.header.type = FFX_API_CONFIGURE_DESC_TYPE_FRAMEGENERATION;
    off.flags = FFX_FRAMEGENERATION_FLAG_NO_SWAPCHAIN_CONTEXT_NOTIFY;
    off.frameID = 4;
    f.configure(&ctx, &off.header);
    rc = f.destroy(&ctx, nullptr);
    CHECK(rc == FFX_API_RETURN_OK, "frame generation ffxDestroyContext = %u", rc);
    printf("frame generation: PASS\n");
    return true;
}

int main(int argc, char** argv)
{
    setvbuf(stdout, nullptr, _IONBF, 0);
    if (argc < 2) {
        printf("usage: ffx_smoke <upscaler library> [<frame generation library>]\n");
        return 2;
    }
    Vk vk;
    if (!vk_init(vk)) return 1;
    test_upscaler(vk, argv[1]);
    if (argc > 2) test_framegen(vk, argv[2]);
    vkDeviceWaitIdle(vk.dev);
    if (g_vk_errors) {
        printf("FAIL: %d Vulkan validation errors\n", g_vk_errors);
        g_fail = 1;
    }
    printf(g_fail ? "RESULT: FAIL\n" : "RESULT: PASS\n");
    return g_fail;
}
