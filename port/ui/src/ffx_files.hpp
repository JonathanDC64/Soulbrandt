// Written for Demon's Souls. The files FSR 3.1 needs (Settings > Picture > Upscaler, Frame generation): the runtime
// loads them from RSX_FFX_DIR. They are not in the zip; they are downloaded when the player says so, the upscaler's and
// frame generation's in one download. On Windows they are AMD's signed binaries from AMD's FidelityFX SDK on GitHub, at
// a pinned commit: a loader and the upscaler, then frame generation, a set per renderer (_dx12 or _vk), and everything
// here is about the renderer's set (the one this process runs, else the one the Renderer row has). On Linux and the Mac
// they are our builds of that SDK's source for the Vulkan renderer (.so or .dylib), the upscaler then frame
// generation, from this project's release (.github/workflows/ffx-archive.yml). Each file is checked against its pinned
// size and SHA-256 before it is put in place. Nothing here runs, reads or writes until start() (present() only looks at
// the files' sizes).
#pragma once

#include <filesystem>
#include <string>

namespace ui::ffx {

// The folder the files are in: RSX_FFX_DIR when set (the player's own wins), else ffx in the data folder, else ffx beside
// the program.
std::filesystem::path dir();

// The upscaler's files (two on Windows, one elsewhere) are in dir() with their pinned sizes. A few stat calls: no
// hashing. (A copy from before frame generation, with those, still runs the upscaler.)
bool present();
// And frame generation's file too.
bool frame_generation_present();

// The commit the files are taken or built from, and AMD's licence for them (its name, and the page it is read at, at
// that commit), for the question that asks before the download. The player's receipt (settings ffx_licence) is the
// commit: a pin that moves asks again.
std::string pinned_commit();
std::string licence_name();
std::string licence_url();

enum class State { Idle, Running, Done, Failed };

// Downloads what is missing, on a thread of its own, into dir(). Does nothing while it runs.
void start();
State state();
unsigned long long progress();  // bytes in place so far, of total()
unsigned long long total();     // all the files' pinned sizes
unsigned long long frame_generation_size();  // frame generation's file's
std::string megabytes(unsigned long long bytes);  // "87 MB", for the questions and texts
std::string why();              // after Failed: a short reason
// Ends a download and waits for its thread. A stopped file's .part stays, to carry on from.
void stop();

}  // namespace ui::ffx
