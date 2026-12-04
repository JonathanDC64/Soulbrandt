// settings_hooks.hpp for the game: each hook forwards to the UI.
#include "settings_hooks.hpp"

#include "app.hpp"
#include "dlss_files.hpp"
#include "dlssg_files.hpp"
#include "dlss_licence_window.hpp"
#include "ffx_files.hpp"
#include "input.hpp"
#include "looks.hpp"
#include "modal.hpp"
#include "question.hpp"
#include "report.hpp"
#include "settings.hpp"
#include "settings_catalog.hpp"
#include "settings_values.hpp"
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
#include <memory>
#include <optional>
#include <string_view>

// cellPad.h (declared here: des_ui does not take ps3recomp's include paths): the i-th controller connected now, its
// PAD_CONTROLLER name ("controller1", "playstation2") and what it is ("DualSense (USB)"); 0 past the last.
extern "C" int cellPad_host_controller(int i, char* id, int idn, char* name, int namen);
extern "C" uint8_t g_des_region;  // des_region.h
extern "C" void ps3_setenv(const char* name, const char* value);  // boot_main.cpp: through the getenv cache
extern "C" int des_frame_target_mhz(void);                        // des_options.cpp: the frame rate its pacing aims at (mHz); 0: none
#ifdef _WIN32
// The renderer's frame generation getters (rsxc_fg.inc, the D3D12 renderer): 0 and "" while it is not running.
extern "C" int rsxc_fg_dlss_most(void);
extern "C" int rsxc_fg_auto_pick(void);
extern "C" int rsxc_fg_why(void);
extern "C" const char* rsxc_fg_why_text(int why);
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
// The last RSX_AA value but FSR 3.1 and DLSS: Cancel, a failed download or job and Decline go back to it.
std::string sAaBefore = "0";
// The last of Anti-aliasing's own (0 to 2): turning the Upscaler off goes back to it. Kept for this run only.
std::string sAaLast = "0";
std::string sAaNotice;        // a toast waiting for the UI to be awake (the UI thread's only)
bool sAaWatching = false;     // a download this run started is running: its end is acted on once
bool sAaNoticeWarns = false;  // the toast is a warning
// DLSS: NVIDIA's licence text is fetched, then shown (the frame hook opens the page once the UI is awake), then the
// build job runs. sLicenceSum is the text's SHA-256, what Accept keeps and passes on.
bool sLicenceShow = false;    // the licence page is to be opened
bool sLicenceUp = false;      // from the licence's arrival until the page is answered
std::string sLicenceSum;
constexpr int kDlaaMb = 63;        // NVIDIA's files, as the help says (dlss.json's sizes)
constexpr int kDlaaFetched = 900;  // of the job's 1000: the downloads (dlss.py SDK_PART); the build is the rest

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

// The job could not be had. Files already there keep working (a failed update changes nothing; a pick says so, the check
// at start only logs). With none there, back to the choice before, and why in a toast.
void dlaa_fail(std::string why) {
    const std::size_t eol = why.find('\n');
    if (eol != std::string::npos) why.resize(eol);
    if (why.size() > 200) why = why.substr(0, 200) + "...";
    std::fprintf(stderr, "[ui] DLSS: not ready (%s)\n", why.c_str());
    if (!dlaa_chosen()) return;
    if (dlss::present()) {
        if (sPick) aa_tell("DLSS's files could not be brought up to date (" + why + "). The ones here are used.", true);
        return;
    }
    if (!sPick) return;
    settings::set("RSX_AA", sAaBefore);
    aa_tell("DLSS could not be made ready (" + why + "). The Upscaler is back to " + upscaler_name(sAaBefore) + ".",
            true);
}

void dlaa_build(const std::string& sum) {
    if (!dlss::build(sum)) dlaa_fail(dlss::why());
}

// DLSS picked (again: the choice in use pressed again, which only gets what is missing): the licence text comes first,
// then the job, which does nothing when the files are current. Not for a folder the player named (RSX_DLSS_DIR).
void dlaa_begin(bool again) {
    if (settings::dlss_dir_given() || dlss::busy() || sLicenceUp) return;
    if (again && dlss::present()) return;
    sPick = true;
    if (!dlss::fetch_licence()) dlaa_fail(dlss::why());
}

