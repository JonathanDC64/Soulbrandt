// settings_hooks.hpp for the game: each hook forwards to the UI.
#include "settings_hooks.hpp"

#include "app.hpp"
#include "dlss_files.hpp"
#include "dlss_licence_window.hpp"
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
#include <memory>
#include <optional>
#include <string_view>

// cellPad.h (declared here: des_ui does not take ps3recomp's include paths): the i-th controller connected now, its
// PAD_CONTROLLER name ("controller1", "playstation2") and what it is ("DualSense (USB)"); 0 past the last.
extern "C" int cellPad_host_controller(int i, char* id, int idn, char* name, int namen);
extern "C" uint8_t g_des_region;  // des_region.h
extern "C" void ps3_setenv(const char* name, const char* value);  // boot_main.cpp: through the getenv cache
#if defined(_WIN32) && defined(PS3RECOMP_RSX_HAL)
// What drew the last 3D scene (rsxc_up.inc, the D3D12 renderer): 0 none, 1 FXAA, 2 SMAA, 3 TAA, 4 FSR 3.1, 5 DLSS; the
// render size, the output size and the render size as a percent of the output. Only a PS3RECOMP_RSX_HAL runtime has
// it (port/CMakeLists.txt gives this file that define with the others'): without it the footer is not shown.
extern "C" int rsxc_up_drawing(unsigned* rw, unsigned* rh, unsigned* ow, unsigned* oh, unsigned* pct);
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

bool up_drawing(UpDrawing& out) {
#if defined(_WIN32) && defined(PS3RECOMP_RSX_HAL)
    out.engine = rsxc_up_drawing(&out.rw, &out.rh, &out.ow, &out.oh, &out.pct);
    return true;
#else
    (void)out;
    return false;
#endif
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

void aa_again() {
    if (renderer_is_d3d12() && dlaa_chosen()) return dlaa_begin(true);
    aa_changed();
}

void aa_row_again() {
    const std::string v = settings::in_use("RSX_AA");
    if (v == "3" || v == "4" || v == "5") settings::set("RSX_AA", "0");
}

void aa_poll() {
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
    return !sAaNotice.empty() || sLicenceShow;
}

void aa_notice_drain() {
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
