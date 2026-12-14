// Written for Demon's Souls (touch_controls.hpp, docs/204).
#include "touch_controls.hpp"

#include "des_ui.h"

#ifdef __ANDROID__

#include "game_menu.hpp"
#include "host_pads.hpp"
#include "settings.hpp"
#include "ui.hpp"

#include <RmlUi/Core/Context.h>
#include <RmlUi/Core/Element.h>
#include <RmlUi/Core/ElementDocument.h>
#include <RmlUi/Core/ElementUtilities.h>
#include <SDL3/SDL_system.h>
#include <jni.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <mutex>
#include <string>
#include <vector>

extern "C" {
void cellPad_host_touch(int on, uint32_t buttons, const uint8_t axes[6]);  // ps3recomp, libs/input/cellPad.h
int cellSail_host_playing(void);                                           // ps3recomp, libs/codec/cellSail.h
uint64_t des_frame_count(void);                                             // des_options.cpp: the game's frames
// des_menu_mouse.cpp, on the menu canvas: a middle click there unequips; a slider is there; the menus take clicks;
// the middle click.
int des_menu_mouse_unequip_at(float x, float y);
int des_menu_mouse_slider_at(float x, float y);
int des_menu_mouse_reach(void);
void des_menu_mouse_middle(float x, float y);
}

