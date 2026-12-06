// Written for Demon's Souls. The files FSR 3.1 needs from AMD (Settings > Picture > Upscaler, Frame generation): the
// runtime loads them from RSX_FFX_DIR. They are not in the zip; they come from AMD's FidelityFX SDK on GitHub, at a
// pinned commit, when the player says so: the two of the upscaler and the one of frame generation, in one download.
// There is a set per renderer (_dx12 or _vk), and everything here is about the renderer's set: the one this process
// runs, else the one the Renderer row has. Each file is checked against its pinned size and SHA-256 before it is put
// in place. Nothing here runs, reads or writes until start() (present() only looks at the files' sizes).
#pragma once

#include <filesystem>
#include <string>

namespace ui::ffx {

// The folder the files are in: RSX_FFX_DIR when set (the player's own wins), else ffx in the data folder, else ffx beside
// the program.
std::filesystem::path dir();

// The upscaler's two files are in dir() with their pinned sizes. Windows only (false elsewhere). A few stat calls: no
// hashing. (A copy from before frame generation, with those two, still runs the upscaler.)
bool present();
// And frame generation's file too.
bool frame_generation_present();

// The commit the files are taken from, and AMD's licence for them (its name, and the page it is read at, at that commit),
// for the question that asks before the download. The player's receipt (settings ffx_licence) is the commit: a pin that
// moves asks again.
std::string pinned_commit();
std::string licence_name();
std::string licence_url();

enum class State { Idle, Running, Done, Failed };

// Downloads what is missing, on a thread of its own, into dir(). Does nothing while it runs. Fails at once with
// "Windows only" elsewhere.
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
