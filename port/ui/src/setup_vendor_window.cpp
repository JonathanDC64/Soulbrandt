// Written for Demon's Souls. See setup_vendor_window.hpp.
#include "setup_vendor_window.hpp"

#include "dlss_files.hpp"
#include "ffx_files.hpp"
#include "nvidia_licence.hpp"
#include "nvidia_licence_window.hpp"
#include "report.hpp"
#include "settings.hpp"
#include "settings_hooks.hpp"
#include "ui.hpp"

#include <algorithm>
#include <cstdio>

namespace ui {
namespace {

using files::Kind;

struct Words {
    const char* name;
    std::string about;
};

Words words_of(Kind kind) {
    switch (kind) {
    case Kind::Dlss:
        return {"DLSS and DLAA (NVIDIA)",
                "Upscaling, and sharper, steadier edges, for NVIDIA RTX graphics cards. About " +
                    std::to_string(dlss::kDownloadMb) + " MB, and a small part is built on this PC."};
    case Kind::DlssFg:
    case Kind::DlssFgVk:   // (not listed: DLSS's files bring it on the Vulkan renderer)
        return {"DLSS Frame Generation (NVIDIA)",
                "Makes extra frames, so motion looks smoother. For RTX 40 series cards and newer. About 9 MB, and a small "
                "part is built on this PC."};
    case Kind::Fsr:
        return {"FSR 3.1 (AMD)",
                "Upscaling and frame generation. Runs on any graphics card. About " + ffx::megabytes(ffx::total()) +
#ifdef _WIN32
                    " from AMD. Ticking it means you agree to the AMD licence below."};
#else
                    ", built from AMD's source. Ticking it means you agree to the AMD licence below."};
#endif
    }
    return {"", ""};
}

}  // namespace

std::vector<Kind> SetupVendorWindow::listed() {
    std::vector<Kind> out;
#if defined(_WIN32) || DES_RSX_VK_UPSCALERS  // (off Windows the Vulkan renderer's: port/CMakeLists.txt)
    namespace hooks = catalog::hooks;
    // (both renderers: on Vulkan DLSS's files bring its frame generation's too, so DLSS Frame Generation is listed on
    // D3D12 only, where it is Streamline's)
    std::string why;
    const bool tables = nvidia::pins(why) != nullptr;  // (without setup's tables NVIDIA's licences cannot be shown)
    if (tables && hooks::nvidia_gpu() && !hooks::dlaa_dir_given()) out.push_back(Kind::Dlss);
    if (tables && hooks::renderer_is_d3d12() && hooks::fg_gpu() && !hooks::fg_dir_given()) out.push_back(Kind::DlssFg);
    out.push_back(Kind::Fsr);
#endif
    return out;
}

bool SetupVendorWindow::needed() {
    const std::vector<Kind> kinds = listed();
    return std::any_of(kinds.begin(), kinds.end(), [](Kind k) { return !files::present(k); });
}

SetupVendorWindow::SetupVendorWindow(Props props) : SetupPage("setup-vendor"), mProps(std::move(props)) {
    for (const Kind kind : listed()) {
        Item item;
        item.kind = kind;
        item.here = files::present(kind);
        mItems.push_back(item);
    }
    files::setup_page_up() = true;  // (the game's own hooks leave the jobs' ends to this page)
    draw_pick();
}

SetupVendorWindow::~SetupVendorWindow() {
    for (const Item& i : mItems)
        if (i.state == State::Running) files::stop(i.kind);
    files::setup_page_up() = false;
}

bool SetupVendorWindow::focus() {
    if (!mActions.empty() && mActions[0]->focus()) return true;
    return SetupPage::focus();
}

std::vector<std::vector<Button*>> SetupVendorWindow::nav_lines() const {
    std::vector<std::vector<Button*>> out;
    for (const auto& b : mTicks) out.push_back({b.get()});
    for (const auto& b : mLinks) out.push_back({b.get()});
    out.push_back(line(mActions));
    return out;
}

bool SetupVendorWindow::any_ticked() const {
    return std::any_of(mItems.begin(), mItems.end(), [](const Item& i) { return i.ticked && !i.here; });
}

bool SetupVendorWindow::any_running() const {
    return std::any_of(mItems.begin(), mItems.end(), [](const Item& i) { return i.state == State::Running; });
}

void SetupVendorWindow::back() {
    if (mPhase == Phase::Getting) return stop_downloads();
    finish();  // (Skip, or Continue)
}

void SetupVendorWindow::finish() {
    play_sound(kSoundClick);
    pop();
    if (mProps.onDone) mProps.onDone();
}

// ---- 1. Pick ----