namespace ui::touch {
namespace {

using clock_type = std::chrono::steady_clock;

// The messages on_finger's send gets (the same numbers as Windows').
constexpr unsigned kMouseMove = 0x0200, kLeftDown = 0x0201, kLeftUp = 0x0202, kWheel = 0x020A, kKeyDown = 0x0100,
                   kKeyUp = 0x0101;
constexpr unsigned long long kF1 = 0x70;  // VK_F1: this UI's menu (des_ui.cpp)
constexpr int kWheelDelta = 120;          // WHEEL_DELTA: a notch

constexpr auto kSettingEvery = std::chrono::milliseconds(250);  // the settings are read again at most this often
constexpr auto kPadsEvery = std::chrono::seconds(1);            // the pads are looked at about this often
constexpr auto kTapTime = std::chrono::milliseconds(250);       // a touch lifted sooner, without moving, is a tap
constexpr auto kDoubleTapGap = std::chrono::milliseconds(350);  // a second tap this soon after the first locks on
constexpr auto kHoldTime = std::chrono::milliseconds(450);      // a finger held still this long in a menu: Unequip
constexpr float kHitScale = 1.3f;     // a control's hit area against its drawn size
constexpr float kStickRadius = 12.f;  // u: how far the stick's knob goes
constexpr float kStickMinY = 25.f;    // u: the stick starts below this (above it the left side turns the camera)
constexpr float kLeftZone = 0.45f;    // the stick's part of the width; the rest turns the camera
constexpr float kTapSlop = 2.5f;      // u: a touch that moves further is a drag, not a tap
constexpr float kDoubleTapNear = 15.f;  // u: how near the first tap the second must land
constexpr float kWheelStep = 6.f;     // u: a drag this far in a menu is one notch of the wheel
constexpr int kBuzzMs = 18;           // a press's buzz
// Run with the stick (an opt-in row): a finger this far past the ring holds Circle, until it comes back inside
// kRunBack; Circle stays held kRunMinHold at least, as a let-go sooner is the game's roll.
constexpr float kRunPast = 1.35f, kRunBack = 1.1f;  // of the radius
constexpr auto kRunMinHold = std::chrono::milliseconds(600);

// The menu's set stays until the game has drawn this many frames with no menu: between two prompts, or a prompt and
// the next screen, it draws none for a few (4 and 6 seen), and the fight's buttons flashed up between them.
constexpr uint64_t kMenuGoneFrames = 12;
// The game's frames a screen the taps don't reach must last before its arrows show by themselves: a
// list closing and its grid coming back pass through a few such frames, and the arrows flashed.
constexpr uint64_t kUnreachedFrames = 15;

// Degrees the camera turns for a drag of 1 % of the screen's height, by Touch camera speed.
constexpr float kLookSpeeds[4] = {1.0f, 1.6f, 2.4f, 3.4f};
constexpr int kLookSpeedDefault = 1;

// CELL_PAD_CTRL_*
constexpr uint32_t kSelect = 1u << 0, kL3 = 1u << 1, kR3 = 1u << 2, kStart = 1u << 3, kUp = 1u << 4,
                   kRight = 1u << 5, kDown = 1u << 6, kLeft = 1u << 7, kL2 = 1u << 8, kR2 = 1u << 9, kL1 = 1u << 10,
                   kR1 = 1u << 11, kTriangle = 1u << 12, kCircle = 1u << 13, kCross = 1u << 14, kSquare = 1u << 15;

// How a control looks: a pad's shape (<menu-art>, bare) on a disc, words on a disc (the shoulders), or words on a bar.
enum class Look { Art, Round, Bar };

// Which controls show: the fight's while playing, the menu's while a menu of the game is up, the menu's arrows while
// it is up and they are wanted (Act::Arrows, or a screen the taps don't reach), some always.
enum class Set { Fight, Menu, Arrows, Always };

// What a press does besides its buttons: this UI's menu (F1), or the menu's arrows shown or hidden.
enum class Act { Pad, Menu, Arrows };

// One button, in the UI's pixels.
struct Control {
    const char* name;  // its name in the log (PAD_TOUCH_LOG)
    const char* text;  // Look::Art: <menu-art>'s button; else the words it shows
    Look look;
    float cx, cy, w, h;
    uint32_t buttons;
    int trigger;  // 1: L2, 2: R2 (their axis goes to 255 too)
    Set set;
    Act act = Act::Pad;
};

constexpr size_t kControls = 26;

// The action arc (docs/204): R1 under the right thumb, Circle, R2, L1 and L2 round it, Cross, Square and Triangle
// further out, lock-on above. The D-pad as four words on the left edge, above the stick's resting place (the HUD's
// equipment is under it). Start, Select and Menu stacked in the top right corner, Start lowest and Menu apart above
// them (clear of the frame rate's box and the HUD's world tendency at the top, R3 and Triangle under them, and the
// menus' column below).
// In the game's menus a tap clicks, so the pad keeps to the edges, where a 16:9 menu has nothing: its four buttons in a
// column on the right (Circle, back, lowest), and on the left a button that shows the D-pad's arrows (shown anyway on a
// screen the taps don't reach). Only Start stays in the corner.
std::vector<Control> layout(float width, float height) {
    const float u = height / 100.f, W = width;
    const float rx = W - 18.f * u, ry = 80.f * u;  // R1
    auto at = [&](float radius, float degrees, float& x, float& y) {
        const float a = degrees * 0.0174532925f;
        x = rx + radius * u * std::cos(a);
        y = ry - radius * u * std::sin(a);
    };
    float ox, oy, r2x, r2y, l1x, l1y, l2x, l2y, xx, xy, sx, sy, tx, ty;
    at(21.f, 180.f, ox, oy);
    at(21.f, 144.f, r2x, r2y);
    at(21.f, 108.f, l1x, l1y);
    at(21.f, 72.f, l2x, l2y);
    at(37.f, 165.f, xx, xy);
    at(37.f, 135.f, sx, sy);
    at(37.f, 105.f, tx, ty);
    const float big = 16.f * u, ring = 11.5f * u, outer = 10.5f * u;
    const float lx = 10.f * u, lw = 16.f * u, lh = 6.f * u;  // the D-pad's words
    const float tx0 = W - 8.5f * u, tw = 13.f * u, th = 5.5f * u;  // the corner's column
    const float ex = W - 6.f * u, eb = 8.5f * u;  // the menu's column of buttons
    const float dx = 14.f * u, dy = 50.f * u, ds = 8.5f * u, db = 8.f * u;  // the menu's arrows (clear of its panels)
    return {
        {"r1", "R1", Look::Round, rx, ry, big, big, kR1, 0, Set::Fight},
        {"circle", "circle", Look::Art, ox, oy, ring, ring, kCircle, 0, Set::Fight},
        {"r2", "R2", Look::Round, r2x, r2y, ring, ring, kR2, 2, Set::Fight},
        {"l1", "L1", Look::Round, l1x, l1y, ring, ring, kL1, 0, Set::Fight},
        {"l2", "L2", Look::Round, l2x, l2y, ring, ring, kL2, 1, Set::Fight},
        {"cross", "cross", Look::Art, xx, xy, outer, outer, kCross, 0, Set::Fight},
        {"square", "square", Look::Art, sx, sy, outer, outer, kSquare, 0, Set::Fight},
        {"triangle", "triangle", Look::Art, tx, ty, outer, outer, kTriangle, 0, Set::Fight},
        {"r3", "R3", Look::Round, W - 10.f * u, 44.f * u, 10.f * u, 10.f * u, kR3, 0, Set::Fight},
        {"lhand", "L. Hand", Look::Bar, lx, 33.f * u, lw, lh, kLeft, 0, Set::Fight},
        {"rhand", "R. Hand", Look::Bar, lx, 41.f * u, lw, lh, kRight, 0, Set::Fight},
        {"spell", "Spell", Look::Bar, lx, 49.f * u, lw, lh, kUp, 0, Set::Fight},
        {"item", "Item", Look::Bar, lx, 57.f * u, lw, lh, kDown, 0, Set::Fight},
        {"l3", "L3", Look::Round, lx, 22.f * u, 8.f * u, 8.f * u, kL3, 0, Set::Fight},
        {"mtriangle", "triangle", Look::Art, ex, 40.f * u, eb, eb, kTriangle, 0, Set::Menu},
        {"msquare", "square", Look::Art, ex, 51.f * u, eb, eb, kSquare, 0, Set::Menu},
        {"mcross", "cross", Look::Art, ex, 62.f * u, eb, eb, kCross, 0, Set::Menu},
        {"mcircle", "circle", Look::Art, ex, 73.f * u, eb, eb, kCircle, 0, Set::Menu},
        {"arrows", "dpad", Look::Art, 6.f * u, 73.f * u, eb, eb, 0, 0, Set::Menu, Act::Arrows},
        {"up", "up", Look::Art, dx, dy - ds, db, db, kUp, 0, Set::Arrows},
        {"down", "down", Look::Art, dx, dy + ds, db, db, kDown, 0, Set::Arrows},
        {"left", "left", Look::Art, dx - ds, dy, db, db, kLeft, 0, Set::Arrows},
        {"right", "right", Look::Art, dx + ds, dy, db, db, kRight, 0, Set::Arrows},
        {"menu", "Menu", Look::Bar, tx0, 13.f * u, tw, th, 0, 0, Set::Fight, Act::Menu},
        {"select", "Select", Look::Bar, tx0, 25.5f * u, tw, th, kSelect, 0, Set::Fight},
        {"start", "Start", Look::Bar, tx0, 32.5f * u, tw, th, kStart, 0, Set::Always},
    };
}

// movie: a movie plays and no menu of the game is up; only Start (Set::Always) shows then, as it skips it.
bool in_set(const Control& c, bool in_menu, bool arrows, bool movie) {
    switch (c.set) {
    case Set::Fight: return !in_menu && !movie;
    case Set::Menu: return in_menu;
    case Set::Arrows: return in_menu && arrows;
    default: return true;
    }
}

struct Stick {
    int finger = -1;
    float ox = 0.f, oy = 0.f;  // where it started
    float x = 0.f, y = 0.f;    // the finger now
};

// Mouse: the fingers while the controls are hidden (this UI's menus). Look: a drag that turns the camera. Pointer: a
// finger in a menu of the game (a tap clicks, a drag scrolls).
enum class Owner { Control, Stick, Look, Pointer, Mouse };

struct Finger {
    int id;
    Owner owner;
    int idx = 0;                 // the control's index
    float sx = 0.f, sy = 0.f;    // where it came down
    float lx = 0.f, ly = 0.f;    // where it was last
    clock_type::time_point at{};
    bool moved = false;          // further than kTapSlop from where it came down
    float wheel = 0.f;           // a menu drag short of a notch (u)
    int wx = 0, wy = 0;          // Pointer, Mouse: where it came down, in the window's pixels (the game menu's)
    bool held = false;           // Pointer: looked at once held still kHoldTime
    bool unequipped = false;     // Pointer: held on an equipment slot, so Unequip went (its lifting clicks nothing)
    bool slide = false;          // Pointer: came down on a slider: the left button held, the thumb follows the finger
    bool dragged = false;        // Mouse: further than kTapSlop (of the window's height) from where it came down
};

// Shared between the window's thread (on_finger) and the UI's (update).
std::mutex g_mutex;
bool g_shown = false;    // update's decision: fingers may take controls
bool g_in_menu = false;  // update's: a menu of the game is up (its controls show, the fight's don't)
bool g_arrows = false;   // update's: the menu's arrows show (asked for, or the taps don't reach the screen)
bool g_movie = false;    // update's: a movie plays, no menu of the game is up (only Start shows; no stick)
bool g_arrows_asked = false;  // the arrows' button turned them on (until the menu goes)
float g_w = 0.f, g_h = 0.f;
std::vector<Control> g_controls;
int g_held[kControls] = {};
Stick g_stick;
float g_last_x = -1.f, g_last_y = -1.f;  // where the stick was last (its faint ring), -1 for its first place
std::vector<Finger> g_fingers;
int g_mouse_finger = -1;
clock_type::time_point g_tap_at{};  // the last tap on the camera's side (the double tap's first), and where
float g_tap_x = 0.f, g_tap_y = 0.f;
bool g_tapped = false;
bool g_pushed = false;  // what cellPad_host_touch was last given
uint32_t g_pushed_buttons = 0;
uint8_t g_pushed_axes[6] = {};
bool g_running = false;  // run with the stick: Circle held, since g_run_from
clock_type::time_point g_run_from{};

// The camera's turn dragged and not taken yet (degrees, x right, y down), for the game's thread.
std::mutex g_look_mutex;
float g_look_x = 0.f, g_look_y = 0.f;
std::atomic<bool> g_on{false};  // g_shown, for the game's thread
std::atomic<int> g_speed{kLookSpeedDefault};
std::atomic<bool> g_buzz{true};  // Touch buzz
std::atomic<bool> g_stick_run{false};  // Run with the stick

// The UI thread's.
std::atomic<bool> g_menu_open{false};
clock_type::time_point g_setting_at{};
clock_type::time_point g_pads_at{};
int g_mode = 1;  // 0 off, 1 automatic, 2 on
float g_opacity = 1.f;  // Touch controls opacity
bool g_pad_connected = false;
bool g_want = false;

constexpr int kNone = -1000000;  // (a place not set yet)

struct Elements {
    Rml::Element* root = nullptr;
    Rml::Element* pad[kControls] = {};
    Rml::Element* art[kControls] = {};
    Rml::Element* base = nullptr;
    Rml::Element* knob = nullptr;
    float w = 0.f, h = 0.f;  // the size it was placed for
    bool down[kControls] = {};
    bool gone[kControls] = {};
    bool arrows_on = false;  // the arrows' button lit
    bool idle = true, stick_gone = false;
    int knob_x = kNone, knob_y = kNone, base_x = kNone, base_y = kNone;
    bool hidden = true;
    float opacity = -1.f;  // what the root was given
};
Elements g_el;

// Whether the controls want to show now, apart from a menu: the setting, and in Automatic whether a controller is
// connected. (The UI's thread: it keeps its own times.)
bool want() {
    const clock_type::time_point now = clock_type::now();
    if (now >= g_setting_at) {
        g_setting_at = now + kSettingEvery;
        const std::string v = settings::get("touch_controls");
        g_mode = v == "on" ? 2 : v == "off" ? 0 : 1;
        const std::string s = settings::get("touch_look_speed");
        const int speed = s.empty() ? kLookSpeedDefault : std::atoi(s.c_str()) - 1;
        g_speed.store(speed >= 0 && speed < 4 ? speed : kLookSpeedDefault, std::memory_order_relaxed);
        const std::string o = settings::get("touch_opacity");
        const int percent = o.empty() ? 100 : std::atoi(o.c_str());
        g_opacity = float(std::clamp(percent, 10, 100)) / 100.f;
        g_buzz.store(settings::get("touch_buzz") != "0", std::memory_order_relaxed);
        g_stick_run.store(settings::get("touch_stick_run") == "1", std::memory_order_relaxed);
    }
    if (g_mode == 1 && now >= g_pads_at) {
        g_pads_at = now + kPadsEvery;
        CellPadHostPad pads[8];
        g_pad_connected = cellPad_host_pads(pads, 8) > 0;
    }
    g_want = g_mode == 2 || (g_mode == 1 && !g_pad_connected);
    return g_want;
}

int hit(float x, float y) {
    int best = -1;
    float best_score = 1.f;
    for (size_t i = 0; i < g_controls.size(); i++) {
        const Control& c = g_controls[i];
        if (!in_set(c, g_in_menu, g_arrows, g_movie)) continue;
        const float rx = c.w * 0.5f * kHitScale, ry = c.h * 0.5f * kHitScale;
        const float nx = (x - c.cx) / rx, ny = (y - c.cy) / ry;
        const float score = c.look != Look::Bar ? std::sqrt(nx * nx + ny * ny) : std::max(std::fabs(nx), std::fabs(ny));
        if (score <= best_score) {
            best_score = score;
            best = int(i);
        }
    }
    return best;
}

// A stick's pad value: 128 +/- 127 over the radius, up (negative y) is 0.
uint8_t axis(float offset) {
    const float r = kStickRadius * g_h / 100.f;
    return uint8_t(std::clamp(std::lround(128.f + offset / r * 127.f), 0l, 255l));
}

// The stick's offset from its base, held to the radius.
void stick_offset(const Stick& s, float& dx, float& dy) {
    dx = s.x - s.ox;
    dy = s.y - s.oy;
    const float r = kStickRadius * g_h / 100.f, len = std::sqrt(dx * dx + dy * dy);
    if (len > r && len > 0.f) {
        dx *= r / len;
        dy *= r / len;
    }
}

// Gives the game what is held, and the extra buttons pressed for a moment (under g_mutex). Only when it changed.
void push(uint32_t extra = 0) {
    uint32_t buttons = extra;
    uint8_t axes[6] = {128, 128, 128, 128, 0, 0};
    for (size_t i = 0; i < g_controls.size(); i++) {
        if (g_held[i] <= 0) continue;
        buttons |= g_controls[i].buttons;
        if (g_controls[i].trigger == 1) axes[4] = 255;
        if (g_controls[i].trigger == 2) axes[5] = 255;
    }
    if (g_stick.finger >= 0) {
        float dx = 0.f, dy = 0.f;
        stick_offset(g_stick, dx, dy);
        axes[0] = axis(dx);
        axes[1] = axis(dy);
    }
    // Run with the stick (update calls this every frame while it runs, so a finger come back still lets go).
    const clock_type::time_point now = clock_type::now();
    const bool held_long = now - g_run_from >= kRunMinHold;
    if (g_stick.finger >= 0 && g_stick_run.load(std::memory_order_relaxed)) {
        const float r = kStickRadius * g_h / 100.f;
        const float len = std::hypot(g_stick.x - g_stick.ox, g_stick.y - g_stick.oy);
        if (!g_running && len > r * kRunPast) {
            g_running = true;
            g_run_from = now;
        } else if (g_running && len < r * kRunBack && held_long) {
            g_running = false;
        }
    } else if (g_running && held_long) {
        g_running = false;
    }
    if (g_running) buttons |= kCircle;
    if (g_pushed && buttons == g_pushed_buttons && std::equal(axes, axes + 6, g_pushed_axes)) return;
    g_pushed = true;
    g_pushed_buttons = buttons;
    std::copy(axes, axes + 6, g_pushed_axes);
    cellPad_host_touch(1, buttons, axes);
}

// Lets go of every control, the stick and the camera (under g_mutex); their fingers are dropped and their lifting
// changes nothing. off: the controls are going away, so port 0 is the pads' again.
void release_all(bool off) {
    std::fill(std::begin(g_held), std::end(g_held), 0);
    g_stick = Stick{};
    g_running = false;
    g_tapped = false;
    g_fingers.erase(std::remove_if(g_fingers.begin(), g_fingers.end(), [](const Finger& f) { return f.owner != Owner::Mouse; }),
        g_fingers.end());
    {
        std::lock_guard<std::mutex> lock(g_look_mutex);
        g_look_x = g_look_y = 0.f;
    }
    if (off) {
        if (g_pushed) {
            g_pushed = false;
            cellPad_host_touch(0, 0, nullptr);
        }
    } else {
        push();
    }
}

Finger* find_finger(int id) {
    for (Finger& f : g_fingers)
        if (f.id == id) return &f;
    return nullptr;
}

// Lets go of what a finger holds (under g_mutex), before it is dropped.
void let_go(const Finger& f) {
    if (f.owner == Owner::Control) g_held[f.idx] = std::max(0, g_held[f.idx] - 1);
    if (f.owner == Owner::Stick) {
        g_last_x = g_stick.ox;
        g_last_y = g_stick.oy;
        g_stick = Stick{};
    }
    if (f.owner == Owner::Mouse) g_mouse_finger = -1;
}

void drop_finger(int id) {
    g_fingers.erase(std::remove_if(g_fingers.begin(), g_fingers.end(), [id](const Finger& f) { return f.id == id; }),
        g_fingers.end());
}

// A camera drag's move (under g_mutex): the turn, in degrees, for the game's thread. Held to half a turn: the game
// takes it only while its camera runs (and drops a take after a long gap, as for the mouse).
void look(float dx, float dy) {
    const float u = g_h / 100.f;
    if (u <= 0.f) return;
    const float k = kLookSpeeds[g_speed.load(std::memory_order_relaxed)] / u;
    std::lock_guard<std::mutex> lock(g_look_mutex);
    g_look_x = std::clamp(g_look_x + dx * k, -180.f, 180.f);
    g_look_y = std::clamp(g_look_y + dy * k, -180.f, 180.f);
}

// Where the stick's ring rests while nobody holds it: where it was last, or its first place (right of the D-pad's words
// and above the HUD's equipment, which starts 82.7 % down).
void idle_base(float width, float height, float& x, float& y) {
    const float u = height / 100.f;
    x = g_last_x >= 0.f ? g_last_x : 30.f * u;
    y = g_last_y >= 0.f ? g_last_y : 69.f * u;
    (void)width;
}

auto px(float v) { return Rml::Property(std::round(v), Rml::Unit::PX); }

void place(Rml::Element* e, float cx, float cy, float w, float h) {
    e->SetProperty(Rml::PropertyId::Left, px(cx - w / 2.f));
    e->SetProperty(Rml::PropertyId::Top, px(cy - h / 2.f));
    e->SetProperty(Rml::PropertyId::Width, px(w));
    e->SetProperty(Rml::PropertyId::Height, px(h));
}

// touch-controls > (touch-pad > menu-art) or (touch-pad.words[.bar] > touch-words), one per control, and
// touch-stick(.idle) > touch-knob. Under the other elements of the overlay (the notes draw over it).
void build(Rml::ElementDocument* doc) {
    g_el = Elements{};
    g_el.root = doc->InsertBefore(doc->CreateElement("touch-controls"), doc->GetFirstChild());
    if (g_el.root == nullptr) return;
    g_el.root->SetClass("off", true);
    const std::vector<Control> controls = layout(1.f, 1.f);
    for (size_t i = 0; i < kControls; i++) {
        g_el.pad[i] = append(g_el.root, "touch-pad");
        if (g_el.pad[i] == nullptr) continue;
        if (controls[i].look != Look::Art) {
            g_el.pad[i]->SetClass("words", true);
            g_el.pad[i]->SetClass("bar", controls[i].look == Look::Bar);
            // (in an element of their own: RmlUi lays out no bare text in a flex box, and draws none)
            Rml::Element* words = append(g_el.pad[i], "touch-words");
            if (words != nullptr) words->SetInnerRML(controls[i].text);
            continue;
        }
        g_el.art[i] = append(g_el.pad[i], "menu-art");
        if (g_el.art[i] == nullptr) continue;
        g_el.art[i]->SetAttribute("device", Rml::String("playstation"));
        g_el.art[i]->SetAttribute("button", Rml::String(controls[i].text));
        g_el.art[i]->SetAttribute("bare", Rml::String("1"));
    }
    g_el.base = append(g_el.root, "touch-stick");
    if (g_el.base != nullptr) g_el.knob = append(g_el.base, "touch-knob");
}

// Places every element for the UI's size (g_controls already holds it).
void place_all() {
    const float u = g_h / 100.f;
    for (size_t i = 0; i < kControls; i++) {
        const Control& c = g_controls[i];
        if (g_el.pad[i] == nullptr) continue;
        place(g_el.pad[i], c.cx, c.cy, c.w, c.h);
        if (c.look != Look::Art)
            g_el.pad[i]->SetProperty(Rml::PropertyId::FontSize, px(c.h * (c.look == Look::Bar ? 0.44f : 0.34f)));
        if (g_el.art[i] != nullptr) g_el.art[i]->SetProperty(Rml::PropertyId::Height, px(std::min(c.h, c.w) * 0.7f));
    }
    static const bool log = [] {
        const char* v = std::getenv("PAD_TOUCH_LOG");
        return v != nullptr && v[0] != '\0' && v[0] != '0';
    }();
    if (log)  // (where each control is, for a test that taps them)
        for (const Control& c : g_controls)
            std::fprintf(stderr, "[ui] touch control %s %.0f %.0f\n", c.name, c.cx, c.cy);
    if (g_el.base != nullptr) {
        g_el.base->SetProperty(Rml::PropertyId::Width, px(2.f * kStickRadius * u));
        g_el.base->SetProperty(Rml::PropertyId::Height, px(2.f * kStickRadius * u));
        if (g_el.knob != nullptr) {
            g_el.knob->SetProperty(Rml::PropertyId::Width, px(9.f * u));
            g_el.knob->SetProperty(Rml::PropertyId::Height, px(9.f * u));
        }
        g_el.base_x = g_el.base_y = g_el.knob_x = g_el.knob_y = kNone;  // (set again below)
    }
}

// Shows the controls of the set in use and hides the rest, and lights the arrows' button while they show (the UI's
// thread).
void show_sets(bool in_menu, bool arrows, bool movie) {
    for (size_t i = 0; i < kControls; i++) {
        const bool gone = !in_set(g_controls[i], in_menu, arrows, movie);
        if (g_el.pad[i] != nullptr && gone != g_el.gone[i]) {
            g_el.gone[i] = gone;
            g_el.pad[i]->SetClass("gone", gone);
        }
        if (g_controls[i].act == Act::Arrows && g_el.pad[i] != nullptr && arrows != g_el.arrows_on) {
            g_el.arrows_on = arrows;
            g_el.pad[i]->SetClass("on", arrows);
        }
    }
    if (g_el.base != nullptr && (in_menu || movie) != g_el.stick_gone) {
        g_el.stick_gone = in_menu || movie;
        g_el.base->SetClass("gone", g_el.stick_gone);
    }
}

struct Message {
    unsigned msg;
    unsigned long long wp;
    long long lp;
};

// A short buzz for a press (GameActivity.buzz, the phone's vibrator), unless Touch buzz is off. The window's thread.
void buzz() {
    if (!g_buzz.load(std::memory_order_relaxed)) return;
    static jclass activity_class = nullptr;
    static jmethodID method = nullptr;
    static int tries = 0;  // (the activity may not be up for the first press: a few presses try again)
    JNIEnv* env = static_cast<JNIEnv*>(SDL_GetAndroidJNIEnv());
    if (env == nullptr) return;
    if (method == nullptr) {
        if (tries >= 3) return;
        jobject activity = static_cast<jobject>(SDL_GetAndroidActivity());
        if (activity == nullptr) return;
        tries++;
        jclass local = env->GetObjectClass(activity);
        env->DeleteLocalRef(activity);
        jmethodID m = local != nullptr ? env->GetStaticMethodID(local, "buzz", "(I)V") : nullptr;
        if (env->ExceptionCheck()) {
            env->ExceptionClear();
            m = nullptr;
        }
        if (m != nullptr) {
            activity_class = static_cast<jclass>(env->NewGlobalRef(local));
            if (activity_class != nullptr) method = m;
        }
        if (local != nullptr) env->DeleteLocalRef(local);
        if (method == nullptr) {
            if (tries >= 3) std::fprintf(stderr, "[ui] touch controls: no buzz (GameActivity.buzz not found)\n");
            return;
        }
    }
    env->CallStaticVoidMethod(activity_class, method, jint(kBuzzMs));
    if (env->ExceptionCheck()) env->ExceptionClear();
}

// A finger held still kHoldTime on an equipment slot of a game menu: Unequip, as the mouse's middle button does
// (#746), with a buzz, and its lifting clicks nothing (a tap there opens the slot's list). Elsewhere a held finger is
// still a tap. The UI's thread, each frame of a menu (a finger held still sends nothing).
void hold_to_unequip() {
    struct Held {
        int id, wx, wy;
        clock_type::time_point at;  // (Android gives a lifted finger's id to the next one: this tells them apart)
    };
    Held held[4];
    int n = 0;
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        const clock_type::time_point now = clock_type::now();
        for (Finger& f : g_fingers) {
            if (f.owner != Owner::Pointer || f.moved || f.held || f.slide || now - f.at < kHoldTime || n == 4) continue;
            f.held = true;
            held[n++] = {f.id, f.wx, f.wy, f.at};
        }
    }
    bool any = false;
    for (int i = 0; i < n; i++) {
        float cx, cy;
        if (!ui::game_menu::canvas_of(held[i].wx, held[i].wy, cx, cy) || !des_menu_mouse_unequip_at(cx, cy)) continue;
        {
            std::lock_guard<std::mutex> lock(g_mutex);
            Finger* f = find_finger(held[i].id);
            // (lifted meanwhile, its id maybe another finger's now: it clicked)
            if (f == nullptr || f->owner != Owner::Pointer || f->at != held[i].at) continue;
            f->unequipped = true;
        }
        des_menu_mouse_middle(cx, cy);
        std::fprintf(stderr, "[ui] touch controls: held on an equipment slot, unequip\n");
        any = true;
    }
    if (any) buzz();
}

}  // namespace

