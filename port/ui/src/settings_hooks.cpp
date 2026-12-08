// settings_hooks.hpp for the game: each hook forwards to the UI.
#include "settings_hooks.hpp"

#include "app.hpp"
#include "dlss_files.hpp"
#include "dlssg_files.hpp"
#include "files_flow.hpp"
#include "get_files_window.hpp"
#include "ffx_files.hpp"
#include "host.hpp"
#include "input.hpp"
#include "looks.hpp"
#include "modal.hpp"
#include "question.hpp"
#include "report.hpp"
#include "settings.hpp"
#include "settings_catalog.hpp"
#include "settings_values.hpp"
#include "nvidia_licence.hpp"
#include "nvidia_licence_window.hpp"
#include "setup_pc.hpp"
#include "sha256.hpp"
#include "souls_model.hpp"
#include "stick_preview.hpp"
#include "ui.hpp"
#include "update_window.hpp"
#include "updates.hpp"
#include "../../des_seamless.h"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <memory>
#include <optional>
#include <string_view>

// cellPad.h (declared here: des_ui does not take ps3recomp's include paths): the i-th controller connected now, its
// PAD_CONTROLLER name ("controller1", "playstation2") and what it is ("DualSense (USB)"); 0 past the last.
extern "C" int cellPad_host_controller(int i, char* id, int idn, char* name, int namen);
extern "C" uint8_t g_des_region;  // des_region.h
extern "C" void ps3_setenv(const char* name, const char* value);  // boot_main.cpp: through the getenv cache
extern "C" int des_frame_target_mhz(void);                        // des_options.cpp: the frame rate its pacing aims at (mHz); 0: none
#if defined(_WIN32) || DES_RSX_VK_UPSCALERS
// The renderer's frame generation getters (rsx_out.c asks the renderer that runs: rsxc_fg.inc's D3D12 one,
// rsxc_fgvk.inc's Vulkan one): 0 and "" while it is not running. Off Windows only the Vulkan renderer has them
// (DES_RSX_VK_UPSCALERS: port/CMakeLists.txt).
extern "C" int rsxc_fg_dlss_most(void);
extern "C" int rsxc_fg_auto_pick(void);
extern "C" int rsxc_fg_why(void);
extern "C" const char* rsxc_fg_why_text(int why);
extern "C" int rsxc_up_rule_fg_why(int maker, int aa, int hdr);
#endif
#if (defined(_WIN32) && defined(PS3RECOMP_RSX_HAL)) || DES_RSX_VK_UPSCALERS
// What drew the last 3D scene (rsxc_up.inc, the renderer that runs): 0 none, 1 FXAA, 2 SMAA, 3 TAA, 4 FSR 3.1, 5 DLSS;
// the render size, the output size and the render size as a percent of the output. Only a PS3RECOMP_RSX_HAL runtime has
// it (port/CMakeLists.txt gives this file that define with the others'): without it the footer is not shown.
extern "C" int rsxc_up_drawing(unsigned* rw, unsigned* rh, unsigned* ow, unsigned* oh, unsigned* pct);
// Why the Upscaler's FSR 3.1 or DLSS is not running (rsxc_dlss.inc, the renderer that runs): a code, 0 while it runs or
// is not the choice, and its words. Only a PS3RECOMP_RSX_HAL runtime has them (port/CMakeLists.txt gives this file
// that define with the others'): without the route switch they are not there to link to, and the note stays empty.
extern "C" int rsxc_up_why(void);
extern "C" const char* rsxc_up_why_text(int why);
#define DES_UP_GETTERS 1
#endif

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
using files::Kind;

// The last RSX_AA value but FSR 3.1 and DLSS: Cancel, a failed download or job and Not now go back to it.
std::string sAaBefore = "0";
// The last of Anti-aliasing's own (0 to 2): turning the Upscaler off goes back to it. Kept for this run only.
std::string sAaLast = "0";
std::string sAaNotice;        // a toast waiting for the UI to be awake (the UI thread's only)
bool sAaWatching = false;     // a download this run started is running: its end is acted on once
bool sAaNoticeWarns = false;  // the toast is a warning
// NVIDIA's licences: one screen for DLSS and for DLSS frame generation (nvidia_licence_window.hpp). The frame hook opens it
// once the UI is awake; the answer goes on with the pick that asked (sLicenceFor). One Accept writes both receipts.
bool sLicenceShow = false;    // the licence page is to be opened
bool sLicenceUp = false;      // from the asking until the page is answered
Kind sLicenceFor = Kind::Dlss;

