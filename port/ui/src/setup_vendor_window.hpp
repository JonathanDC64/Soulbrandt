// Written for Demon's Souls. An optional step in setup's Options: "NVIDIA and AMD files". The graphics options DLSS, DLSS
// Frame Generation and FSR 3.1 need files from NVIDIA or AMD that are not in the download (files_flow.hpp). This page lists
// the ones this PC can use, with nothing ticked, so they can be had now and be ready at the first pick; Skip is as easy as
// Download, and the game asks for them at the pick as before. It is for Windows with the D3D12 renderer and lists an
// engine by the same checks the Settings rows use (settings_hooks.hpp): DLSS and DLAA with an NVIDIA card, DLSS Frame
// Generation with an RTX 40 series or newer, FSR 3.1 with any.
//
// A ticked NVIDIA item opens NVIDIA's licence screen first (nvidia_licence_window.hpp: the same screen as in the game, and one
// Accept covers both engines); the AMD line shows its licence with a link, and ticking it is the player's agreement. The
// downloads are the game's own jobs, so the files land where the Settings rows look for them. The page shows each one's
// progress, can stop them, and says plainly what went wrong.
#pragma once

#include "files_flow.hpp"
#include "setup_page.hpp"

#include <functional>
#include <string>
#include <vector>

namespace ui {

class SetupVendorWindow : public SetupPage {
public:
    struct Props {
        std::function<void()> onDone;  // after the page has closed, whichever way: setup goes on
    };

    // The engines this PC lists (none off Windows or with the Vulkan renderer, and none whose files are all here are
    // listed as to get: they show as already there). Empty: the step is not shown.
    static std::vector<files::Kind> listed();
    // Some listed engine has files to get: the step is worth showing.
    static bool needed();

    explicit SetupVendorWindow(Props props);
    ~SetupVendorWindow() override;

    bool focus() override;

protected:
    std::vector<std::vector<Button*>> nav_lines() const override;
    void tick() override;
    void back() override;

private:
    enum class Phase { Pick, Getting, Done };
    enum class State { Idle, Running, Done, Failed, Stopped };
    struct Item {
        files::Kind kind;
        bool here = false;    // its files are in place already
        bool ticked = false;
        State state = State::Idle;
        std::string failure;  // plain
        Rml::Element* mark = nullptr;
        Rml::Element* bar = nullptr;
        Rml::Element* line = nullptr;
    };

    void draw_pick();
    void draw_getting();
    void draw_done();
    void toggle(size_t i);
    void download();
    void licence_answered(bool accepted);
    void start_downloads();
    void stop_downloads();
    void finish();
    bool any_ticked() const;
    bool any_running() const;

    Props mProps;
    std::vector<Item> mItems;
    Phase mPhase = Phase::Pick;
    bool mStopping = false;
    Rml::Element* mBody = nullptr;
    Buttons mTicks, mLinks, mActions;
};

}  // namespace ui