bool on_finger(unsigned long long wp, long long lp, int clientW, int clientH,
    const std::function<void(unsigned msg, unsigned long long wp, long long lp)>& send) {
    constexpr unsigned long long kFingerAsk = 1ull << 18;  // the window's question (RSX_FINGER_ASK), no finger
    if (wp & kFingerAsk) return true;
    const int id = int(wp & 0xFFFF);
    const int action = int((wp >> 16) & 3);  // 0 down, 1 moved, 2 up, 3 cancelled
    const int px_x = int(short(lp & 0xFFFF)), px_y = int(short((lp >> 16) & 0xFFFF));
    std::vector<Message> out;  // sent after the lock is let go
    bool menu_key = false;     // (so is F1)
    bool pressed = false;      // a control or the lock-on's double tap: a buzz (after the lock too)
    bool pointer_up = false;   // a finger in a game menu lifted: the pointer (the sword) hides, after its messages
    bool on_slider = false;    // a finger came down on a slider of the game's menu (asked before the lock)
    if (action == 0) {
        float cx, cy;
        on_slider = ui::game_menu::canvas_of(px_x, px_y, cx, cy) && des_menu_mouse_slider_at(cx, cy) != 0;
    }
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        const float x = g_w > 0.f && clientW > 0 ? float(px_x) * g_w / float(clientW) : float(px_x);
        const float y = g_h > 0.f && clientH > 0 ? float(px_y) * g_h / float(clientH) : float(px_y);
        const float u = g_h / 100.f;
        const clock_type::time_point now = clock_type::now();
        uint32_t pulse = 0;  // pressed for a moment (the runtime's latch makes the game see it)
        if (action == 0) {
            if (const Finger* old = find_finger(id)) {  // (one that never lifted: what it held is let go)
                let_go(*old);
                drop_finger(id);
            }
            bool taken = false;
            if (g_shown && g_h > 0.f) {
                Finger f{id, Owner::Control};
                f.sx = f.lx = x;
                f.sy = f.ly = y;
                f.at = now;
                if (const int c = hit(x, y); c >= 0) {
                    f.idx = c;
                    g_held[c]++;
                    menu_key = g_controls[c].act == Act::Menu;
                    if (g_controls[c].act == Act::Arrows) {  // (update shows them anyway where the taps don't reach)
                        g_arrows_asked = !g_arrows;
                        g_arrows = g_arrows_asked;
                    }
                    pressed = true;
                } else if (g_in_menu) {  // the game's menu: the pointer goes there (its glow), a tap clicks on lifting
                    f.owner = Owner::Pointer;
                    f.wx = px_x;
                    f.wy = px_y;
                    out.push_back({kMouseMove, 0, lp});
                    if (on_slider) {  // a slider: the button down now, its thumb goes to the finger and follows it
                        f.slide = true;
                        out.push_back({kLeftDown, 0, lp});
                    }
                } else if (!g_movie && x < g_w * kLeftZone && y > kStickMinY * u) {
                    f.owner = Owner::Stick;
                    if (g_stick.finger < 0) g_stick = {id, x, y, x, y};
                    else f.owner = Owner::Look;  // (a second finger on the left: the stick is taken)
                } else {
                    f.owner = Owner::Look;
                }
                g_fingers.push_back(f);
                taken = true;
            }
            if (!taken && g_mouse_finger < 0) {
                g_mouse_finger = id;
                Finger f{id, Owner::Mouse};
                f.wx = px_x;
                f.wy = px_y;
                g_fingers.push_back(f);
                out.push_back({kTouchMessage, static_cast<unsigned long long>(id & 0xFFFF), lp});
            }
        } else if (Finger* f = find_finger(id)) {
            const bool lifted = action >= 2;
            const bool was_tap = !f->moved;
            if (!f->moved && std::hypot(x - f->sx, y - f->sy) > kTapSlop * u) f->moved = true;
            if (was_tap && f->moved && f->owner == Owner::Pointer) f->ly = f->sy;  // (the wheel counts from the down)
            if (f->owner == Owner::Stick && !lifted) {
                g_stick.x = x;
                g_stick.y = y;
            } else if (f->owner == Owner::Look) {
                look(x - f->lx, y - f->ly);
                // A tap, and a second one soon after near it: lock on (R3).
                if (action == 2 && !f->moved && now - f->at < kTapTime) {
                    if (g_tapped && now - g_tap_at < kDoubleTapGap && std::hypot(x - g_tap_x, y - g_tap_y) < kDoubleTapNear * u) {
                        pulse = kR3;
                        pressed = true;
                        g_tapped = false;
                    } else {
                        g_tapped = true;
                        g_tap_at = now;
                        g_tap_x = x;
                        g_tap_y = y;
                    }
                }
            } else if (f->owner == Owner::Pointer) {
                if (f->slide) {  // a slider's thumb follows the finger (game_menu's on_move); lifting lets the button go
                    out.push_back({kMouseMove, 0, lp});
                    if (lifted) out.push_back({kLeftUp, 0, lp});
                } else if (f->moved && !lifted) {  // a drag scrolls the list under where it came down
                    f->wheel += y - f->ly;  // (a notch per kWheelStep)
                    const int notches = int(f->wheel / (kWheelStep * u));
                    if (notches != 0) {
                        f->wheel -= float(notches) * kWheelStep * u;
                        // (down the screen is the wheel turned up: the list follows the finger)
                        const unsigned short delta = static_cast<unsigned short>(short(notches * kWheelDelta));
                        out.push_back({kWheel, static_cast<unsigned long long>(delta) << 16, lp});
                    }
                } else if (action == 2 && !f->moved && !f->unequipped) {  // a tap: a click where it lifted
                    out.push_back({kMouseMove, 0, lp});
                    out.push_back({kLeftDown, 0, lp});
                    out.push_back({kLeftUp, 0, lp});
                }
                pointer_up = lifted;
            } else if (f->owner == Owner::Mouse) {
                // (kTouchMessage: still until past the slop; a tap lifts where it came down)
                const float slop = kTapSlop * float(clientH > 0 ? clientH : int(g_h)) / 100.f;
                if (!f->dragged && std::hypot(float(px_x - f->wx), float(px_y - f->wy)) > slop) f->dragged = true;
                if (lifted || f->dragged) {
                    const long long at = f->dragged ? lp
                                                    : static_cast<long long>((unsigned(f->wy) & 0xFFFFu) << 16 |
                                                                             (unsigned(f->wx) & 0xFFFFu));
                    const unsigned long long twp = static_cast<unsigned long long>(id & 0xFFFF) |
                                                   static_cast<unsigned long long>(action) << 16;
                    out.push_back({kTouchMessage, twp, at});
                }
            }
            f->lx = x;
            f->ly = y;
            if (lifted) {
                let_go(*f);
                drop_finger(id);
            }
        }
        if (g_shown) {
            if (pulse != 0) push(pulse);
            push();
        }
    }
    if (pressed) buzz();
    if (send) {
        for (const Message& m : out) send(m.msg, m.wp, m.lp);
        if (menu_key) {  // (pressed and let go at once: the menu that opens hides the controls, finger and all)
            send(kKeyDown, kF1, 1);
            send(kKeyUp, kF1, (3ll << 30) | 1);
        }
    }
    // No finger hovers: the sword stayed where the last one lifted. The next one shows it again where it lands,
    // before its click (a click while it is hidden would only show it).
    if (pointer_up) ui::game_menu::on_key();
    return true;
}

