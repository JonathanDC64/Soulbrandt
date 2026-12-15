// The Android page's send (android_send.cpp) on its own, against the one phone on USB: setup's data folder, the game
// folder setup was given and the player's folder stubbed below. It does what the page's "Install on my Android device"
// does: adb (the SDK's, or the pinned download into the player's folder), the server, the app, the module and its
// stamp, the pipeline lists, setup's prepared files, the game (only when the phone lacks it), the app's start.
//
//   android_send_check <setup's data folder> <the game folder> <the player's folder> [stop=<seconds>]
//
// Setup's data folder holds android/ (des_app.apk, des_game.so, des_game.stamp, pso_index/, spv.zip) and inputs/.
// stop=<seconds> presses Close that long after the start and checks the page goes back to waiting, with nothing left
// running. Prints the page's lines as they change, then "android_send_check: done", "stopped" or "failed"; exit 1 on a
// failure. Windows only. Built on demand: cmake --build <build> --target android_send_check.
#include "android_send.hpp"
#include "report.hpp"
#include "setup_engine.hpp"

#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <string>
#include <thread>
#include <vector>

namespace fs = std::filesystem;

namespace {
fs::path g_data, g_game, g_player;
}

// What android_send.cpp needs of setup_engine.cpp and report.cpp.
namespace ui::setup {
const fs::path& data_dir() {
    return g_data;
}
Launch launch_state() {
    Launch l;
    l.state = State::Ready;
    l.game = g_game;
    return l;
}
}  // namespace ui::setup

namespace ui::report {
const fs::path& data_dir() {
    return g_player;
}
fs::path program_dir() {
    return g_player;
}
std::wstring widen(const std::string& s) {
    if (s.empty()) return {};
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), int(s.size()), nullptr, 0);
    std::wstring w(size_t(n > 0 ? n : 0), L'\0');
    if (n > 0) MultiByteToWideChar(CP_UTF8, 0, s.data(), int(s.size()), w.data(), n);
    return w;
}
bool replace_file(const fs::path& from, const fs::path& to) {
    return MoveFileExW(from.c_str(), to.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != 0;
}
}  // namespace ui::report

int main(int argc, char** argv) {
    if (argc < 4) {
        std::fprintf(stderr, "usage: android_send_check <setup's data folder> <the game folder> <the player's folder> "
                             "[stop=<seconds>]\n");
        return 2;
    }
    // (argv is in the code page here, as fs::path(char*) reads it)
    g_data = fs::path(argv[1]);
    g_game = fs::path(argv[2]);
    g_player = fs::path(argv[3]);
    int stopAfter = -1;
    if (argc > 4 && !std::strncmp(argv[4], "stop=", 5)) stopAfter = std::atoi(argv[4] + 5);

    namespace as = ui::android_send;
    std::printf("available: %s\n", as::available() ? "yes" : "no");
    for (const std::string& m : as::missing()) std::printf("missing: %s\n", m.c_str());

    const auto t0 = std::chrono::steady_clock::now();
    const auto secs = [&] {
        return std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    };
    as::start();
    std::vector<std::string> shown;
    bool stopped = false;
    for (;;) {
        const as::Status s = as::status();
        for (size_t i = 0; i < s.lines.size(); i++)
            if (i >= shown.size() || shown[i] != s.lines[i]) std::printf("%7.1f  %s\n", secs(), s.lines[i].c_str());
        shown = s.lines;
        std::fflush(stdout);
        if (s.state == as::State::Done || s.state == as::State::Failed) {
            std::printf("android_send_check: %s (%.0f s)\n", s.state == as::State::Done ? "done" : "failed", secs());
            return s.state == as::State::Done ? 0 : 1;
        }
        if (stopped && s.state == as::State::Idle) {
            std::printf("android_send_check: stopped (%.0f s)\n", secs());
            return 0;
        }
        if (stopAfter >= 0 && !stopped && secs() >= stopAfter) {
            std::printf("%7.1f  (Close)\n", secs());
            as::stop();
            stopped = true;
            if (as::status().state != as::State::Idle) {
                std::printf("android_send_check: failed (still running after stop)\n");
                return 1;
            }
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(200));
    }
}