bool fsr_chosen() {
    return settings::in_use("RSX_AA") == "4";
}

bool dlaa_chosen() {
    return settings::in_use("RSX_AA") == "5";
}

// What the Upscaler row calls an RSX_AA value (Anti-aliasing's own values are its Off).
std::string upscaler_name(const std::string& value) {
    return value == "3" ? "TAA" : value == "4" ? "FSR 3.1" : value == "5" ? "DLSS" : "Off";
}

void aa_tell(const std::string& text, bool warns) {
    sAaNotice = text;
    sAaNoticeWarns = warns;
}

bool sPick = false;  // the job running is for a pick (its end is told in a toast), not the quiet check at start

// A job's own words, one line of them, for the log.
std::string log_line(std::string why) {
    const std::size_t eol = why.find('\n');
    if (eol != std::string::npos) why.resize(eol);
    if (why.size() > 200) why = why.substr(0, 200) + "...";
    return why;
}

void licence_ask(Kind kind) {
    sLicenceFor = kind;
    sLicenceShow = sLicenceUp = true;
}

// The pinned licence tables (nvidia_licence.hpp): null, with the reason logged, when setup's files cannot be read.
const nvidia::Pins* licence_pins() {
    std::string why;
    const nvidia::Pins* pins = nvidia::pins(why);
    if (!pins) std::fprintf(stderr, "[ui] NVIDIA's licences: not readable (%s)\n", log_line(why).c_str());
    return pins;
}

// ---- Upscaler: DLSS ----

// The job could not be had. Files already there keep working (a failed update changes nothing; a pick says so, the check
// at start only logs). With none there, back to the choice before, and why in a toast and in the window if it is up.
void dlaa_fail(const std::string& raw) {
    std::fprintf(stderr, "[ui] DLSS: not ready (%s)\n", log_line(raw).c_str());
    const std::string plain = files::plain_failure(raw);
    files::pick(Kind::Dlss).failed(plain);
    if (!dlaa_chosen()) return;
    if (dlss::present()) {
        if (sPick) aa_tell("DLSS's files could not be brought up to date. " + plain + " The ones here are used.", true);
        return;
    }
    if (!sPick) return;
    settings::set("RSX_AA", sAaBefore);
    aa_tell("DLSS could not be made ready. " + plain + " The Upscaler is back to " + upscaler_name(sAaBefore) + ".", true);
}

// Starts the job (the licences are accepted). A pick that has files to get shows the window; files already here are brought
// up to date quietly.
void dlaa_build() {
    std::string why;
    if (!files::start(Kind::Dlss, why)) return dlaa_fail(why);
    if (sPick && !dlss::present()) files::pick(Kind::Dlss).begin("RSX_AA", sAaBefore);
}

// DLSS picked (again: the choice in use pressed again, which only gets what is missing): NVIDIA's licences first, unless they
// were accepted, then the job, which does nothing when the files are current. Not for a folder the player named
// (RSX_DLSS_DIR).
void dlaa_begin(bool again) {
    if (settings::dlss_dir_given() || dlss::busy() || sLicenceUp) return;
    if (again && dlss::present()) return;
    sPick = true;
    const nvidia::Pins* pins = licence_pins();
    if (!pins) return dlaa_fail("setup's files could not be read");
    if (!nvidia::accepted(*pins, false)) return licence_ask(Kind::Dlss);
    dlaa_build();
}

// At start with DLSS on (or, on the Vulkan renderer, DLSS frame generation: the same files) and its licences accepted:
// the same job once, quietly. It skips in a moment when its stamp is current, and rebuilds for a new pin, bridge source
// or recipe, or when the frame generation model is missing (an install from before it). The files stay usable meanwhile.
void dlaa_check_at_start() {
    const bool fg_vk = !renderer_is_d3d12() && settings::in_use("RSX_FG") == "2";
    if (!(dlaa_chosen() || fg_vk) || settings::dlss_dir_given() || !dlss::present() || dlss::busy()) return;
    const nvidia::Pins* pins = licence_pins();
    if (!pins || !nvidia::accepted(*pins, false)) return;
    sPick = false;
    std::fprintf(stderr, "[ui] DLSS: checking that its files are current\n");
    dlaa_build();
}

void fg_vk_job_end(dlss::Result end);  // (frame generation's, below)

