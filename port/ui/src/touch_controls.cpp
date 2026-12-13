// Written for Demon's Souls (touch_controls.hpp).
#include "touch_controls.hpp"

#ifdef __ANDROID__

#include "game_menu.hpp"
#include "host_pads.hpp"
#include "settings.hpp"
#include "ui.hpp"

#include <RmlUi/Core/Context.h>
#include <RmlUi/Core/Element.h>
#include <RmlUi/Core/ElementDocument.h>
#include <RmlUi/Core/ElementUtilities.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <mutex>
#include <string>
#include <vector>

extern "C" {
void cellPad_host_touch(int on, uint32_t buttons, const uint8_t axes[6]);  // ps3recomp, libs/input/cellPad.h
}

namespace ui::touch {
namespace {

using clock_type = std::chrono::steady_clock;

// The messages on_finger's send gets (the same numbers as Windows').
constexpr unsigned kMouseMove = 0x0200, kLeftDown = 0x0201, kLeftUp = 0x0202, kKeyDown = 0x0100, kKeyUp = 0x0101;
constexpr unsigned long long kF1 = 0x70;  // VK_F1: this UI's menu (des_ui.cpp)

constexpr auto kSettingEvery = std::chrono::milliseconds(250);  // the setting is read again at most this often
constexpr auto kPadsEvery = std::chrono::seconds(1);            // the pads are looked at about this often
constexpr float kHitScale = 1.3f;     // a control's hit area against its drawn size
constexpr float kStickRadius = 12.f;  // u: how far a stick's knob goes
constexpr float kStickMinY = 25.f;    // u: no stick starts above this (L2, R2, SELECT, START and Menu are there)
constexpr float kLeftZone = 0.45f;    // the left stick's part of the width

// CELL_PAD_CTRL_*
constexpr uint32_t kSelect = 1u << 0, kR3 = 1u << 2, kStart = 1u << 3, kUp = 1u << 4, kRight = 1u << 5, kDown = 1u << 6,
                   kLeft = 1u << 7, kL2 = 1u << 8, kR2 = 1u << 9, kL1 = 1u << 10, kR1 = 1u << 11,
                   kTriangle = 1u << 12, kCircle = 1u << 13, kCross = 1u << 14, kSquare = 1u << 15;

enum class Shape { Circle, Pill, Square };

// One button, in the UI's pixels. art: <menu-art>'s attribute and value (a button, or the D-pad's lit way); none
// for Menu, which has its name.
struct Control {
    const char* art_attr;
    const char* art;
    Shape shape;
    float cx, cy, w, h;
    uint32_t buttons;
    int trigger;        // 1: L2, 2: R2 (their axis goes to 255 too)
    bool menu = false;  // this UI's menu (F1), not the pad's
};

constexpr size_t kControls = 16;

std::vector<Control> layout(float width, float height) {
    const float u = height / 100.f, W = width;
    const float fx = W - 22.f * u, fy = 70.f * u, fo = 13.f * u, d = 14.f * u;
    const float dx = 34.f * u, dy = 34.f * u, dof = 7.f * u, ds = 8.f * u;
    const float pw = 16.f * u, ph = 10.f * u;
    return {
        {"button", "triangle", Shape::Circle, fx, fy - fo, d, d, kTriangle, 0},
        {"button", "circle", Shape::Circle, fx + fo, fy, d, d, kCircle, 0},
        {"button", "cross", Shape::Circle, fx, fy + fo, d, d, kCross, 0},
        {"button", "square", Shape::Circle, fx - fo, fy, d, d, kSquare, 0},
        {"button", "r1", Shape::Pill, W - 14.f * u, 30.f * u, pw, ph, kR1, 0},
        {"button", "r2", Shape::Pill, W - 14.f * u, 14.f * u, pw, ph, kR2, 2},
        {"button", "l1", Shape::Pill, 14.f * u, 30.f * u, pw, ph, kL1, 0},
        {"button", "l2", Shape::Pill, 14.f * u, 14.f * u, pw, ph, kL2, 1},
        {"dpad", "up", Shape::Square, dx, dy - dof, ds, ds, kUp, 0},
        {"dpad", "down", Shape::Square, dx, dy + dof, ds, ds, kDown, 0},
        {"dpad", "left", Shape::Square, dx - dof, dy, ds, ds, kLeft, 0},
        {"dpad", "right", Shape::Square, dx + dof, dy, ds, ds, kRight, 0},
        {"button", "r3", Shape::Circle, W - 42.f * u, 52.f * u, 10.f * u, 10.f * u, kR3, 0},
        {"button", "select", Shape::Pill, W / 2.f - 9.f * u, 7.f * u, 12.f * u, 6.f * u, kSelect, 0},
        {"button", "start", Shape::Pill, W / 2.f + 9.f * u, 7.f * u, 12.f * u, 6.f * u, kStart, 0},
        {nullptr, nullptr, Shape::Pill, W / 2.f - 27.f * u, 7.f * u, 12.f * u, 6.f * u, 0, 0, true},
    };
}

// Where a stick's base is drawn while nobody holds it (a hint: the stick goes where the finger comes down).
void idle_base(int stick, float width, float height, float& x, float& y) {
    const float u = height / 100.f;
    x = stick == 0 ? 20.f * u : width - 62.f * u;
    y = stick == 0 ? 72.f * u : 78.f * u;
}

struct Stick {
    int finger = -1;
    float ox = 0.f, oy = 0.f;  // where it started
    float x = 0.f, y = 0.f;    // the finger now
};

enum class Owner { Control, Stick, Mouse };

struct Finger {
    int id;
    Owner owner;
    int idx;  // the control's index, or the stick's
};

// Shared between the window's thread (on_finger) and the UI's (update).
std::mutex g_mutex;
bool g_shown = false;  // update's decision: fingers may take controls
float g_w = 0.f, g_h = 0.f;
std::vector<Control> g_controls;
int g_held[kControls] = {};
Stick g_stick[2];
std::vector<Finger> g_fingers;
int g_mouse_finger = -1;
bool g_pushed = false;  // what cellPad_host_touch was last given
uint32_t g_pushed_buttons = 0;
uint8_t g_pushed_axes[6] = {};

// The UI thread's.
std::atomic<bool> g_menu_open{false};
clock_type::time_point g_setting_at{};
clock_type::time_point g_pads_at{};
int g_mode = 1;  // 0 off, 1 automatic, 2 on
bool g_pad_connected = false;
bool g_want = false;

constexpr int kNone = -1000000;  // (a place not set yet)

struct Elements {
    Rml::Element* root = nullptr;
    Rml::Element* pad[kControls] = {};
    Rml::Element* art[kControls] = {};
    Rml::Element* base[2] = {};
    Rml::Element* knob[2] = {};
    float w = 0.f, h = 0.f;  // the size it was placed for
    bool down[kControls] = {};
    bool idle[2] = {true, true};
    int knob_x[2] = {kNone, kNone}, knob_y[2] = {kNone, kNone}, base_x[2] = {kNone, kNone}, base_y[2] = {kNone, kNone};
    bool hidden = true;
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
        const float rx = c.w * 0.5f * kHitScale, ry = c.h * 0.5f * kHitScale;
        const float nx = (x - c.cx) / rx, ny = (y - c.cy) / ry;
        const float score = c.shape == Shape::Circle ? std::sqrt(nx * nx + ny * ny) : std::max(std::fabs(nx), std::fabs(ny));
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

// Gives the game what is held (under g_mutex). Only when it changed.
void push() {
    uint32_t buttons = 0;
    uint8_t axes[6] = {128, 128, 128, 128, 0, 0};
    for (size_t i = 0; i < g_controls.size(); i++) {
        if (g_held[i] <= 0) continue;
        buttons |= g_controls[i].buttons;
        if (g_controls[i].trigger == 1) axes[4] = 255;
        if (g_controls[i].trigger == 2) axes[5] = 255;
    }
    float dx = 0.f, dy = 0.f;
    if (g_stick[0].finger >= 0) {
        stick_offset(g_stick[0], dx, dy);
        axes[0] = axis(dx);
        axes[1] = axis(dy);
    }
    if (g_stick[1].finger >= 0) {
        stick_offset(g_stick[1], dx, dy);
        axes[2] = axis(dx);
        axes[3] = axis(dy);
    }
    if (g_pushed && buttons == g_pushed_buttons && std::equal(axes, axes + 6, g_pushed_axes)) return;
    g_pushed = true;
    g_pushed_buttons = buttons;
    std::copy(axes, axes + 6, g_pushed_axes);
    cellPad_host_touch(1, buttons, axes);
}

// Lets go of every control and stick (under g_mutex); their fingers are dropped and their lifting changes nothing.
void release_all() {
    std::fill(std::begin(g_held), std::end(g_held), 0);
    g_stick[0] = Stick{};
    g_stick[1] = Stick{};
    g_fingers.erase(std::remove_if(g_fingers.begin(), g_fingers.end(), [](const Finger& f) { return f.owner != Owner::Mouse; }),
        g_fingers.end());
    if (g_pushed) {
        g_pushed = false;
        cellPad_host_touch(0, 0, nullptr);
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
    if (f.owner == Owner::Stick) g_stick[f.idx] = Stick{};
    if (f.owner == Owner::Mouse) g_mouse_finger = -1;
}

void drop_finger(int id) {
    g_fingers.erase(std::remove_if(g_fingers.begin(), g_fingers.end(), [id](const Finger& f) { return f.id == id; }),
        g_fingers.end());
}

auto px(float v) { return Rml::Property(std::round(v), Rml::Unit::PX); }

void place(Rml::Element* e, float cx, float cy, float w, float h) {
    e->SetProperty(Rml::PropertyId::Left, px(cx - w / 2.f));
    e->SetProperty(Rml::PropertyId::Top, px(cy - h / 2.f));
    e->SetProperty(Rml::PropertyId::Width, px(w));
    e->SetProperty(Rml::PropertyId::Height, px(h));
}

// touch-controls > (touch-pad(.square) > menu-art) x 15, touch-pad.label (Menu), touch-stick(.idle) > touch-knob,
// twice. Under the other elements of the overlay (the notes draw over it).
void build(Rml::ElementDocument* doc) {
    g_el = Elements{};
    g_el.root = doc->InsertBefore(doc->CreateElement("touch-controls"), doc->GetFirstChild());
    if (g_el.root == nullptr) return;
    g_el.root->SetClass("off", true);
    const std::vector<Control> controls = layout(1.f, 1.f);
    for (size_t i = 0; i < kControls; i++) {
        g_el.pad[i] = append(g_el.root, "touch-pad");
        if (g_el.pad[i] == nullptr) continue;
        g_el.pad[i]->SetClass("square", controls[i].shape == Shape::Square);
        if (controls[i].menu) {
            g_el.pad[i]->SetClass("label", true);
            g_el.pad[i]->SetInnerRML("Menu");
            continue;
        }
        g_el.art[i] = append(g_el.pad[i], "menu-art");
        if (g_el.art[i] == nullptr) continue;
        g_el.art[i]->SetAttribute("device", Rml::String("playstation"));
        g_el.art[i]->SetAttribute(controls[i].art_attr, Rml::String(controls[i].art));
    }
    for (int s = 0; s < 2; s++) {
        g_el.base[s] = append(g_el.root, "touch-stick");
        if (g_el.base[s] != nullptr) g_el.knob[s] = append(g_el.base[s], "touch-knob");
    }
}

// Places every element for the UI's size (g_controls already holds it).
void place_all() {
    const float u = g_h / 100.f;
    for (size_t i = 0; i < kControls; i++) {
        const Control& c = g_controls[i];
        if (g_el.pad[i] == nullptr) continue;
        place(g_el.pad[i], c.cx, c.cy, c.w, c.h);
        if (c.menu) g_el.pad[i]->SetProperty(Rml::PropertyId::FontSize, px(c.h * 0.5f));
        if (g_el.art[i] != nullptr) g_el.art[i]->SetProperty(Rml::PropertyId::Height, px(std::min(c.h, c.w) * 0.62f));
    }
    for (int s = 0; s < 2; s++) {
        if (g_el.base[s] == nullptr) continue;
        g_el.base[s]->SetProperty(Rml::PropertyId::Width, px(2.f * kStickRadius * u));
        g_el.base[s]->SetProperty(Rml::PropertyId::Height, px(2.f * kStickRadius * u));
        if (g_el.knob[s] != nullptr) {
            g_el.knob[s]->SetProperty(Rml::PropertyId::Width, px(9.f * u));
            g_el.knob[s]->SetProperty(Rml::PropertyId::Height, px(9.f * u));
        }
        g_el.base_x[s] = g_el.base_y[s] = g_el.knob_x[s] = g_el.knob_y[s] = kNone;  // (set again below)
    }
}

}  // namespace

bool on_finger(unsigned long long wp, long long lp, int clientW, int clientH,
    const std::function<void(unsigned msg, unsigned long long wp, long long lp)>& send) {
    const int id = int(wp & 0xFFFF);
    const int action = int((wp >> 16) & 3);  // 0 down, 1 moved, 2 up, 3 cancelled
    const int px_x = int(short(lp & 0xFFFF)), px_y = int(short((lp >> 16) & 0xFFFF));
    unsigned mouse_msgs[2] = {0, 0};  // sent after the lock is let go
    bool menu_key = false;            // (so is F1)
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        const float x = g_w > 0.f && clientW > 0 ? float(px_x) * g_w / float(clientW) : float(px_x);
        const float y = g_h > 0.f && clientH > 0 ? float(px_y) * g_h / float(clientH) : float(px_y);
        const float u = g_h / 100.f;
        if (action == 0) {
            if (const Finger* old = find_finger(id)) {  // (one that never lifted: what it held is let go)
                let_go(*old);
                drop_finger(id);
            }
            bool taken = false;
            // In the game's own menus a finger off the buttons points and clicks (docs/114); while playing it does
            // nothing, since the mouse's clicks would reach the game as its keys and buttons.
            const bool pointing = ui::game_menu::active();
            if (g_shown && g_h > 0.f) {
                if (const int c = hit(x, y); c >= 0) {
                    g_fingers.push_back({id, Owner::Control, c});
                    g_held[c]++;
                    menu_key = g_controls[c].menu;
                    taken = true;
                } else if (!pointing) {
                    const int s = x < g_w * kLeftZone ? 0 : 1;
                    if (y > kStickMinY * u && g_stick[s].finger < 0) {
                        g_stick[s] = {id, x, y, x, y};
                        g_fingers.push_back({id, Owner::Stick, s});
                    }
                    taken = true;
                }
            }
            if (!taken && g_mouse_finger < 0) {
                g_mouse_finger = id;
                g_fingers.push_back({id, Owner::Mouse, 0});
                mouse_msgs[0] = kMouseMove;
                mouse_msgs[1] = kLeftDown;
            }
        } else if (Finger* f = find_finger(id)) {
            const bool lifted = action >= 2;
            if (f->owner == Owner::Stick && !lifted) {
                g_stick[f->idx].x = x;
                g_stick[f->idx].y = y;
            } else if (f->owner == Owner::Mouse) {
                mouse_msgs[0] = lifted ? kLeftUp : kMouseMove;
            }
            if (lifted) {
                let_go(*f);
                drop_finger(id);
            }
        }
        if (g_shown) push();
    }
    for (const unsigned msg : mouse_msgs)
        if (msg != 0 && send) send(msg, 0, lp);
    if (menu_key && send) {  // (pressed and let go at once: the menu that opens hides the controls, finger and all)
        send(kKeyDown, kF1, 1);
        send(kKeyUp, kF1, (3ll << 30) | 1);
    }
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
            release_all();
            std::fprintf(stderr, "[ui] touch controls hidden\n");
        }
        return;
    }