// At start with DLSS on and its licence accepted: the same job once, quietly. It skips in a moment when its stamp is
// current, and rebuilds for a new pin, bridge source or recipe. The files stay usable meanwhile.
void dlaa_check_at_start() {
    const std::string sum = settings::get("dlss_licence");
    if (!dlaa_chosen() || sum.empty() || settings::dlss_dir_given() || !renderer_is_d3d12() || !dlss::present() ||
        dlss::busy())
        return;
    sPick = false;
    std::fprintf(stderr, "[ui] DLSS: checking that its files are current\n");
    dlaa_build(sum);
}

void dlaa_poll() {
    static bool checked = false;
    if (!checked) {
        checked = true;
        dlaa_check_at_start();
    }
    switch (dlss::poll()) {
    case dlss::Result::None:
        return;
    case dlss::Result::Licence: {
        const std::string sum = sha256_file(dlss::licence());
        if (sum.empty()) return dlaa_fail("NVIDIA's licence text could not be read");
        if (!dlaa_chosen()) return;  // (the player went on to another choice meanwhile)
        if (settings::get("dlss_licence") == sum) {
            std::fprintf(stderr, "[ui] DLSS: NVIDIA's licence was accepted before\n");
            return dlaa_build(sum);
        }
        sLicenceSum = sum;
        sLicenceShow = sLicenceUp = true;
        return;
    }
    case dlss::Result::Built:
        // (the core tries again for its files after any ps3_setenv; the value is the same, so DLSS starts now)
        ps3_setenv("RSX_DLSS_DIR", report::narrow(dlss::built_dir().wstring()).c_str());
        std::fprintf(stderr, "[ui] DLSS: NVIDIA's files and the bridge are %s\n",
                     dlss::skipped() ? "current" : "in place");
        if (!dlaa_chosen()) return;
        if (sPick) aa_tell("DLSS is on.", false);
        else if (!dlss::skipped()) aa_tell("DLSS's files were brought up to date.", false);
        return;
    case dlss::Result::Failed:
        return dlaa_fail(dlss::why());
    }
}

void licence_answered(bool accepted) {
    sLicenceUp = false;
    if (accepted) {
        settings::set("dlss_licence", sLicenceSum);
        std::fprintf(stderr, "[ui] DLSS: NVIDIA's licence accepted\n");
        if (dlaa_chosen()) dlaa_build(sLicenceSum);
    } else {
        std::fprintf(stderr, "[ui] DLSS: NVIDIA's licence declined\n");
        if (dlaa_chosen()) {
            settings::set("RSX_AA", sAaBefore);
            aa_tell("DLSS was not turned on.", false);
        }
    }
}

// ---- Frame generation ----
// FSR 3.1's file (AMD's third, which every FSR download brings) is fetched by ffx_files; DLSS's files by setup's `dlssg` job,
// after the licence page. Either way the choice takes effect at once (RSX_FG is live: the core makes the swap chain again
// between two frames, and tries again after the setenv that ends a job), so the end of a job is told in a toast.
std::string sFgBefore = "0";       // the last RSX_FG whose files are in place: Cancel, Decline and a failed job go back to it
std::string sFgNotice;             // a toast waiting for the UI to be awake
bool sFgNoticeWarns = false;
bool sFgFsrWatching = false;       // a download this run started for frame generation is running: its end is acted on once
bool sFgLicenceShow = false;       // the licence page is to be opened
bool sFgLicenceUp = false;         // from the licence's arrival until the page is answered
std::string sFgLicenceSum;
bool sFgPick = false;              // the job running is for a pick (its end is told in a toast), not the quiet check at start
constexpr int kFgMb = 9;           // NVIDIA's files, as the help says (dlssg.json's sizes)
constexpr int kFgFetched = 900;    // of the job's 1000: the downloads (dlssg.py); the build is the rest

bool fg_fsr_chosen() {
    return settings::in_use("RSX_FG") == "1";
}

bool fg_dlss_chosen() {
    return settings::in_use("RSX_FG") == "2";
}

// DLSS picked: settings::set has put RSX_FG=2 into the environment, and the core switches as soon as it finds the files, which
// can be those of an earlier licence, before the new licence page is answered. So the live value stays at the last choice
// (sFgBefore) until the job reports Built (or fails with files in place); declining or a failure sets the last choice again.
bool sFgHeld = false;              // the live RSX_FG is held at sFgBefore while DLSS's licence and job are open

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

