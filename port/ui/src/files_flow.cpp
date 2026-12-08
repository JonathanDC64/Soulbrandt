// Written for Demon's Souls (files_flow.hpp).
#include "files_flow.hpp"

#include "dlss_files.hpp"
#include "dlssg_files.hpp"
#include "ffx_files.hpp"
#include "nvidia_licence.hpp"
#include "settings.hpp"

#include <algorithm>
#include <cctype>
#include <cstdio>

namespace ui::files {
namespace {

constexpr int kDlssMb = 72;       // NVIDIA's files, as the Upscaler row's help says (dlss.json's Windows sizes)
constexpr int kDlssFgMb = 9;      // (dlssg.json's)
constexpr int kFetched = 900;     // of the job's 1000: the downloads (dlss.py and dlssg.py SDK_PART); the build is the rest

std::string mb_of(unsigned long long bytes) {
    return std::to_string((bytes + 500000) / 1000000);
}

Progress nvidia_progress(int permille, int totalMb) {
    Progress p;
    p.building = permille >= kFetched;
    p.fraction = std::clamp(permille / 1000.f, 0.f, 1.f);
    const int mb = std::min(totalMb, permille * totalMb / kFetched);
    p.megabytes = std::to_string(mb) + " of " + std::to_string(totalMb) + " MB";
    p.step = p.building ? "Building a small part on this PC" : "Downloading NVIDIA's files";
    return p;
}

bool has(const std::string& lower, const char* word) {
    return lower.find(word) != std::string::npos;
}

}  // namespace

const char* engine_name(Kind kind) {
    return kind == Kind::Dlss ? "DLSS" : kind == Kind::Fsr ? "FSR 3.1" : "DLSS Frame Generation";
}

const char* window_title(Kind kind) {
    return kind == Kind::Dlss  ? "Getting DLSS ready"
           : kind == Kind::Fsr ? "Getting FSR ready"
                               : "Getting DLSS Frame Generation ready";
}

const char* window_body(Kind kind) {
    return kind == Kind::Fsr ? "Downloading AMD's files. They are checked before they are used."
                             : "Downloading NVIDIA's files and building a small part on this PC. They are checked before "
                               "they are used.";
}

bool nvidia(Kind kind) {
    return kind != Kind::Fsr;
}

bool present(Kind kind) {
    switch (kind) {
    case Kind::Dlss: return dlss::present();
    case Kind::DlssFg: return dlssg::present();
    case Kind::DlssFgVk: return dlss::fg_present();
    case Kind::Fsr: break;
    }
    return ffx::frame_generation_present();
}

bool busy(Kind kind) {
    switch (kind) {
    case Kind::Dlss:
    case Kind::DlssFgVk: return dlss::busy();
    case Kind::DlssFg: return dlssg::busy();
    case Kind::Fsr: break;
    }
    return ffx::state() == ffx::State::Running;
}

bool start(Kind kind, std::string& why) {
    if (kind == Kind::Fsr) {
        ffx::start();
        if (ffx::state() != ffx::State::Failed) return true;
        why = ffx::why();
        return false;
    }
    if (busy(kind)) {  // (a job for these files runs already, a check at the game's start, say: it brings them)
        why.clear();
        return true;
    }
    const nvidia::Pins* pins = nullptr;
    if (std::string problem; !(pins = nvidia::pins(problem))) {
        why = problem;
        return false;
    }
    const bool own = kind != Kind::DlssFg;   // (DLSS's job: the Upscaler's, and the Vulkan renderer's frame generation)
    const bool ok = own ? dlss::build(pins->dlssSum) : dlssg::build(pins->dlssgSum);
    if (!ok) why = own ? dlss::why() : dlssg::why();
    return ok;
}

void stop(Kind kind) {
    if (kind == Kind::Dlss || kind == Kind::DlssFgVk) dlss::stop();
    else if (kind == Kind::DlssFg) dlssg::stop();
    else ffx::stop();
}

Progress progress(Kind kind) {
    if (kind == Kind::Dlss || kind == Kind::DlssFgVk) return nvidia_progress(dlss::permille(), kDlssMb);
    if (kind == Kind::DlssFg) return nvidia_progress(dlssg::permille(), kDlssFgMb);
    Progress p;
    const unsigned long long total = ffx::total(), done = ffx::progress();
    p.fraction = total ? std::clamp(float(double(done) / double(total)), 0.f, 1.f) : 0.f;
    p.megabytes = mb_of(done) + " of " + mb_of(total) + " MB";
    p.step = "Downloading AMD's files";
    return p;
}

std::string row_progress(Kind kind) {
    const Progress p = progress(kind);
    return p.building ? "building a small part on this PC" : p.megabytes;
}

// The job's own words (which are only for the log) sorted by what they say, in this order: a file that failed its check,
// the disk or the folder, the part built here, then the network.
std::string plain_failure(const std::string& raw) {
    std::string s = raw;
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return char(std::tolower(c)); });
    if (has(s, "sha-256") || has(s, "did not match") || has(s, "does not match") || has(s, "its check") ||
        has(s, "larger than the manifest"))
        return "A downloaded file failed its check, so it was not used. Try again.";
    if (has(s, "could not be saved") || has(s, "could not be made") || has(s, ".part file") || has(s, "no space") ||
        has(s, "disk") || has(s, "permission") || has(s, "access is denied") || has(s, "read-only"))
        return "The files could not be saved. The disk may be full, or the folder cannot be written to.";
    if (has(s, "bridge") || has(s, "linker") || has(s, "failed (exit"))
        return "The small part built on this PC failed. The log has the details.";
    if (has(s, "no answer") || has(s, "http ") || has(s, "download") || has(s, "curl") || has(s, "certificate") ||
        has(s, "connect") || has(s, "timed out") || has(s, "resolve") || has(s, "range other") || has(s, "network"))
        return "The server could not be reached. Check your internet connection, then try again.";
    return "Something went wrong. Try again later. The log has the details.";
}

