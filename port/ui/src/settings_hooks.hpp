// What Settings' rows (settings_catalog.cpp, settings_values.cpp) read or do outside settings.cpp: the gamepads, the
// game's swords, updates, the window's scale. settings_hooks.cpp forwards each to the UI; tests/settings_catalog_check.cpp
// has its own, so the table is checked without RmlUi, a window or a game.
#pragma once

#include <string>
#include <string_view>
#include <vector>

namespace ui::catalog::hooks {

std::string escape(std::string_view text);  // ui::escape: text made safe in RML
void open_url(const char* url);
void toast(const std::string& text, int seconds);

int region();  // des_region.h: 0 the US disc, 1 the European, 2 the Japanese, 3 the Asian

// Picture: the Upscaler's FSR 3.1, which needs AMD's files (ffx_files.hpp), downloaded when the player says so
bool renderer_is_d3d12();  // the renderer running, or the Renderer setting before one has started
enum class FsrFiles { Ready, Missing, Downloading };
FsrFiles fsr_files();
std::string upscaler_why();                // the renderer's words for why the chosen FSR 3.1 or DLSS is not running; "" when it runs
std::string fsr_progress();                // "23 of 58 MB", while they download
// DLSS (RSX_AA=5) needs NVIDIA's files and a bridge built on this PC (dlss_files.hpp): NVIDIA's licence screen (one for
// DLSS and its frame generation: nvidia_licence.hpp), then setup's `dlss` job, started when the player picks it. While it
// runs a window shows the progress with Hide and Cancel (get_files_window.hpp).
enum class DlaaFiles { Ready, Missing, Working };
DlaaFiles dlaa_files();
bool nvidia_gpu();                         // an NVIDIA graphics adapter is in this PC (DLSS is not listed without one)
bool dlaa_dir_given();                     // the player named the folder of the files (RSX_DLSS_DIR): none is fetched
std::string dlaa_progress();               // "23 of 63 MB", then "building a small part on this PC"
// What drew the last 3D scene, from the D3D12 renderer (rsxc_up_drawing): engine 0 none (no scene in the last 2 s),
// 1 FXAA, 2 SMAA, 3 TAA, 4 FSR 3.1, 5 DLSS; the render size, the output size (equal: native) and the render size as a
// percent of the output.
struct UpDrawing {
    int engine = 0;
    unsigned rw = 0, rh = 0, ow = 0, oh = 0, pct = 0;
};
bool up_drawing(UpDrawing& out);           // false: no renderer here to ask (not Windows, or no D3D12 runtime): no footer
// Why the picture is SDR while the HDR row is On, for its note; empty when it is HDR, or before the game's first frame.
std::string hdr_why();
void aa_seen(const std::string& value);    // RSX_AA is this now: Cancel goes back to the last one but FSR 3.1 or DLSS; the Upscaler's Off, to the last of Anti-aliasing's own
void aa_changed();                         // an Upscaler choice was set: asks about FSR 3.1's download, or starts DLSS's job
void aa_again();                           // the choice in use pressed again: asks again while its files are missing
void aa_row_again();                       // Anti-aliasing's Off pressed while an Upscaler is on (it shows Off): turns it off
// Frame generation (RSX_FG): FSR 3.1's file comes with AMD's download (ffx_files.hpp), DLSS's files from setup's `dlssg`
// job after NVIDIA's licences (dlssg_files.hpp). Both take effect at once (the core makes the swap chain again).
enum class FgFiles { Ready, Missing, Working };
FgFiles fg_files(bool dlss);                // FSR 3.1's file (false) or DLSS's files (true)
std::string fg_progress(bool dlss);         // "23 of 87 MB", then for DLSS "building a small part on this PC"
std::string fg_failure(bool dlss);          // the plain sentence for why the last try to get its files failed; "" none
bool fg_gpu();                              // an NVIDIA RTX 40 or newer is in this PC (DLSS frame generation is not listed without)
bool fg_dir_given();                        // the player named the folder of DLSS frame generation's files (RSX_SL_DIR)
void fg_seen(const std::string& value);     // RSX_FG is this now: Cancel and Decline go back to the last one whose files are in place
void fg_changed();                          // a Frame generation choice was set: asks about FSR's file, or starts DLSS's job
void fg_again();                            // the choice in use pressed again: asks again while its files are missing
// The renderer's rules (ps3recomp rsxc_up_rules.h, through rsxc_up_rule_fg_why) for these choices, the engine taken as
// ready: 0 frames are made, 2 (FG_WHY_HDR) HDR output keeps them off, 7 (FG_WHY_NO_AA) the AA gives the engine no inputs.
// 0 where there is no renderer of frame generation to ask (it is Windows only).
int fg_rule(bool dlss, const std::string& aa, bool hdr);
int fg_dlss_most();                         // the most DLSS frame generation makes here, as a multiplier; 0 while not known (not running)
// What Auto picked in the running game (the renderer's getters), for the Amount row's note. engine: frame generation runs
// (the game started with it on and it started). pick: the multiplier in force, 0 none. why: the renderer's words for why
// none ("" none to say). capMhz: the game's frame rate cap in mHz, 0 uncapped.
struct FgAuto {
    bool engine = false;
    int pick = 0;
    int whyCode = 0;
    std::string why;
    int capMhz = 0;
};
FgAuto fg_auto();
// The frame hook (des_ui.cpp): the end of a download or job is acted on there, and told in a toast once the UI is awake.
void aa_poll();
bool aa_notice_pending();
void aa_notice_drain();

// Controls
std::string menu_chord_label();  // the gamepad buttons that open the menu ("L3 + R3")
struct PadSupport {
    std::string value, help;  // help: RML
};
PadSupport pad_support();
struct Pad {
    std::string id;    // PAD_CONTROLLER's value for it ("controller1")
    std::string name;  // what it is ("DualSense (USB)"); "" when it can't say
};
std::vector<Pad> connected_pads();
int stick_default_zone();  // the deadzone, in percent, the connected controller has without one set

// Interface
struct Sword {
    std::string name, label;
};
std::vector<Sword> swords();
void apply_scale();
void apply_look();  // Menu look: the menus take the chosen look at once
bool menu_height_used();  // Menu height: the chosen look's frame takes its height from it (looks.hpp's menuHeight)
bool start_effects_used();  // Start screen smoke, Soul flame: the chosen look draws them (DeS UI)

// Network
void party_size_changed();  // Players when you host: a host takes the new size at once

// About
std::string update_status();
bool update_possible();
bool update_from_launcher();        // RecompLauncher brings the updates (updates::from_launcher)
bool update_checking();
void update_check();
std::string update_found_version();  // "" when no newer release was found
void open_update_notes();
std::string update_kept_version();   // the version an update kept to go back to; "" (or from the launcher)
void ask_go_back(const std::string& version);
bool data_dir_known();  // logs and reports have a folder (report::data_dir)

}  // namespace ui::catalog::hooks
