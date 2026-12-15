// Written for Demon's Souls. The start screen's Android page (docs/203 section 11, android_send.hpp): what it is for,
// the steps after Prepare for Android, and its buttons: Prepare for Android (setup's progress page with the engine's
// Android step, SetupWindow), Open the folder (once it is made) and Close.
#pragma once

namespace ui {

// prepare: Prepare for Android is pressed at once (a test, DES_UI_OPEN=android-prepare).
void open_android_send(bool prepare = false);

}  // namespace ui
