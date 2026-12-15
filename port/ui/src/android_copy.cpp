// Written for Demon's Souls (android_copy.hpp): the plan, the copy and the thread. The backends are in
// android_copy_wpd.cpp and android_copy_desktop.cpp.
#include "android_copy.hpp"

#include "path_utf8.hpp"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <map>
#include <set>
#include <system_error>
#include <utility>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <objbase.h>
#endif

namespace ui::android_copy {

namespace fs = std::filesystem;

namespace {

constexpr char kStamp[] = "des_game.stamp";

// "game-3.pack" at the folder's top: 3; else 0.
int pack_number(const std::string& name) {
    if (name.size() < 11 || name.compare(0, 5, "game-") != 0 || name.compare(name.size() - 5, 5, ".pack") != 0)
        return 0;
    const std::string digits = name.substr(5, name.size() - 10);
    if (digits.empty() || digits.size() > 6) return 0;
    for (char c : digits)
        if (c < '0' || c > '9') return 0;
    return std::atoi(digits.c_str());
}

bool top_level(const std::string& rel) {
    return rel.find('/') == std::string::npos;
}

bool read_src_head(const fs::path& path, Head& head) {
    std::ifstream in(path, std::ios::binary);
    if (!in) return false;
    in.read(reinterpret_cast<char*>(head.data()), std::streamsize(head.size()));
    return size_t(in.gcount()) == head.size();
}

std::string join(const std::string& folder, const std::string& rel) {
    return folder + "/" + rel;
}

std::string size_text(uint64_t bytes) {
    char buf[32];
    if (bytes >= (1ull << 30)) std::snprintf(buf, sizeof buf, "%.1f GB", double(bytes) / double(1ull << 30));
    else std::snprintf(buf, sizeof buf, "%llu MB", (unsigned long long)((bytes + (1u << 20) - 1) >> 20));
    return buf;
}

// COM on the thread that talks to the phone (Windows Portable Devices); nothing elsewhere.
struct ThreadScope {
#ifdef _WIN32
    bool on = SUCCEEDED(CoInitializeEx(nullptr, COINIT_MULTITHREADED));
    ~ThreadScope() {
        if (on) CoUninitialize();
    }
#endif
};

}  // namespace

std::string problem_text(const Result& r) {
    switch (r.problem) {
        case Problem::None: return "";
        case Problem::NoPhone:
            return "No phone found. Plug it in with a USB cable, unlock it, and pick File transfer on the phone.";
        case Problem::NoStorage:
            return "The phone shows no files. Unlock it and allow access to its files. If that does not help, unplug it "
                   "and plug it in again.";
        case Problem::NoFolderView:
            return "This computer cannot copy to the phone for you. Close this window and copy the folder by hand, "
                   "with the steps on the previous page.";
        case Problem::NoSpace:
            return "The phone needs about " + size_text(r.need) + " free for this, and has " + size_text(r.have) +
                   ". Free some space on it, then try again.";
        case Problem::Failed:
            return "The copy stopped. Unlock the phone, unplug it and plug it in again, then try again.";
        case Problem::NoSource:
            return "The folder for your phone is not made yet. Prepare for Android first.";
        case Problem::Cancelled: return "The copy was stopped.";
    }
    return "";
}

bool scan_source(const fs::path& folder, std::vector<SrcFile>& out) {
    std::error_code ec;
    if (!fs::is_directory(folder, ec)) return false;
    for (fs::recursive_directory_iterator it(folder, fs::directory_options::skip_permission_denied, ec), end;
         !ec && it != end; it.increment(ec)) {
        std::error_code e2;
        if (!it->is_regular_file(e2)) continue;
        SrcFile f;
        f.path = it->path();
        f.rel = path_generic_utf8(fs::relative(it->path(), folder, e2));
        f.size = uint64_t(it->file_size(e2));
        if (e2) return false;
        out.push_back(std::move(f));
    }
    if (ec) return false;
    std::sort(out.begin(), out.end(), [](const SrcFile& a, const SrcFile& b) { return a.rel < b.rel; });
    return true;
}

Plan make_plan(const std::vector<SrcFile>& source, Target& phone, const std::string& folder) {
    Plan plan;
    std::vector<Entry> top;
    plan.target_has_folder = phone.list(folder, top);
    auto on_phone = [&](const std::string& name) -> const Entry* {
        for (const Entry& e : top)
            if (e.name == name) return &e;
        return nullptr;
    };

    std::vector<const SrcFile*> packs;
    const SrcFile* stamp = nullptr;
    int lastPart = 0;
    for (const SrcFile& f : source) {
        if (top_level(f.rel) && f.rel == kStamp) stamp = &f;
        else if (top_level(f.rel) && pack_number(f.rel) > 0) {
            packs.push_back(&f);
            lastPart = std::max(lastPart, pack_number(f.rel));
        }
    }
    std::sort(packs.begin(), packs.end(),
              [](const SrcFile* a, const SrcFile* b) { return pack_number(a->rel) < pack_number(b->rel); });

    if (const Entry* e = on_phone(kStamp); e && !e->folder) {
        plan.steps.push_back({Step::Kind::DeleteStamp, kStamp, {}, e->size});
        plan.freed += e->size;
    }
    if (lastPart > 0)  // (a PC with no pack leaves the phone's alone)
        for (const Entry& e : top)
            if (!e.folder && pack_number(e.name) > lastPart) {
                plan.steps.push_back({Step::Kind::DeleteStale, e.name, {}, e.size});
                plan.freed += e.size;
            }

    auto copy = [&](const SrcFile& f, Step::Kind kind) {
        plan.steps.push_back({kind, f.rel, f.path, f.size});
        plan.bytes += f.size;
        plan.files++;
        if (top_level(f.rel))
            if (const Entry* e = on_phone(f.rel); e && !e->folder) plan.freed += e->size;
    };
    for (const SrcFile& f : source) {
        if (&f == stamp) continue;
        if (top_level(f.rel) && pack_number(f.rel) > 0) continue;
        copy(f, Step::Kind::Copy);
    }
    for (const SrcFile* p : packs) {
        const Entry* e = on_phone(p->rel);
        bool same = false;
        if (e && !e->folder && e->size == p->size) {
            Head mine{}, theirs{};
            same = read_src_head(p->path, mine) && phone.read_head(join(folder, p->rel), theirs) && mine == theirs;
        }
        if (same) plan.steps.push_back({Step::Kind::Skip, p->rel, p->path, p->size});
        else copy(*p, Step::Kind::Copy);
    }
    if (stamp) copy(*stamp, Step::Kind::CopyStamp);
    return plan;
}

Result run(Target& phone, const std::vector<SrcFile>& source, const std::string& folder, const ProgressFn& progress,
           const std::atomic<bool>& cancel) {
    Result result;
    auto fail = [&](Problem p, const std::string& at = "") {
        result.problem = p;
        result.stopped_at = at;
        return result;
    };
    if (source.empty()) return fail(Problem::NoSource);
    const Plan plan = make_plan(source, phone, folder);
    const uint64_t free = phone.free_bytes();
    if (free != kUnknown && plan.bytes > free + plan.freed) {
        result.need = plan.bytes;
        result.have = free;
        return fail(Problem::NoSpace);
    }

    Progress prog;
    prog.total = plan.bytes;
    prog.files_total = plan.files;
    auto report = [&] {
        if (progress) progress(prog);
    };
    report();

    std::set<std::string> known;                          // folders on the phone, listed or made
    std::map<std::string, std::set<std::string>> names;   // each one's files there
    auto ensure = [&](const std::string& dir) {           // dir: `folder` or below it
        std::string path;
        size_t from = 0;
        while (from <= dir.size()) {
            size_t slash = dir.find('/', from);
            if (slash == std::string::npos) slash = dir.size();
            path = dir.substr(0, slash);
            from = slash + 1;
            if (known.count(path)) continue;
            std::vector<Entry> entries;
            if (phone.list(path, entries)) {
                for (const Entry& e : entries) names[path].insert(e.name);
            } else if (!phone.make_folder(path)) {
                return false;
            }
            known.insert(path);
        }
        return true;
    };

    for (const Step& step : plan.steps) {
        if (cancel.load()) return fail(Problem::Cancelled);
        const std::string path = join(folder, step.rel);
        switch (step.kind) {
            case Step::Kind::Skip: break;
            case Step::Kind::DeleteStamp:
            case Step::Kind::DeleteStale:
                if (!phone.remove_file(path)) return fail(Problem::Failed, step.rel);
                break;
            case Step::Kind::Copy:
            case Step::Kind::CopyStamp: {
                const size_t slash = step.rel.rfind('/');
                const std::string dir = slash == std::string::npos ? folder : join(folder, step.rel.substr(0, slash));
                if (!ensure(dir)) return fail(Problem::Failed, step.rel);
                const std::string leaf = slash == std::string::npos ? step.rel : step.rel.substr(slash + 1);
                if (names[dir].count(leaf) && !phone.remove_file(path)) return fail(Problem::Failed, step.rel);
                names[dir].erase(leaf);
                prog.current = step.rel;
                report();
                const bool ok = phone.put(path, step.src, step.size, [&](uint64_t n) {
                    prog.done += n;
                    report();
                    return !cancel.load();
                });
                if (!ok) {
                    phone.remove_file(path);  // (what was written of it; false when there is none)
                    return fail(cancel.load() ? Problem::Cancelled : Problem::Failed, step.rel);
                }
                names[dir].insert(leaf);
                prog.files_done++;
                report();
                break;
            }
        }
    }
    return result;
}

Copier::Copier(std::unique_ptr<Backend> backend, fs::path source)
    : mBackend(std::move(backend)), mSource(std::move(source)) {}

Copier::~Copier() {
    mCancel = true;
    join();
}

void Copier::join() {
    if (mThread.joinable()) mThread.join();
}

void Copier::start() {
    join();
    {
        std::lock_guard<std::mutex> lock(mLock);
        mStatus = {};
        mStatus.phase = Phase::Finding;
    }
    mCancel = false;
    mThread = std::thread([this] { find_thread(); });
}

void Copier::choose(size_t index) {
    std::string id;
    {
        std::lock_guard<std::mutex> lock(mLock);
        if (mStatus.phase != Phase::Choosing || index >= mPhones.size()) return;
        id = mPhones[index].id;
        mStatus.phase = Phase::Copying;
    }
    join();
    mThread = std::thread([this, id] { copy_thread(id); });
}

void Copier::cancel() {
    mCancel = true;
}

Copier::Status Copier::status() const {
    std::lock_guard<std::mutex> lock(mLock);
    return mStatus;
}

void Copier::find_thread() {
    [[maybe_unused]] ThreadScope com;
    Found found;
    if (mBackend) found = mBackend->find();
    else found.problem = Problem::NoFolderView;
    std::string id;
    {
        std::lock_guard<std::mutex> lock(mLock);
        if (mCancel) {
            mStatus.phase = Phase::Stopped;
            mStatus.result.problem = Problem::Cancelled;
            return;
        }
        if (found.problem != Problem::None || found.phones.empty()) {
            mStatus.phase = Phase::Stopped;
            mStatus.result.problem = found.problem != Problem::None ? found.problem : Problem::NoPhone;
            return;
        }
        mPhones = found.phones;
        if (mPhones.size() > 1) {
            mStatus.phase = Phase::Choosing;
            for (const Candidate& c : mPhones) mStatus.phones.push_back(c.name);
            return;
        }
        mStatus.phase = Phase::Copying;
        id = mPhones[0].id;
    }
    copy_thread(id);
}

void Copier::copy_thread(std::string id) {
    [[maybe_unused]] ThreadScope com;
    auto stop = [&](Result r) {
        std::lock_guard<std::mutex> lock(mLock);
        mStatus.phase = r.problem == Problem::None ? Phase::Done : Phase::Stopped;
        mStatus.result = std::move(r);
    };
    std::vector<SrcFile> source;
    if (!scan_source(mSource, source) || source.empty()) return stop({Problem::NoSource});
    std::unique_ptr<Target> phone = mBackend->open(id);
    if (!phone) return stop({Problem::NoStorage});
    const std::string folder = path_utf8(mSource.filename());
    Result r = run(*phone, source, folder,
                   [this](const Progress& p) {
                       std::lock_guard<std::mutex> lock(mLock);
                       mStatus.progress = p;
                   },
                   mCancel);
    phone.reset();
    stop(std::move(r));
}

}  // namespace ui::android_copy
