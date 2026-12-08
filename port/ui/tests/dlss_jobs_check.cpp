// dlss_files.cpp and dlssg_files.cpp on their own: the two setup jobs the game starts together at its start with DLSS as
// the Upscaler and as frame generation (settings_hooks.cpp) take turns on setup's engine, which refuses a second job with
// "Setup is already running." (its run lock). The jobs here are tests/dlss_jobs_fake_setup.py, which takes the same lock
// the real jobs do. Checks: both jobs asked for in one frame start without blocking and without failing, they never run
// at the same time, and a job that waits can be stopped. Also here, because they need the same stand-ins: NVIDIA's
// licence receipts (one acceptance covers DLSS and its frame generation, a moved pin asks again), the pin tables'
// reader, the download window's pick (Hide keeps the job running, Cancel stops it and puts the choice back) and the
// plain failure sentences.
//
//   dlss_jobs_check <the repository's tools/setup folder> <python>
//
// Windows only (the jobs are); elsewhere it passes at once. Built on demand: cmake --build <build> --target dlss_jobs_check.
#include "dlss_files.hpp"
#include "dlssg_files.hpp"
#include "files_flow.hpp"
#include "nvidia_licence.hpp"
#include "settings.hpp"

#include "dlss_jobs_check_stubs.hpp"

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

// NVIDIA's licences (nvidia_licence.hpp): read from the real pin tables.
void check_licences(const fs::path& tables) {
    auto& values = ui::settings::stub_settings();
    values.clear();
    ui::nvidia::Pins pins;
    std::string why;
    check(ui::nvidia::read_pins(tables, pins, why), "the pin tables are read (" + why + ")");
    check(pins.dlssSum.size() == 64 && pins.dlssgSum.size() == 64, "both pinned sums are SHA-256s");
    check(pins.dlssSum != pins.dlssgSum, "the two sums differ");
    check(pins.licences.size() >= 2, "each licence is listed by name");
    bool linked = !pins.licences.empty();
    for (const auto& l : pins.licences) linked = linked && !l.name.empty() && l.url.rfind("https://", 0) == 0;
    check(linked, "each licence has a name and an https link");

    std::string missing;
    check(!ui::nvidia::read_pins(tables / "nowhere", pins, missing) && !missing.empty(), "missing tables give a reason");

    ui::nvidia::read_pins(tables, pins, why);
    check(!ui::nvidia::accepted(pins, false) && !ui::nvidia::accepted(pins, true), "nothing is accepted at first");
    ui::nvidia::accept(pins);
    check(ui::nvidia::accepted(pins, false) && ui::nvidia::accepted(pins, true),
          "one acceptance covers DLSS and its frame generation");
    check(values["dlss_licence"] == pins.dlssSum && values["dlssg_licence"] == pins.dlssgSum,
          "the receipts are the pinned sums");

    ui::nvidia::Pins moved = pins;
    moved.dlssgSum = std::string(64, 'a');
    check(!ui::nvidia::accepted(moved, true), "a moved pin asks again (frame generation)");
    check(ui::nvidia::accepted(moved, false), "and the one that did not move does not");
    moved = pins;
    moved.dlssSum = std::string(64, 'b');
    check(!ui::nvidia::accepted(moved, false) && ui::nvidia::accepted(moved, true), "a moved pin asks again (DLSS)");
    values.clear();
}

