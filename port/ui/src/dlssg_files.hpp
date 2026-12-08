// Written for Demon's Souls. What NVIDIA's DLSS frame generation (Settings > Picture > Frame generation, RSX_FG=2)
// needs on this PC: the runtime loads des_sl_bridge.dll, NVIDIA's Streamline (sl.interposer.dll and its plugins) and
// nvngx_dlssg.dll from RSX_SL_DIR. None of them is in the zip. They come from setup's `dlssg` job
// (tools/setup/des_setup/dlssg.py), which fetches about 9 MB of NVIDIA's files from GitHub (each checked by size and
// SHA-256) and builds the bridge from our source, but only after the player has accepted NVIDIA's licences
// (nvidia_licence.hpp: one screen for DLSS and for its frame generation): accepting passes the pinned texts' SHA-256 to
// build(), which the job checks. Nothing here runs, reads or writes until build() is called (present() only looks for
// the files).
//
// One job at a time, on setup's engine (setup_engine.hpp) as a child process; the UI reads it once a frame (poll).
#pragma once

#include <filesystem>
#include <string>

namespace ui::dlssg {

// The folder the files are in: RSX_SL_DIR when the player set it before the start (settings::sl_dir_given; their own
// wins, and no job ever runs for it), else streamline in setup's data folder, where the job puts them.
std::filesystem::path dir();

// The bridge, Streamline's interposer and NVIDIA's frame generation model are in dir(). Windows only (false elsewhere).
// A few stat calls.
bool present();

// The PC has an NVIDIA graphics adapter that makes frames with DLSS: an RTX 40 or newer (Ada's first chip has device ID
// 0x2680 and every later one is above it; DES_RENDERER_GPU_ID=<vendor>:<device> in hex stands in for it, in tests). The
// runtime asks Streamline too and falls back with a log line. Asked once (dlss::nvidia_adapter: Windows and Linux, never a
// Mac). On Linux it says whether the Vulkan renderer's DLSS frame generation can run; Streamline is Windows only.
bool capable_gpu();

enum class Step { Idle, Build };

// Starts the job that fetches the files and builds the bridge, once `licence` (the pinned texts' SHA-256) is accepted.
// The job refuses a sum that is not the pinned one. False, with why(), when it cannot start (not Windows, setup's files
// or Python missing, a job running already). A job that finds setup's engine taken by the other job waits for it.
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
std::filesystem::path built_dir();    // where the job puts the files (setup's data folder's streamline)
// Ends a job and waits for it. What it fetched stays, to carry on from.
void stop();

}  // namespace ui::dlssg
