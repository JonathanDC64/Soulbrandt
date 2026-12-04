// Written for Demon's Souls. NVIDIA's licence page: before DLSS's files are fetched (dlss_files.hpp), or DLSS frame
// generation's (dlssg_files.hpp), the licence text they come under is shown on the setup pages' shell, scrolling under the heading, its buttons in view. Accept (the
// answer is the text's SHA-256, which the job checks against its pin) or Decline, which is the safe one: it comes first
// and has the focus, and Circle declines. With no text to show there is no Accept.
//
// The pad: L1 and R1 scroll a page, Up and Down a few lines, Left and Right move between the buttons.
#pragma once

#include "setup_page.hpp"

#include <filesystem>
#include <functional>
#include <string>

namespace ui {

class DlssLicenceWindow : public SetupPage {
public:
    struct Props {
        std::filesystem::path text;       // NVIDIA's licence text (UTF-8, a paragraph a line)
        // What the page says about it: the step's name, the heading and the line under it. Empty: DLSS's.
        std::string rail, title, lead;
        std::function<void()> accepted;   // run after the page has closed
        std::function<void()> declined;
        std::function<void()> closed;     // the page is gone, whichever way it closed
    };
    explicit DlssLicenceWindow(Props props);
    ~DlssLicenceWindow() override;

protected:
    std::vector<std::vector<Button*>> nav_lines() const override;
    void back() override;
    bool scroll(int pages) override;
    bool handle_nav_command(Rml::Event& event, NavCommand cmd) override;

private:
    void answer(bool accept);

    Props mProps;
    Buttons mButtons;
};

}  // namespace ui