void dlaa_poll() {
    static bool checked = false;
    if (!checked) {
        checked = true;
        dlaa_check_at_start();
    }
    const dlss::Result end = dlss::poll();
    if (end == dlss::Result::None) return;
    fg_vk_job_end(end);  // (the Vulkan renderer's DLSS frame generation: the same job)
    switch (end) {
    case dlss::Result::None:
        return;
    case dlss::Result::Built:
        files::pick(Kind::Dlss).done();
        // (the core tries again for its files after any ps3_setenv; the value is the same, so DLSS starts now)
        ps3_setenv("RSX_DLSS_DIR", report::narrow(dlss::built_dir().wstring()).c_str());
        std::fprintf(stderr, "[ui] DLSS: NVIDIA's files and the bridge are %s\n",
                     dlss::skipped() ? "current" : "in place");
        if (!dlaa_chosen()) return;
        // (a job that found the files current did nothing the player waited for: no toast)
        if (!dlss::skipped()) aa_tell(sPick ? "DLSS is on." : "DLSS's files were brought up to date.", false);
        return;
    case dlss::Result::Failed:
        return dlaa_fail(dlss::why());
    }
}

// ---- Frame generation ----
// FSR 3.1's file (AMD's third, which every FSR download brings) is fetched by ffx_files; DLSS's files by setup's `dlssg` job,
// after NVIDIA's licences. Either way the choice takes effect at once (RSX_FG is live: the core makes the swap chain again
// between two frames, and tries again after the setenv that ends a job), so the end of a job is told in a toast.
std::string sFgBefore = "0";       // the last RSX_FG whose files are in place: Cancel, Not now and a failed job go back to it
std::string sFgNotice;             // a toast waiting for the UI to be awake
bool sFgNoticeWarns = false;
bool sFgFsrWatching = false;       // a download this run started for frame generation is running: its end is acted on once
bool sFgPick = false;              // the job running is for a pick (its end is told in a toast), not the quiet check at start

bool fg_fsr_chosen() {
    return settings::in_use("RSX_FG") == "1";
}

// DLSS frame generation's files: Streamline's on the D3D12 renderer (dlssg_files.hpp); on the Vulkan one DLSS's own
// bridge with NVIDIA's frame generation model beside it, which DLSS's job brings (dlss_files.hpp), from RSX_DLSS_DIR.
bool fg_on_d3d12() {
    return renderer_is_d3d12();
}

Kind fg_kind() {
    return fg_on_d3d12() ? Kind::DlssFg : Kind::DlssFgVk;
}

bool fg_dlss_present() {
    return fg_on_d3d12() ? dlssg::present() : dlss::fg_present();
}

bool fg_dlss_busy() {
    return fg_on_d3d12() ? dlssg::busy() : dlss::busy();
}

bool fg_dlss_dir_given() {
    return fg_on_d3d12() ? settings::sl_dir_given() : settings::dlss_dir_given();
}

bool fg_dlss_chosen() {
    return settings::in_use("RSX_FG") == "2";
}

// DLSS picked: settings::set has put RSX_FG=2 into the environment, and the core switches as soon as it finds the files, which
// can be those of an earlier licence, before the licences are answered. So the live value stays at the last choice
// (sFgBefore) until the job reports Built (or fails with files in place); Not now or a failure sets the last choice again.
bool sFgHeld = false;              // the live RSX_FG is held at sFgBefore while DLSS's licences and job are open

void fg_hold() {
    if (settings::pinned("RSX_FG")) return;
    sFgHeld = true;
    ps3_setenv("RSX_FG", sFgBefore.c_str());
}

void fg_release() {
    if (!sFgHeld) return;
    sFgHeld = false;
    if (fg_dlss_chosen() && !settings::pinned("RSX_FG")) ps3_setenv("RSX_FG", "2");
}

void fg_tell(const std::string& text, bool warns) {
    sFgNotice = text;
    sFgNoticeWarns = warns;
}

std::string fg_name(const std::string& value) {
    return value == "1" ? "FSR 3.1" : value == "2" ? "DLSS" : "Off";
}

void fg_revert(const std::string& text, bool warns) {
    sFgHeld = false;
    settings::set("RSX_FG", sFgBefore);
    fg_tell(text + " Frame generation is back to " + fg_name(sFgBefore) + ".", warns);
}

void fg_dlss_fail(const std::string& raw) {
    std::fprintf(stderr, "[ui] DLSS frame generation: not ready (%s)\n", log_line(raw).c_str());
    const std::string plain = files::plain_failure(raw);
    files::pick(fg_kind()).failed(plain);
    if (!fg_dlss_chosen()) return;
    if (fg_dlss_present()) {
        fg_release();  // (the files that are here are used: the core switches now)
        if (sFgPick)
            fg_tell("DLSS frame generation's files could not be brought up to date. " + plain + " The ones here are used.",
                    true);
        return;
    }
    if (!sFgPick) return;
    fg_revert("DLSS frame generation could not be made ready. " + plain, true);
}

