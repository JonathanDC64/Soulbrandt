// Settings' rows on their own (settings_catalog.cpp, with settings.cpp and settings_values.cpp; settings_hooks.hpp is
// this file's): every row's setting exists, its choices and numbers are sound, its help is written as the window
// expects (no "(KEY)" line, no "(original)" in a choice), and each row's text, notes and buttons can be made. For each
// disc region, the Language section shows its one row (none, and no heading, on the Japanese disc). The restart
// question (menu_pages.cpp) can name each restart-only setting by its row, with its value as the row shows it. No
// window, no game: the defaults only, in a settings file of its own under the system's temporary folder.
//
// Prints each tab's rows, a line per failure and "settings_catalog_check: N rows, M failed"; exit 1 on a failure.
// Built on demand: cmake --build <build> --target settings_catalog_check, then settings_catalog_check.
#include "settings.hpp"
#include "settings_catalog.hpp"
#include "settings_hooks.hpp"
#include "settings_rows.hpp"
#include "../../des_seamless.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <optional>
#include <regex>
#include <set>
#include <string>
#include <system_error>
#include <type_traits>
#include <variant>
#include <vector>

#ifdef _WIN32
#include <process.h>
#define getpid _getpid
#else
#include <unistd.h>
#endif

extern "C" void ps3_setenv(const char* name, const char* value) {
#ifdef _WIN32
    _putenv_s(name, value ? value : "");
#else
    if (value && *value) setenv(name, value, 1);
    else unsetenv(name);
#endif
}

// What settings.cpp needs of report.cpp and privacy.cpp: no data folder.
namespace ui::report {
const std::filesystem::path& data_dir() {
    static const std::filesystem::path none;
    return none;
}
void set_data_dir(const std::filesystem::path&) {}
std::string this_pc() { return "test-pc"; }
std::wstring widen(const std::string& s) { return std::wstring(s.begin(), s.end()); }  // (ASCII paths only here)
std::string narrow(const std::wstring& w) {
    std::string s;
    for (wchar_t c : w) s += char(c);
    return s;
}
FILE* open_file(const std::filesystem::path& path, const char* mode) {
#ifdef _WIN32
    return _wfopen(path.c_str(), std::wstring(mode, mode + std::strlen(mode)).c_str());
#else
    return std::fopen(path.c_str(), mode);
#endif
}
bool replace_file(const std::filesystem::path& from, const std::filesystem::path& to) {
    std::error_code ec;
    std::filesystem::rename(from, to, ec);
    return !ec;
}
}  // namespace ui::report

// What settings.cpp needs of setup_engine.cpp: no setup folder (RSX_DLSS_DIR is left alone).
namespace ui::setup {
const std::filesystem::path& data_dir() {
    static const std::filesystem::path none;
    return none;
}
}  // namespace ui::setup

namespace ui::privacy {
int version() { return 1; }
void set_needed(bool) {}
}  // namespace ui::privacy

// What settings.cpp needs of seamless co-op (des_seamless.cpp): off.
namespace des::seamless {
Mode mode() { return Mode::Off; }
bool start(const std::string&, std::string*) { return false; }
void held(const std::string&) {}
}  // namespace des::seamless

namespace {
int g_region = 0;
bool g_d3d12 = true;
bool g_fgGpu = true;
bool g_nvidiaGpu = true;
std::string g_fgFailure;                       // the last try's plain failure sentence
ui::catalog::hooks::FgFiles g_fgFiles = ui::catalog::hooks::FgFiles::Missing;
int g_fgMost = 2;
ui::catalog::hooks::FgAuto g_fgAuto;
}  // namespace

// settings_hooks.hpp, made up: two pads (one that can't say what it is), two swords, no updates.
namespace ui::catalog::hooks {
std::string escape(std::string_view text) {
    std::string out;
    for (char c : text) {
        if (c == '&') out += "&amp;";
        else if (c == '<') out += "&lt;";
        else if (c == '>') out += "&gt;";
        else if (c == '"') out += "&quot;";
        else out += c;
    }
    return out;
}
void open_url(const char*) {}
void toast(const std::string&, int) {}
int region() { return g_region; }
std::string menu_chord_label() { return "L3 + R3"; }
PadSupport pad_support() { return {"Xbox, PlayStation", "Gamepads the game reads."}; }
std::vector<Pad> connected_pads() { return {{"controller1", "Xbox Wireless Controller"}, {"controller2", ""}}; }
int stick_default_zone() { return 24; }
std::vector<Sword> swords() { return {{settings::get("DES_CURSOR_SWORD"), "The default sword"}, {"other", "Another"}}; }
void apply_scale() {}
void apply_look() {}
bool menu_height_used() { return true; }
bool start_effects_used() { return true; }
void party_size_changed() {}
std::string update_status() { return "Up to date."; }
bool update_possible() { return true; }
bool update_from_launcher() { return false; }
bool update_checking() { return false; }
void update_check() {}
std::string update_found_version() { return "9.9.9"; }
void open_update_notes() {}
std::string update_kept_version() { return "0.1.0"; }
void ask_go_back(const std::string&) {}
bool data_dir_known() { return false; }
std::string g_up_why;                  // the renderer's words for why the chosen upscaler is not running
std::string upscaler_why() { return g_up_why; }
bool renderer_is_d3d12() { return g_d3d12; }
bool g_files = false;  // the files of FSR 3.1 and DLSS are there
FsrFiles fsr_files() { return g_files ? FsrFiles::Ready : FsrFiles::Missing; }
std::string fsr_progress() { return "23 of 58 MB"; }
DlaaFiles dlaa_files() { return g_files ? DlaaFiles::Ready : DlaaFiles::Missing; }
std::string dlaa_progress() { return "23 of 63 MB"; }
std::string hdr_why() { return {}; }
void aa_seen(const std::string&) {}
void aa_changed() {}
void aa_again() {}
void aa_row_again() {}
bool nvidia_gpu() { return g_nvidiaGpu; }
bool g_up_known = true;  // a renderer to ask
UpDrawing g_up;          // what it says drew the last scene
bool up_drawing(UpDrawing& out) {
    out = g_up;
    return g_up_known;
}
bool dlaa_dir_given() { return false; }
FgFiles fg_files(bool) { return g_fgFiles; }
std::string fg_progress(bool) { return "23 of 87 MB"; }
std::string fg_failure(bool) { return g_fgFailure; }
bool fg_gpu() { return g_fgGpu; }
bool fg_dir_given() { return false; }
void fg_seen(const std::string&) {}
void fg_changed() {}
void fg_again() {}
// (the renderer's rules, rsxc_up_rules.h, as ps3recomp's test_rsx_up_rules checks them: HDR first, then the AA)
int fg_rule(bool dlss, const std::string& aa, bool hdr) {
    if (hdr) return 2;
    return aa == "4" || aa == "5" || (!dlss && aa == "3") ? 0 : 7;
}
int fg_dlss_most() { return g_fgMost; }
FgAuto fg_auto() { return g_fgAuto; }
void aa_poll() {}
bool aa_notice_pending() { return false; }
void aa_notice_drain() {}
}  // namespace ui::catalog::hooks

