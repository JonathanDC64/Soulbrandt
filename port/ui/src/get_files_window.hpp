// Written for Demon's Souls. The window a pick in Settings > Picture opens when it needs files (DLSS, DLSS Frame
// Generation, FSR 3.1: files_flow.hpp), built like PreworkModal: a title ("Getting DLSS ready"), one line, a bar and a line
// under it with "23 of 63 MB" and what is being done. Two buttons, as the menus' own:
//   Hide    the window closes and the job goes on; the row's note carries the progress and a toast the end.
//   Cancel  the job stops and the setting goes back to what it was before the pick. Files already fetched stay, and a part
//           file may stay so a later try carries on from it.
// Esc and the pad's back button hide it. When the job is done the window closes itself (the toast says the engine is on).
// When it failed, the window says why in a plain sentence and has one button, Close.
#pragma once

#include "button.hpp"
#include "files_flow.hpp"
#include "window.hpp"

#include <functional>
#include <memory>

namespace ui {

class GetFilesWindow : public WindowSmall {
public:
    struct Props {
        files::Kind kind = files::Kind::Dlss;
        std::function<void()> hide;    // run when Hide is pressed (the window closes itself)
        std::function<void()> cancel;  // run when Cancel is pressed: stops the job, puts the setting back
        std::function<void()> closed;  // the window is gone, whichever way it closed
    };

    explicit GetFilesWindow(Props props);
    ~GetFilesWindow() override;

    void update() override;
    bool focus() override;

protected:
    bool handle_nav_command(Rml::Event& event, NavCommand cmd) override;

private:
    void hide_pressed();
    void cancel_pressed();
    void refresh(const files::View& view);

    Props mProps;
    Rml::Element* mBody = nullptr;
    Rml::Element* mProgressBox = nullptr;
    Rml::Element* mProgress = nullptr;
    Rml::Element* mDetail = nullptr;
    std::unique_ptr<Button> mHideButton, mCancelButton;
    bool mFailed = false;
    bool mFinished = false;
};

}  // namespace ui