void fg_dlss_build() {
    std::string why;
    if (!files::start(fg_kind(), why)) return fg_dlss_fail(why);
    if (sFgPick && !fg_dlss_present()) files::pick(fg_kind()).begin("RSX_FG", sFgBefore);
}

// DLSS picked (again: the choice in use pressed again, which only gets what is missing): NVIDIA's licences first, unless they
// were accepted (with DLSS's: one screen for both), then the job, which does nothing when the files are current. Not for a
// folder the player named (RSX_SL_DIR; RSX_DLSS_DIR on the Vulkan renderer). On Vulkan the job is DLSS's, under DLSS's
// licence alone (no Streamline there); a DLSS job that runs already, for the Upscaler, brings the files too.
void fg_dlss_begin(bool again) {
    if (fg_dlss_dir_given()) return;
    if (again && fg_dlss_present()) return;
    fg_hold();
    if (fg_dlss_busy() || sLicenceUp) return;
    sFgPick = true;
    const nvidia::Pins* pins = licence_pins();
    if (!pins) return fg_dlss_fail("setup's files could not be read");
    if (!nvidia::accepted(*pins, fg_on_d3d12())) return licence_ask(fg_kind());
    fg_dlss_build();
}

// At start with DLSS frame generation on and its licences accepted: the same job once, quietly (it skips in a moment when
// its stamp is current).
void fg_dlss_check_at_start() {   // (the Vulkan renderer's: dlaa_check_at_start, DLSS's job)
    if (!fg_dlss_chosen() || settings::sl_dir_given() || !renderer_is_d3d12() || !dlssg::present() || dlssg::busy()) return;
    const nvidia::Pins* pins = licence_pins();
    if (!pins || !nvidia::accepted(*pins, true)) return;
    sFgPick = false;
    std::fprintf(stderr, "[ui] DLSS frame generation: checking that its files are current\n");
    fg_dlss_build();
}

void fg_dlss_poll() {
    static bool checked = false;
    if (!checked) {
        checked = true;
        fg_dlss_check_at_start();
    }
    switch (dlssg::poll()) {
    case dlssg::Result::None:
        return;
    case dlssg::Result::Built:
        files::pick(Kind::DlssFg).done();
        // (the core reads RSX_SL_DIR at start; the folder is the same, but a started game may not have had the value)
        ps3_setenv("RSX_SL_DIR", report::narrow(dlssg::built_dir().wstring()).c_str());
        std::fprintf(stderr, "[ui] DLSS frame generation: NVIDIA's files and the bridge are %s\n",
                     dlssg::skipped() ? "current" : "in place");
        fg_release();  // (the files and the licences are in place: the core switches now)
        if (!fg_dlss_chosen()) return;
        // (a job that found the files current did nothing the player waited for: no toast)
        if (!dlssg::skipped())
            fg_tell(sFgPick ? "DLSS frame generation's files are in place. It is switched on now."
                            : "DLSS frame generation's files were brought up to date.",
                    false);
        return;
    case dlssg::Result::Failed:
        return fg_dlss_fail(dlssg::why());
    }
}

// The end of DLSS's job (dlaa_poll reads it once) for the Vulkan renderer's DLSS frame generation: its files came with
// it, whichever pick started it.
void fg_vk_job_end(dlss::Result end) {
    if (fg_on_d3d12()) return;
    if (end != dlss::Result::Built || !dlss::fg_present()) {   // (failed, or built without the model: not ready)
        if (end != dlss::Result::None && (sFgPick || fg_dlss_chosen()))
            fg_dlss_fail(end == dlss::Result::Built ? "NVIDIA's frame generation file is not there after the job"
                                                    : dlss::why());
        sFgPick = false;
        return;
    }
    files::pick(Kind::DlssFgVk).done();
    const bool told = sFgPick;
    sFgPick = false;
    fg_release();  // (the files and the licence are in place: the core switches now)
    if (!fg_dlss_chosen() || dlss::skipped() || !told) return;
    fg_tell("DLSS frame generation's files are in place. It is switched on now.", false);
}

