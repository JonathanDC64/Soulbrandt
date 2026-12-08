// Written for Demon's Souls. What DLSS (Settings > Picture > Upscaler, RSX_AA=5) needs on this PC: the runtime loads
// des_dlss_bridge.dll and NVIDIA's nvngx_dlss.dll from RSX_DLSS_DIR. Neither is in the zip. They come from setup's
// `dlss` job (tools/setup/des_setup/dlss.py), which fetches NVIDIA's DLSS files from GitHub at a pinned commit (each
// checked by size and SHA-256) and builds the bridge from our source, but only after the player has accepted NVIDIA's
// licence (nvidia_licence.hpp: one screen for DLSS and for its frame generation): accepting passes the pinned
// text's SHA-256 to build(), which the job checks. Nothing here runs, reads or writes until build() is called
// (present() only looks for the two files).
//
// One job at a time, on setup's engine (setup_engine.hpp) as a child process; the UI reads it once a frame (poll).
#pragma once

#include <filesystem>
#include <string>

namespace ui::dlss {

// The folder the files are in: RSX_DLSS_DIR when the player set it before the start (settings::dlss_dir_given; their own
// wins, and no job ever runs for it), else dlss in setup's data folder, where the
// job puts them.
std::filesystem::path dir();

// Both files are in dir(): on Linux des_dlss_bridge.so and NVIDIA's libnvidia-ngx-dlss.so.<version>. Windows and Linux
// (false on a Mac). A few stat calls.
bool present();

// The Vulkan renderer's DLSS frame generation can load its files: present(), and NVIDIA's frame generation model
// (nvngx_dlssg.dll; libnvidia-ngx-dlssg.so.<version> on Linux) beside them, which the same job puts there. Windows and
// Linux (false on a Mac).
bool fg_present();

// An NVIDIA graphics adapter (vendor 0x10DE) with a PCI device ID of at least min_device is in this PC: a hardware
// adapter of DXGI's on Windows, a display controller on Linux's PCI bus (/sys/bus/pci/devices); never on a Mac.
// DES_RENDERER_GPU_ID=<vendor>:<device> in hex stands in for it, in tests. Asked each call (nvidia_gpu() and
// dlssg::capable_gpu() keep their answers).
bool nvidia_adapter(unsigned min_device);

// The PC has an NVIDIA graphics adapter (nvidia_adapter(0)). Not whether it is an RTX: the renderer falls back to TAA
// with a log line on a card without DLSS. Asked once.
bool nvidia_gpu();

// The job's downloads, in MB, as the rows' help and setup's window say them: dlss.json's sizes for this platform, with
// the Vulkan headers the bridge is built with.
#ifdef _WIN32
inline constexpr int kDownloadMb = 72;
#else
inline constexpr int kDownloadMb = 69;
#endif

enum class Step { Idle, Build };

// Starts the job that fetches the files and builds the bridge, once `licence` (the pinned text's SHA-256) is accepted.
// The job refuses a sum that is not the pinned text's. False, with why(), when it cannot start (a Mac, setup's
// files or Python missing, a job running already). A job that finds setup's engine taken by the other job waits for it.
bool build(const std::string& licence);

// The job's end, once, as the frame hook reads it (the UI thread).
enum class Result {
    None,     // nothing ended (or the job was stopped)
    Built,    // build is done: the files are in place
    Failed,   // it failed: why()
};
Result poll();

bool skipped();                       // after Built: the job found everything current and did nothing
Step step();                          // what runs now
bool busy();                          // a job runs
int permille();                       // the build's progress, 0 to 1000 (the downloads are the first 900)
std::string why();                    // after Failed: a short reason, or why a start failed
std::filesystem::path built_dir();    // where the job puts the files (setup's data folder's dlss)
// Ends a job and waits for it. What it fetched stays, to carry on from.
void stop();

}  // namespace ui::dlss