void update(Rml::ElementDocument* overlay, bool menu_open) {
    g_menu_open.store(menu_open, std::memory_order_relaxed);
    Rml::Context* context = overlay != nullptr ? overlay->GetContext() : nullptr;
    const Rml::Vector2i dim = context != nullptr ? context->GetDimensions() : Rml::Vector2i(0, 0);
    const bool show = context != nullptr && dim.x > 0 && dim.y > 0 && !menu_open && want();

    if (!show) {
        if (!g_el.hidden) {
            g_el.hidden = true;
            if (g_el.root != nullptr) g_el.root->SetClass("off", true);
        }
        std::lock_guard<std::mutex> lock(g_mutex);
        if (g_shown) {
            g_shown = false;
            g_on.store(false, std::memory_order_relaxed);
            release_all(true);
            std::fprintf(stderr, "[ui] touch controls hidden\n");
        }
        return;
    }

    if (g_el.root == nullptr) {
        build(overlay);
        if (g_el.root == nullptr) return;
    }
    const float w = float(dim.x), h = float(dim.y);
    static uint64_t menu_frame = 0;  // the game's frame when its menu was last up
    static bool menu_seen = false;
    const uint64_t frame = des_frame_count();
    if (ui::game_menu::active()) menu_frame = frame, menu_seen = true;
    const bool in_menu = menu_seen && frame - menu_frame < kMenuGoneFrames;
    static uint64_t reach_frame = 0;  // the game's frame when the taps last reached the screen
    if (!in_menu || des_menu_mouse_reach() != 0) reach_frame = frame;
    const bool unreached = frame - reach_frame >= kUnreachedFrames;  // (back at once when they reach again)
    const bool movie = !in_menu && cellSail_host_playing() != 0;
    bool arrows = false;
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        if (w != g_w || h != g_h) {
            g_w = w;
            g_h = h;
            g_controls = layout(w, h);
            g_last_x = g_last_y = -1.f;
            release_all(false);  // (the old places no longer fit)
        }
        if (in_menu != g_in_menu) {  // (the other set's controls: what they held is let go)
            g_in_menu = in_menu;
            g_arrows_asked = false;  // (the next menu starts without its arrows)
            release_all(false);
            std::fprintf(stderr, "[ui] touch controls: %s\n", in_menu ? "the game's menu" : "playing");
        }
        if (movie != g_movie) {  // (the fight's controls go or come back: what they held is let go)
            g_movie = movie;
            release_all(false);
            if (movie || !in_menu)  // (a menu that ends it has said so above)
                std::fprintf(stderr, "[ui] touch controls: %s\n", movie ? "a movie (Start only)" : "playing");
        }
        // (a finger on an arrow that goes keeps it held until it lifts, as on any control)
        arrows = in_menu && (g_arrows_asked || unreached);
        if (arrows != g_arrows) {
            g_arrows = arrows;
            std::fprintf(stderr, "[ui] touch controls: arrows %s%s\n", arrows ? "shown" : "hidden",
                arrows && !g_arrows_asked ? " (the taps don't reach this screen)" : "");
        }
        if (!g_shown) {
            std::fprintf(stderr, "[ui] touch controls shown (%.0fx%.0f)\n", w, h);
            g_shown = true;
            g_on.store(true, std::memory_order_relaxed);
            push();  // (port 0 is theirs from now, before any finger)
        }
    }
    if (w != g_el.w || h != g_el.h) {
        g_el.w = w;
        g_el.h = h;
        place_all();
    }
    if (g_el.hidden) {
        g_el.hidden = false;
        g_el.root->SetClass("off", false);
    }
    show_sets(in_menu, arrows, movie);
    if (in_menu) hold_to_unequip();
    if (g_opacity != g_el.opacity) {
        g_el.opacity = g_opacity;
        g_el.root->SetProperty(Rml::PropertyId::Opacity, Rml::Property(g_opacity, Rml::Unit::NUMBER));
    }

    // What is held, into the elements.
    int held[kControls];
    Stick stick;
    float bx = 0.f, by = 0.f;
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        if (g_running) push();  // (Circle let go once held long enough, without a finger's move)
        std::copy(std::begin(g_held), std::end(g_held), held);
        stick = g_stick;
        idle_base(w, h, bx, by);
    }
    for (size_t i = 0; i < kControls; i++) {
        const bool down = held[i] > 0;
        if (down != g_el.down[i] && g_el.pad[i] != nullptr) {
            g_el.down[i] = down;
            g_el.pad[i]->SetClass("down", down);
        }
    }
    if (g_el.base == nullptr || g_el.knob == nullptr) return;
    const float u = h / 100.f, r = kStickRadius * u, kr = 4.5f * u;
    const float border = 1.f * Rml::ElementUtilities::GetDensityIndependentPixelRatio(overlay);  // (overlay.rcss's)
    const bool idle = stick.finger < 0;
    float dx = 0.f, dy = 0.f;
    if (!idle) {
        bx = stick.ox;
        by = stick.oy;
        stick_offset(stick, dx, dy);
    }
    if (idle != g_el.idle) {
        g_el.idle = idle;
        g_el.base->SetClass("idle", idle);
    }
    const int ix = int(std::lround(bx)), iy = int(std::lround(by));
    if (ix != g_el.base_x || iy != g_el.base_y) {
        g_el.base_x = ix;
        g_el.base_y = iy;
        g_el.base->SetProperty(Rml::PropertyId::Left, px(bx - r));
        g_el.base->SetProperty(Rml::PropertyId::Top, px(by - r));
    }
    const int kx = int(std::lround(dx)), ky = int(std::lround(dy));
    if (kx != g_el.knob_x || ky != g_el.knob_y) {
        g_el.knob_x = kx;
        g_el.knob_y = ky;
        // (the knob's place is inside the base's border)
        g_el.knob->SetProperty(Rml::PropertyId::Left, px(r - border - kr + dx));
        g_el.knob->SetProperty(Rml::PropertyId::Top, px(r - border - kr + dy));
    }
}

