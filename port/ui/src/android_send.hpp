// Written for Demon's Souls. Setup's Android page (docs/203 section 11): "Prepare for Android" runs setup's
// Android step (`des_setup android`, tools/setup/des_setup/android.py: the game's code for phones, the shader pack and
// the folder for the phone), then the player copies that folder onto the phone by hand and installs the app from it.
// No USB debugging and no adb on the player's side (docs/203 section 9): the developer scripts (tools/android/) keep
// those. Windows and Linux; not on Android itself, nor on the Mac yet (docs/203 section 8).
#pragma once

#include <filesystem>
#include <string>
#include <vector>

namespace ui::android_send {

// The folder the player copies onto the phone, named as the app looks for it there (GameActivity.java).
inline constexpr char kFolder[] = "Soulbrandt-Android";  // (the fixed folder name)

// Setup's screens offer Play on Android (its Ready start screen, the end of a build for this PC).
bool offered();
// Setup's data folder's android/copy-to-phone, which holds the one folder kFolder: the folder the page opens.
std::filesystem::path copy_folder();
// kFolder is made: its stamp is in it (setup copies the stamp last).
bool ready();
// The engine's command for Prepare for Android (SetupWindow::Props::command).
std::vector<std::string> prepare_command();
// What the player does after it, a sentence each, in order.
std::vector<std::string> steps();

}  // namespace ui::android_send
