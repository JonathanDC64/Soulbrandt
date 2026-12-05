// Written for Demon's Souls. See nvidia_licence_window.hpp.
#include "nvidia_licence_window.hpp"

#include "report.hpp"
#include "ui.hpp"

#include <algorithm>

namespace ui {

NvidiaLicenceWindow::NvidiaLicenceWindow(Props props) : SetupPage("setup-nvidia-licence"), mProps(std::move(props)) {
    using S = RailStep::State;
    set_rail({{"NVIDIA's licences", "", S::Now}});
    set_heading("NVIDIA's licences",
                "To use DLSS, DLAA or DLSS Frame Generation, NVIDIA's files are downloaded to this PC. They come under "
                "the licences below. Accepting them is between you and NVIDIA.");
    auto* box = panel(append(content(), "setup-body"), true);
    for (const nvidia::Licence& l : mProps.licences) {
        auto* row = found(box, "setup-info", l.name, "Opens in your browser.");
        Buttons link;
        set_buttons(link, append(row, "setup-row-end"),
                    {{"Read it", [url = l.url] { report::open_url(url); }, Look::Quiet}});
        for (auto& b : link) mLinks.push_back(std::move(b));
    }
    text(content(), "setup-note",
         "Together they cover DLSS, DLAA, DLSS Frame Generation and Streamline, the part that NVIDIA's frame generation "
         "runs through. One Accept is enough for all of them, here and in the game.");
    // Not now first, so it has the focus: a stray Cross must not accept.
    set_buttons(mActions, footer_row(),
                {{"Not now", [this] { answer(false); }, Look::Quiet}, {"Accept", [this] { answer(true); }, Look::Primary}});
    set_hints({{"cross", nullptr, "Select"}, {"circle", nullptr, "Not now"}, {nullptr, "L1 R1", "Scroll"}});
}

NvidiaLicenceWindow::~NvidiaLicenceWindow() {
    if (mProps.closed) mProps.closed();
}

bool NvidiaLicenceWindow::focus() {
    if (!mActions.empty() && mActions[0]->focus()) return true;
    return SetupPage::focus();
}

void NvidiaLicenceWindow::answer(bool accept) {
    play_sound(accept ? kSoundPlay : kSoundClick);
    const std::function<void()> run = accept ? mProps.accepted : mProps.declined;
    pop();
    if (run) run();
}

std::vector<std::vector<Button*>> NvidiaLicenceWindow::nav_lines() const {
    std::vector<std::vector<Button*>> out;
    for (const auto& b : mLinks) out.push_back({b.get()});
    out.push_back(line(mActions));
    return out;
}

void NvidiaLicenceWindow::back() {
    answer(false);
}

bool NvidiaLicenceWindow::scroll(int pages) {
    Rml::Element* page = content();
    const float step = std::max(24.f, page->GetClientHeight() * 0.8f);
    page->SetScrollTop(std::max(0.f, page->GetScrollTop() + step * float(pages)));
    return true;
}

}  // namespace ui