// The licence screen was answered: Accept writes both receipts and goes on with the pick that asked; Not now puts that
// pick's setting back.
void licence_answered(bool accepted) {
    sLicenceUp = false;
    const Kind kind = sLicenceFor;
    if (accepted) {
        std::fprintf(stderr, "[ui] NVIDIA's licences accepted (for %s)\n", files::engine_name(kind));
        if (const nvidia::Pins* pins = licence_pins()) nvidia::accept(*pins);
        if (kind == Kind::Dlss) {
            if (dlaa_chosen()) dlaa_build();
        } else if (fg_dlss_chosen()) {
            fg_dlss_build();
        }
        return;
    }
    std::fprintf(stderr, "[ui] NVIDIA's licences: not now (for %s)\n", files::engine_name(kind));
    if (kind == Kind::Dlss) {
        if (!dlaa_chosen()) return;
        settings::set("RSX_AA", sAaBefore);
        aa_tell("DLSS was not turned on.", false);
    } else {
        sFgHeld = false;
        if (!fg_dlss_chosen()) return;
        settings::set("RSX_FG", sFgBefore);
        fg_tell("DLSS frame generation was not turned on.", false);
    }
}

// ---- FSR 3.1 ----

// AMD's licence: a receipt keyed to the pinned commit, so a pin that moves asks again. Pressing Download is the agreement.
bool fsr_receipt() {
    return settings::get("ffx_licence") == ffx::pinned_commit();
}

// Where the files come from, for the question (ffx_files.hpp): AMD's own on Windows, our builds of AMD's source elsewhere.
#ifdef _WIN32
constexpr const char* kFsrFrom = " They come from AMD's FidelityFX page on GitHub and are checked before use. They are AMD's, under the ";
#else
constexpr const char* kFsrFrom = " They are this project's builds of AMD's FidelityFX SDK, from its releases on GitHub, and are "
                                 "checked before use. They are under the ";
#endif

// The download's question, with the licence by name and a link: Read the licence opens the page and asks again.
void fsr_ask(const std::string& title, const std::string& what, const std::string& after, std::function<void()> download,
             std::function<void()> cancel) {
    const bool asked = ask(Question{
        .title = title,
        .body = what + kFsrFrom +
                ffx::licence_name() + ": Download means you agree to it, and Read the licence opens it in your browser. " +
                after,
        .answers = {{"Download",
                        [download] {
                            settings::set("ffx_licence", ffx::pinned_commit());
                            download();
                        }},
                    {"Read the licence",
                        [=] {
                            open_url(ffx::licence_url().c_str());
                            fsr_ask(title, what, after, download, cancel);
                        }},
                    {"Cancel", cancel}},
        .safe = 2,
    });
    if (!asked) cancel();  // (another question is up: nothing was agreed)
}

// Starts AMD's download for a pick of `key` (it held `before`). The window shows it.
void fsr_download(const char* key, const std::string& before, bool& watching) {
    std::string why;
    if (!files::start(Kind::Fsr, why)) {
        std::fprintf(stderr, "[ui] FSR 3.1: the download could not start (%s)\n", log_line(why).c_str());
        const std::string plain = files::plain_failure(why);
        files::pick(Kind::Fsr).failed(plain);
        settings::set(key, before);
        if (std::string_view(key) == "RSX_AA")
            aa_tell("FSR 3.1 could not be made ready. " + plain + " The Upscaler is back to " + upscaler_name(before) + ".",
                    true);
        else
            fg_tell("FSR 3.1 could not be made ready. " + plain + " Frame generation is back to " + fg_name(before) + ".",
                    true);
        return;
    }
    watching = true;
    files::pick(Kind::Fsr).begin(key, before);
}

// FSR 3.1 picked: AMD's third file is asked for when it is missing (with the upscaler's two, when those are missing too).
void fg_fsr_begin() {
    if (ffx::frame_generation_present()) return;
    if (ffx::state() == ffx::State::Running) {  // (a download is on already: it brings every file)
        sFgFsrWatching = true;
        files::pick(Kind::Fsr).begin("RSX_FG", sFgBefore);
        return;
    }
    const auto go = [] { fsr_download("RSX_FG", sFgBefore, sFgFsrWatching); };
    if (fsr_receipt()) return go();
    const bool all = !ffx::present();
#ifdef _WIN32
    const std::string need = all ? "three files from AMD (" + ffx::megabytes(ffx::total()) + "; the Upscaler's two come with it)."
                                 : "one file from AMD (" + ffx::megabytes(ffx::frame_generation_size()) + ").";
#else
    const std::string need = all ? "two files (" + ffx::megabytes(ffx::total()) + ", with the Upscaler's)."
                                 : "one file (" + ffx::megabytes(ffx::frame_generation_size()) + ").";
#endif
    fsr_ask("Download AMD's frame generation file?", "FSR 3.1 frame generation needs " + need,
            "Frame generation switches on when the download is done.", go, [] { settings::set("RSX_FG", sFgBefore); });
}