namespace {

namespace catalog = ui::catalog;
namespace settings = ui::settings;

int g_fail = 0;
std::string g_where;  // "Tab > Row"

void check(bool ok, const std::string& what) {
    if (!ok) {
        std::printf("  FAIL %s: %s\n", g_where.c_str(), what.c_str());
        g_fail++;
    }
}

// The help must not say its own "(KEY)": the window adds it (settings_catalog.hpp).
const std::regex kKeyLine(R"(\(([A-Z][A-Z0-9_]+|[a-z][a-z0-9_]+)\)\s*$)");

void check_kind(const catalog::RowDesc& row, const catalog::ChoiceRow& kind) {
    check(!(kind.live && !kind.choices.empty()), "both fixed and live choices");
    const std::vector<catalog::Choice> list = kind.live ? kind.live(settings::get(row.key)) : kind.choices;
    check(!list.empty(), "no choices");
    std::set<std::string> values;
    int originals = 0;
    for (const catalog::Choice& c : list) {
        check(values.insert(c.value).second, "the value \"" + c.value + "\" twice");
        check(!c.label.empty(), "a choice without a label");
        check(c.label.find("(original)") == std::string::npos,
            "\"" + c.label + "\" says (original): mark it Choice::original instead");
        originals += c.original;
        check(c.locked.empty() || !c.original, "a locked choice that is the original");
        check(c.locked.empty() || c.locked.back() != '.', "\"" + c.label + "\"'s reason ends in a full stop");
    }
    check(originals <= 1, "more than one original choice");
    if (!kind.live) {  // (the default must be one of the choices, or it shows as "Custom (...)")
        std::string def = settings::get(row.key);
        if (def.empty() && !kind.blank.empty()) def = kind.blank;
        check(values.count(def) == 1, "the default \"" + def + "\" is not one of the choices");
    }
    if (kind.custom) {
        check(!kind.custom->label.empty() && bool(kind.custom->value), "Custom without a label or a value");
        if (kind.custom->value) kind.custom->value();
    }
    if (kind.liveNote) {
        check(!kind.liveNote->note.text.empty() && kind.liveNote->visible, "a live note without text or a test");
        if (kind.liveNote->visible) kind.liveNote->visible();
    }
}

void check_kind(const catalog::RowDesc& row, const catalog::ToggleRow&) {
    const std::string def = settings::get(row.key);
    check(def.empty() || def == "0" || def == "1", "an on/off default of \"" + def + "\"");
}

void check_kind(const catalog::RowDesc&, const catalog::NumberRow& kind) {
    check(kind.min < kind.max, "min " + std::to_string(kind.min) + " is not below max " + std::to_string(kind.max));
    check(kind.step >= 1 && (kind.max - kind.min) % kind.step == 0, "a step that does not reach max");
    check(bool(kind.get) && bool(kind.set), "no get or set");
    if (!kind.get) return;
    const int v = kind.get();
    check(v >= kind.min && v <= kind.max, "its default " + std::to_string(v) + " is out of range");
    if (kind.format) check(!kind.format(v).empty(), "an empty formatted value");
    check(kind.stick == -1 || kind.stick == 0 || kind.stick == 1, "a stick other than 0 or 1");
}

void check_kind(const catalog::RowDesc&, const catalog::TextRow& kind) {
    check(kind.maxLength > 0, "no maximum length");
}

void check_kind(const catalog::RowDesc&, const catalog::InfoRow& kind) {
    kind.value();
}

void check_kind(const catalog::RowDesc&, const catalog::ActionRow&) {}

int check_row(const catalog::TabDesc& tab, const catalog::RowDesc& row) {
    g_where = tab.title + " > " + row.label;
    check(!row.label.empty(), "no label");
    const bool sets = !std::holds_alternative<catalog::InfoRow>(row.kind) && !std::holds_alternative<catalog::ActionRow>(row.kind);
    if (sets) {
        check(!row.key.empty() && settings::find(row.key), "the setting \"" + row.key + "\" is not in settings.cpp's kDefs");
    } else {
        check(row.key.empty(), "a key on a row that changes nothing");
        check(!(row.flags & catalog::kHideKey), "kHideKey on a row without a key");
    }
    const std::string help = row.help();
    check(!help.empty(), "no help");
    check(row.key.empty() || help.find("(" + row.key + ")") == std::string::npos, "the help says (" + row.key + ")");
    check(!std::regex_search(help, kKeyLine), "the help ends in a (KEY) line");
    const std::string full = catalog::help_with_key(row);
    check(row.key.empty() || (row.flags & catalog::kHideKey) || full.ends_with("(" + row.key + ")"),
        "help_with_key adds no (KEY)");
    row.footnote();
    if (row.notes)
        for (const catalog::Note& n : row.notes()) check(!n.text.empty(), "an empty note");
    if (row.locked) {
        row.locked();
        check(!row.lockedValue().empty(), "locked, with no value to show then");
    }
    if (row.buttons)
        for (const catalog::Button& b : row.buttons()) {
            check(!b.text.empty() && bool(b.press), "a button without text or press");
            if (b.disabled) b.disabled();
        }
    std::visit([&](const auto& kind) { check_kind(row, kind); }, row.kind);
    return 1;
}

// The restart question names what waits for a restart by its row: "Start maximized (Off)". Every restart-only setting
// has a row to name it by, but those never changed from Settings: the mods (the Mods window's own file now), the
// co-op host's address (the Co-op window applies it at once), co-op's two servers (by hand in settings.ini only)
// and, outside developer builds, Custom's address (its row, the only way to change it, is in developer builds only).
// A toggle and a number read as their rows show them, and a change waits for a restart until it is changed back.
void check_restart_names() {
    g_where = "restart question";
    std::set<std::string> elsewhere = {"DES_MODS", "DES_SEAMLESS_ADDRESS", "DES_SEAMLESS_INTRO", "DES_SEAMLESS_STUN"};
#if !DES_DEV
    elsewhere.insert("DES_NET_CUSTOM");
#endif
    for (const settings::Def& d : settings::defs()) {
        if (d.apply != settings::Apply::Restart || elsewhere.count(d.key)) continue;
        check(catalog::shown(d.key).has_value(), std::string("no row names ") + d.key + " (the question would show the key)");
    }
    const auto shown = [](const char* key) {
        const std::optional<catalog::Shown> s = catalog::shown(key);
        return s ? s->label + " (" + s->value + ")" : std::string("none");
    };
    check(settings::restart_pending().empty(), "something waits at the start");
    settings::set("DES_MAXIMIZED", "0");
    settings::set("DES_NET_P2P_PORT", "4000");
    check(shown("DES_MAXIMIZED") == "Start maximized (Off)", "Start maximized reads " + shown("DES_MAXIMIZED"));
    check(shown("DES_NET_P2P_PORT") == "P2P port (4000)", "P2P port reads " + shown("DES_NET_P2P_PORT"));
    const std::vector<std::string> waiting = settings::restart_pending();
    check(waiting == std::vector<std::string>{"DES_MAXIMIZED", "DES_NET_P2P_PORT"},
        "waiting: " + std::to_string(waiting.size()) + " settings, not the two changed");
    settings::set("DES_MAXIMIZED", "1");
    settings::set("DES_NET_P2P_PORT", "3658");
    check(settings::restart_pending().empty(), "changed back, something still waits");
}

// Co-op's settings on their own (the Seamless co-op screen's Settings): one tab of three sections, "When you host",
// "When you join" and "On your screen", each with the rows of the Network tab's section of that heading, in its
// order. The host's rows are the ones whose setting counts in the host's game for everyone (the players, the enemies'
// health); Co-op notices is each player's own, hosting or joining.
// Anti-aliasing and Upscaler share RSX_AA: each shows Off for the other's values, and Quality shows only with an
// Upscaler on.
void check_aa_rows() {
    g_where = "Picture > Anti-aliasing, Upscaler, Quality";
    const catalog::RowDesc* aa = nullptr;
    const catalog::RowDesc* up = nullptr;
    const catalog::RowDesc* quality = nullptr;
    const catalog::RowDesc* model = nullptr;
    for (const catalog::TabDesc& tab : catalog::tabs())
        for (const catalog::SectionDesc& s : tab.sections)
            for (const catalog::RowDesc& r : s.rows) {
                if (tab.title != "Picture") continue;
                if (r.label == "Anti-aliasing") aa = &r;
                if (r.label == "Upscaler") up = &r;
                if (r.label == "Quality") quality = &r;
                if (r.label == "DLSS model") model = &r;
            }
    const auto* aaKind = aa ? std::get_if<catalog::ChoiceRow>(&aa->kind) : nullptr;
    const auto* upKind = up ? std::get_if<catalog::ChoiceRow>(&up->kind) : nullptr;
    check(aaKind && upKind && quality && aa->key == "RSX_AA" && up->key == "RSX_AA" && quality->key == "RSX_UPSCALE",
          "the three rows, the first two on RSX_AA");
    if (!aaKind || !upKind || !quality || !aaKind->counts_as || !upKind->counts_as || !quality->when) {
        check(false, "no counts_as or no when");
        return;
    }
    const char* const aaShows[6] = {"0", "1", "2", "0", "0", "0"};
    const char* const upShows[6] = {"0", "0", "0", "3", "4", "5"};
    for (int v = 0; v < 6; v++) {
        const std::string value = std::to_string(v);
        check(aaKind->counts_as(value) == aaShows[v], "Anti-aliasing shows " + aaKind->counts_as(value) + " for " + value);
        check(upKind->counts_as(value) == upShows[v], "Upscaler shows " + upKind->counts_as(value) + " for " + value);
        settings::set("RSX_AA", value);
        check(quality->when() == (v >= 3), "Quality's shown state for RSX_AA=" + value);
        if (model && model->when) check(model->when() == (v == 5), "DLSS model's shown state for RSX_AA=" + value);
    }
    settings::set("RSX_AA", "0");

    // DLSS model: RSX_DLSS_PRESET, live; Auto (unset) first and the default, then the models by their letters.
    const auto* modelKind = model ? std::get_if<catalog::ChoiceRow>(&model->kind) : nullptr;
    check(modelKind && model->key == "RSX_DLSS_PRESET" && model->when, "the DLSS model row, on RSX_DLSS_PRESET, shown by a rule");
    if (!modelKind) return;
    check(settings::get("RSX_DLSS_PRESET").empty(), "RSX_DLSS_PRESET defaults to unset (Auto)");
    const char* const wanted[5][2] = {{"", "Auto"}, {"K", "Transformer (K)"}, {"M", "Transformer 2 (M)"},
        {"E", "CNN (E)"}, {"default", "NVIDIA's default"}};
    check(modelKind->choices.size() == 5, "five DLSS models");
    for (size_t i = 0; i < modelKind->choices.size() && i < 5; i++)
        check(modelKind->choices[i].value == wanted[i][0] && modelKind->choices[i].label == wanted[i][1],
              std::string("the DLSS model choice ") + wanted[i][1]);
    const settings::Def* def = settings::find("RSX_DLSS_PRESET");
    check(def && def->apply == settings::Apply::Live, "RSX_DLSS_PRESET is live (the renderer reads it each frame)");
}

// The footer under the Upscaler's rows: what really drew the last scene, from the renderer (stubbed here).
void check_up_footer() {
    g_where = "Picture > Drawing";
    const catalog::RowDesc* row = nullptr;
    for (const catalog::TabDesc& tab : catalog::tabs())
        for (const catalog::SectionDesc& s : tab.sections)
            for (const catalog::RowDesc& r : s.rows)
                if (tab.title == "Picture" && r.label == "Drawing") row = &r;
    const auto* info = row ? std::get_if<catalog::InfoRow>(&row->kind) : nullptr;
    check(info && info->everyFrame && row->key.empty() && row->when, "an info row read every frame, shown by a rule");
    if (!info || !row->when) return;
    namespace hooks = ui::catalog::hooks;
    const auto draws = [&](const char* aa, int engine, unsigned rw, unsigned rh, unsigned ow, unsigned oh, unsigned pct) {
        settings::set("RSX_AA", aa);
        hooks::g_up = {engine, rw, rh, ow, oh, pct};
        return info->value();
    };
    const auto says = [&](const std::string& got, const std::string& want) {
        check(got == want, "\"" + got + "\" for \"" + want + "\"");
    };
    says(draws("5", 5, 1280, 720, 1920, 1080, 67), "DLSS Quality 1280x720 to 1920x1080");
    says(draws("5", 5, 1920, 1080, 1920, 1080, 100), "DLAA 1920x1080");
    says(draws("4", 4, 1114, 626, 1920, 1080, 58), "FSR 3.1 Balanced 1114x626 to 1920x1080");
    says(draws("4", 4, 1920, 1080, 1920, 1080, 100), "FSR 3.1 Native AA 1920x1080");
    says(draws("4", 4, 960, 540, 1920, 1080, 50), "FSR 3.1 Performance 960x540 to 1920x1080");
    says(draws("4", 4, 640, 360, 1920, 1080, 33), "FSR 3.1 Ultra Performance 640x360 to 1920x1080");
    says(draws("4", 4, 1000, 562, 1920, 1080, 52), "FSR 3.1 52% 1000x562 to 1920x1080");
    says(draws("3", 3, 960, 540, 1920, 1080, 50), "TAA 960x540 to 1920x1080");
    says(draws("3", 3, 1920, 1080, 1920, 1080, 100), "TAA 1920x1080");
    says(draws("5", 3, 1280, 720, 1920, 1080, 67), "(DLSS not running: TAA in its place)");
    says(draws("4", 3, 1280, 720, 1920, 1080, 67), "(FSR 3.1 not running: TAA in its place)");
    says(draws("5", 0, 0, 0, 0, 0, 0), "(no 3D picture right now)");
    says(draws("3", 0, 0, 0, 0, 0, 0), "(no 3D picture right now)");
    for (int v = 0; v < 6; v++) {
        settings::set("RSX_AA", std::to_string(v));
        check(row->when() == (v >= 3), "the footer's shown state for RSX_AA=" + std::to_string(v));
    }
    settings::set("RSX_AA", "5");
    hooks::g_up_known = false;  // (not Windows, or a runtime without the getter: no footer at all)
    check(!row->when(), "a footer without a renderer to ask");
    hooks::g_up_known = true;
    settings::set("RSX_AA", "0");
}

// Frame generation: its rows follow RSX_FG (Off / FSR 3.1 / DLSS), the Amount's list follows the engine, and the notes
// say what keeps frames from being made.
void check_fg_rows() {
    g_where = "Picture > Frame generation, Amount, NVIDIA Reflex";
    const catalog::RowDesc* fg = nullptr;
    const catalog::RowDesc* amount = nullptr;
    const catalog::RowDesc* reflex = nullptr;
    for (const catalog::TabDesc& tab : catalog::tabs())
        for (const catalog::SectionDesc& s : tab.sections)
            for (const catalog::RowDesc& r : s.rows) {
                if (tab.title != "Picture") continue;
                if (r.label == "Frame generation") fg = &r;
                if (r.label == "Amount") amount = &r;
                if (r.label == "NVIDIA Reflex") reflex = &r;
            }
#if defined(_WIN32) || DES_RSX_VK_UPSCALERS  // (off Windows the Vulkan renderer's: port/CMakeLists.txt)
    check(fg && amount && reflex && fg->key == "RSX_FG" && amount->key == "RSX_FG_MULT" && reflex->key == "RSX_FG_REFLEX",
          "the three rows and their keys");
    if (!fg || !amount || !reflex || !amount->when || !reflex->when) {
        check(false, "no when on Amount or Reflex");
        return;
    }
    const auto values = [](const catalog::RowDesc* row, const std::string& current) {
        std::string out;
        const auto* kind = std::get_if<catalog::ChoiceRow>(&row->kind);
        if (kind)
            for (const catalog::Choice& c : kind->live ? kind->live(current) : kind->choices)
                out += (out.empty() ? "" : ",") + c.value;
        return out;
    };
    const auto notes = [](const catalog::RowDesc* row) {
        std::string out;
        if (row->notes)
            for (const catalog::Note& n : row->notes()) out += n.text + "|";
        return out;
    };
    const auto has = [](const std::string& text, const char* part) { return text.find(part) != std::string::npos; };

    check(settings::get("RSX_FG_REFLEX") == "0", "Reflex defaults to Off: " + settings::get("RSX_FG_REFLEX"));

    // Which choices the Frame generation row lists: FSR 3.1, and DLSS with a card that can, on either renderer; a saved
    // one stays.
    check(values(fg, "0") == "0,1,2", "Frame generation lists Off, FSR 3.1, DLSS: " + values(fg, "0"));
    g_fgGpu = false;
    check(values(fg, "0") == "0,1", "no DLSS without an RTX 40: " + values(fg, "0"));
    check(values(fg, "2") == "0,1,2", "a saved DLSS stays listed: " + values(fg, "2"));
    g_fgGpu = true;
    g_d3d12 = false;
    check(values(fg, "0") == "0,1,2", "Vulkan lists Off, FSR 3.1, DLSS: " + values(fg, "0"));
    g_fgGpu = false;
    check(values(fg, "0") == "0,1", "no DLSS on Vulkan without an RTX 40: " + values(fg, "0"));
    g_fgGpu = true;
    g_d3d12 = true;

    // Amount shows only while an engine is chosen. Reflex is its own row, not gated on the engine: it shows with an
    // NVIDIA card (any RSX_FG, D3D12 or Vulkan), or where a saved choice is not Off.
    for (const char* v : {"0", "1", "2"}) {
        settings::set("RSX_FG", v);
        const bool on = std::string(v) != "0";
        check(amount->when() == on, std::string("Amount's shown state for RSX_FG=") + v);
        check(reflex->when(), std::string("Reflex shows with D3D12 and an NVIDIA card, RSX_FG=") + v);
    }
    settings::set("RSX_FG", "0");
    g_nvidiaGpu = false;
    check(!reflex->when(), "Reflex hidden without an NVIDIA card");
    g_d3d12 = false;
    g_nvidiaGpu = true;
    check(reflex->when(), "Reflex shows on Vulkan with an NVIDIA card");
    g_nvidiaGpu = false;
    settings::set("RSX_FG_REFLEX", "2");
    check(reflex->when(), "a saved Reflex choice keeps showing without an NVIDIA card");
    settings::set("RSX_FG_REFLEX", "0");
    g_nvidiaGpu = true;
    g_d3d12 = true;
    settings::set("RSX_FG", "1");
    check(values(amount, "0") == "0,2", "FSR 3.1 makes 2x: " + values(amount, "0"));
    settings::set("RSX_FG", "2");
    g_fgMost = 0;
    check(values(amount, "0") == "0,2,3,4", "DLSS unknown: Auto to 4x: " + values(amount, "0"));
    g_fgMost = 2;
    check(values(amount, "0") == "0,2", "an RTX 40 makes 2x: " + values(amount, "0"));
    check(values(amount, "4") == "0,2,4", "a saved 4x keeps its name: " + values(amount, "4"));
    g_fgMost = 6;
    check(values(amount, "0") == "0,2,3,4", "the list stops at 4x: " + values(amount, "0"));
    g_d3d12 = false;   // (DLSS on the Vulkan renderer: the card's most too)
    g_fgMost = 4;
    check(values(amount, "0") == "0,2,3,4", "Vulkan, an RTX 50 makes 4x: " + values(amount, "0"));
    g_fgMost = 2;
    check(values(amount, "0") == "0,2", "Vulkan, an RTX 40 makes 2x: " + values(amount, "0"));
    g_d3d12 = true;
    g_fgMost = 6;
    check(values(reflex, "0") == "0,1,2", "Reflex: Off, On, On + Boost: " + values(reflex, "0"));
    check(!(reflex->flags & catalog::kSub), "Reflex is not a sub-row");
    check(reflex->help().find("RTX 40 series and newer") != std::string::npos, "Reflex's help names the cards");

    // Reflex sits right after Amount in the same section, and is locked without an RTX 40.
    for (const catalog::TabDesc& tab : catalog::tabs())
        for (const catalog::SectionDesc& s : tab.sections)
            for (size_t i = 0; i + 1 < s.rows.size(); i++)
                if (&s.rows[i] == amount) check(&s.rows[i + 1] == reflex, "Reflex is not right after Amount");
    check(reflex->locked && reflex->lockedValue() == "Off: needs DLSS frame generation", "Reflex has no locked value");
    if (reflex->locked) {
        check(!reflex->locked(), "Reflex locked with an RTX 40 in the PC");
        g_fgGpu = false;
        check(reflex->locked(), "Reflex not locked without an RTX 40");
        g_fgGpu = true;
    }

    // Reflex's notes: DLSS keeps it on (Off is On there); with another engine it acts later; none without an RTX 40.
    settings::set("RSX_FG", "2");
    settings::set("RSX_FG_REFLEX", "0");
    check(has(notes(reflex), "DLSS frame generation keeps Reflex on: Off is On here."), "Reflex Off with DLSS: " + notes(reflex));
    settings::set("RSX_FG_REFLEX", "1");
    check(notes(reflex).empty(), "Reflex On with DLSS: no note: " + notes(reflex));
    settings::set("RSX_FG_REFLEX", "2");
    check(notes(reflex).empty(), "Reflex On + Boost with DLSS: no note: " + notes(reflex));
    for (const char* v : {"0", "1"}) {
        settings::set("RSX_FG", v);
        check(has(notes(reflex), "Acts while Frame generation is DLSS"), std::string("Reflex note with RSX_FG=") + v);
    }
    g_fgGpu = false;
    check(notes(reflex).empty(), "no Reflex note without an RTX 40: " + notes(reflex));
    g_fgGpu = true;
    settings::set("RSX_FG_REFLEX", "0");
    settings::set("RSX_FG", "2");

    // Notes: files, the Upscaler, HDR; and Auto's pick.
    settings::set("RSX_AA", "0");
    std::string n = notes(fg);
    check(has(n, "NVIDIA's files are missing") && has(n, "FSR 3.1 or DLSS as the Upscaler"), "DLSS notes: " + n);
    settings::set("RSX_AA", "5");
    check(!has(notes(fg), "as the Upscaler"), "DLSS with the DLSS upscaler: no Upscaler note");
    for (const char* aa : {"1", "2", "3"}) {  // (FXAA, SMAA and TAA: DLSS's engine takes FSR 3.1 or DLSS only)
        settings::set("RSX_AA", aa);
        check(has(notes(fg), "FSR 3.1 or DLSS as the Upscaler"),
              std::string("DLSS frame generation with RSX_AA=") + aa + ": " + notes(fg));
    }
    settings::set("RSX_FG", "1");
    settings::set("RSX_AA", "0");
    check(has(notes(fg), "needs an Upscaler (TAA, FSR 3.1 or DLSS)"), "FSR 3.1 frame generation wants an Upscaler: " + notes(fg));
    for (const char* aa : {"3", "5"}) {  // (TAA and DLSS give it its vectors too)
        settings::set("RSX_AA", aa);
        check(!has(notes(fg), "Upscaler"), std::string("FSR 3.1 frame generation with RSX_AA=") + aa + ": no Upscaler note");
    }
    for (const char* aa : {"1", "2"}) {  // (FXAA, SMAA: no vectors)
        settings::set("RSX_AA", aa);
        check(has(notes(fg), "needs an Upscaler"), std::string("FSR 3.1 frame generation with RSX_AA=") + aa + ": " + notes(fg));
    }
    settings::set("RSX_AA", "4");
    check(!has(notes(fg), "Upscaler") && has(notes(fg), "frame generation file is missing"), "FSR notes: " + notes(fg));
    settings::set("RSX_HDR", "1");
    check(!has(notes(fg), "HDR"), "HDR alone is no note for FSR 3.1 frame generation: " + notes(fg));
    ps3_setenv("RSX_FG_HDR", "0");  // (pinned from outside: the renderer keeps frames off with HDR)
    check(has(notes(fg), "RSX_FG_HDR=0 is set: no frames are made while HDR is on"), "HDR knob note: " + notes(fg));
    ps3_setenv("RSX_FG_HDR", "");
    check(!has(notes(fg), "HDR"), "the knob unset: no HDR note: " + notes(fg));
    settings::set("RSX_FG", "2");  // (DLSS: HDR10 on the swap chain; only the display refusing it keeps frames off)
    settings::set("RSX_AA", "5");
    g_fgFiles = ui::catalog::hooks::FgFiles::Ready;
    g_fgAuto = {true, 0, 2, "off (HDR)", 0};
    check(has(notes(fg), "refused the HDR10 picture"), "DLSS HDR10 refused note: " + notes(fg));
    g_fgAuto = {true, 0, 0, "", 0};
    check(!has(notes(fg), "HDR"), "DLSS with HDR and frames made: no HDR note: " + notes(fg));
    g_fgAuto = {};
    g_fgFiles = ui::catalog::hooks::FgFiles::Missing;
    settings::set("RSX_FG", "1");
    settings::set("RSX_AA", "4");
    settings::set("RSX_HDR", "0");
    g_d3d12 = false;
    check(!has(notes(fg), "D3D12"), "frame generation on Vulkan names D3D12: " + notes(fg));
    g_d3d12 = true;
    settings::set("RSX_FG", "0");
    check(notes(fg).empty() && notes(amount).empty(), "no notes with frame generation off");

    // The "why not" notes: the card, the files (and why the last try failed), the engine that did not start.
    settings::set("RSX_FG", "2");
    settings::set("RSX_AA", "5");
    g_fgGpu = false;
    check(has(notes(fg), "RTX 40 series or newer"), "card note: " + notes(fg));
    g_fgGpu = true;
    g_fgFiles = ui::catalog::hooks::FgFiles::Missing;
    check(has(notes(fg), "NVIDIA's files are missing") && !has(notes(fg), "The last try failed"),
          "files note without a failure: " + notes(fg));
    g_fgFailure = "The server could not be reached. Check your internet connection, then try again.";
    check(has(notes(fg), "The last try failed: The server could not be reached."), "files note with the failure: " + notes(fg));
    g_fgFailure.clear();
    g_fgFiles = ui::catalog::hooks::FgFiles::Ready;
    g_fgAuto = {true, 0, 5, "", 0};
    check(has(notes(fg), "DLSS frame generation could not start here") && has(notes(fg), "update it"),
          "DLSS engine-did-not-start note: " + notes(fg));
    settings::set("RSX_FG", "1");
    settings::set("RSX_AA", "4");
    check(has(notes(fg), "could not start here") && !has(notes(fg), "update it"), "FSR engine-did-not-start note: " + notes(fg));
    g_fgAuto = {true, 0, 1, "", 0};
    check(!has(notes(fg), "could not start here"), "a different reason: no engine note: " + notes(fg));
    g_fgAuto = {};
    g_fgFiles = ui::catalog::hooks::FgFiles::Missing;
    settings::set("RSX_FG", "0");

    settings::set("RSX_FG", "2");
    settings::set("RSX_FG_MULT", "0");
    g_fgAuto = {true, 2, 0, "", 59940};
    n = notes(amount);
    check(has(n, "Auto: 2x (59.94 fps x 2 = 119.88 fps shown)"), "Auto's pick: " + n);
    g_fgAuto = {true, 0, 1, "the frame rate times two is past the display's refresh", 165000};
    n = notes(amount);
    check(has(n, "Auto: none, the frame rate times two is past the display's refresh"), "Auto's none: " + n);
    g_fgAuto = {true, 0, 6, "the F1 menu is open", 0};
    check(notes(amount).empty(), "no note for the menu being open (it comes and goes)");
    g_fgAuto = {true, 2, 0, "", 0};
    n = notes(amount);
    check(has(n, "Auto: 2x (the frame rate is unlocked)"), "Auto's pick with no cap: " + n);
    g_fgAuto = {true, 0, 5, "frame generation could not start here", 0};
    n = notes(amount);
    check(has(n, "Auto: none, frame generation could not start here"), "Auto's none (the engine does not run): " + n);
    g_fgAuto = {true, 0, 4, "no game picture", 60000};
    check(notes(amount).empty(), "no note for a menu's 'no inputs'");
    g_fgAuto = {false, 0, 0, "", 60000};
    check(notes(amount).empty(), "no Auto note before the game started with it");
    settings::set("RSX_FG_MULT", "4");
    g_fgMost = 2;
    check(has(notes(amount), "2x at most here"), "a fixed amount past the card's most: " + notes(amount));
    settings::set("RSX_FG_MULT", "0");
    settings::set("RSX_FG", "0");
    g_fgMost = 2;
    g_fgAuto = {};
#else
    check(!fg && !amount && !reflex, "no frame generation rows without the renderer's");
#endif
}

// About > Trademarks: NVIDIA's and AMD's marks show only while that engine is in use (RSX_AA 5 / RSX_FG 2: DLSS; RSX_AA 4 /
// RSX_FG 1: FSR 3.1), the engines first and then the legend.
void check_trademarks() {
    g_where = "About > Trademarks";
    const catalog::SectionDesc* marks = nullptr;
    for (const catalog::TabDesc& tab : catalog::tabs())
        for (const catalog::SectionDesc& s : tab.sections)
            if (tab.title == "About" && s.title == "Trademarks") marks = &s;
#if defined(_WIN32) || DES_RSX_VK_UPSCALERS
    check(marks && marks->when && marks->rows.size() == 2, "a Trademarks section with a heading test and two rows");
    if (!marks || !marks->when || marks->rows.size() != 2) return;
    const catalog::RowDesc& nv = marks->rows[0];
    const catalog::RowDesc& amd = marks->rows[1];
    check(nv.label == "NVIDIA" && amd.label == "AMD", "the rows are NVIDIA and AMD");
    check(std::holds_alternative<catalog::InfoRow>(nv.kind) && std::holds_alternative<catalog::InfoRow>(amd.kind) &&
              !nv.buttons && !amd.buttons && nv.key.empty() && amd.key.empty(),
          "the rows are read-only info rows");
    const auto has = [](const std::string& text, const char* part) { return text.find(part) != std::string::npos; };
    const auto nvShown = [&] { return !nv.when || nv.when(); };
    const auto amdShown = [&] { return !amd.when || amd.when(); };
    const char* const kNvLegendFg = " NVIDIA, DLSS and Reflex are trademarks and/or registered trademarks of NVIDIA Corporation "
                                    "in the U.S. and other countries.";
    const char* const kNvLegendUp = " NVIDIA and DLSS are trademarks and/or registered trademarks of NVIDIA Corporation in "
                                    "the U.S. and other countries.";
    const char* const kAmdLegend = ". AMD, FidelityFX, FSR and combinations thereof are trademarks of Advanced Micro Devices, "
                                   "Inc.";

    // No engine in use: the heading and both rows are hidden.
    for (const char* aa : {"0", "1", "2", "3"}) {  // (none, FXAA, SMAA, TAA)
        settings::set("RSX_AA", aa);
        check(!marks->when() && !nvShown() && !amdShown(), std::string("marks shown with RSX_AA=") + aa + " and no frame generation");
    }
    settings::set("RSX_AA", "0");
    settings::set("RSX_FG", "0");
    check(!marks->when() && !nvShown() && !amdShown(), "marks shown with no engine in use");

    // DLSS upscaler only.
    settings::set("RSX_AA", "5");
    check(marks->when() && nvShown() && !amdShown(), "DLSS upscaler: only NVIDIA's row");
    std::string line = nv.help();
    check(line == std::string("This game uses NVIDIA DLSS.") + kNvLegendUp, "DLSS upscaler line: " + line);
    check(std::get<catalog::InfoRow>(nv.kind).value() == "DLSS", "DLSS upscaler value: " + std::get<catalog::InfoRow>(nv.kind).value());
    check(std::get<catalog::InfoRow>(nv.kind).everyFrame && std::get<catalog::InfoRow>(amd.kind).everyFrame, "the values are read each frame");

    // DLSS frame generation only.
    settings::set("RSX_AA", "0");
    settings::set("RSX_FG", "2");
    check(marks->when() && nvShown() && !amdShown(), "DLSS frame generation: only NVIDIA's row");
    line = nv.help();
    check(line == std::string("This game uses NVIDIA DLSS Frame Generation and NVIDIA Reflex, through NVIDIA Streamline.") +
                      kNvLegendFg,
          "DLSS frame generation line: " + line);
    check(std::get<catalog::InfoRow>(nv.kind).value() == "DLSS Frame Generation and Reflex", "DLSS frame generation value");

    // Both.
    settings::set("RSX_AA", "5");
    line = nv.help();
    check(line == std::string("This game uses NVIDIA DLSS, NVIDIA DLSS Frame Generation and NVIDIA Reflex, through NVIDIA "
                              "Streamline.") + kNvLegendFg,
          "DLSS and DLSS frame generation line: " + line);

    // Vulkan: Reflex comes from the driver, without Streamline.
    const bool wasD3d12 = g_d3d12;
    g_d3d12 = false;
    line = nv.help();
    check(line == std::string("This game uses NVIDIA DLSS, NVIDIA DLSS Frame Generation and NVIDIA Reflex.") + kNvLegendFg,
          "Vulkan: DLSS and DLSS frame generation line: " + line);
    check(std::get<catalog::InfoRow>(nv.kind).value() == "DLSS, DLSS Frame Generation and Reflex",
          "Vulkan: DLSS and DLSS frame generation value");
    g_d3d12 = wasD3d12;

    // FSR 3.1 upscaler only, frame generation only, both: AMD's row.
    settings::set("RSX_AA", "4");
    settings::set("RSX_FG", "0");
    check(marks->when() && !nvShown() && amdShown(), "FSR 3.1 upscaler: only AMD's row");
    line = amd.help();
    check(line == std::string("This game uses AMD FidelityFX Super Resolution 3.1 (FSR 3.1)") + kAmdLegend,
          "FSR 3.1 upscaler line: " + line);
    settings::set("RSX_AA", "0");
    settings::set("RSX_FG", "1");
    check(marks->when() && !nvShown() && amdShown(), "FSR 3.1 frame generation: only AMD's row");
    line = amd.help();
    check(line == std::string("This game uses AMD FidelityFX Super Resolution 3.1 (FSR 3.1) frame generation") + kAmdLegend,
          "FSR 3.1 frame generation line: " + line);
    settings::set("RSX_AA", "4");
    line = amd.help();
    check(line == std::string("This game uses AMD FidelityFX Super Resolution 3.1 (FSR 3.1) and its frame generation") +
                      kAmdLegend,
          "FSR 3.1 and its frame generation line: " + line);

    // One of each (DLSS upscaler with FSR 3.1 frame generation): both rows.
    settings::set("RSX_AA", "5");
    check(marks->when() && nvShown() && amdShown(), "DLSS upscaler with FSR 3.1 frame generation: both rows");
    check(has(nv.help(), "This game uses NVIDIA DLSS.") && has(amd.help(), "frame generation. AMD"), "one line each: " + amd.help());
    settings::set("RSX_AA", "0");
    settings::set("RSX_FG", "0");
#else
    check(!marks, "no Trademarks section without the renderer's upscalers");
#endif
}

bool& g_nvidia = g_nvidiaGpu;  // (the Frame generation checks' flag: one NVIDIA card for all)
std::string& g_up_why = ui::catalog::hooks::g_up_why;
bool& g_files = ui::catalog::hooks::g_files;

const catalog::RowDesc* find_row(const char* tabTitle, const char* label) {
    for (const catalog::TabDesc& tab : catalog::tabs())
        if (tab.title == tabTitle)
            for (const catalog::SectionDesc& s : tab.sections)
                for (const catalog::RowDesc& r : s.rows)
                    if (r.label == label) return &r;
    return nullptr;
}

// The Upscaler lists FSR 3.1 and DLSS on every PC: one this PC can't run is locked with a reason, can't be picked
// or stepped to, and the renderer's reason it is not running shows as a note.
void check_upscaler_locks() {
    g_where = "Picture > Upscaler (locked choices)";
    const catalog::RowDesc* up = find_row("Picture", "Upscaler");
    if (!up) return check(false, "no Upscaler row");
    if (!std::get<catalog::ChoiceRow>(up->kind).live) {
        // (without the renderer's upscalers the row is a fixed list: FSR 3.1 and DLSS are listed and locked, and never
        // taken)
        int locked = 0;
        for (const catalog::Choice& c : std::get<catalog::ChoiceRow>(up->kind).choices) locked += !c.locked.empty();
        check(locked == 2, "FSR 3.1 and DLSS are not both locked without the renderer's upscalers");
        check(!ui::rows::pick(*up, 2) && !ui::rows::pick(*up, 3), "a locked choice was picked");
        check(settings::get("RSX_AA") == "0", "picking a locked choice changed RSX_AA");
        return;
    }
    const auto locked_of = [&](const char* value) -> std::string {
        for (const catalog::Choice& c : std::get<catalog::ChoiceRow>(up->kind).live(settings::get("RSX_AA")))
            if (c.value == value) return c.locked;
        return "(not listed)";
    };
    const auto item_of = [&](const char* label) -> ui::rows::Item {
        for (const ui::rows::Item& i : ui::rows::items(*up))
            if (i.label == label) return i;
        return {.label = "(not listed)"};
    };
    settings::set("RSX_AA", "0");
    g_d3d12 = true, g_nvidia = true;
    check(locked_of("4").empty() && locked_of("5").empty(), "FSR 3.1 or DLSS locked on a PC that runs both");
    g_nvidia = false;
    check(locked_of("4").empty(), "FSR 3.1 locked without an NVIDIA card");
    check(!locked_of("5").empty() && locked_of("5") != "(not listed)", "DLSS not locked without an NVIDIA card");
    check(locked_of("5").find("NVIDIA") != std::string::npos, "DLSS's reason does not name the card: " + locked_of("5"));
    const ui::rows::Item dlss = item_of("DLSS");
    check(dlss.disabled && !dlss.reason.empty(), "a locked DLSS is not an item that is disabled with a reason");
    check(!ui::rows::pick(*up, 3), "a locked DLSS was picked");
    check(settings::get("RSX_AA") == "0", "picking a locked DLSS changed RSX_AA to " + settings::get("RSX_AA"));
    // Off D3D12 (Vulkan) FSR 3.1 and DLSS run too: DLSS is locked for the card only.
    g_d3d12 = false;
    check(locked_of("4").empty(), "FSR 3.1 locked off D3D12: " + locked_of("4"));
    check(locked_of("5").find("NVIDIA") != std::string::npos && locked_of("5").find("D3D12") == std::string::npos,
          "DLSS's reason off D3D12 is not the card's: " + locked_of("5"));
    g_nvidia = true;
    check(locked_of("5").empty(), "DLSS locked on Vulkan with an NVIDIA card: " + locked_of("5"));
    g_nvidia = false;
    // Stepping from TAA goes to FSR 3.1 on either renderer, and no further while DLSS is locked.
    settings::set("RSX_AA", "3");
    check(ui::rows::step(*up, 1) && settings::get("RSX_AA") == "4", "did not step from TAA to FSR 3.1 off D3D12");
    check(!ui::rows::step(*up, 1) && settings::get("RSX_AA") == "4", "stepped from FSR 3.1 onto DLSS off D3D12");
    g_d3d12 = true;
    check(!ui::rows::step(*up, 1) && settings::get("RSX_AA") == "4", "stepped from FSR 3.1 onto a locked DLSS");
    g_nvidia = true;
    check(ui::rows::step(*up, 1) && settings::get("RSX_AA") == "5", "did not step to DLSS when it can run");
    // The note: the renderer's words, once the file notes have nothing to say; none while it runs.
    auto has_why = [&] {
        for (const catalog::Note& n : up->notes())
            if (n.text.find("TAA runs instead") != std::string::npos && n.text.find("is not running") != std::string::npos)
                return n.text;
        return std::string();
    };
    g_up_why = "its files are missing";
    check(has_why().empty(), "the why-note is said beside a note about the missing files");
    g_files = true;
    g_up_why = "";
    check(has_why().empty(), "a why-note while the renderer says nothing");
    g_up_why = "this graphics card cannot run it";
    const std::string note = has_why();
    check(note.find("DLSS is not running") != std::string::npos && note.find(g_up_why) != std::string::npos,
        "the why-note for DLSS is \"" + note + "\"");
    settings::set("RSX_AA", "4");
    g_up_why = "its files are missing";
    check(has_why().find("FSR 3.1 is not running") != std::string::npos, "no why-note for FSR 3.1");
    settings::set("RSX_AA", "0");
    check(has_why().empty(), "a why-note with no engine chosen");
    g_up_why = "";
    g_files = false;
}

// Sharpness: a dependent row under Quality, shown while an upscaler or TAA is chosen, Default (empty) then 0 to 100% in
// tens, live, and none of its own in kDefs' default.
void check_sharpness_row() {
    g_where = "Picture > Sharpness";
    const catalog::RowDesc* r = find_row("Picture", "Sharpness");
    if (!r) return check(false, "no Sharpness row");
    check(r->key == "RSX_SHARPEN", "its key is " + r->key);
    check((r->flags & catalog::kSub) != 0, "not marked as a sub-option");
    check(r->when && bool(r->help().size()), "no when or help");
    const auto* kind = std::get_if<catalog::ChoiceRow>(&r->kind);
    check(kind && kind->live, "not a live choice row");
    if (!kind || !kind->live || !r->when) return;
    const std::vector<catalog::Choice> list = kind->live("");
    check(list.size() == 12, "choices: " + std::to_string(list.size()) + ", not Default and 0 to 100 in tens");
    if (list.size() == 12) {
        check(list[0].value.empty() && list[0].label == "Default", "the first choice is not Default");
        check(list[1].value == "0" && list[1].label == "0%" && list[11].value == "100" && list[11].label == "100%",
            "the range is not 0% to 100%");
        for (size_t i = 2; i < 12; i++) check(std::stoi(list[i].value) == int(i - 1) * 10, "a step off in " + list[i].label);
    }
    check(settings::get("RSX_SHARPEN").empty(), "RSX_SHARPEN does not default to empty");
    const settings::Def* def = settings::find("RSX_SHARPEN");
    check(def && def->apply == settings::Apply::Live, "RSX_SHARPEN is not live");
    for (int v = 0; v < 6; v++) {
        settings::set("RSX_AA", std::to_string(v));
        check(r->when() == (v >= 3), "Sharpness's shown state for RSX_AA=" + std::to_string(v));
    }
    settings::set("RSX_AA", "3");
    check(ui::rows::pick(*r, 5) && settings::get("RSX_SHARPEN") == "40", "the fifth choice is not 40%");
    check(ui::rows::pick(*r, 0) && settings::get("RSX_SHARPEN").empty(), "Default does not clear it");
    settings::set("RSX_AA", "0");
}

void check_coop_tab() {
    g_where = "coop_tabs";
    const std::vector<catalog::TabDesc>& coop = catalog::coop_tabs();
    check(coop.size() == 1 && coop[0].sections.size() == 3, "not one tab of three sections");
    if (coop.size() != 1 || coop[0].sections.size() != 3) return;
    const char* const heads[3] = {catalog::kCoopHost, catalog::kCoopJoin, catalog::kCoopScreen};
    const char* const titles[3] = {"When you host", "When you join", "On your screen"};
    for (int k = 0; k < 3; k++) {
        const catalog::SectionDesc& c = coop[0].sections[(size_t)k];
        check(c.title == titles[k], "section " + std::to_string(k) + " is headed '" + c.title + "'");
        bool found = false;
        for (const catalog::TabDesc& tab : catalog::tabs())
            for (const catalog::SectionDesc& s : tab.sections)
                if (tab.title == "Network" && s.title == std::string(catalog::kCoopHeading) + heads[k]) {
                    found = true;
                    bool same = s.rows.size() == c.rows.size();
                    for (size_t i = 0; same && i < c.rows.size(); i++)
                        same = c.rows[i].label == s.rows[i].label && c.rows[i].key == s.rows[i].key;
                    check(same, std::string("not the rows of Network > ") + s.title);
                    check(!c.rows.empty(), std::string("no rows in ") + s.title);
                }
        check(found, std::string("no Network > ") + catalog::kCoopHeading + heads[k] + " section");
    }
    const auto has = [&](int k, const char* key) {
        for (const catalog::RowDesc& r : coop[0].sections[(size_t)k].rows)
            if (r.key == key) return true;
        return false;
    };
    check(has(0, "DES_SEAMLESS_PLAYERS") && has(0, "DES_SEAMLESS_DIFFICULTY") &&
              has(0, "DES_SEAMLESS_DIFFICULTY_ATTACK") && has(0, "DES_SEAMLESS_DIFFICULTY_DEFENSE"),
          "a host's row not under When you host");
    check(has(1, "DES_SEAMLESS_GLOW") && !has(0, "DES_SEAMLESS_GLOW"), "the glow not under When you join");
    check(has(2, "coop_notices") && !has(0, "coop_notices") && !has(1, "coop_notices"),
          "Co-op notices not under On your screen");
}

// The Game tab's Language rows shown on a disc of region r, and its heading.
void check_region(int r, int rows, bool heading) {
    g_region = r;
    g_where = "Game > Language, region " + std::to_string(r);
    for (const catalog::TabDesc& tab : catalog::tabs()) {
        if (tab.title != "Game") continue;
        for (const catalog::SectionDesc& s : tab.sections) {
            if (s.title != "Language") continue;
            check((!s.when || s.when()) == heading, std::string("the heading is ") + (heading ? "hidden" : "shown"));
            int shown = 0;
            for (const catalog::RowDesc& row : s.rows) shown += !row.when || row.when();
            check(shown == rows, std::to_string(shown) + " rows shown, not " + std::to_string(rows));
            return;
        }
    }
    check(false, "no Language section");
}

// A sub-option (kSub) is drawn with an arrow before its label and keeps its plain label everywhere else: no row
// starts a section as one (it has no row above to depend on), none repeats the arrow in its label, and the rows that
// depend on another row's value are marked.
void check_sub_rows() {
    g_where = "sub-options";
    int marked = 0;
    for (const catalog::TabDesc& tab : catalog::tabs())
        for (const catalog::SectionDesc& s : tab.sections)
            for (size_t i = 0; i < s.rows.size(); i++) {
                const catalog::RowDesc& r = s.rows[i];
                if (!(r.flags & catalog::kSub)) continue;
                marked++;
                check(i > 0, r.label + " starts its section but sits under a row");
                check(r.label.find("\xE2\x86\xB3") == std::string::npos, r.label + " has the arrow in its label");
            }
    const auto marks = [&](const char* label) {
        for (const catalog::TabDesc& tab : catalog::tabs())
            for (const catalog::SectionDesc& s : tab.sections)
                for (const catalog::RowDesc& r : s.rows)
                    if (r.label == label) return (r.flags & catalog::kSub) != 0;
        return false;
    };
    check(marks("Quality"), "Quality is not marked");
    check(marks("Sharpness"), "Sharpness is not marked");
    check(marks("Custom frame rate"), "Custom frame rate is not marked");
    check(marks("Ambient occlusion quality"), "Ambient occlusion quality is not marked");
    check(marks("Custom glow colour"), "Custom glow colour is not marked");
#if defined(_WIN32) || DES_RSX_VK_UPSCALERS
    check(marks("Amount"), "Amount is not marked");
    check(!marks("NVIDIA Reflex"), "NVIDIA Reflex is marked as a sub-option");
#endif
    check(!marks("Upscaler") && !marks("Frame generation"), "a parent row is marked");
    check(marked >= 4, "too few sub-options");
}

}  // namespace