void SetupVendorWindow::draw_pick() {
    using S = RailStep::State;
    mPhase = Phase::Pick;
    set_rail({{"Your game", "", S::Done}, {"Build", "Done", S::Done}, {"Options", "", S::Now}, {"Play", "", S::Todo}});
    set_heading("NVIDIA and AMD files",
                "Some graphics options need files from NVIDIA or AMD that are not in the download. You can get them now, "
                "so they are ready, or skip this: the game asks for them when you first pick one of those options. "
                "Nothing is downloaded unless you tick it.");
    mTicks.clear();  // (their listeners go before their elements)
    mLinks.clear();
    mActions.clear();
    clear_children(content());
    mBody = nullptr;
    auto* box = panel(append(content(), "setup-body"), true);
    for (size_t i = 0; i < mItems.size(); ++i) {
        Item& item = mItems[i];
        const Words w = words_of(item.kind);
        auto button = std::make_unique<Button>(box, "");
        Rml::Element* root = button->root();
        root->SetClass("setup-check", true);
        item.mark = icon(root, "setup-box");
        item.mark->SetClass("on", item.ticked);
        auto* wordsBox = append(root, "setup-found-text");
        text(wordsBox, "setup-found-key", w.name);
        text(wordsBox, "setup-found-value", w.about);
        if (item.here) text(root, "setup-tag", "Already here")->SetClass("ok", true);
        button->set_disabled(item.here);
        button->on_pressed([this, i] {
            play_sound(kSoundItemChange);
            mPending = [this, i] { toggle(i); };
        });
        mTicks.push_back(std::move(button));
    }
    const bool fsr = std::any_of(mItems.begin(), mItems.end(), [](const Item& i) { return i.kind == Kind::Fsr; });
    const bool nvidiaListed = std::any_of(mItems.begin(), mItems.end(), [](const Item& i) { return files::nvidia(i.kind); });
    if (fsr) {  // AMD's licence by name, with a link
        auto* row = found(box, "setup-info", ffx::licence_name(), "Opens in your browser.");
        Buttons link;
        set_buttons(link, append(row, "setup-row-end"),
                    {{"Read it", [] { report::open_url(ffx::licence_url()); }, Look::Quiet}});
        for (auto& b : link) mLinks.push_back(std::move(b));
    }
    if (nvidiaListed)
        text(content(), "setup-note",
             "NVIDIA's files come under NVIDIA's licences. Ticking one of them shows the licences first, and nothing "
             "downloads until you accept.");
    set_buttons(mActions, footer_row(),
                {{"Skip", [this] { finish(); }, Look::Quiet},
                 {"Download", [this] { download(); }, Look::Primary}});
    mActions[1]->set_disabled(!any_ticked());
    set_hints({{"cross", nullptr, "Select"}, {"circle", nullptr, "Skip"}, {nullptr, "L1 R1", "Scroll"}});
}

void SetupVendorWindow::toggle(size_t i) {
    if (mPhase != Phase::Pick || i >= mItems.size() || mItems[i].here) return;
    mItems[i].ticked = !mItems[i].ticked;
    if (mItems[i].mark) mItems[i].mark->SetClass("on", mItems[i].ticked);
    if (mActions.size() > 1) mActions[1]->set_disabled(!any_ticked());
}

// Download: NVIDIA's licences first when an NVIDIA item is ticked and they were not accepted (one screen for both engines),
// then the jobs.
void SetupVendorWindow::download() {
    if (!any_ticked()) return;
    bool nvidiaAsk = false;
    const nvidia::Pins* pins = nullptr;
    std::string why;
    for (const Item& i : mItems)
        if (i.ticked && !i.here && files::nvidia(i.kind)) {
            if (!pins) pins = nvidia::pins(why);
            if (!pins || !nvidia::accepted(*pins, i.kind == Kind::DlssFg)) nvidiaAsk = true;
        }
    if (!nvidiaAsk) return start_downloads();
    if (!pins) {  // (setup's tables went missing after the page listed them)
        std::fprintf(stderr, "[setup] NVIDIA's licences: not readable (%s)\n", why.c_str());
        for (Item& i : mItems)
            if (i.ticked && files::nvidia(i.kind)) {
                i.ticked = false;
                if (i.mark) i.mark->SetClass("on", false);
            }
        if (mActions.size() > 1) mActions[1]->set_disabled(!any_ticked());
        return;
    }
    push(std::make_unique<NvidiaLicenceWindow>(NvidiaLicenceWindow::Props{
        .licences = pins->licences,
        .accepted = [this] { licence_answered(true); },
        .declined = [this] { licence_answered(false); },
    }));
}

void SetupVendorWindow::licence_answered(bool accepted) {
    if (accepted) {
        std::string why;
        if (const nvidia::Pins* pins = nvidia::pins(why)) nvidia::accept(*pins);
        std::fprintf(stderr, "[setup] NVIDIA's licences accepted\n");
        return start_downloads();
    }
    std::fprintf(stderr, "[setup] NVIDIA's licences: not now\n");
    for (Item& i : mItems)  // (nothing downloads: the NVIDIA items are unticked, the rest is left as it was)
        if (files::nvidia(i.kind)) {
            i.ticked = false;
            if (i.mark) i.mark->SetClass("on", false);
        }
    if (mActions.size() > 1) mActions[1]->set_disabled(!any_ticked());
}