bool visible() {
    return want() && !g_menu_open.load(std::memory_order_relaxed);
}

bool wanted() { return want(); }

namespace {
std::atomic<bool> g_type_by_touch{false};
std::atomic<unsigned> g_finger_downs{0};
unsigned g_pads_prev = 0, g_extra_prev = 0;  // (the UI's thread)

// The choice changing hands, in the log with DES_MOUSELOG.
void typing_now(bool byTouch) {
    static const bool log = [] {
        const char* v = std::getenv("DES_MOUSELOG");
        return v && *v && *v != '0';
    }();
    if (g_type_by_touch.exchange(byTouch, std::memory_order_relaxed) != byTouch && log)
        std::fprintf(stderr, "[mouse] typing: %s\n", byTouch ? "by touch (the phone's keyboard)" : "by pad (the pad keyboard)");
}
}  // namespace

void note_finger() noexcept {
    g_finger_downs.fetch_add(1, std::memory_order_relaxed);
    typing_now(true);
}

void note_pads(unsigned buttons, unsigned extra) noexcept {
    const bool fresh = (buttons & ~g_pads_prev) || (extra & ~g_extra_prev);
    g_pads_prev = buttons;
    g_extra_prev = extra;
    if (fresh) typing_now(false);
}

bool typing_by_touch() noexcept { return g_type_by_touch.load(std::memory_order_relaxed); }

