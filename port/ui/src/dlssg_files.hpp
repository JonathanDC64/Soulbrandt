// Written for Demon's Souls. What NVIDIA's DLSS frame generation (Settings > Picture > Frame generation, RSX_FG=2)
// needs on this PC: the runtime loads des_sl_bridge.dll, NVIDIA's Streamline (sl.interposer.dll and its plugins) and
// nvngx_dlssg.dll from RSX_SL_DIR. None of them is in the zip. They come from setup's `dlssg` job
// (tools/setup/des_setup/dlssg.py), which fetches about 9 MB of NVIDIA's files from GitHub (each checked by size and
// SHA-256) and builds the bridge from our source, but only after the player has accepted NVIDIA's licences: first the
// job fetches the licence text alone (fetch_licence), the page shows it, and accepting passes the text's SHA-256 back
// (build). Nothing here runs, reads or writes until one of those is called (present() only looks for the files).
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
// runtime asks Streamline too and falls back with a log line. Windows only (false elsewhere); asked once.
bool capable_gpu();

enum class Step { Idle, Licence, Build };

// Starts the job that fetches NVIDIA's licence text. False, with why(), when the job cannot start (not Windows, setup's
// files or Python missing, a job running already).
bool fetch_licence();
// Starts the job that fetches the files and builds the bridge, once `licence` (the SHA-256 of the text shown) is
// accepted. The job refuses a sum that is not the pinned text's. False, with why(), as above.
bool build(const std::string& licence);

// The job's end, once, as the frame hook reads it (the UI thread).
enum class Result {
    None,     // nothing ended
    Licence,  // fetch_licence is done: licence() is the text's file
    Built,    // build is done: the files are in place
    Failed,   // either failed: why()
};
Result poll();

bool skipped();                       // after Built: the job found everything current and did nothing
Step step();                          // what runs now
bool busy();                          // a job runs
int permille();                       // the build's progress, 0 to 1000 (the downloads are the first 900)
std::filesystem::path licence();      // after Result::Licence: NVIDIA's licence text
std::string why();                    // after Failed: a short reason, or why a start failed
std::filesystem::path built_dir();    // where the job puts the files (setup's data folder's streamline)
// Ends a job and waits for it. What it fetched stays, to carry on from.
void stop();

}  // namespace ui::dlssg
