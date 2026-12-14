// Written for Demon's Souls (android_send_window.hpp).
#include "android_send_window.hpp"

#include "android_send.hpp"
#include "modal.hpp"
#include "report.hpp"
#include "sound.hpp"
#include "ui.hpp"

#include <chrono>
#include <memory>
#include <string>
#include <utility>

namespace ui {
namespace {

// Before a send: what it does, and what it does not find yet.
std::string intro() {
    std::string text =
        "Sends the Android app and this game to your phone or handheld over a USB cable, then starts it there. Turn "
        "on USB debugging on it first (Settings, About phone: tap Build number 7 times; then Developer options, USB "
        "debugging). Keep this page open until it says Done.";
    std::string need;
    for (const std::string& n : android_send::missing()) need += (need.empty() ? "" : ", ") + n;
    if (!need.empty()) text += "\n\nNot found yet: " + need + ".";
    return text;
}

void close_page(Modal& m) {
    android_send::stop();
    m.pop();
}

// The steps as they go, read five times a second.
class AndroidSendWindow final : public Modal {
public:
    explicit AndroidSendWindow(Props props) : Modal(std::move(props)) {}

    void update() override {
        const auto now = std::chrono::steady_clock::now();
        if (now >= mNext && !pending_close()) {
            mNext = now + std::chrono::milliseconds(200);
            const android_send::Status s = android_send::status();
            if (!s.lines.empty()) {
                std::string text;
                for (const std::string& l : s.lines) text += (text.empty() ? "" : "\n") + l;
                if (text != mShown) {
                    mShown = text;
                    set_body(escape_lines(text));
                }
            }
        }
        Modal::update();
    }

private:
    std::chrono::steady_clock::time_point mNext{};
    std::string mShown;
};

}  // namespace

void open_android_send() {
    push_document(std::make_unique<AndroidSendWindow>(Modal::Props{
        .title = "Android",
        .bodyRml = escape_lines(intro()),
        .actions = {ModalAction{.label = "Install on my Android device",
                                .onPressed =
                                    [](Modal&) {
                                        play_sound(kSoundItemEnable);
                                        android_send::start();
                                    },
                                .isDisabled =
                                    [] { return android_send::status().state == android_send::State::Running; }},
                    ModalAction{.label = "I'll copy it myself",
                                .onPressed =
                                    [](Modal&) {
                                        play_sound(kSoundItemChange);
                                        report::open_local(android_send::folder());
                                    }},
                    ModalAction{.label = "Close",
                                .onPressed =
                                    [](Modal& m) {
                                        play_sound(kSoundWindowClose);
                                        close_page(m);
                                    }}},
        .onDismiss = close_page,
        .isVertical = true,
    }));
}

}  // namespace ui
