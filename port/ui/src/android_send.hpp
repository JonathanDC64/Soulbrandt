// Written for Demon's Souls. "Install on my Android device" (docs/203 section 7): the PC sends the Android app, the
// game's module for phones, its pipeline lists, the prepared copies and the game folder to a phone on USB with adb,
// then starts the app. adb is the Android SDK's when this PC has one, else Google's platform-tools, downloaded on
// first use and checked against a pinned size and SHA-256 (never bundled). Not on Android itself.
#pragma once

#include <filesystem>
#include <string>
#include <vector>

namespace ui::android_send {

// Setup's android/ folder: des_app.apk, des_game.so and its stamp (des_game.stamp), pso_index/ and spv.zip (the
// shader pack, one file, optional; setup's Android build fills it).
std::filesystem::path folder();
// The folder is there: the start screen shows its Android row.
bool available();
// What a send needs and does not find, each in a few words for the player; empty when all is there.
std::vector<std::string> missing();

enum class State { Idle, Running, Done, Failed };
struct Status {
    State state = State::Idle;
    std::vector<std::string> lines;  // one per step, oldest first; the last is the step running (or why it failed)
};

// Starts the steps on a thread of their own; nothing when they run already.
void start();
// Ends the steps, and the adb server they started (the page's Close). Waits for the thread.
void stop();
Status status();

}  // namespace ui::android_send
