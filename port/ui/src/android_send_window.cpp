// Written for Demon's Souls (android_send_window.hpp).
#include "android_send_window.hpp"

#include "android_send.hpp"
#include "modal.hpp"
#include "report.hpp"
#include "setup_window.hpp"
#include "sound.hpp"
#include "ui.hpp"

#include <memory>
#include <string>
#include <utility>

namespace ui {
namespace {

std::string page_text() {
    std::string text = "Play on an Android phone or handheld (Android 13 or newer) with the game set up on this PC. "
                       "Prepare for Android builds the game's code for phones and a folder to copy onto the phone. The "
                       "first time takes a while; after that, only what changed.\n\n";
    text += android_send::ready() ? "The folder is ready. Then:" : "Then:";
    int n = 0;
    for (const std::string& step : android_send::steps()) text += "\n" + std::to_string(++n) + ". " + step;
    return text;
}

// Setup's progress page with the Android step, over the page (which shows again when it closes). cover: the page is
// up, so it is hidden under it; else (the page just pushed, a test) it goes on top.
void prepare(Document& page, bool cover) {
    play_sound(kSoundWindowOpen);
    auto window = std::make_unique<SetupWindow>(SetupWindow::Props{.command = android_send::prepare_command()});
    if (cover) page.push(std::move(window));
    else push_document(std::move(window));
}

class AndroidPage final : public Modal {
public:
    explicit AndroidPage(Props props) : Modal(std::move(props)) {}

    // Back from Prepare for Android: the folder may be ready now.
    void uncover() override {
        set_body(escape_lines(page_text()));
        Modal::uncover();
    }
};

}  // namespace

void open_android_send(bool prepare_now) {
    Document& page = push_document(std::make_unique<AndroidPage>(Modal::Props{
        .title = "Android",
        .bodyRml = escape_lines(page_text()),
        .actions = {ModalAction{.label = "Prepare for Android", .onPressed = [](Modal& m) { prepare(m, true); }},
                    ModalAction{.label = "Open the folder",
                                .onPressed =
                                    [](Modal&) {
                                        play_sound(kSoundItemChange);
                                        report::open_local(android_send::copy_folder());
                                    },
                                .isDisabled = [] { return !android_send::ready(); }},
                    ModalAction{.label = "Close",
                                .onPressed =
                                    [](Modal& m) {
                                        play_sound(kSoundWindowClose);
                                        m.pop();
                                    }}},
        .isVertical = true,
    }));
    if (prepare_now) prepare(page, false);
}

}  // namespace ui
