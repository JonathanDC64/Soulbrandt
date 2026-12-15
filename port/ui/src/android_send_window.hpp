// Written for Demon's Souls. "Play on Android", a setup screen (docs/203 section 11, android_send.hpp): for a game
// already set up on this PC (setup's Ready screen, which the launcher's Setup opens, and the end of a build). What it
// is for, the folder for the phone when it is made, the steps after it, and Prepare for Android (setup's progress
// screen with the engine's Android step, SetupWindow), Open the folder (once it is made) and Back. A first setup
// reaches the same step from "Where will you play?" (setup_screens.hpp), after the build.
#pragma once

#include "setup_page.hpp"

#include <vector>

namespace ui {

class SetupAndroidWindow : public SetupPage {
public:
    SetupAndroidWindow();

    void uncover() override;  // (back from Prepare for Android: the folder may be made now)
    bool focus() override;    // (the main button first)
    // Prepare for Android: setup's progress screen with the Android step. cover: this screen is up, so it goes under
    // it; else (it was just pushed, a test) the progress screen goes on top.
    void prepare(bool cover = true);

protected:
    std::vector<std::vector<Button*>> nav_lines() const override;
    void back() override;

private:
    void draw();

    Rml::Element* mBody = nullptr;
    Buttons mActions;
};

// The screen over the documents up (a test: DES_UI_OPEN=android). prepare: Prepare for Android is pressed at once
// (a test, DES_UI_OPEN=android-prepare).
void open_android_send(bool prepare = false);

}  // namespace ui
