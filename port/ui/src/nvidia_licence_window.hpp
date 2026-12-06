// Written for Demon's Souls. NVIDIA's licence screen: one for DLSS, DLAA, DLSS Frame Generation and Streamline, in the game
// (settings_hooks.cpp) and in setup (setup_vendor_window.hpp). It lists each licence by name with a link that opens it in
// the browser, says what they cover, and has one Accept. Not now (Back, Esc, Circle) leaves everything as it was. The
// licences themselves are read on the pages the links open, at the pinned commit (nvidia_licence.hpp); none of their text
// is kept here. Accepting writes the receipts of both (nvidia::accept), which the owner of the screen does in `accepted`.
#pragma once

#include "nvidia_licence.hpp"
#include "setup_page.hpp"

#include <functional>
#include <vector>

namespace ui {

class NvidiaLicenceWindow : public SetupPage {
public:
    struct Props {
        std::vector<nvidia::Licence> licences;
        std::function<void()> accepted;  // run after the page has closed
        std::function<void()> declined;  // Not now
        std::function<void()> closed;    // the page is gone, whichever way it closed
    };
    explicit NvidiaLicenceWindow(Props props);
    ~NvidiaLicenceWindow() override;

    bool focus() override;  // Not now, the safe one

protected:
    std::vector<std::vector<Button*>> nav_lines() const override;
    void back() override;
    bool scroll(int pages) override;

private:
    void answer(bool accept);

    Props mProps;
    Buttons mLinks, mActions;
};

}  // namespace ui
