// The providers the upscaler library offers (AMD's DLLs each have such a list; it is not in the SDK).
#include "api/internal/ffx_provider.h"
#include "upscalers/fsr3/include/ffx_provider_fsr3upscale.h"

static ffxProvider* const s_providers[] = {
    &ffxProvider_FSR3Upscale::GetInstance(),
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
