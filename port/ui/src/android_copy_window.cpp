// Written for Demon's Souls (android_copy_window.hpp). The looks are the setup screens' (setup.rcss): a panel with the
// percent and the bar as the build's, a callout for what comes next or what went wrong, the rail with its last step
// ("Copy to your phone") now.
#include "android_copy_window.hpp"

#include "android_send.hpp"
#include "setup_engine.hpp"
#include "sound.hpp"
#include "ui.hpp"
#include "version.hpp"

#include <cstdio>
#include <string>
#include <utility>

namespace ui {

namespace {

using android_copy::Copier;

std::string size_text(uint64_t bytes) {
    char buf[32];
    if (bytes >= (1ull << 30)) std::snprintf(buf, sizeof buf, "%.1f GB", double(bytes) / double(1ull << 30));
    else std::snprintf(buf, sizeof buf, "%llu MB", (unsigned long long)(bytes >> 20));
    return buf;
}

}  // namespace

AndroidCopyWindow::AndroidCopyWindow() : SetupPage("setup-android-copy") {
    mBody = append(content(), "setup-body");
    begin();
}

AndroidCopyWindow::~AndroidCopyWindow() {
    mActions.clear();  // (their listeners go before their elements)
    mCopier.reset();   // (stops the copy; a call still waiting on the phone ends by itself)
}

void AndroidCopyWindow::begin() {
    mCopier = std::make_unique<Copier>(android_copy::system_backend(),
                                       android_send::copy_folder() / android_send::kFolder);
    mCopier->start();
    mShownPhase = Copier::Phase::Idle;
    draw(mCopier->status());
}

void AndroidCopyWindow::put(Rml::Element* element, std::string& shown, const std::string& text) {
    if (shown == text || !element) return;
    shown = text;
    set_text_content(element, text);
}

void AndroidCopyWindow::draw_rail() {
    using S = RailStep::State;
    const Copier::Phase phase = mShownPhase;
    const bool done = phase == Copier::Phase::Done;
    set_rail({{"Your game", "", S::Done},
              {"Build", "Done", S::Done},
              {"Prepare", "Done", S::Done},
              {"Copy to your phone", done ? "Done" : "", done ? S::Done : S::Now}});
}

void AndroidCopyWindow::draw(const Copier::Status& status) {
    using Phase = Copier::Phase;
    mShownPhase = status.phase;
    mShownPhones = status.phones.size();
    mShownAnswered = status.answered;
    mShownPhone = status.phone;
    mActions.clear();  // (their listeners go before their elements)
    clear_children(mBody);
    mPercent = mBytes = mFiles = mBar = nullptr;
    mShownPercent.clear();
    mShownBytes.clear();
    mShownFiles.clear();
    std::vector<Action> actions;
    switch (status.phase) {
        case Phase::Idle:
        case Phase::Finding:
            set_heading("Looking for your phone", "Keep the phone plugged in and unlocked.");
            found(panel(mBody), "setup-info", "Waiting for the phone",
                  "Plug it in with a USB cable and pick File transfer on the phone.");
            actions.push_back({"Cancel", [this] { back(); }, Look::Quiet});
            break;
        case Phase::Choosing: {
            set_heading("Which phone?", "More than one phone is plugged in. Pick the one to copy to.");
            for (size_t i = 0; i < status.phones.size(); ++i)
                actions.push_back({status.phones[i],
                                   [this, i] {
                                       play_sound(kSoundWindowOpen);
                                       mCopier->choose(i);
                                   },
                                   i == 0 ? Look::Primary : Look::Plain});
            actions.push_back({"Cancel", [this] { back(); }, Look::Quiet});
            break;
        }
        case Phase::Copying: {
            if (!status.answered) {
                // (no answer from the phone yet: a phone that answers is here for a moment, one with its "allow
                // access" prompt up or not set to File transfer stays here)
                set_heading("Waiting for your phone",
                            "Keep " + (status.phone.empty() ? std::string("it") : status.phone) +
                                " plugged in and unlocked.");
                auto* steps = append(callout(mBody, "info", "If the copy does not start, on the phone", ""), "setup-guide");
                text(steps, "setup-guide-item", "1. Unlock it.");
                text(steps, "setup-guide-item", "2. In its USB notification, pick File transfer.");
                text(steps, "setup-guide-item", "3. If it asks to allow access to its data, tap Allow.");
                actions.push_back({"Try again", [this] { begin(); }, Look::Plain});
                actions.push_back({"Cancel", [this] { back(); }, Look::Quiet});
                break;
            }
            set_heading("Copying to your phone",
                        status.phone.empty() ? std::string("Keep the phone plugged in and unlocked. The first copy takes a while.")
                                             : "To " + status.phone +
                                                   ". Keep it plugged in and unlocked; the first copy takes a while.");
            auto* box = panel(mBody, true);
            auto* row = append(box, "setup-row");
            mPercent = append(row, "setup-percent");
            mBytes = append(row, "setup-eta");
            mBar = append(box, "progress");
            mBar->SetClass("setup-meter", true);
            mBar->SetAttribute("value", 0.f);
            mFiles = text(box, "setup-note", "");
            actions.push_back({"Cancel", [this] { back(); }, Look::Quiet});
            break;
        }
        case Phase::Done:
            set_heading("Copied to your phone", "The folder is on the phone.");
            found(panel(mBody), "setup-ok", "On the phone",
                  "The game and the app are on the phone, in " + std::string(android_send::kFolder) +
                      ", in its internal storage.");
            {
                auto* steps = append(callout(mBody, "info", "Now, on the phone", ""), "setup-guide");
                text(steps, "setup-guide-item",
                     "1. Open " + std::string(android_send::kFolder) + " in the Files app and tap " +
                         android_send::kFolder + ".apk to install the app.");
                text(steps, "setup-guide-item", "2. Start " + std::string(kProductName) + " and allow access to your files.");
            }
            actions.push_back({"Close", [this] { back(); }, Look::Primary});
            break;
        case Phase::Stopped: {
            using android_copy::Problem;
            const Problem problem = status.result.problem;
            const bool byHand = problem == Problem::NoFolderView || problem == Problem::NoSource;
            if (problem == Problem::NoPhone || problem == Problem::NoStorage)
                set_heading("No phone found", "Plug it in and unlock it, then try again.");
            else if (problem == Problem::NoSpace)
                set_heading("Not enough space on the phone", "Free some space, then try again.");
            else if (problem == Problem::NoSource)
                set_heading("Nothing to copy yet", "Prepare for Android first.");
            else if (problem == Problem::NoFolderView)
                set_heading("Copy it by hand", "This computer cannot copy to the phone for you.");
            else
                set_heading("The copy did not finish", "What is on the phone is kept. A new copy carries on from there.");
            callout(mBody, status.result.problem == android_copy::Problem::Cancelled ? "info" : "err",
                    android_copy::problem_text(status.result), "");
            if (!byHand) actions.push_back({"Try again", [this] { begin(); }, Look::Primary});
            actions.push_back({"Close", [this] { back(); }, byHand ? Look::Primary : Look::Quiet});
            break;
        }
    }
    set_buttons(mActions, footer_row(), std::move(actions));
    set_hints({{"cross", nullptr, "Select"}, {"circle", nullptr, status.phase == Phase::Copying ? "Cancel" : "Back"}});
    draw_rail();
    if (visible() && !button_focused()) focus();
}

void AndroidCopyWindow::tick() {
    if (!mCopier) return;
    const Copier::Status status = mCopier->status();
    if (status.phase != mShownPhase || status.phones.size() != mShownPhones || status.answered != mShownAnswered ||
        status.phone != mShownPhone) {
        draw(status);
        return;
    }
    if (status.phase != Copier::Phase::Copying || !mBar) return;
    const android_copy::Progress& p = status.progress;
    const int tenths = p.total ? int(p.done * 1000 / p.total) : 0;
    put(mPercent, mShownPercent, std::to_string(tenths / 10) + "%");
    put(mBytes, mShownBytes, size_text(p.done) + " of " + size_text(p.total));
    put(mFiles, mShownFiles, std::to_string(p.files_done) + " of " + std::to_string(p.files_total) + " files");
    mBar->SetAttribute("value", float(tenths) / 1000.f);
}

std::vector<std::vector<Button*>> AndroidCopyWindow::nav_lines() const {
    return {line(mActions)};
}

void AndroidCopyWindow::back() {
    play_sound(kSoundWindowClose);
    pop();
}

void open_android_copy() {
    play_sound(kSoundWindowOpen);
    push_document(std::make_unique<AndroidCopyWindow>());
}

}  // namespace ui