// ---- 2. Getting ----

void SetupVendorWindow::start_downloads() {
    for (Item& i : mItems) {
        if (!i.ticked || i.here) continue;
        if (i.kind == Kind::Fsr) settings::store("ffx_licence", ffx::pinned_commit());  // (ticking it was the agreement)
        std::string why;
        if (files::start(i.kind, why)) {
            i.state = State::Running;
        } else {
            std::fprintf(stderr, "[setup] %s: the download could not start (%s)\n", files::engine_name(i.kind), why.c_str());
            i.state = State::Failed;
            i.failure = files::plain_failure(why);
        }
    }
    mStopping = false;
    draw_getting();
}

void SetupVendorWindow::stop_downloads() {
    if (mStopping) return;
    mStopping = true;
    for (const Item& i : mItems)
        if (i.state == State::Running) files::stop(i.kind);
    if (mActions.size() > 0) mActions[0]->set_disabled(true);
    if (mActions.size() > 0) mActions[0]->set_text("Stopping...");
}

void SetupVendorWindow::draw_getting() {
    using S = RailStep::State;
    mPhase = Phase::Getting;
    set_rail({{"Your game", "", S::Done}, {"Build", "Done", S::Done}, {"Options", "Getting the files", S::Busy},
              {"Play", "", S::Todo}});
    set_heading("Getting the files",
                "This can take a few minutes. You can stop it: what has been fetched stays, and the game carries on from it "
                "later.");
    mTicks.clear();
    mLinks.clear();
    mActions.clear();
    clear_children(content());
    auto* box = panel(append(content(), "setup-body"), true);
    for (Item& i : mItems) {
        i.mark = nullptr;
        i.bar = nullptr;
        i.line = nullptr;
        if (i.state == State::Idle) continue;
        auto* row = append(box, "setup-row");
        text(row, "setup-found-key", words_of(i.kind).name);
        i.bar = append(box, "progress");
        i.bar->SetClass("setup-meter", true);
        i.bar->SetAttribute("value", 0.f);
        i.line = text(box, "setup-found-value", "");
    }
    set_buttons(mActions, footer_row(), {{"Stop", [this] { stop_downloads(); }, Look::Quiet}});
    set_hints({{"cross", nullptr, "Select"}, {"circle", nullptr, "Stop"}});
    focus();
}

void SetupVendorWindow::tick() {
    if (mPhase != Phase::Getting) return;
    for (Item& i : mItems) {
        if (i.state != State::Running) {
            if (i.line && i.state == State::Failed) set_text_content(i.line, i.failure);
            continue;
        }
        std::string failure;
        const files::End end = files::poll_end(i.kind, failure);
        if (end == files::End::Done) {
            i.state = State::Done;
        } else if (end == files::End::Failed) {
            i.state = State::Failed;
            i.failure = failure;
        } else if (mStopping && !files::busy(i.kind)) {
            i.state = State::Stopped;
        }
        if (!i.line) continue;
        if (i.state == State::Running) {
            const files::Progress p = files::progress(i.kind);
            i.bar->SetAttribute("value", p.fraction);
            set_text_content(i.line, p.megabytes + ". " + p.step + ".");
        } else if (i.state == State::Done) {
            i.bar->SetAttribute("value", 1.f);
            set_text_content(i.line, "Ready.");
        } else if (i.state == State::Failed) {
            set_text_content(i.line, i.failure);
        }
    }
    if (!any_running()) draw_done();
}

// ---- 3. Done ----

void SetupVendorWindow::draw_done() {
    using S = RailStep::State;
    mPhase = Phase::Done;
    set_rail({{"Your game", "", S::Done}, {"Build", "Done", S::Done}, {"Options", "", S::Now}, {"Play", "", S::Todo}});
    const bool all = std::none_of(mItems.begin(), mItems.end(),
                                  [](const Item& i) { return i.state == State::Failed || i.state == State::Stopped; });
    set_heading(all ? "The files are ready" : "NVIDIA and AMD files",
                all ? "They are in place. Pick the option in Settings > Picture, in the game."
                    : "Some of the files are not in place. You can try again in the game: pick the option in Settings > "
                      "Picture.");
    mTicks.clear();
    mLinks.clear();
    mActions.clear();
    clear_children(content());
    auto* box = panel(append(content(), "setup-body"), true);
    for (const Item& i : mItems) {
        if (i.state == State::Idle) continue;
        const char* mark = i.state == State::Done ? "setup-ok" : i.state == State::Failed ? "setup-err" : "setup-warn";
        const std::string value = i.state == State::Done     ? "Ready."
                                  : i.state == State::Failed ? i.failure
                                                             : "Stopped. What was fetched stays.";
        found(box, mark, words_of(i.kind).name, value);
    }
    set_buttons(mActions, footer_row(), {{"Continue", [this] { finish(); }, Look::Primary}});
    set_hints({{"cross", nullptr, "Select"}, {"circle", nullptr, "Continue"}});
    focus();
}

}  // namespace ui
