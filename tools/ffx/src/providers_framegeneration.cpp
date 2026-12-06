// The providers the frame generation library offers (AMD's DLLs each have such a list; it is not in the SDK).
// FFX_FG_SWAPCHAIN: AMD's Vulkan frame generation swap chain (paces and presents the made frames).
#include "api/internal/ffx_provider.h"
#include "framegeneration/fsr3/include/ffx_provider_fsr3framegeneration.h"
#if FFX_FG_SWAPCHAIN
#include "framegeneration/fsr3/include/ffx_provider_fsr3framegenerationswapchain.h"
#endif

#if !FFX_FG_SWAPCHAIN
// The Vulkan backend always points its swap chain hook here. Without AMD's swap chain only the
// FFX_FRAMEGENERATION_FLAG_NO_SWAPCHAIN_CONTEXT_NOTIFY route works, and it never calls this.
#include "backend/vk/ffx_vk.h"
FfxErrorCode ffxSetFrameGenerationConfigToSwapchainVK(FfxFrameGenerationConfig const*)
{
    return FFX_ERROR_INVALID_ARGUMENT;
}
#endif

static ffxProvider* const s_providers[] = {
    &ffxProvider_Fsr3FrameGeneration::GetInstance(),
#if FFX_FG_SWAPCHAIN
    &ffxProvider_Fsr3FrameGenerationSwapChain::GetInstance(),
#endif
};

ffxProvider* GetProvider(ffxStructType_t descType, uint64_t overrideId, void* device, std::optional<ffxProviderExternal>& ext)
{
    return GetProvider(descType, overrideId, device, ext, s_providers);
}

uint64_t GetProviderVersions(ffxStructType_t descType, void* device, uint64_t capacity, uint64_t* versionIds, const char** versionNames,
                             std::optional<ffxProviderExternal>& ext)
{
    return GetProviderVersions(descType, device, capacity, versionIds, versionNames, ext, s_providers);
}
