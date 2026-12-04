// dlss_files.cpp and dlssg_files.cpp on their own: the two setup jobs the game starts together at its start with DLSS as
// the Upscaler and as frame generation (settings_hooks.cpp) take turns on setup's engine, which refuses a second job with
// "Setup is already running." (its run lock). The jobs here are tests/dlss_jobs_fake_setup.py, which takes the same lock
// the real jobs do. Checks: both jobs asked for in one frame start without blocking and without failing, they never run
// at the same time, a job that waits can be stopped, and a licence job waits like a build.
//
//   dlss_jobs_check <the repository's tools/setup folder> <python>
//
// Windows only (the jobs are); elsewhere it passes at once. Built on demand: cmake --build <build> --target dlss_jobs_check.
#include "dlss_files.hpp"
#include "dlssg_files.hpp"

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#ifdef _WIN32
#include <process.h>
#define getpid _getpid
#else
#include <unistd.h>
#endif

namespace fs = std::filesystem;
using Clock = std::chrono::steady_clock;

namespace {

int g_passed = 0, g_failed = 0;

void check(bool ok, const std::string& what) {
    if (ok) {
        g_passed++;
    } else {
        g_failed++;
        std::printf("FAIL %s\n", what.c_str());
    }
}

struct Run {
    std::string job;
    double start = 0, end = 0;
};

std::vector<Run> read_log(const fs::path& file) {
    std::vector<Run> runs;
    std::ifstream in(file);
    std::string kind, job;
    double t = 0;
    while (in >> kind >> job >> t) {
        if (kind == "start") {
            runs.push_back({job, t, 0});
        } else {
            for (Run& r : runs)
                if (r.job == job && r.end == 0) r.end = t;
        }
    }
    return runs;
}

// Reads both jobs once a frame until each has ended (or the time is up); what each returned, in order.
struct Ends {
    ui::dlss::Result a = ui::dlss::Result::None;
    ui::dlssg::Result b = ui::dlssg::Result::None;
    bool done = false;
};

Ends frames(bool wantA, bool wantB, int seconds) {
    Ends e;
    const auto until = Clock::now() + std::chrono::seconds(seconds);
    bool gotA = !wantA, gotB = !wantB;
    while (Clock::now() < until && !(gotA && gotB)) {
        if (!gotA) {
            const auto r = ui::dlss::poll();
            if (r != ui::dlss::Result::None) {
                e.a = r;
                gotA = true;
            }
        }
        if (!gotB) {
            const auto r = ui::dlssg::poll();
            if (r != ui::dlssg::Result::None) {
                e.b = r;
                gotB = true;
            }
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    e.done = gotA && gotB;
    return e;
}

double ms_since(Clock::time_point t) {
    return std::chrono::duration<double, std::milli>(Clock::now() - t).count();
}

}  // namespace

int main(int argc, char** argv) {
#ifndef _WIN32
    (void)argc;
    (void)argv;
    std::printf("dlss_jobs_check: Windows only, nothing to check here\n");
    return 0;
#else
    if (argc < 3) {
        std::printf("usage: dlss_jobs_check <tools/setup folder> <python>\n");
        return 2;
    }
    std::error_code ec;
    const fs::path root = fs::temp_directory_path(ec) / ("dlss_jobs_check_" + std::to_string(getpid()));
    const fs::path data = root / "data";
    fs::create_directories(data, ec);
    const fs::path script = fs::path(__FILE__).parent_path() / "dlss_jobs_fake_setup.py";
    _putenv_s("DES_SETUP_DATA", data.string().c_str());
    // (a shell's `command -v python` gives the name without .exe, which CreateProcess does not add)
    fs::path python = argv[2];
    if (!fs::exists(python, ec) && fs::exists(fs::path(python).concat(".exe"), ec)) python.concat(".exe");
    _putenv_s("DES_SETUP_PYTHON", python.string().c_str());
    _putenv_s("DES_SETUP_SCRIPT", script.string().c_str());
    _putenv_s("DES_JOBS_CHECK_TOOLS", argv[1]);
    _putenv_s("DES_JOBS_CHECK_SECONDS", "1.0");

    // Both builds asked for in one frame, as at the game's start.
    {
        const auto t0 = Clock::now();
        const bool a = ui::dlss::build("a");
        const bool b = ui::dlssg::build("b");
        check(a && b, "both builds are accepted (" + ui::dlss::why() + " / " + ui::dlssg::why() + ")");
        check(ms_since(t0) < 500, "the two starts blocked the caller");
        check(ui::dlss::busy() && ui::dlssg::busy(), "both report busy while one waits");
        const Ends e = frames(true, true, 30);
        check(e.done, "both ended in time");
        check(e.a == ui::dlss::Result::Built, "DLSS built (" + ui::dlss::why() + ")");
        check(e.b == ui::dlssg::Result::Built, "DLSS frame generation built (" + ui::dlssg::why() + ")");
        check(!ui::dlss::busy() && !ui::dlssg::busy(), "idle after");
        const auto runs = read_log(data / "jobs.log");
        check(runs.size() == 2, "two runs in the log");
        if (runs.size() == 2) check(runs[1].start >= runs[0].end, "the second job started after the first ended");
    }
    fs::remove(data / "jobs.log", ec);

    // The other way round, and a licence job waiting like a build.
    {
        const bool b = ui::dlssg::build("b");
        const bool a = ui::dlss::fetch_licence();
        check(a && b, "a build and a licence job are accepted");
        const Ends e = frames(true, true, 30);
        check(e.done, "both ended in time (2)");
        check(e.b == ui::dlssg::Result::Built, "frame generation built first");
        check(e.a == ui::dlss::Result::Licence, "DLSS's licence came after it (" + ui::dlss::why() + ")");
        check(fs::exists(ui::dlss::licence()), "the licence file is there");
        const auto runs = read_log(data / "jobs.log");
        check(runs.size() == 2 && runs[0].job == "dlssg" && runs[1].job == "dlss", "frame generation ran first");
        if (runs.size() == 2) check(runs[1].start >= runs[0].end, "no overlap (2)");
    }
    fs::remove(data / "jobs.log", ec);

    // A job that waits can be stopped; the one running goes on, and the slot is free after.
    {
        check(ui::dlss::build("a") && ui::dlssg::build("b"), "both accepted (3)");
        ui::dlssg::stop();
        check(!ui::dlssg::busy(), "the waiting job is gone after stop");
        const Ends e = frames(true, false, 30);
        check(e.a == ui::dlss::Result::Built, "the running job went on");
        check(read_log(data / "jobs.log").size() == 1, "the stopped job never ran");
        check(ui::dlssg::build("b"), "the slot is free again");
        const Ends f = frames(false, true, 30);
        check(f.b == ui::dlssg::Result::Built, "and the job after it runs");
    }

    fs::remove_all(root, ec);
    std::printf("dlss_jobs_check: %d passed, %d failed\n", g_passed, g_failed);
    return g_failed ? 1 : 0;
#endif
}
