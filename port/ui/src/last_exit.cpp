// Written for Demon's Souls (last_exit.hpp).
#include "last_exit.hpp"

#ifdef __ANDROID__

#include "question.hpp"
#include "report.hpp"
#include "report_ack.hpp"

#include <atomic>
#include <cstdio>
#include <filesystem>
#include <mutex>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace ui::last_exit {
namespace {

std::atomic<bool> g_started{false};
std::atomic<bool> g_pending{false};
std::mutex g_lock;
std::string g_reason;                 // the word GameActivity wrote: "low memory", "crash", ...
std::string g_url;                    // the issue page, filled in
std::filesystem::path g_zip;          // empty: the report could not be saved

// The value of "<key>: " in the text's lines.
std::string value_of(const std::string& text, const std::string& key) {
    const std::string mark = key + ": ";
    for (size_t at = 0; at < text.size();) {
        size_t end = text.find('\n', at);
        if (end == std::string::npos) end = text.size();
        if (text.compare(at, mark.size(), mark) == 0) {
            std::string v = text.substr(at + mark.size(), end - at - mark.size());
            while (!v.empty() && (v.back() == '\r' || v.back() == ' ')) v.pop_back();
            return v;
        }
        at = end + 1;
    }
    return {};
}

// The last run's log: the one of the process that ended (logs/des.<pid>.log, when another copy ran beside it), else
// the run before this one (des.prev.log: this run's own start moved it there).
std::filesystem::path last_run_log(const std::string& pid) {
    std::error_code ec;
    const auto logs = report::data_dir() / L"logs";
    if (!pid.empty()) {
        const auto by_pid = logs / report::widen("des." + pid + ".log");
        if (std::filesystem::exists(by_pid, ec)) return by_pid;
    }
    const auto prev = logs / L"des.prev.log";
    return std::filesystem::exists(prev, ec) ? prev : std::filesystem::path{};
}

void make_report() {
    const auto reports = report::data_dir() / L"reports";
    const auto info_path = reports / L"last-exit.txt";
    const auto trace_path = reports / L"last-exit-trace.bin";
    std::error_code ec;
    if (!std::filesystem::exists(info_path, ec)) return;
    const auto info_bytes = report::read_file(info_path);
    const std::string info(info_bytes.begin(), info_bytes.end());
    std::string stamp = value_of(info, "timestamp");
    if (stamp.empty() || stamp.find_first_not_of("0123456789") != std::string::npos) stamp = report::timestamp();
    const std::string reason = value_of(info, "reason");

    std::vector<report::File> files;
    const std::string system = report::redact(report::system_info());
    files.push_back({"system.txt", report::bytes(system)});
    files.push_back({"last-exit.txt", report::bytes(report::redact(info))});
    if (auto trace = report::read_file(trace_path); !trace.empty()) files.push_back({"last-exit-trace.bin", std::move(trace)});
    if (const auto log = last_run_log(value_of(info, "pid")); !log.empty())
        files.push_back({"des.log", report::bytes(report::redact_log(report::read_head_tail(log, 120, 512 << 10)))});
    const auto zip = report::write_bundle("closed-" + stamp, files);

    const std::string what = "The game closed unexpectedly" + (reason.empty() ? std::string() : " (" + reason + ")") + ".";
    std::string details = "## System\n```\n" + report::system_summary(system) + "```\n\n";
    details += zip.empty() ? "(The report file could not be saved.)\n"
                           : "Report file: `" + report::narrow(zip.filename().wstring()) +
                                 "` (in Soulbrandt/reports on your device). It has the log of the run that closed and "   // (the fixed folder name)
                                 "what Android says about why.\n";
    std::fprintf(stderr, "[report] the last run ended unexpectedly (%s): %s\n", reason.c_str(),
                 zip.empty() ? "no report saved" : report::narrow(zip.wstring()).c_str());

    // Shown once: the files go, as the report file has them, or stay under the time of the exit when it could not be
    // saved.
    const auto kept = [&](const char* stem, const char* ext, const std::filesystem::path& from) {
        std::error_code e;
        if (!std::filesystem::exists(from, e)) return;
        if (!zip.empty()) std::filesystem::remove(from, e);
        else report::replace_file(from, reports / report::widen(stem + stamp + ext));
    };
    kept("last-exit-", ".txt", info_path);
    kept("last-exit-trace-", ".bin", trace_path);

    {
        std::lock_guard<std::mutex> lock(g_lock);
        g_reason = reason;
        g_zip = zip;
        g_url = zip.empty() ? std::string() : report::issue_url("", what, details);
    }
    g_pending.store(true, std::memory_order_release);
}

}  // namespace

void start() {
    if (g_started.exchange(true) || report::data_dir().empty()) return;
    std::thread(make_report).detach();
}

bool pending() { return g_pending.load(std::memory_order_acquire); }

void discard() { g_pending.store(false); }

void show() {
    if (!pending()) return;
    std::string reason, url;
    std::filesystem::path zip;
    {
        std::lock_guard<std::mutex> lock(g_lock);
        reason = g_reason;
        url = g_url;
        zip = g_zip;
    }
    Question q;
    q.title = "The game closed unexpectedly";
    q.body = reason == "low memory" ? "Last time the phone ran out of memory and closed the game."
                                    : "Last time the game stopped on its own.";
    if (zip.empty()) {
        q.body += " The report could not be saved.";
        q.answers.push_back({"Close", nullptr});
        q.safe = 0;
    } else {
        q.body += " A report was saved in the Soulbrandt/reports folder. You can open the issue page and attach it there.";   // (the fixed folder name)
        q.answers.push_back({"Open the issue page", [url, zip] {
                                 with_zip_ack([url, zip] { report::open_issue(url, zip); });
                             }});
        q.answers.push_back({"Close", nullptr});
        q.safe = 1;
    }
    if (ask(std::move(q))) g_pending.store(false);
}

}  // namespace ui::last_exit

#else

namespace ui::last_exit {
void start() {}
bool pending() { return false; }
void show() {}
void discard() {}
}  // namespace ui::last_exit

#endif
