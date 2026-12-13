// Written for Demon's Souls (heat_notice.hpp).
#include "heat_notice.hpp"

#ifdef __ANDROID__

#include "ui.hpp"

#include <android/thermal.h>

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

namespace ui::heat_notice {
namespace {

using clock_type = std::chrono::steady_clock;
constexpr auto kLookEvery = std::chrono::seconds(2);
constexpr auto kQuietFor = std::chrono::minutes(10);
constexpr auto kToastDuration = std::chrono::seconds(10);

// (All on the render thread, the frame hook's, but the flag.)
AThermalManager* g_manager = nullptr;
bool g_tried = false;
clock_type::time_point g_next_look{};
clock_type::time_point g_quiet_until{};
int g_status = ATHERMAL_STATUS_NONE;
bool g_armed = true;  // cleared when shown; set again once the phone is below severe
std::atomic<bool> g_pending{false};

// DES_HEAT_FAKE: the status to use in place of the phone's (-2: not set).
int fake_status() {
    static const int v = [] {
        const char* s = std::getenv("DES_HEAT_FAKE");
        return s && *s ? std::atoi(s) : -2;
    }();
    return v;
}

int read_status() {
    if (const int f = fake_status(); f >= -1) return f;
    if (!g_tried) {
        g_tried = true;
        g_manager = AThermal_acquireManager();
        if (!g_manager) std::fprintf(stderr, "[ui] heat: Android gives no thermal status here\n");
    }
    return g_manager ? int(AThermal_getCurrentThermalStatus(g_manager)) : ATHERMAL_STATUS_ERROR;
}

// The frame rate is above the game's 30 (DES_FPS: "" and "30" are 30, "unlocked" has none).
bool fps_above_30() {
    const char* v = std::getenv("DES_FPS");
    if (!v || !*v) return false;
    return std::strcmp(v, "unlocked") == 0 || std::atoi(v) > 30;
}

}  // namespace

bool pending() {
    const auto now = clock_type::now();
    if (now >= g_next_look) {
        g_next_look = now + kLookEvery;
        const int s = read_status();
        if (s != g_status) {
            if (s >= ATHERMAL_STATUS_MODERATE || g_status >= ATHERMAL_STATUS_MODERATE)
                std::fprintf(stderr, "[ui] heat: the phone's thermal status is %d (was %d)\n", s, g_status);
            g_status = s;
        }
        if (s < ATHERMAL_STATUS_SEVERE) {
            g_armed = true;
        } else if (g_armed && now >= g_quiet_until) {
            g_armed = false;
            g_quiet_until = now + kQuietFor;
            g_pending.store(true, std::memory_order_relaxed);
        }
    }
    return g_pending.load(std::memory_order_relaxed);
}

void show() {
    if (!g_pending.exchange(false)) return;
    std::string text = "It may slow down to cool off.";
    if (fps_above_30()) text += " A frame rate of 30 keeps it cooler: Settings > Display > Frame rate.";
    push_toast({
        .type = "warning",
        .title = "The phone is hot",
        .content = "<toast-message-text>" + escape(text) + "</toast-message-text>",
        .duration = kToastDuration,
    });
    std::fprintf(stderr, "[ui] heat notice shown (thermal status %d)\n", g_status);
}

void discard() { g_pending.store(false); }

}  // namespace ui::heat_notice

#else

namespace ui::heat_notice {
bool pending() { return false; }
void show() {}
void discard() {}
}  // namespace ui::heat_notice

#endif
