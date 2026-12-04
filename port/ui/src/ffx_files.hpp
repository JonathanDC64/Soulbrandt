// Written for Demon's Souls. The two files FSR 3.1 needs from AMD (Settings > Picture > Anti-aliasing): the runtime
// loads them from RSX_FFX_DIR. They are not in the zip; they come from AMD's FidelityFX SDK on GitHub, at a pinned
// commit, when the player says so. Each file is checked against its pinned size and SHA-256 before it is put in place.
// Nothing here runs, reads or writes until start() (present() only looks at the two files' sizes).
#pragma once

#include <filesystem>
#include <string>

namespace ui::ffx {

// The folder the files are in: RSX_FFX_DIR when set (the player's own wins), else ffx in the data folder, else ffx beside
// the program.
std::filesystem::path dir();

// Both files are in dir() with their pinned sizes. Windows only (false elsewhere). A few stat calls: no hashing.
bool present();

enum class State { Idle, Running, Done, Failed };

// Downloads what is missing, on a thread of its own, into dir(). Does nothing while it runs. Fails at once with
// "Windows only" elsewhere.
void start();
State state();
unsigned long long progress();  // bytes in place so far, of total()
unsigned long long total();     // both files' pinned sizes
std::string why();              // after Failed: a short reason
// Ends a download and waits for its thread. A stopped file's .part stays, to carry on from.
void stop();

}  // namespace ui::ffx
