// Written for Demon's Souls (dlss_files.hpp).
#include "dlss_files.hpp"

#include "path_utf8.hpp"
#include "setup_engine.hpp"
#include "settings.hpp"
#include "setup_protocol.hpp"
#include "setup_slot.hpp"

#include <cstdio>
#include <cstdlib>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
// (after windows.h)
#include <dxgi.h>
#endif

namespace ui::dlss {
namespace {

namespace fs = std::filesystem;

#ifdef _WIN32
constexpr char kBridge[] = "des_dlss_bridge.dll";
constexpr char kModel[] = "nvngx_dlss.dll";
constexpr char kFgModel[] = "nvngx_dlssg.dll";   // (the Vulkan renderer's DLSS frame generation: dlss.py puts it there too)
#else
// Linux: the bridge's Vulkan half, and NVIDIA's models under NVIDIA's own names, which end in the SDK's version
// (libnvidia-ngx-dlss.so.310.9.16: dlss.py's model_linux and model_fg_linux): these are the names before it.
constexpr char kBridge[] = "des_dlss_bridge.so";
constexpr char kModel[] = "libnvidia-ngx-dlss.so.";
constexpr char kFgModel[] = "libnvidia-ngx-dlssg.so.";
#endif

fs::path from_utf8(const std::string& s) {
    return fs::path(std::u8string(s.begin(), s.end()));
}

bool is_file(const fs::path& p) {
    std::error_code ec;
    return fs::is_regular_file(p, ec);
}

#if defined(_WIN32) || defined(__linux__)
// A model is in `folder`: on Windows its one name; on Linux kModel or kFgModel and a version (digits and dots), so a
// copy dlss.py is putting in place (<name>.part) or has moved aside (<name>.old) is not taken for it.
bool has_model(const fs::path& folder, const char* name) {
#ifdef _WIN32
    return is_file(folder / name);
#else
    const std::string_view start(name);
    std::error_code ec;
    for (fs::directory_iterator it(folder, ec), end; !ec && it != end; it.increment(ec)) {
        const std::string file = it->path().filename().string();
        if (file.size() <= start.size() || file.compare(0, start.size(), start) != 0) continue;
        if (file.find_first_not_of("0123456789.", start.size()) == std::string::npos && is_file(it->path())) return true;
    }
    return false;
#endif
}
#endif

struct Job {
    setup::Engine engine;  // (destroyed after nothing it reads: its end stops the process)
    setup::Status status;
    Step step = Step::Idle;
    bool waiting = false;                // step is asked for, and the engine is another job's: poll() starts it
    std::vector<std::string> waitingArgs;
    std::string why;
};

Job& job() {
    static Job j;  // (its end at exit stops the process and everything it started)
    return j;
}

// Starts the engine on `args` for `step`, which holds the slot (setup_slot.hpp). False, with why, when it cannot start;
// the slot is given back then.
bool launch(Job& j, Step step, const std::vector<std::string>& args) {
    if (!j.engine.start_command(args)) {
        setup::slot_release();
        j.why = j.engine.why().empty() ? "setup could not start" : j.engine.why();
        std::fprintf(stderr, "[ui] DLSS: the job could not start (%s)\n", j.why.c_str());
        return false;
    }
    j.step = step;
    std::fprintf(stderr, "[ui] DLSS: the build job started\n");
    return true;
}

bool start(Step step, const std::vector<std::string>& what) {
    Job& j = job();
#if defined(_WIN32) || defined(__linux__)
    if (j.step != Step::Idle) return false;
    j.why.clear();
    j.status = {};
    std::vector<std::string> args = {"dlss", "--data", path_utf8(setup::data_dir())};
    args.insert(args.end(), what.begin(), what.end());
    // A developer's test knob, not a setting: the bridge's source folder when the source tree has none at the default
    // place yet (tools/setup/des_setup/dlss.py --bridge).
    if (const char* src = std::getenv("DES_DLSS_BRIDGE_SRC"); src && *src) {
        args.push_back("--bridge");
        args.push_back(src);
    }
    // The other job holds the engine: wait for it, never fail with "Setup is already running." (poll() starts this one).
    if (!setup::slot_take()) {
        j.step = step;
        j.waiting = true;
        j.waitingArgs = std::move(args);
        std::fprintf(stderr, "[ui] DLSS: the build job waits for the other setup job\n");
        return true;
    }
    return launch(j, step, args);
#else
    (void)step;
    (void)what;
    j.why = "Windows and Linux only";
    return false;
#endif
}

}  // namespace

fs::path built_dir() {
    const fs::path& data = setup::data_dir();
    return data.empty() ? fs::path() : data / "dlss";
}

fs::path dir() {
    if (settings::dlss_dir_given())
        if (const char* given = std::getenv("RSX_DLSS_DIR"); given && *given) return from_utf8(given);
    return built_dir();
}

bool nvidia_adapter(unsigned min_device) {
    constexpr unsigned kNvidia = 0x10DE;
    if (const char* id = std::getenv("DES_RENDERER_GPU_ID"); id && *id) {  // (settings.cpp's test stand-in)
        unsigned vendor = 0, device = 0;
        return std::sscanf(id, "%x:%x", &vendor, &device) == 2 && vendor == kNvidia && device >= min_device;
    }
#ifdef _WIN32
    IDXGIFactory1* factory = nullptr;
    if (FAILED(CreateDXGIFactory1(__uuidof(IDXGIFactory1), reinterpret_cast<void**>(&factory)))) return false;
    bool any = false;
    IDXGIAdapter1* adapter = nullptr;
    for (UINT i = 0; !any && factory->EnumAdapters1(i, &adapter) != DXGI_ERROR_NOT_FOUND; i++) {
        DXGI_ADAPTER_DESC1 d{};
        if (SUCCEEDED(adapter->GetDesc1(&d)) && !(d.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) && d.VendorId == kNvidia &&
            d.DeviceId >= min_device)
            any = true;
        adapter->Release();
    }
    factory->Release();
    return any;
#elif defined(__linux__)
    // Each PCI function the kernel lists whose class is a display controller (0x03xxxx: VGA or 3D, as a laptop's second
    // GPU is): its vendor and device IDs, which sysfs gives as hex ("0x10de"). No driver or Vulkan is asked.
    std::error_code ec;
    for (fs::directory_iterator it("/sys/bus/pci/devices", ec), end; !ec && it != end; it.increment(ec)) {
        const auto hex = [&](const char* name) -> unsigned long {
            std::FILE* f = std::fopen((it->path() / name).c_str(), "r");
            if (!f) return 0;
            unsigned long v = 0;
            if (std::fscanf(f, "%lx", &v) != 1) v = 0;
            std::fclose(f);
            return v;
        };
        if ((hex("class") >> 16) == 0x03 && hex("vendor") == kNvidia && hex("device") >= min_device) return true;
    }
    return false;
#else
    return false;  // (a Mac: no NVIDIA graphics card runs on one)
#endif
}

bool nvidia_gpu() {
    static const bool found = nvidia_adapter(0);
    return found;
}

bool skipped() {
    const Job& j = job();
    return !j.status.steps.empty() && j.status.steps.front().state == setup::Status::State::Skipped;
}

bool present() {
#if defined(_WIN32) || defined(__linux__)
    const fs::path folder = dir();
    return !folder.empty() && is_file(folder / kBridge) && has_model(folder, kModel);
#else
    return false;
#endif
}

bool fg_present() {
#if defined(_WIN32) || defined(__linux__)
    const fs::path folder = dir();
    return present() && has_model(folder, kFgModel);
#else
    return false;
#endif
}

bool build(const std::string& licence) {
    return start(Step::Build, {"--accept", licence});
}

Result poll() {
    Job& j = job();
    if (j.step == Step::Idle) return Result::None;
    if (j.waiting) {
        if (!setup::slot_take()) return Result::None;
        j.waiting = false;
        const std::vector<std::string> args = std::move(j.waitingArgs);
        if (launch(j, j.step, args)) return Result::None;
        j.step = Step::Idle;
        return Result::Failed;  // (why() says why)
    }
    j.engine.poll(j.status);
    if (!j.status.finished()) return Result::None;
    setup::slot_release();
    j.step = Step::Idle;
    const setup::Status& s = j.status;
    if (s.result == "stopped") return Result::None;
    if (s.result == "ok") return Result::Built;
    j.why = s.errorText.empty() ? std::string("setup stopped") : s.errorText;
    std::fprintf(stderr, "[ui] DLSS: the job failed (%s)\n", j.why.c_str());
    return Result::Failed;
}

Step step() {
    return job().step;
}

bool busy() {
    return job().step != Step::Idle;
}

int permille() {
    const Job& j = job();
    return j.status.progress == "dlss" ? static_cast<int>(j.status.progressN) : 0;
}

std::string why() {
    return job().why;
}

void stop() {
    Job& j = job();
    if (j.waiting) {  // (never started: nothing to end)
        j.waiting = false;
        j.waitingArgs.clear();
        j.step = Step::Idle;
        return;
    }
    j.engine.stop();
}

}  // namespace ui::dlss
