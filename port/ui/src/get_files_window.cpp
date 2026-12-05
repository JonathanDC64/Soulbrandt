// Written for Demon's Souls (get_files_window.hpp). The markup and styles are PreworkModal's.
#include "get_files_window.hpp"

#include "ui.hpp"

namespace ui {

GetFilesWindow::GetFilesWindow(Props props) : WindowSmall("modal"), mProps(std::move(props)) {
    auto* header = append(mDialog, "modal-header");
    append_text(append(header, "modal-title"), files::window_title(mProps.kind));
    append(header, "icon")->SetClass("verifying", true);

    auto* body = append(mDialog, "modal-body");
    mBody = body;
    append_text(body, files::window_body(mProps.kind));
    mProgressBox = append(body, "verification-progress");
    mProgress = append(mProgressBox, "progress");
    mProgress->SetClass("info", true);
    mProgress->SetAttribute("value", 0.f);
    mDetail = append(mProgressBox, "small");

    auto* actions = append(mDialog, "modal-actions");
    mHideButton = std::make_unique<Button>(actions, "Hide");
    mHideButton->root()->SetClass("modal-btn", true);
    mHideButton->on_pressed([this] { hide_pressed(); });
    mCancelButton = std::make_unique<Button>(actions, "Cancel");
    mCancelButton->root()->SetClass("modal-btn", true);
    mCancelButton->on_pressed([this] { cancel_pressed(); });
    play_sound(kSoundWindowOpen);
    refresh(files::pick(mProps.kind).view());
}

GetFilesWindow::~GetFilesWindow() {
    if (mProps.closed) mProps.closed();
}

void GetFilesWindow::update() {
    if (!mFinished) {
        const files::View view = files::pick(mProps.kind).view();
        if (view.state == files::View::State::Done) {
            mFinished = true;
            pop();  // (the toast says the engine is on)
        } else {
            refresh(view);
        }
    }
    mHideButton->update();
    mCancelButton->update();
    WindowSmall::update();
}

bool GetFilesWindow::focus() {
    return mHideButton->focus();  // (Hide is the safe one: the download goes on)
}

bool GetFilesWindow::handle_nav_command(Rml::Event& event, NavCommand cmd) {
    if (cmd == NavCommand::Cancel || cmd == NavCommand::Menu) {
        hide_pressed();
        event.StopPropagation();
        return true;
    }
    if (cmd == NavCommand::Left || cmd == NavCommand::Right) {
        if (mFailed) return true;
        Button& to = cmd == NavCommand::Left ? *mHideButton : *mCancelButton;
        if (to.focus()) play_sound(kSoundItemFocus);
        return true;
    }
    return false;
}

void GetFilesWindow::hide_pressed() {
    if (mFinished) return;
    mFinished = true;
    play_sound(kSoundWindowClose);
    if (!mFailed && mProps.hide) mProps.hide();
    pop();
}

void GetFilesWindow::cancel_pressed() {
    if (mFinished || mFailed) return;
    mFinished = true;
    play_sound(kSoundWindowClose);
    if (mProps.cancel) mProps.cancel();
    pop();
}

void GetFilesWindow::refresh(const files::View& view) {
    if (view.state == files::View::State::Failed) {
        if (mFailed) return;
        mFailed = true;
        set_text_content(mBody, view.failure);  // (the bar and its line go with the text they were children of)
        mProgressBox = mProgress = mDetail = nullptr;
        mCancelButton->root()->SetProperty("display", "none");
        mHideButton->set_text("Close");
        return;
    }
    if (mFailed || !mProgress) return;
    mProgress->SetAttribute("value", view.progress.fraction);
    set_text_content(mDetail, view.progress.megabytes + ". " + view.progress.step + ".");
}

}  // namespace ui
