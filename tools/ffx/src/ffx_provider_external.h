// AMD's source uses a driver-side provider (ffxProviderExternal, std::optional by value in ffx_api.cpp and
// ffx_provider.h) that is not in the SDK. This one is never valid, so only the providers built into the
// library are offered. prepare.py includes it in ffx_provider.h right after class ffxProvider.
#pragma once

class ffxProviderExternal : public ffxProvider
{
public:
    ffxProviderExternal(void* device, uint64_t descType) : ffxProvider(0, 0, "none")
    {
        (void)device;
        (void)descType;
    }

    bool Valid() const { return false; }

    bool CanProvide(uint64_t) const override { return false; }
    bool IsSupported(void*) const override { return false; }

    ffxReturnCode_t CreateContext(ffxContext*, ffxCreateContextDescHeader*, Allocator&) override { return FFX_API_RETURN_ERROR; }
    ffxReturnCode_t DestroyContext(ffxContext*, Allocator&) override { return FFX_API_RETURN_ERROR; }
    ffxReturnCode_t Configure(ffxContext*, const ffxConfigureDescHeader*) const override { return FFX_API_RETURN_ERROR; }
    ffxReturnCode_t Query(ffxContext*, ffxQueryDescHeader*) const override { return FFX_API_RETURN_ERROR; }
    ffxReturnCode_t Dispatch(ffxContext*, const ffxDispatchDescHeader*) const override { return FFX_API_RETURN_ERROR; }
};