void Pick::begin(const std::string& key, const std::string& before) {
    if (mState != State::Running) {
        mRestore.clear();
        mFailure.clear();
        mState = State::Running;
    }
    const std::string now = settings::get(key);
    const auto known = std::find_if(mRestore.begin(), mRestore.end(), [&](const Restore& r) { return r.key == key; });
    if (known == mRestore.end()) {
        mRestore.push_back({key, before, now});
    } else if (known->mine != now) {  // (the player chose something else since, and picks again: that is the new "before")
        known->before = before;
        known->mine = now;
    }
    mWanted = !mUp;
}

void Pick::done() {
    if (mState == State::Running) mState = State::Done;
}

void Pick::failed(std::string sentence) {
    if (mState != State::Running) return;
    mState = State::Failed;
    mFailure = std::move(sentence);
}

void Pick::reset() {
    mState = State::Idle;
    mRestore.clear();
    mFailure.clear();
    mWanted = false;
}

View Pick::view() const {
    View v;
    v.progress = progress(mKind);
    if (mState == State::Done) {
        v.state = View::State::Done;
        v.progress.fraction = 1.f;
    } else if (mState == State::Failed) {
        v.state = View::State::Failed;
        v.failure = mFailure;
    }
    return v;
}

void Pick::hide() {
    mWanted = false;
}

bool Pick::cancel() {
    mWanted = false;
    if (mState != State::Running) return false;
    std::fprintf(stderr, "[ui] %s: the download was cancelled\n", engine_name(mKind));
    stop(mKind);
    for (const Restore& r : mRestore)
        if (settings::get(r.key) == r.mine) settings::set(r.key, r.before);
    mRestore.clear();
    mState = State::Idle;
    return true;
}

Pick& pick(Kind kind) {
    static Pick sDlss(Kind::Dlss), sDlssFg(Kind::DlssFg), sFsr(Kind::Fsr), sDlssFgVk(Kind::DlssFgVk);
    return kind == Kind::Dlss ? sDlss : kind == Kind::DlssFg ? sDlssFg : kind == Kind::DlssFgVk ? sDlssFgVk : sFsr;
}

bool& setup_page_up() {
    static bool up = false;
    return up;
}

End poll_end(Kind kind, std::string& failure) {
    if (kind == Kind::Fsr) {
        static bool consumed = false;
        const ffx::State state = ffx::state();
        if (state == ffx::State::Running || state == ffx::State::Idle) {
            consumed = false;
            return End::None;
        }
        if (consumed) return End::None;
        consumed = true;
        if (state == ffx::State::Done) return End::Done;
        failure = plain_failure(ffx::why());
        std::fprintf(stderr, "[ui] FSR 3.1: AMD's files could not be downloaded (%s)\n", ffx::why().c_str());
        return End::Failed;
    }
    if (kind == Kind::Dlss || kind == Kind::DlssFgVk) {   // (one job: setup's page lists only Dlss for it)
        const dlss::Result r = dlss::poll();
        if (r == dlss::Result::Built) return End::Done;
        if (r != dlss::Result::Failed) return End::None;
        failure = plain_failure(dlss::why());
        return End::Failed;
    }
    const dlssg::Result r = dlssg::poll();
    if (r == dlssg::Result::Built) return End::Done;
    if (r != dlssg::Result::Failed) return End::None;
    failure = plain_failure(dlssg::why());
    return End::Failed;
}

}  // namespace ui::files
