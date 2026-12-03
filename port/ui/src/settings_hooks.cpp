// settings_hooks.hpp for the game: each hook forwards to the UI.
#include "settings_hooks.hpp"

#include "app.hpp"
#include "ffx_files.hpp"
#include "input.hpp"
#include "looks.hpp"
#include "modal.hpp"
#include "question.hpp"
#include "report.hpp"
#include "settings.hpp"
#include "settings_catalog.hpp"
#include "settings_values.hpp"
#include "souls_model.hpp"
#include "stick_preview.hpp"
#include "ui.hpp"
#include "update_window.hpp"
#include "updates.hpp"
#include "../../des_seamless.h"

#include <chrono>
#include <cstdint>
#include <cstdio>
#include <memory>
#include <optional>
#include <string_view>

// cellPad.h (declared here: des_ui does not take ps3recomp's include paths): the i-th controller connected now, its
// PAD_CONTROLLER name ("controller1", "playstation2") and what it is ("DualSense (USB)"); 0 past the last.
extern "C" int cellPad_host_controller(int i, char* id, int idn, char* name, int namen);
extern "C" uint8_t g_des_region;  // des_region.h
extern "C" void ps3_setenv(const char* name, const char* value);  // boot_main.cpp: through the getenv cache

namespace ui::catalog::hooks {

std::string escape(std::string_view text) {
    return ui::escape(text);
}

void open_url(const char* url) {
    report::open_url(url);
}

void toast(const std::string& text, int seconds) {
    push_toast({.content = text, .duration = std::chrono::seconds(seconds)});
}

int region() {
    return g_des_region;
}

std::string menu_chord_label() {
    return input::chord_label(settings::get_int("pad_menu_chord"));
}

PadSupport pad_support() {
    const input::PadSupport pads = input::pad_support();
    return {pads.value, pads.help};
}

std::vector<Pad> connected_pads() {
    std::vector<Pad> out;
    char id[16], name[64];
    for (int i = 0; cellPad_host_controller(i, id, int(sizeof id), name, int(sizeof name)); ++i) out.push_back({id, name});
    return out;
}

int stick_default_zone() {
    return ui::stick_default_zone();
}

std::vector<Sword> swords() {
    std::vector<Sword> out;
    for (const models::Sword& s : models::swords()) out.push_back({s.name, s.label});
    return out;
}

void apply_scale() {
    ui::apply_scale();
}

void apply_look() {
    looks::apply();
}

bool menu_height_used() {
    return looks::current().menuHeight;
}

bool start_effects_used() {
    return looks::current().id == "des";  // (des.rcss's start screen: the smoke and the logo's flame)
}

void party_size_changed() {
    des::seamless::party_size_changed();
}

std::string update_status() {
    return updates::status_line();
}

bool update_possible() {
    return updates::possible() && !updates::from_launcher();
}

bool update_from_launcher() {
    return updates::from_launcher();
}

bool update_checking() {
    return updates::state() == updates::State::Checking;
}

void update_check() {
    updates::start_check();
}

std::string update_found_version() {
    return updates::state() == updates::State::Found ? updates::found().version : std::string();
}

void open_update_notes() {
    push_document(std::make_unique<UpdateWindow>(UpdateWindow::Props{
        .open = UpdateWindow::Open::Notes, .release = updates::found(), .overGame = updates::over_game()}));
}

// None in a copy RecompLauncher installed: going back would put another version in place behind the launcher's back,
// as our own update would (docs/166 section 6).
std::string update_kept_version() {
    return updates::from_launcher() ? std::string() : updates::kept_version();
}

// Go back to the version the last update kept (updates.hpp), asked first. Over the game, the program starts again with
// setup's screens alone for it: a running game cannot replace its own files.
void ask_go_back(const std::string& kept) {
    push_document(std::make_unique<Modal>(Modal::Props{
        .title = "Go back to " + kept + "?",
        .bodyText = "The game starts again as " + kept + ". Your saves and settings stay, and " +
                    updates::this_version() + " is kept.",
        .actions =
            {
                ModalAction{.label = "Cancel",
                    .onPressed =
                        [](Modal& modal) {
                            play_sound(kSoundWindowClose);
                            modal.pop();
                        }},
                ModalAction{.label = "Go back",
                    .onPressed =
                        [](Modal& modal) {
                            play_sound(kSoundClick);
                            modal.pop();
                            if (updates::over_game()) {
                                updates::restart_into("update-back", "");
                            } else {
                                push_document(std::make_unique<UpdateWindow>(
                                    UpdateWindow::Props{.open = UpdateWindow::Open::Back}));
                            }
                        }},
            },
        .onDismiss = [](Modal& modal) { modal.pop(); },
        .icon = "question-mark",
    }));
}

bool data_dir_known() {
    return !report::data_dir().empty();
}

namespace {
std::string sAaBefore = "0";  // the last Anti-aliasing value but FSR 3.1: Cancel, and a failed download, go back to it
std::string sAaNotice;        // a toast waiting for the UI to be awake (the UI thread's only)
bool sAaWatching = false;     // a download this run started is running: its end is acted on once
bool sAaNoticeWarns = false;  // the toast is a warning

bool fsr_chosen() {
    return settings::in_use("RSX_AA") == "4";
}
}  // namespace

bool renderer_is_d3d12() {
    if (const char* r = report::renderer_name(nullptr)) return std::string_view(r) == "d3d12";
    return settings::in_use("RSX_BACKEND") != "vulkan";  // (before the window: as the Renderer row says)
}

FsrFiles fsr_files() {
    if (ffx::present()) return FsrFiles::Ready;
    return ffx::state() == ffx::State::Running ? FsrFiles::Downloading : FsrFiles::Missing;
}

std::string fsr_progress() {
    const auto mb = [](unsigned long long bytes) { return std::to_string((bytes + 500000) / 1000000); };
    return mb(ffx::progress()) + " of " + mb(ffx::total()) + " MB";
}

void aa_seen(const std::string& value) {
    if (value != "4") sAaBefore = value;
}

void aa_changed() {
    if (!fsr_chosen() || !renderer_is_d3d12() || ffx::present() || ffx::state() == ffx::State::Running) return;
    const bool asked = ask(Question{
        .title = "Download AMD's FSR files?",
        .body = "FSR 3.1 needs two files from AMD (58 MB). They come from AMD's FidelityFX page on GitHub and are "
                "checked before use. They are AMD's, under AMD's licence (Settings > About > Made with). TAA runs "
                "until they are in place.",
        .answers = {{"Download",
                        [] {
                            sAaWatching = true;
                            ffx::start();
                        }},
                    {"Cancel", [] { settings::set("RSX_AA", sAaBefore); }}},
        .safe = 1,
    });
    if (!asked) settings::set("RSX_AA", sAaBefore);  // (another question is up: nothing was agreed)
}

void aa_poll() {
    if (!sAaWatching) return;
    const ffx::State state = ffx::state();
    if (state == ffx::State::Running) return;
    sAaWatching = false;
    if (state == ffx::State::Done) {
        // (the core tries again for its files after any ps3_setenv; the value is the same, so FSR starts now)
        ps3_setenv("RSX_FFX_DIR", report::narrow(ffx::dir().wstring()).c_str());
        std::fprintf(stderr, "[ui] FSR 3.1: AMD's files are in place\n");
        if (fsr_chosen()) {
            sAaNotice = "FSR 3.1 is on.";
            sAaNoticeWarns = false;
        }
    } else if (state == ffx::State::Failed) {
        std::fprintf(stderr, "[ui] FSR 3.1: AMD's files could not be downloaded (%s)\n", ffx::why().c_str());
        if (!fsr_chosen()) return;
        settings::set("RSX_AA", sAaBefore);
        const std::optional<Shown> now = shown("RSX_AA");
        sAaNotice = "AMD's files could not be downloaded (" + ffx::why() + "). Anti-aliasing is back to " +
                    (now ? now->value : sAaBefore) + ".";
        sAaNoticeWarns = true;
    }
}

bool aa_notice_pending() {
    return !sAaNotice.empty();
}

void aa_notice_drain() {
    if (sAaNotice.empty()) return;
    push_toast({.type = sAaNoticeWarns ? "warning" : "", .title = "Anti-aliasing",
        .content = "<toast-message-text>" + escape(sAaNotice) + "</toast-message-text>",
        .duration = std::chrono::seconds(8)});
    sAaNotice.clear();
}

}  // namespace ui::catalog::hooks