void fg_dlss_fail(std::string why) {
    const std::size_t eol = why.find('\n');
    if (eol != std::string::npos) why.resize(eol);
    if (why.size() > 200) why = why.substr(0, 200) + "...";
    std::fprintf(stderr, "[ui] DLSS frame generation: not ready (%s)\n", why.c_str());
    if (!fg_dlss_chosen()) return;
    if (dlssg::present()) {
        fg_release();  // (the files that are here are used: the core switches now)
        if (sFgPick)
            fg_tell("DLSS frame generation's files could not be brought up to date (" + why + "). The ones here are used.",
                    true);
        return;
    }
    if (!sFgPick) return;
    fg_revert("DLSS frame generation could not be made ready (" + why + ").", true);
}

void fg_dlss_build(const std::string& sum) {
    if (!dlssg::build(sum)) fg_dlss_fail(dlssg::why());
}

// DLSS picked (again: the choice in use pressed again, which only gets what is missing): the licence text comes first, then
// the job, which does nothing when the files are current. Not for a folder the player named (RSX_SL_DIR).
void fg_dlss_begin(bool again) {
    if (settings::sl_dir_given()) return;
    if (again && dlssg::present()) return;
    fg_hold();
    if (dlssg::busy() || sFgLicenceUp) return;
    sFgPick = true;
    if (!dlssg::fetch_licence()) fg_dlss_fail(dlssg::why());
}

// At start with DLSS frame generation on and its licences accepted: the same job once, quietly (it skips in a moment when
// its stamp is current).
void fg_dlss_check_at_start() {
    const std::string sum = settings::get("dlssg_licence");
    if (!fg_dlss_chosen() || sum.empty() || settings::sl_dir_given() || !renderer_is_d3d12() || !dlssg::present() ||
        dlssg::busy())
        return;
    sFgPick = false;
    std::fprintf(stderr, "[ui] DLSS frame generation: checking that its files are current\n");
    fg_dlss_build(sum);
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
    case dlssg::Result::Licence: {
        const std::string sum = sha256_file(dlssg::licence());
        if (sum.empty()) return fg_dlss_fail("NVIDIA's licence text could not be read");
        if (!fg_dlss_chosen()) return fg_release();  // (the player went on to another choice meanwhile)
        if (settings::get("dlssg_licence") == sum) {
            std::fprintf(stderr, "[ui] DLSS frame generation: NVIDIA's licences were accepted before\n");
            return fg_dlss_build(sum);
        }
        sFgLicenceSum = sum;
        sFgLicenceShow = sFgLicenceUp = true;
        return;
    }
    case dlssg::Result::Built:
        // (the core reads RSX_SL_DIR at start; the folder is the same, but a started game may not have had the value)
        ps3_setenv("RSX_SL_DIR", report::narrow(dlssg::built_dir().wstring()).c_str());
        std::fprintf(stderr, "[ui] DLSS frame generation: NVIDIA's files and the bridge are %s\n",
                     dlssg::skipped() ? "current" : "in place");
        fg_release();  // (the files and the licence are in place: the core switches now)
        if (!fg_dlss_chosen()) return;
        if (sFgPick) fg_tell("DLSS frame generation's files are in place. It is switched on now.", false);
        else if (!dlssg::skipped()) fg_tell("DLSS frame generation's files were brought up to date.", false);
        return;
    case dlssg::Result::Failed:
        return fg_dlss_fail(dlssg::why());
    }
}

void fg_licence_answered(bool accepted) {
    sFgLicenceUp = false;
    if (accepted) {
        settings::set("dlssg_licence", sFgLicenceSum);
        std::fprintf(stderr, "[ui] DLSS frame generation: NVIDIA's licences accepted\n");
        if (fg_dlss_chosen()) fg_dlss_build(sFgLicenceSum);
    } else {
        std::fprintf(stderr, "[ui] DLSS frame generation: NVIDIA's licences declined\n");
        sFgHeld = false;
        if (fg_dlss_chosen()) {
            settings::set("RSX_FG", sFgBefore);
            fg_tell("DLSS frame generation was not turned on.", false);
        }
    }
}