void fg_fsr_poll() {
    if (!sFgFsrWatching) return;
    const ffx::State state = ffx::state();
    if (state == ffx::State::Running) return;
    sFgFsrWatching = false;
    if (state == ffx::State::Done) {
        files::pick(Kind::Fsr).done();
        ps3_setenv("RSX_FFX_DIR", report::narrow(ffx::dir().wstring()).c_str());
        std::fprintf(stderr, "[ui] FSR 3.1 frame generation: AMD's files are in place\n");
        if (fg_fsr_chosen()) fg_tell("FSR 3.1 frame generation's file is in place. It is switched on now.", false);
    } else if (state == ffx::State::Failed) {
        std::fprintf(stderr, "[ui] FSR 3.1 frame generation: AMD's files could not be downloaded (%s)\n",
                     log_line(ffx::why()).c_str());
        const std::string plain = files::plain_failure(ffx::why());
        files::pick(Kind::Fsr).failed(plain);
        if (fg_fsr_chosen()) fg_revert("AMD's file could not be downloaded. " + plain, true);
    }
}

void fg_poll() {
    fg_dlss_poll();
    fg_fsr_poll();
}

// The download window's Cancel: the job stops, the settings it changed go back (Pick::cancel), and a toast says so.
void window_cancelled(Kind kind) {
    if (!files::pick(kind).cancel()) return;
    if (kind == Kind::DlssFg || kind == Kind::DlssFgVk) {
        sFgHeld = false;
        fg_tell("DLSS frame generation was not turned on.", false);
        return;
    }
    if (kind == Kind::Fsr) sAaWatching = sFgFsrWatching = false;  // (the one download is for both; DLSS's has no watcher)
    aa_tell(kind == Kind::Dlss ? "DLSS was not turned on." : "The download was cancelled. FSR 3.1 was not turned on.", false);
}

void show_window(Kind kind) {
    files::pick(kind).window_opened();
    push_document(std::make_unique<GetFilesWindow>(GetFilesWindow::Props{
        .kind = kind,
        .hide = [kind] { files::pick(kind).hide(); },
        .cancel = [kind] { window_cancelled(kind); },
        .closed = [kind] { files::pick(kind).window_closed(); },
    }));
}

constexpr Kind kKinds[] = {Kind::Dlss, Kind::DlssFg, Kind::Fsr, Kind::DlssFgVk};
}  // namespace

// Asked as the row is drawn. Says nothing for a second after the picture went SDR or the row went On (the swap chain
// changes between frames), and asks Windows about the display at most once a second (DXGI's outputs).
std::string hdr_why() {
    using Clock = std::chrono::steady_clock;
    static bool sdr = false;
    static Clock::time_point since, asked;
    static std::string said;
    if (settings::in_use("RSX_HDR") != "1" || host::hdr_output() != 0) {
        sdr = false;
        return {};
    }
    const Clock::time_point now = Clock::now();
    if (!sdr) {
        sdr = true;
        since = now;
        said.clear();
    }
    if (now - since < std::chrono::seconds(1)) return {};
    if (said.empty() || now - asked >= std::chrono::seconds(1)) {
        asked = now;
#ifdef _WIN32
        said = setup::display().hdr
                   ? "The picture stays SDR: Windows has HDR on for this display, but the game's HDR output could "
                     "not start. The game's log says why."
                   : "The picture stays SDR: HDR is off for this display in Windows. Turn on Use HDR in Windows' "
                     "Settings > System > Display.";
#else
        said = "The picture stays SDR: the desktop offers this window no HDR output. Turn on HDR for the display in "
               "your desktop's settings, then restart the game.";
#endif
    }
    return said;
}

bool renderer_is_d3d12() {
#ifdef _WIN32
    if (const char* r = report::renderer_name(nullptr)) return std::string_view(r) == "d3d12";
    return settings::in_use("RSX_BACKEND") != "vulkan";  // (before the window: as the Renderer row says)
#else
    return false;  // (off Windows the upscalers and frame generation are the Vulkan renderer's: vkd3d's D3D12 has none)
#endif
}

FsrFiles fsr_files() {
    if (ffx::present()) return FsrFiles::Ready;
    return ffx::state() == ffx::State::Running ? FsrFiles::Downloading : FsrFiles::Missing;
}

std::string fsr_progress() {
    return files::row_progress(Kind::Fsr);
}

bool nvidia_gpu() {
    return dlss::nvidia_gpu();
}

bool dlaa_dir_given() {
    return settings::dlss_dir_given();
}

