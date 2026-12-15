// Written for Demon's Souls (android_send_window.hpp).
#include "android_send_window.hpp"

#include "android_copy_window.hpp"
#include "android_send.hpp"
#include "path_utf8.hpp"
#include "report.hpp"
#include "setup_engine.hpp"
#include "setup_window.hpp"
#include "sound.hpp"
#include "ui.hpp"

#include <memory>
#include <string>
#include <utility>

namespace ui {

SetupAndroidWindow::SetupAndroidWindow() : SetupPage("setup-android") {
    mBody = append(content(), "setup-body");
    set_hints({{"cross", nullptr, "Select"}, {"circle", nullptr, "Back"}});
    draw();
}

void SetupAndroidWindow::draw() {
    using S = RailStep::State;
    const bool ready = android_send::ready();
    const setup::Launch launch = setup::launch_state();
    mActions.clear();  // (their listeners go before their elements)
    clear_children(mBody);
    set_heading("Play on Android", "On an Android phone or handheld with Android 13 or newer. The phone's files are "
                                   "made from the game set up on this PC.");
    auto* box = panel(mBody);
    if (launch.state == setup::State::Ready)
        found(box, "setup-ok", "Your game",
              "Set up on this PC" + (launch.game.empty() ? std::string(".") : ", from " + path_utf8(launch.game) + "."));
    else if (launch.state == setup::State::AndroidOnly && launch.androidCurrent)  // (the PC's part not built: docs/203)
        found(box, "setup-ok", "Your game", "Set up for your phone.");
    else
        found(box, "setup-info", "Your game", "Set up the game on this PC first.");
    if (ready)
        found(box, "setup-ok", "The folder for your phone",
              std::string(android_send::kFolder) + ", in " +
                  path_utf8(std::filesystem::path(android_send::copy_folder()).make_preferred()) + ".");
    else
        found(box, "setup-info", "The folder for your phone",
              "Prepare for Android builds the game's code for phones and puts the game in a folder to copy onto the "
              "phone. The first time takes a while; after that, only what changed.");
    auto* steps = append(callout(mBody, "info", ready ? "Next, with your phone" : "Then, with your phone", ""),
                         "setup-guide");
    if (ready && android_send::offered())
        text(steps, "setup-guide-item", "Or, with the phone plugged in, press Copy to my phone to do step 2 for you.");
    int n = 0;
    for (const std::string& step : android_send::steps())
        text(steps, "setup-guide-item", std::to_string(++n) + ". " + step);
    std::vector<Action> actions;
    if (ready && android_send::offered())
        actions.push_back({"Copy to my phone", [] { open_android_copy(); }, Look::Primary});
    if (ready)
        actions.push_back({"Open the folder",
                           [] {
                               play_sound(kSoundItemChange);
                               report::open_local(android_send::copy_folder());
                           },
                           android_send::offered() ? Look::Plain : Look::Primary});
    actions.push_back({"Prepare for Android", [this] { prepare(); }, ready ? Look::Plain : Look::Primary});
    actions.push_back({"Back", [this] { back(); }, Look::Quiet});
    set_buttons(mActions, footer_row(), std::move(actions));
    // (else the Android step stops at once: set up first)
    const bool built = launch.state == setup::State::Ready ||
                       (launch.state == setup::State::AndroidOnly && launch.androidCurrent);
    set_rail({{"Your game", "", built ? S::Done : S::Now},
              {"Build", built ? "Done" : "", built ? S::Done : S::Todo},
              {"Prepare", ready ? "Done" : "", ready ? S::Done : built ? S::Now : S::Todo},
              {"Copy to your phone", "", ready && built ? S::Now : S::Todo}});
}

void SetupAndroidWindow::uncover() {
    SetupPage::uncover();
    draw();
    if (visible() && !button_focused()) focus();
}

bool SetupAndroidWindow::focus() {
    if (asking()) return SetupPage::focus();
    if (!mActions.empty() && mActions[0]->focus()) return true;
    return SetupPage::focus();
}

void SetupAndroidWindow::prepare(bool cover) {
    play_sound(kSoundWindowOpen);
    auto window = std::make_unique<SetupWindow>(SetupWindow::Props{.command = android_send::prepare_command()});
    if (cover) push(std::move(window));
    else push_document(std::move(window));
}

std::vector<std::vector<Button*>> SetupAndroidWindow::nav_lines() const {
    return {line(mActions)};
}

void SetupAndroidWindow::back() {
    play_sound(kSoundWindowClose);
    pop();
}

void open_android_send(bool prepare_now) {
    Document& page = push_document(std::make_unique<SetupAndroidWindow>());
    if (prepare_now) static_cast<SetupAndroidWindow&>(page).prepare(false);
}

}  // namespace ui