// FSR 3.1 picked: AMD's third file is asked for when it is missing (with the upscaler's two, when those are missing too).
void fg_fsr_begin() {
    if (ffx::frame_generation_present()) return;
    if (ffx::state() == ffx::State::Running) {  // (a download is on already: it brings every file)
        sFgFsrWatching = true;
        return;
    }
    const bool all = !ffx::present();
    const bool asked = ask(Question{
        .title = "Download AMD's frame generation file?",
        .body = std::string("FSR 3.1 frame generation needs ") +
                (all ? "three files from AMD (87 MB; the Upscaler's two come with it)" : "one file from AMD (30 MB)") +
                ". They come from AMD's FidelityFX page on GitHub and are checked before use. They are AMD's, under "
                "AMD's licence (Settings > About > Made with). Frame generation switches on when the download is done.",
        .answers = {{"Download",
                        [] {
                            sFgFsrWatching = true;
                            ffx::start();
                        }},
                    {"Cancel", [] { settings::set("RSX_FG", sFgBefore); }}},
        .safe = 1,
    });
    if (!asked) settings::set("RSX_FG", sFgBefore);  // (another question is up: nothing was agreed)
}

void fg_poll() {
    fg_dlss_poll();
    if (!sFgFsrWatching) return;
    const ffx::State state = ffx::state();
    if (state == ffx::State::Running) return;
    sFgFsrWatching = false;
    if (state == ffx::State::Done) {
        ps3_setenv("RSX_FFX_DIR", report::narrow(ffx::dir().wstring()).c_str());
        std::fprintf(stderr, "[ui] FSR 3.1 frame generation: AMD's files are in place\n");
        if (fg_fsr_chosen()) fg_tell("FSR 3.1 frame generation's file is in place. It is switched on now.", false);
    } else if (state == ffx::State::Failed) {
        std::fprintf(stderr, "[ui] FSR 3.1 frame generation: AMD's files could not be downloaded (%s)\n",
                     ffx::why().c_str());
        if (fg_fsr_chosen()) fg_revert("AMD's file could not be downloaded (" + ffx::why() + ").", true);
    }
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

bool nvidia_gpu() {
    return dlss::nvidia_gpu();
}

bool dlaa_dir_given() {
    return settings::dlss_dir_given();
}

DlaaFiles dlaa_files() {
    if (dlss::present()) return DlaaFiles::Ready;
    return dlss::busy() || sLicenceUp ? DlaaFiles::Working : DlaaFiles::Missing;
}

std::string dlaa_progress() {
    if (dlss::step() == dlss::Step::Build) {
        const int p = dlss::permille();
        if (p >= kDlaaFetched) return "building a small part on this PC";
        return std::to_string(std::min(kDlaaMb, p * kDlaaMb / kDlaaFetched)) + " of " + std::to_string(kDlaaMb) + " MB";
    }
    return dlss::step() == dlss::Step::Licence ? "fetching NVIDIA's licence"
                                               : "waiting for you to accept NVIDIA's licence";
}

FgFiles fg_files(bool dlss) {
    if (dlss) {
        if (dlssg::present()) return FgFiles::Ready;
        return dlssg::busy() || sFgLicenceUp ? FgFiles::Working : FgFiles::Missing;
    }
    if (ffx::frame_generation_present()) return FgFiles::Ready;
    return ffx::state() == ffx::State::Running ? FgFiles::Working : FgFiles::Missing;
}

std::string fg_progress(bool dlss) {
    if (!dlss) return fsr_progress();
    if (dlssg::step() == dlssg::Step::Build) {
        const int p = dlssg::permille();
        if (p >= kFgFetched) return "building a small part on this PC";
        return std::to_string(std::min(kFgMb, p * kFgMb / kFgFetched)) + " of " + std::to_string(kFgMb) + " MB";
    }
    return dlssg::step() == dlssg::Step::Licence ? "fetching NVIDIA's licences"
                                                 : "waiting for you to accept NVIDIA's licences";
}

bool fg_gpu() {
    return dlssg::capable_gpu();
}

bool fg_dir_given() {
    return settings::sl_dir_given();
}

void fg_seen(const std::string& value) {
    if (sFgHeld) return;  // (DLSS is picked but not answered: the last choice stays the one to go back to)
    if (value == "0" || (value == "1" && ffx::frame_generation_present()) || (value == "2" && dlssg::present()))
        sFgBefore = value;
}

void fg_changed() {
    if (!fg_dlss_chosen() && sFgHeld) sFgHeld = false;  // (another choice while DLSS's licence was open: the core takes this one)
    if (!renderer_is_d3d12()) return;
    if (fg_dlss_chosen()) return fg_dlss_begin(false);
    if (fg_fsr_chosen()) fg_fsr_begin();
}

void fg_again() {
    if (!renderer_is_d3d12()) return;
    if (fg_dlss_chosen()) return fg_dlss_begin(true);
    if (fg_fsr_chosen()) fg_fsr_begin();
}

int fg_dlss_most() {
#ifdef _WIN32
    return rsxc_fg_dlss_most();
#else
    return 0;
#endif
}

FgAuto fg_auto() {
    FgAuto a;
#ifdef _WIN32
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
    if (!renderer_is_d3d12()) return;
    if (dlaa_chosen()) return dlaa_begin(false);
    if (!fsr_chosen() || ffx::present() || ffx::state() == ffx::State::Running) return;
    const bool asked = ask(Question{
        .title = "Download AMD's FSR files?",
        .body = "FSR 3.1 needs three files from AMD (87 MB: two for the Upscaler, one for frame generation). They "
                "come from AMD's FidelityFX page on GitHub and are checked before use. They are AMD's, under AMD's licence (Settings > About > Made with). TAA runs "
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

void aa_again() {
    if (renderer_is_d3d12() && dlaa_chosen()) return dlaa_begin(true);
    aa_changed();
}

void aa_row_again() {
    const std::string v = settings::in_use("RSX_AA");
    if (v == "3" || v == "4" || v == "5") settings::set("RSX_AA", "0");
}

void aa_poll() {
    fg_poll();
    dlaa_poll();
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
        sAaNotice = "AMD's files could not be downloaded (" + ffx::why() + "). The Upscaler is back to " +
                    upscaler_name(sAaBefore) + ".";
        sAaNoticeWarns = true;
    }
}

bool aa_notice_pending() {
    return !sAaNotice.empty() || sLicenceShow || !sFgNotice.empty() || sFgLicenceShow;
}

void aa_notice_drain() {
    if (sFgLicenceShow) {
        std::fprintf(stderr, "[ui] DLSS frame generation: the licence page is up\n");
        sFgLicenceShow = false;
        push_document(std::make_unique<DlssLicenceWindow>(DlssLicenceWindow::Props{
            .text = dlssg::licence(),
            .rail = "NVIDIA's licences",
            .title = "NVIDIA's licences for DLSS frame generation",
            .lead = "To use DLSS frame generation, NVIDIA's files are downloaded to this PC. They come under NVIDIA's "
                    "licences below (DLSS, Reflex and Streamline); accepting them is between you and NVIDIA.",
            .accepted = [] { fg_licence_answered(true); },
            .declined = [] { fg_licence_answered(false); },
            .closed = [] { sFgLicenceUp = false; },
        }));
    }
    if (!sFgNotice.empty()) {
        push_toast({.type = sFgNoticeWarns ? "warning" : "", .title = "Frame generation",
            .content = "<toast-message-text>" + escape(sFgNotice) + "</toast-message-text>",
            .duration = std::chrono::seconds(8)});
        sFgNotice.clear();
    }
    if (sLicenceShow) {
        std::fprintf(stderr, "[ui] DLSS: the licence page is up\n");
        sLicenceShow = false;
        push_document(std::make_unique<DlssLicenceWindow>(DlssLicenceWindow::Props{
            .text = dlss::licence(),
            .accepted = [] { licence_answered(true); },
            .declined = [] { licence_answered(false); },
            .closed = [] { sLicenceUp = false; },
        }));
    }
    if (sAaNotice.empty()) return;
    push_toast({.type = sAaNoticeWarns ? "warning" : "", .title = "Upscaler",
        .content = "<toast-message-text>" + escape(sAaNotice) + "</toast-message-text>",
        .duration = std::chrono::seconds(8)});
    sAaNotice.clear();
}

}  // namespace ui::catalog::hooks
