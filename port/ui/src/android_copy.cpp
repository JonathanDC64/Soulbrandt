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

struct Copier::State {
    std::shared_ptr<Backend> backend;  // (shared by the attempts of one Copier)
    std::filesystem::path source;
    std::atomic<bool> cancel{false};
    mutable std::mutex lock;
    Status status;
    std::vector<Candidate> phones;
};

Copier::Copier(std::unique_ptr<Backend> backend, fs::path source) : mState(std::make_shared<State>()) {
    mState->backend = std::move(backend);
    mState->source = std::move(source);
}

Copier::~Copier() {
    mState->cancel = true;
    if (mThread.joinable()) mThread.detach();  // (it may be waiting on the phone: it ends when its call returns)
}

void Copier::start() {
    if (mThread.joinable()) {  // an earlier start: stopped and let go, the new one gets a state of its own
        mState->cancel = true;
        mThread.detach();
        auto fresh = std::make_shared<State>();
        fresh->backend = mState->backend;
        fresh->source = mState->source;
        mState = std::move(fresh);
    }
    {
        std::lock_guard<std::mutex> lock(mState->lock);
        mState->status = {};
        mState->status.phase = Phase::Finding;
    }
    mState->cancel = false;
    mThread = std::thread([state = mState] { find_thread(state); });
}

void Copier::choose(size_t index) {
    std::string id;
    {
        std::lock_guard<std::mutex> lock(mState->lock);
        if (mState->status.phase != Phase::Choosing || index >= mState->phones.size()) return;
        id = mState->phones[index].id;
        mState->status.phase = Phase::Copying;
        mState->status.phone = mState->phones[index].name;
    }
    if (mThread.joinable()) mThread.detach();  // (the find thread has set Choosing and is returning)
    mThread = std::thread([state = mState, id] { copy_thread(state, id); });
}

void Copier::cancel() {
    mState->cancel = true;
}

Copier::Status Copier::status() const {
    std::lock_guard<std::mutex> lock(mState->lock);
    return mState->status;
}

void Copier::find_thread(std::shared_ptr<State> state) {
    [[maybe_unused]] ThreadScope com;
    Found found;
    if (state->backend) found = state->backend->find();
    else found.problem = Problem::NoFolderView;
    std::string id;
    {
        std::lock_guard<std::mutex> lock(state->lock);
        if (state->cancel) {
            state->status.phase = Phase::Stopped;
            state->status.result.problem = Problem::Cancelled;
            return;
        }
        if (found.problem != Problem::None || found.phones.empty()) {
            state->status.phase = Phase::Stopped;
            state->status.result.problem = found.problem != Problem::None ? found.problem : Problem::NoPhone;
            return;
        }
        state->phones = found.phones;
        if (state->phones.size() > 1) {
            state->status.phase = Phase::Choosing;
            for (const Candidate& c : state->phones) state->status.phones.push_back(c.name);
            return;
        }
        state->status.phase = Phase::Copying;
        state->status.phone = state->phones[0].name;
        id = state->phones[0].id;
    }
    copy_thread(state, id);
}

void Copier::copy_thread(std::shared_ptr<State> state, std::string id) {
    [[maybe_unused]] ThreadScope com;
    auto stop = [&](Result r) {
        std::lock_guard<std::mutex> lock(state->lock);
        state->status.phase = r.problem == Problem::None ? Phase::Done : Phase::Stopped;
        state->status.result = std::move(r);
    };
    std::vector<SrcFile> source;
    if (!scan_source(state->source, source) || source.empty()) return stop({Problem::NoSource});
    std::unique_ptr<Target> phone = state->backend->open(id);  // (may wait on the phone)
    if (state->cancel) return stop({Problem::Cancelled});
    if (!phone) return stop({Problem::NoStorage});
    const std::string folder = path_utf8(state->source.filename());
    Result r = run(*phone, source, folder,
                   [&state](const Progress& p) {
                       std::lock_guard<std::mutex> lock(state->lock);
                       state->status.progress = p;
                       state->status.answered = true;  // (the first report comes after the phone's first answers)
                   },
                   state->cancel);
    phone.reset();
    stop(std::move(r));
}

}  // namespace ui::android_copy