// The pick the download window is for (files_flow.hpp), on a running job.
void check_pick(const fs::path& data) {
    namespace files = ui::files;
    auto& values = ui::settings::stub_settings();
    std::error_code ec;
    fs::remove(data / "jobs.log", ec);

    // Hide: the window closes, the job goes on, its end still arrives.
    values["RSX_AA"] = "5";
    files::Pick& pick = files::pick(files::Kind::Dlss);
    check(ui::dlss::build("a"), "a build for the pick starts");
    pick.begin("RSX_AA", "0");
    check(pick.running(), "the pick is running");
    check(pick.window_wanted(), "the window is asked for");
    pick.window_opened();
    check(!pick.window_wanted() && pick.window_up(), "the window is up");
    pick.hide();
    pick.window_closed();
    check(!pick.window_wanted(), "a hidden window is not asked for again");
    check(files::busy(files::Kind::Dlss), "Hide keeps the job running");
    check(pick.running() && values["RSX_AA"] == "5", "Hide keeps the pick and the setting");
    const Ends e = frames(true, false, 30);
    check(e.a == ui::dlss::Result::Built, "the hidden job ended well");
    pick.done();
    check(pick.view().state == files::View::State::Done && !pick.running(), "the window's view says done");
    pick.reset();

    // Cancel: the job stops and the choice goes back (each setting the pick changed).
    values["RSX_AA"] = "5";
    values["RSX_FG"] = "2";
    check(ui::dlss::build("a"), "a build to cancel starts");
    pick.begin("RSX_AA", "0");
    pick.begin("RSX_FG", "1");
    pick.begin("RSX_FG", "2");  // (a second pick of the same setting keeps the first "before")
    check(pick.cancel(), "Cancel finds the job");
    // (the job ends at the next frame's poll, with nothing to report)
    ui::dlss::Result last = ui::dlss::Result::None;
    for (const auto until = Clock::now() + std::chrono::seconds(10); files::busy(files::Kind::Dlss) && Clock::now() < until;) {
        last = ui::dlss::poll();
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    check(!files::busy(files::Kind::Dlss) && last != ui::dlss::Result::Built, "Cancel stops the job");
    check(values["RSX_AA"] == "0" && values["RSX_FG"] == "1", "Cancel puts the previous choices back");
    check(!pick.running() && !pick.window_wanted(), "and the pick is over");
    check(!pick.cancel(), "a second Cancel finds nothing");

    // Cancel leaves a value the player chose since: Upscaler Off -> FSR, Hide, the player picks TAA, then frame
    // generation -> FSR reopens the window and Cancel. TAA stays; the frame generation pick goes back.
    {
        files::Pick& fsr = files::pick(files::Kind::Fsr);
        values["RSX_AA"] = "4";
        fsr.begin("RSX_AA", "0");
        fsr.hide();
        values["RSX_AA"] = "3";  // (the player's own choice)
        values["RSX_FG"] = "1";
        fsr.begin("RSX_FG", "0");
        check(ui::files::pick(files::Kind::Fsr).running(), "the FSR pick runs");
        // (a pick of the same setting again, after the player's change: the choice before it is the new one to go back to)
        values["RSX_AA"] = "4";
        fsr.begin("RSX_AA", "3");
        // Another pick's Cancel does not touch this one.
        check(!files::pick(files::Kind::Dlss).cancel() && fsr.running(), "cancelling DLSS's pick leaves FSR's running");
        values["RSX_AA"] = "3";  // (the player chose again)
        fsr.cancel();            // (no job runs for it here: the restore needs a running pick, which it is)
        check(values["RSX_AA"] == "3", "Cancel leaves the Upscaler the player chose since");
        check(values["RSX_FG"] == "0", "Cancel puts frame generation back");
        fsr.reset();
        values.clear();
    }

    // A start for files whose job runs already is not a failure: the job brings them.
    {
        check(ui::dlss::build("a"), "a build starts (3)");
        std::string why = "old";
        check(files::start(files::Kind::Dlss, why) && why.empty(), "a start while its job runs is not refused");
        const Ends e = frames(true, false, 30);
        check(e.a == ui::dlss::Result::Built, "and the job it joined ends well");
    }

    // The Vulkan renderer's DLSS frame generation is DLSS's own job (its files come with DLSS's): it joins that job, and
    // Cancel for it stops that job.
    {
        check(files::nvidia(files::Kind::DlssFgVk), "DLSS frame generation on Vulkan is not NVIDIA's files");
        check(std::string(files::engine_name(files::Kind::DlssFgVk)) == files::engine_name(files::Kind::DlssFg),
              "DLSS frame generation has two names");
        check(!files::busy(files::Kind::DlssFgVk), "DLSS frame generation on Vulkan is busy with no job");
        check(ui::dlss::build("a"), "a build starts (4)");
        check(files::busy(files::Kind::DlssFgVk), "DLSS's job is not DLSS frame generation's on Vulkan");
        std::string why = "old";
        check(files::start(files::Kind::DlssFgVk, why) && why.empty(), "frame generation on Vulkan did not join DLSS's job");
        files::stop(files::Kind::DlssFgVk);
        ui::dlss::Result last = ui::dlss::Result::None;   // (it ends at the next poll)
        for (const auto until = Clock::now() + std::chrono::seconds(10); files::busy(files::Kind::Dlss) && Clock::now() < until;) {
            last = ui::dlss::poll();
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
        }
        check(!files::busy(files::Kind::Dlss) && last != ui::dlss::Result::Built,
              "stopping frame generation on Vulkan left DLSS's job running");
    }

    // A failed job: the sentence is the pick's, and the setting is the caller's to put back.
    ui::files::Pick& dlssg = files::pick(files::Kind::DlssFg);
    dlssg.begin("RSX_FG", "0");
    dlssg.failed("The server could not be reached. Check your internet connection, then try again.");
    check(dlssg.view().state == files::View::State::Failed && !dlssg.view().failure.empty(), "a failure keeps its sentence");
    dlssg.reset();
    check(dlssg.view().state == files::View::State::Running && dlssg.view().failure.empty(), "reset forgets it");
    values.clear();
}

// The few sentences a player reads for what went wrong; the raw words never reach them.
void check_sentences() {
    const std::vector<std::string> raws = {
        "SHA-256 of the file did not match the pinned one",
        "a file could not be saved (disk full)",
        "bridge: linker failed (exit 1120)",
        "download of dlss_sdk.zip: no answer",
        "something nobody expected",
    };
    std::vector<std::string> said;
    for (const auto& raw : raws) {
        const std::string s = ui::files::plain_failure(raw);
        check(!s.empty() && s.find(raw) == std::string::npos, "a plain sentence for: " + raw);
        said.push_back(s);
    }
    bool distinct = true;
    for (size_t i = 0; i < said.size(); i++)
        for (size_t j = i + 1; j < said.size(); j++) distinct = distinct && said[i] != said[j];
    check(distinct, "each kind of failure has its own sentence");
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

    // The other way round.
    {
        const bool b = ui::dlssg::build("b");
        const bool a = ui::dlss::build("a");
        check(a && b, "two builds are accepted (2)");
        const Ends e = frames(true, true, 30);
        check(e.done, "both ended in time (2)");
        check(e.b == ui::dlssg::Result::Built, "frame generation built first");
        check(e.a == ui::dlss::Result::Built, "DLSS built after it (" + ui::dlss::why() + ")");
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

    fs::remove(data / "jobs.log", ec);

    check_licences(fs::path(argv[1]) / "des_setup");
    check_pick(data);
    check_sentences();

    fs::remove_all(root, ec);
    std::printf("dlss_jobs_check: %d passed, %d failed\n", g_passed, g_failed);
    return g_failed ? 1 : 0;
#endif
}