unsigned finger_count() noexcept { return g_finger_downs.load(std::memory_order_relaxed); }

}  // namespace ui::touch

extern "C" int des_touch_controls_on(void) {
    return ui::touch::g_on.load(std::memory_order_relaxed) ? 1 : 0;
}

extern "C" int des_touch_look_take(float sens, int* dx, int* dy) {
    *dx = *dy = 0;
    if (!ui::touch::g_on.load(std::memory_order_relaxed)) return 0;
    if (!(sens > 0.f)) return 1;
    std::lock_guard<std::mutex> lock(ui::touch::g_look_mutex);
    const int cx = int(std::clamp(ui::touch::g_look_x / sens, -1e6f, 1e6f));  // (a tiny sensitivity: held in an int)
    const int cy = int(std::clamp(ui::touch::g_look_y / sens, -1e6f, 1e6f));
    ui::touch::g_look_x -= float(cx) * sens;
    ui::touch::g_look_y -= float(cy) * sens;
    *dx = cx;
    *dy = cy;
    return 1;
}

#else

namespace ui::touch {
bool on_finger(unsigned long long, long long, int, int,
    const std::function<void(unsigned, unsigned long long, long long)>&) {
    return false;
}
void update(Rml::ElementDocument*, bool) {}
bool visible() { return false; }
bool wanted() { return false; }
void note_finger() noexcept {}
void note_pads(unsigned, unsigned) noexcept {}
bool typing_by_touch() noexcept { return false; }
unsigned finger_count() noexcept { return 0; }
}  // namespace ui::touch

extern "C" int des_touch_controls_on(void) { return 0; }

extern "C" int des_touch_look_take(float, int* dx, int* dy) {
    *dx = *dy = 0;
    return 0;
}

#endif
