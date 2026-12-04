// Written for Demon's Souls (dlssg_files.hpp).
#include "dlssg_files.hpp"

#include "path_utf8.hpp"
#include "setup_engine.hpp"
#include "settings.hpp"
#include "setup_protocol.hpp"
#include "setup_slot.hpp"

#include <cstdio>
#include <cstdlib>
#include <string>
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

namespace ui::dlssg {
namespace {

namespace fs = std::filesystem;

constexpr char kBridge[] = "des_sl_bridge.dll";
constexpr char kInterposer[] = "sl.interposer.dll";
constexpr char kModel[] = "nvngx_dlssg.dll";

fs::path from_utf8(const std::string& s) {
    return fs::path(std::u8string(s.begin(), s.end()));
}

bool is_file(const fs::path& p) {
    std::error_code ec;
    return fs::is_regular_file(p, ec);
}

struct Job {
    setup::Engine engine;  // (destroyed after nothing it reads: its end stops the process)
    setup::Status status;
    Step step = Step::Idle;
    bool waiting = false;                // step is asked for, and the engine is another job's: poll() starts it
    std::vector<std::string> waitingArgs;
    fs::path licence;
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
        std::fprintf(stderr, "[ui] DLSS frame generation: the job could not start (%s)\n", j.why.c_str());
        return false;
    }
    j.step = step;
    std::fprintf(stderr, "[ui] DLSS frame generation: the %s job started\n", step == Step::Licence ? "licence" : "build");
    return true;
}

bool start(Step step, const std::vector<std::string>& what) {
    Job& j = job();
#ifdef _WIN32
    if (j.step != Step::Idle) return false;
    j.why.clear();
    j.licence.clear();
    j.status = {};
    std::vector<std::string> args = {"dlssg", "--data", path_utf8(setup::data_dir())};
    args.insert(args.end(), what.begin(), what.end());
    // A developer's test knob, not a setting: the bridge's source folder when the source tree has none at the default
    // place yet (tools/setup/des_setup/dlssg.py --bridge).
    if (const char* src = std::getenv("DES_SL_BRIDGE_SRC"); src && *src) {
        args.push_back("--bridge");
        args.push_back(src);
    }
    // The other job holds the engine: wait for it, never fail with "Setup is already running." (poll() starts this one).
    if (!setup::slot_take()) {
        j.step = step;
        j.waiting = true;
        j.waitingArgs = std::move(args);
        std::fprintf(stderr, "[ui] DLSS frame generation: the %s job waits for the other setup job\n",
                     step == Step::Licence ? "licence" : "build");
        return true;
    }
    return launch(j, step, args);
#else
    (void)step;
    (void)what;
    j.why = "Windows only";
    return false;
#endif
}

}  // namespace

fs::path built_dir() {
    const fs::path& data = setup::data_dir();
    return data.empty() ? fs::path() : data / "streamline";
}

fs::path dir() {
    if (settings::sl_dir_given())
        if (const char* given = std::getenv("RSX_SL_DIR"); given && *given) return from_utf8(given);
    return built_dir();
}

bool capable_gpu() {
#ifdef _WIN32
    constexpr unsigned kNvidia = 0x10DE;
    constexpr unsigned kFirstRtx40 = 0x2680;  // AD102, the first Ada chip; Ampere's are all below it
    static const bool found = [] {
        if (const char* id = std::getenv("DES_RENDERER_GPU_ID"); id && *id) {  // (settings.cpp's test stand-in)
            unsigned vendor = 0, device = 0;
            return std::sscanf(id, "%x:%x", &vendor, &device) == 2 && vendor == kNvidia && device >= kFirstRtx40;
        }
        IDXGIFactory1* factory = nullptr;
        if (FAILED(CreateDXGIFactory1(__uuidof(IDXGIFactory1), reinterpret_cast<void**>(&factory)))) return false;
        bool any = false;
        IDXGIAdapter1* adapter = nullptr;
        for (UINT i = 0; !any && factory->EnumAdapters1(i, &adapter) != DXGI_ERROR_NOT_FOUND; i++) {
            DXGI_ADAPTER_DESC1 d{};
            if (SUCCEEDED(adapter->GetDesc1(&d)) && !(d.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) && d.VendorId == kNvidia &&
                d.DeviceId >= kFirstRtx40)
                any = true;
            adapter->Release();
        }
        factory->Release();
        return any;
    }();
    return found;
#else
    return false;
#endif
}

bool skipped() {
    const Job& j = job();
    return !j.status.steps.empty() && j.status.steps.front().state == setup::Status::State::Skipped;
}

bool present() {
#ifdef _WIN32
    const fs::path folder = dir();
    return !folder.empty() && is_file(folder / kBridge) && is_file(folder / kInterposer) && is_file(folder / kModel);
#else
    return false;
#endif
}

bool fetch_licence() {
    return start(Step::Licence, {"--licence"});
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
    const Step was = j.step;
    j.step = Step::Idle;
    const setup::Status& s = j.status;
    if (s.result == "stopped") return Result::None;
    if (s.result == "ok") {
        if (was == Step::Build) return Result::Built;
        if (!s.file.empty()) {
            j.licence = from_utf8(s.file);
            return Result::Licence;
        }
        j.why = "setup gave no licence text";
    } else {
        j.why = s.errorText.empty() ? std::string("setup stopped") : s.errorText;
    }
    std::fprintf(stderr, "[ui] DLSS frame generation: the job failed (%s)\n", j.why.c_str());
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
    return j.status.progress == "dlssg" ? static_cast<int>(j.status.progressN) : 0;
}

fs::path licence() {
    return job().licence;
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

}  // namespace ui::dlssg