int main() {
    // (a settings file of its own, never the player's)
    const std::filesystem::path dir =
        std::filesystem::temp_directory_path() / ("settings_catalog_check_" + std::to_string(getpid()));
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);
    ps3_setenv("DES_SETTINGS", (dir / "settings.ini").string().c_str());
    ps3_setenv("DES_DEV_SESSION", "");
    settings::load_and_apply_env();

    int rows = 0;
    std::set<std::string> tabs;
    for (const catalog::TabDesc& tab : catalog::tabs()) {
        g_where = tab.title;
        check(tabs.insert(tab.title).second, "a second tab of that name");
        std::set<std::string> sections;
        int n = 0;
        for (const catalog::SectionDesc& s : tab.sections) {
            check(s.title.empty() || sections.insert(s.title).second, "a second section " + s.title);
            check(!s.rows.empty(), "an empty section " + s.title);
            for (const catalog::RowDesc& row : s.rows) n += check_row(tab, row);
        }
        std::printf("%s: %d rows\n", tab.title.c_str(), n);
        rows += n;
    }
    check_restart_names();
    check_coop_tab();
    check_aa_rows();
    check_up_footer();
    check_fg_rows();
    check_trademarks();
    check_sub_rows();
    check_upscaler_locks();
    check_sharpness_row();
    check_region(0, 1, true);
    check_region(1, 1, true);
    check_region(2, 0, false);
    check_region(3, 1, true);

    std::filesystem::remove_all(dir, ec);
    std::printf("settings_catalog_check: %d rows, %d failed\n", rows, g_fail);
    return g_fail ? 1 : 0;
}