std::string upscaler_why() {
#if DES_UP_GETTERS
    const int why = rsxc_up_why();
    const char* text = why ? rsxc_up_why_text(why) : nullptr;
    return text ? text : "";
#else
    return "";
#endif
}

bool up_drawing(UpDrawing& out) {
#if DES_UP_GETTERS
    out.engine = rsxc_up_drawing(&out.rw, &out.rh, &out.ow, &out.oh, &out.pct);
    return true;
#else
    (void)out;
    return false;
#endif
}

DlaaFiles dlaa_files() {
    if (dlss::present()) return DlaaFiles::Ready;
    return dlss::busy() || (sLicenceUp && sLicenceFor == Kind::Dlss) ? DlaaFiles::Working : DlaaFiles::Missing;
}

std::string dlaa_progress() {
    if (!dlss::busy()) return "waiting for you to accept NVIDIA's licences";
    return files::row_progress(Kind::Dlss);
}

FgFiles fg_files(bool dlss) {
    if (dlss) {
        if (fg_dlss_present()) return FgFiles::Ready;
        return fg_dlss_busy() || (sLicenceUp && sLicenceFor == fg_kind()) ? FgFiles::Working : FgFiles::Missing;
    }
    if (ffx::frame_generation_present()) return FgFiles::Ready;
    return ffx::state() == ffx::State::Running ? FgFiles::Working : FgFiles::Missing;
}

std::string fg_progress(bool dlss) {
    if (!dlss) return files::row_progress(Kind::Fsr);
    if (!fg_dlss_busy()) return "waiting for you to accept NVIDIA's licences";
    return files::row_progress(fg_kind());
}

std::string fg_failure(bool dlss) {
    const files::Pick& p = files::pick(dlss ? fg_kind() : Kind::Fsr);
    return p.failure_shown() ? p.failure() : std::string();
}

bool fg_gpu() {
    return dlssg::capable_gpu();
}

bool fg_dir_given() {
    return fg_dlss_dir_given();
}

void fg_seen(const std::string& value) {
    if (sFgHeld) return;  // (DLSS is picked but not answered: the last choice stays the one to go back to)
    if (value == "0" || (value == "1" && ffx::frame_generation_present()) || (value == "2" && fg_dlss_present()))
        sFgBefore = value;
}

void fg_changed() {
    if (!fg_dlss_chosen() && sFgHeld) sFgHeld = false;  // (another choice while DLSS's licences were open: the core takes this one)
    if (fg_dlss_chosen()) return fg_dlss_begin(false);
    if (fg_fsr_chosen()) fg_fsr_begin();
}

void fg_again() {
    if (fg_dlss_chosen()) return fg_dlss_begin(true);
    if (fg_fsr_chosen()) fg_fsr_begin();
}

int fg_rule(bool dlss, const std::string& aa, bool hdr) {
#if defined(_WIN32) || DES_RSX_VK_UPSCALERS
    return rsxc_up_rule_fg_why(dlss ? 2 : 1, std::atoi(aa.c_str()), hdr ? 1 : 0);
#else
    (void)dlss, (void)aa, (void)hdr;
    return 0;
#endif
}

int fg_dlss_most() {
#if defined(_WIN32) || DES_RSX_VK_UPSCALERS
    return rsxc_fg_dlss_most();
#else
    return 0;
#endif
}

FgAuto fg_auto() {
    FgAuto a;
#if defined(_WIN32) || DES_RSX_VK_UPSCALERS
    const std::string v = settings::in_use("RSX_FG");
    a.engine = v == "1" || v == "2";
    if (a.engine) {
        a.pick = rsxc_fg_auto_pick();
        a.whyCode = rsxc_fg_why();
        if (a.whyCode) a.why = rsxc_fg_why_text(a.whyCode);
    }
#endif
    a.capMhz = des_frame_target_mhz();
    return a;
}

void aa_seen(const std::string& value) {
    if (value != "4" && value != "5") sAaBefore = value;
    if (value == "0" || value == "1" || value == "2") sAaLast = value;
}

