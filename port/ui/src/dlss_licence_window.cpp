// Written for Demon's Souls. See dlss_licence_window.hpp.
#include "dlss_licence_window.hpp"

#include "ui.hpp"

#include <algorithm>
#include <fstream>
#include <sstream>

namespace ui {
namespace {

// Up and Down: a few lines; L1 and R1: most of a page.
bool scroll_by(Rml::Element* page, float fraction, int steps) {
    const float step = std::max(24.f, page->GetClientHeight() * fraction);
    page->SetScrollTop(std::max(0.f, page->GetScrollTop() + step * float(steps)));
    return true;
}

// The text's lines, each a paragraph (the text has one on a line, with an empty line between sections).
std::vector<std::string> paragraphs(const std::filesystem::path& file) {
    std::vector<std::string> out;
    std::ifstream in(file, std::ios::binary);
    std::string line;
    while (std::getline(in, line)) {
        while (!line.empty() && (line.back() == '\r' || line.back() == ' ' || line.back() == '\t')) line.pop_back();
        if (!line.empty()) out.push_back(line);
    }
    return out;
}

}  // namespace

DlssLicenceWindow::DlssLicenceWindow(Props props) : SetupPage("setup-dlss-licence"), mProps(std::move(props)) {
    using S = RailStep::State;
    set_rail({{mProps.rail.empty() ? "NVIDIA's licence" : mProps.rail.c_str(), "", S::Now}});
    set_heading(mProps.title.empty() ? "NVIDIA's licence for DLSS" : mProps.title,
                mProps.lead.empty() ? "To use DLSS, NVIDIA's files are downloaded to this PC. They come under NVIDIA's "
                                      "licence below; accepting it is between you and NVIDIA."
                                    : mProps.lead);
    auto* box = panel(append(content(), "setup-body"), true);
    box->SetClass("update-notes", true);
    const std::vector<std::string> lines = paragraphs(mProps.text);
    if (lines.empty()) text(box, "update-note-text", "The licence text could not be read.");
    for (size_t i = 0; i < lines.size(); ++i) text(box, i == 0 ? "update-note-head" : "update-note-text", lines[i]);
    // Decline first, so it has the focus: a stray Cross must not accept. With no text read, there is nothing to accept.
    std::vector<Action> actions = {{"Decline", [this] { answer(false); }, Look::Primary}};
    if (!lines.empty()) actions.push_back({"Accept", [this] { answer(true); }, Look::Plain});
    set_buttons(mButtons, footer_row(), std::move(actions));
    set_hints({{"cross", nullptr, "Select"}, {"circle", nullptr, "Decline"}, {nullptr, "L1 R1", "Scroll"}});
}

DlssLicenceWindow::~DlssLicenceWindow() {
    if (mProps.closed) mProps.closed();
}

void DlssLicenceWindow::answer(bool accept) {
    play_sound(accept ? kSoundPlay : kSoundClick);
    const std::function<void()> run = accept ? mProps.accepted : mProps.declined;
    pop();
    if (run) run();
}

std::vector<std::vector<Button*>> DlssLicenceWindow::nav_lines() const {
    return {line(mButtons)};
}

void DlssLicenceWindow::back() {
    answer(false);
}

bool DlssLicenceWindow::scroll(int pages) {
    return scroll_by(content(), 0.8f, pages);
}

bool DlssLicenceWindow::handle_nav_command(Rml::Event& event, NavCommand cmd) {
    // One line of buttons: Up and Down have nowhere to go, so they scroll the text.
    if (!asking() && (cmd == NavCommand::Up || cmd == NavCommand::Down))
        return scroll_by(content(), 0.15f, cmd == NavCommand::Down ? 1 : -1);
    return SetupPage::handle_nav_command(event, cmd);
}

}  // namespace ui