    if (g_el.root == nullptr) {
        build(overlay);
        if (g_el.root == nullptr) return;
    }
    const float w = float(dim.x), h = float(dim.y);
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        if (w != g_w || h != g_h) {
            g_w = w;
            g_h = h;
            g_controls = layout(w, h);
            release_all();  // (the old places no longer fit)
        }
        if (!g_shown) {
            std::fprintf(stderr, "[ui] touch controls shown (%.0fx%.0f)\n", w, h);
            g_shown = true;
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

    // What is held, into the elements.
    int held[kControls];
    Stick stick[2];
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        std::copy(std::begin(g_held), std::end(g_held), held);
        stick[0] = g_stick[0];
        stick[1] = g_stick[1];
    }
    for (size_t i = 0; i < kControls; i++) {
        const bool down = held[i] > 0;
        if (down != g_el.down[i] && g_el.pad[i] != nullptr) {
            g_el.down[i] = down;
            g_el.pad[i]->SetClass("down", down);
        }
    }
    const float u = h / 100.f, r = kStickRadius * u, kr = 4.5f * u;
    const float border = 2.f * Rml::ElementUtilities::GetDensityIndependentPixelRatio(overlay);
    for (int s = 0; s < 2; s++) {
        if (g_el.base[s] == nullptr || g_el.knob[s] == nullptr) continue;
        const bool idle = stick[s].finger < 0;
        float bx = stick[s].ox, by = stick[s].oy, dx = 0.f, dy = 0.f;
        if (idle)
            idle_base(s, w, h, bx, by);
        else
            stick_offset(stick[s], dx, dy);
        if (idle != g_el.idle[s]) {
            g_el.idle[s] = idle;
            g_el.base[s]->SetClass("idle", idle);
        }
        const int ix = int(std::lround(bx)), iy = int(std::lround(by));
        if (ix != g_el.base_x[s] || iy != g_el.base_y[s]) {
            g_el.base_x[s] = ix;
            g_el.base_y[s] = iy;
            g_el.base[s]->SetProperty(Rml::PropertyId::Left, px(bx - r));
            g_el.base[s]->SetProperty(Rml::PropertyId::Top, px(by - r));
        }
        const int kx = int(std::lround(dx)), ky = int(std::lround(dy));
        if (kx != g_el.knob_x[s] || ky != g_el.knob_y[s]) {
            g_el.knob_x[s] = kx;
            g_el.knob_y[s] = ky;
            // (the knob's place is inside the base's border)
            g_el.knob[s]->SetProperty(Rml::PropertyId::Left, px(r - border - kr + dx));
            g_el.knob[s]->SetProperty(Rml::PropertyId::Top, px(r - border - kr + dy));
        }
    }
}

bool visible() {
    return want() && !g_menu_open.load(std::memory_order_relaxed);
}

}  // namespace ui::touch

#else

namespace ui::touch {
bool on_finger(unsigned long long, long long, int, int,
    const std::function<void(unsigned, unsigned long long, long long)>&) {
    return false;
}
void update(Rml::ElementDocument*, bool) {}
bool visible() { return false; }
}  // namespace ui::touch

#endif