void aa_changed() {
    // (the Upscaler row's Off: only an upscaler's value gets here as "0"; Anti-aliasing's last choice comes back)
    if (settings::in_use("RSX_AA") == "0" && sAaLast != "0") return settings::set("RSX_AA", sAaLast);
    if (dlaa_chosen()) return dlaa_begin(false);  // (both renderers: one bridge holds both halves)
    if (!fsr_chosen() || ffx::present()) return;  // (FSR 3.1 runs on both renderers: AMD's set for the one in use)
    if (ffx::state() == ffx::State::Running) {  // (a download is on already, for frame generation: this one rides on it)
        sAaWatching = true;
        files::pick(Kind::Fsr).begin("RSX_AA", sAaBefore);
        return;
    }
    const auto go = [] { fsr_download("RSX_AA", sAaBefore, sAaWatching); };
    if (fsr_receipt()) return go();
    fsr_ask("Download AMD's FSR files?",
#ifdef _WIN32
            "FSR 3.1 needs three files from AMD (" + ffx::megabytes(ffx::total()) +
                ": two for the Upscaler, one for frame generation).",
#else
            "FSR 3.1 needs two files (" + ffx::megabytes(ffx::total()) + ": one for the Upscaler, one for frame generation).",
#endif
            "TAA runs until they are in place.", go, [] { settings::set("RSX_AA", sAaBefore); });
}

void aa_again() {
    if (dlaa_chosen()) return dlaa_begin(true);
    aa_changed();
}

void aa_row_again() {
    const std::string v = settings::in_use("RSX_AA");
    if (v == "3" || v == "4" || v == "5") settings::set("RSX_AA", "0");
}

void aa_poll() {
    if (files::setup_page_up()) return;  // (setup's page has the jobs' ends: files_flow.hpp)
    fg_poll();
    dlaa_poll();
    if (!sAaWatching) return;
    const ffx::State state = ffx::state();
    if (state == ffx::State::Running) return;
    sAaWatching = false;
    if (state == ffx::State::Done) {
        files::pick(Kind::Fsr).done();
        // (the core tries again for its files after any ps3_setenv; the value is the same, so FSR starts now)
        ps3_setenv("RSX_FFX_DIR", report::narrow(ffx::dir().wstring()).c_str());
        std::fprintf(stderr, "[ui] FSR 3.1: AMD's files are in place\n");
        if (fsr_chosen()) {
            sAaNotice = "FSR 3.1 is on.";
            sAaNoticeWarns = false;
        }
    } else if (state == ffx::State::Failed) {
        std::fprintf(stderr, "[ui] FSR 3.1: AMD's files could not be downloaded (%s)\n", log_line(ffx::why()).c_str());
        const std::string plain = files::plain_failure(ffx::why());
        files::pick(Kind::Fsr).failed(plain);
        if (!fsr_chosen()) return;
        settings::set("RSX_AA", sAaBefore);
        sAaNotice = "AMD's files could not be downloaded. " + plain + " The Upscaler is back to " +
                    upscaler_name(sAaBefore) + ".";
        sAaNoticeWarns = true;
    }
}

bool aa_notice_pending() {
    if (!sAaNotice.empty() || sLicenceShow || !sFgNotice.empty()) return true;
    for (const Kind kind : kKinds)
        if (files::pick(kind).window_wanted()) return true;
    return false;
}

void aa_notice_drain() {
    if (sLicenceShow) {
        std::fprintf(stderr, "[ui] NVIDIA's licences: the page is up\n");
        sLicenceShow = false;
        const nvidia::Pins* pins = licence_pins();
        if (!pins) {  // (setup's tables went missing after they were read: nothing can be accepted)
            sLicenceUp = false;
            if (sLicenceFor == Kind::Dlss) dlaa_fail("setup's files could not be read");
            else fg_dlss_fail("setup's files could not be read");
        } else {
            // (a page that goes without an answer, closed with the other documents, counts as "Not now")
            const auto answered = std::make_shared<bool>(false);
            push_document(std::make_unique<NvidiaLicenceWindow>(NvidiaLicenceWindow::Props{
                .licences = pins->licences,
                .accepted = [answered] { *answered = true; licence_answered(true); },
                .declined = [answered] { *answered = true; licence_answered(false); },
                .closed = [answered] { if (!*answered) licence_answered(false); },
            }));
        }
    }
    for (const Kind kind : kKinds)
        if (files::pick(kind).window_wanted()) show_window(kind);
    if (!sFgNotice.empty()) {
        push_toast({.type = sFgNoticeWarns ? "warning" : "", .title = "Frame generation",
            .content = "<toast-message-text>" + escape(sFgNotice) + "</toast-message-text>",
            .duration = std::chrono::seconds(8)});
        sFgNotice.clear();
    }
    if (sAaNotice.empty()) return;
    push_toast({.type = sAaNoticeWarns ? "warning" : "", .title = "Upscaler",
        .content = "<toast-message-text>" + escape(sAaNotice) + "</toast-message-text>",
        .duration = std::chrono::seconds(8)});
    sAaNotice.clear();
}

}  // namespace ui::catalog::hooks
