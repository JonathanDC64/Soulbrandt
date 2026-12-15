// android_copy.cpp and android_copy_desktop.cpp on their own: the plan and the copy of the "Copy to my phone" button
// (docs/203 section 12) against a phone made of memory (the order: the old stamp first, the new stamp last; a part of
// the game pack skipped when the phone's has the same size and first 64 bytes; stale parts deleted; nothing else on the
// phone touched; free space; a stop deleting the half-written file; a file copied again deleted first), and the Linux
// desktop's mounts against a made-up folder posing as the gvfs folder. The same on every platform; the connection to a
// real phone is not tested here. Each case runs in made-up folders under the system's temporary folder, removed at the
// end. Prints one line a case and "android_copy_check: N passed, M failed"; exit 1 on a failure. Built on demand:
//   cmake --build <build> --target android_copy_check, then android_copy_check
#include "android_copy.hpp"

#include "path_utf8.hpp"

#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <fstream>
#include <map>
#include <memory>
#include <mutex>
#include <set>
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
using namespace ui::android_copy;

namespace {

int gPassed = 0, gFailed = 0;

void check(bool ok, const char* what) {
    std::printf("%s: %s\n", ok ? "ok  " : "FAIL", what);
    (ok ? gPassed : gFailed)++;
}

const char kFolder[] = "Soulbrandt-Android";  // (the fixed folder name)

std::string bytes_of(char fill, size_t n) {
    return std::string(n, fill);
}

// A pack part's start: 64 bytes whose last one tells the pack's stamp.
std::string part(char part, char stamp, size_t size) {
    std::string s(size, 'd');
    for (size_t i = 0; i < kHeadBytes; ++i) s[i] = 'H';
    s[12] = part;
    s[40] = stamp;
    return s;
}

void write(const fs::path& p, const std::string& data) {
    fs::create_directories(p.parent_path());
    std::ofstream(p, std::ios::binary) << data;
}

// The phone in memory: paths are the Target's, and every change is logged.
class FakePhone : public Target {
public:
    std::map<std::string, std::string> files;
    std::set<std::string> folders{""};
    std::vector<std::string> log;
    uint64_t free = kUnknown;
    int stopAfterBytes = -1;  // a put fails (as a pulled cable) after this many bytes
    std::function<void()> onStep;
    int headReads = 0;

    uint64_t free_bytes() override { return free; }
    bool list(const std::string& dir, std::vector<Entry>& out) override {
        out.clear();
        if (!folders.count(dir)) return false;
        const std::string prefix = dir.empty() ? "" : dir + "/";
        for (const auto& [path, data] : files)
            if (path.rfind(prefix, 0) == 0 && path.find('/', prefix.size()) == std::string::npos)
                out.push_back({path.substr(prefix.size()), data.size(), false});
        for (const std::string& f : folders)
            if (!f.empty() && f.rfind(prefix, 0) == 0 && f.size() > prefix.size() &&
                f.find('/', prefix.size()) == std::string::npos)
                out.push_back({f.substr(prefix.size()), 0, true});
        return true;
    }
    bool make_folder(const std::string& dir) override {
        log.push_back("mkdir " + dir);
        folders.insert(dir);
        return true;
    }
    bool remove_file(const std::string& path) override {
        log.push_back("remove " + path);
        return files.erase(path) > 0;
    }
    bool put(const std::string& path, const fs::path& src, uint64_t size,
             const std::function<bool(uint64_t)>& step) override {
        log.push_back("put " + path);
        std::ifstream in(src, std::ios::binary);
        std::string data;
        uint64_t written = 0;
        while (written < size) {
            char buf[1000];
            in.read(buf, std::streamsize(std::min<uint64_t>(sizeof buf, size - written)));
            const size_t got = size_t(in.gcount());
            data.append(buf, got);
            written += got;
            files[path] = data;  // (shows as it grows)
            if (onStep) onStep();
            if (stopAfterBytes >= 0 && int(written) >= stopAfterBytes) return false;
            if (!step(got)) return false;
        }
        return true;
    }
    bool read_head(const std::string& path, Head& head) override {
        headReads++;
        const auto it = files.find(path);
        if (it == files.end() || it->second.size() < head.size()) return false;
        for (size_t i = 0; i < head.size(); ++i) head[i] = uint8_t(it->second[i]);
        return true;
    }
};

struct Source {
    fs::path root;
    std::vector<SrcFile> files;
};

Source make_source(const fs::path& base, const std::map<std::string, std::string>& content) {
    Source s;
    s.root = base / kFolder;
    for (const auto& [rel, data] : content) write(s.root / rel, data);
    scan_source(s.root, s.files);
    return s;
}

std::string kind_name(Step::Kind k) {
    switch (k) {
        case Step::Kind::DeleteStamp: return "delete-stamp";
        case Step::Kind::DeleteStale: return "delete-stale";
        case Step::Kind::Copy: return "copy";
        case Step::Kind::Skip: return "skip";
        case Step::Kind::CopyStamp: return "stamp";
    }
    return "?";
}

std::string plan_text(const Plan& plan) {
    std::string out;
    for (const Step& s : plan.steps) out += kind_name(s.kind) + " " + s.rel + "; ";
    return out;
}

size_t at(const std::vector<std::string>& log, const std::string& what) {
    for (size_t i = 0; i < log.size(); ++i)
        if (log[i] == what) return i;
    return size_t(-1);
}

const std::atomic<bool> kNoCancel{false};

void check_plan(const fs::path& base) {
    Source src = make_source(base / "plan", {{"b.txt", "bbb"},
                                             {"a/z.txt", "zz"},
                                             {"des_game.stamp", "new"},
                                             {"game-1.pack", part(1, 'S', 5000)},
                                             {"game-2.pack", part(2, 'S', 3000)},
                                             {"module.so", bytes_of('m', 700)}});
    check(src.files.size() == 6 && src.files[0].rel == "a/z.txt", "the source is scanned, sorted, with `/` in names");

    FakePhone phone;
    phone.folders.insert(kFolder);
    phone.files[std::string(kFolder) + "/des_game.stamp"] = "old";
    phone.files[std::string(kFolder) + "/game-1.pack"] = part(1, 'S', 5000);      // the same
    phone.files[std::string(kFolder) + "/game-2.pack"] = part(2, 'T', 3000);      // an older pack's part
    phone.files[std::string(kFolder) + "/game-4.pack"] = part(4, 'S', 100);       // beyond the PC's last
    phone.files[std::string(kFolder) + "/game-5.pack"] = part(5, 'S', 100);
    phone.files[std::string(kFolder) + "/notes.txt"] = "the player's";
    Plan plan = make_plan(src.files, phone, kFolder);
    check(plan_text(plan) == "delete-stamp des_game.stamp; delete-stale game-4.pack; delete-stale game-5.pack; "
                             "copy a/z.txt; copy b.txt; copy module.so; skip game-1.pack; copy game-2.pack; "
                             "stamp des_game.stamp; ",
          "plan: old stamp, stale parts, the rest, the packs (same one skipped), the stamp last");
    check(plan.files == 5 && plan.bytes == 2 + 3 + 700 + 3000 + 3,
          "plan: the bytes and files to copy leave the skipped part out");

    FakePhone sizeDiffers;
    sizeDiffers.folders.insert(kFolder);
    sizeDiffers.files[std::string(kFolder) + "/game-1.pack"] = part(1, 'S', 4999);
    check(plan_text(make_plan(src.files, sizeDiffers, kFolder)).find("copy game-1.pack") != std::string::npos,
          "plan: a part of another size is copied again");

    FakePhone fresh;
    Plan first = make_plan(src.files, fresh, kFolder);
    check(!first.target_has_folder && first.steps.front().kind == Step::Kind::Copy &&
              first.steps.back().kind == Step::Kind::CopyStamp,
          "plan on an empty phone: no deletes, the stamp last");
    check(fresh.headReads == 0, "plan: no header read when the phone has no part");

    Source nopack = make_source(base / "plan2", {{"x.bin", "x"}, {"des_game.stamp", "s"}});
    FakePhone keeps;
    keeps.folders.insert(kFolder);
    keeps.files[std::string(kFolder) + "/game-3.pack"] = "old";
    check(plan_text(make_plan(nopack.files, keeps, kFolder)).find("delete-stale") == std::string::npos,
          "plan: a PC with no pack leaves the phone's parts alone");
}

void check_run(const fs::path& base) {
    Source src = make_source(base / "run", {{"des_game.stamp", "NEW"},
                                            {"game-1.pack", part(1, 'S', 5000)},
                                            {"inputs/pad.cfg", "cfg"},
                                            {"module.so", bytes_of('m', 2500)}});
    const std::string F = std::string(kFolder) + "/";
    FakePhone phone;
    phone.folders.insert(kFolder);
    phone.folders.insert(F + "game");  // a game folder from the by-hand way
    phone.folders.insert("Download");
    phone.files[F + "game/PS3_GAME/x.bin"] = "x";
    phone.files["Download/other.txt"] = "o";
    phone.files[F + "des_game.stamp"] = "OLD";
    phone.files[F + "module.so"] = "oldmodule";
    phone.files[F + "game-1.pack"] = part(1, 'T', 5000);  // the same size, another header
    phone.files[F + "game-3.pack"] = "stale";
    uint64_t maxDone = 0;
    int calls = 0;
    Result r = run(phone, src.files, kFolder,
                   [&](const Progress& p) {
                       maxDone = std::max(maxDone, p.done);
                       calls++;
                   },
                   kNoCancel);
    check(r.problem == Problem::None, "run: finishes");
    check(phone.files[F + "des_game.stamp"] == "NEW" && phone.files[F + "module.so"] == bytes_of('m', 2500) &&
              phone.files[F + "inputs/pad.cfg"] == "cfg" && phone.files[F + "game-1.pack"] == part(1, 'S', 5000),
          "run: the phone has the new files");
    check(!phone.files.count(F + "game-3.pack"), "run: the stale part is gone");
    check(phone.files.count(F + "game/PS3_GAME/x.bin") && phone.files.count("Download/other.txt") &&
              phone.folders.count("Download") && phone.folders.count(F + "game"),
          "run: nothing else on the phone is touched");
    check(at(phone.log, "remove " + F + "des_game.stamp") == 0, "run: the old stamp is deleted first");
    check(phone.log.back() == "put " + F + "des_game.stamp", "run: the new stamp is written last");
    check(at(phone.log, "remove " + F + "module.so") < at(phone.log, "put " + F + "module.so"),
          "run: a file copied again is deleted first");
    check(at(phone.log, "mkdir " + F + "inputs") < at(phone.log, "put " + F + "inputs/pad.cfg"),
          "run: a new folder is made before its files");
    check(maxDone == 5000 + 3 + 2500 + 3 && calls > 4, "run: progress counts every byte written");

    // The same again: the part now matches and is skipped.
    phone.log.clear();
    r = run(phone, src.files, kFolder, nullptr, kNoCancel);
    check(r.problem == Problem::None && at(phone.log, "put " + F + "game-1.pack") == size_t(-1),
          "run again: the part with the same size and header is not copied");
    check(at(phone.log, "put " + F + "module.so") != size_t(-1), "run again: the small files are copied again");
}

void check_stops(const fs::path& base) {
    Source src = make_source(base / "stops", {{"des_game.stamp", "NEW"}, {"game-1.pack", part(1, 'S', 5000)},
                                              {"m.so", bytes_of('m', 100)}});
    const std::string F = std::string(kFolder) + "/";

    FakePhone cancelled;
    std::atomic<bool> stop{false};
    cancelled.onStep = [&] {
        if (cancelled.files.count(F + "game-1.pack") && cancelled.files[F + "game-1.pack"].size() >= 2000) stop = true;
    };
    cancelled.files[F + "des_game.stamp"] = "OLD";
    cancelled.folders.insert(kFolder);
    Result r = run(cancelled, src.files, kFolder, nullptr, stop);
    check(r.problem == Problem::Cancelled, "cancel: reported as stopped");
    check(!cancelled.files.count(F + "game-1.pack"), "cancel: the half-written part is deleted");
    check(!cancelled.files.count(F + "des_game.stamp"), "cancel: no stamp on the phone (the copy is not finished)");

    FakePhone pulled;
    pulled.folders.insert(kFolder);
    pulled.stopAfterBytes = 2000;
    r = run(pulled, src.files, kFolder, nullptr, kNoCancel);
    check(r.problem == Problem::Failed && !pulled.files.count(F + "game-1.pack") && !pulled.files.count(F + "des_game.stamp"),
          "error: failed, the half-written file is deleted, no stamp");

    FakePhone full;
    full.folders.insert(kFolder);
    full.free = 1000;
    r = run(full, src.files, kFolder, nullptr, kNoCancel);
    check(r.problem == Problem::NoSpace && full.log.empty() && r.need == 5000 + 100 + 3 && r.have == 1000,
          "space: checked first, nothing changed");
    check(!problem_text(r).empty(), "space: has a line for the player");

    FakePhone replacing;
    replacing.folders.insert(kFolder);
    replacing.files[F + "game-1.pack"] = part(1, 'T', 5000);
    replacing.free = 400;  // the old part's room comes back when it is replaced
    r = run(replacing, src.files, kFolder, nullptr, kNoCancel);
    check(r.problem == Problem::None, "space: a part that is replaced gives its room back");

    FakePhone none;
    r = run(none, {}, kFolder, nullptr, kNoCancel);
    check(r.problem == Problem::NoSource, "no source files: reported");
}

// A phone behind a fake backend, for the thread.
class FakeBackend : public Backend {
public:
    FakeBackend(std::vector<Candidate> phones, Problem problem, FakePhone* phone)
        : mPhones(std::move(phones)), mProblem(problem), mPhone(phone) {}
    Found find() override { return {mProblem, mPhones}; }
    std::unique_ptr<Target> open(const std::string& id) override {
        mOpened = id;
        struct Borrow : Target {
            FakePhone* p;
            uint64_t free_bytes() override { return p->free_bytes(); }
            bool list(const std::string& d, std::vector<Entry>& o) override { return p->list(d, o); }
            bool make_folder(const std::string& d) override { return p->make_folder(d); }
            bool remove_file(const std::string& d) override { return p->remove_file(d); }
            bool put(const std::string& d, const fs::path& s, uint64_t n, const std::function<bool(uint64_t)>& f) override {
                return p->put(d, s, n, f);
            }
            bool read_head(const std::string& d, Head& h) override { return p->read_head(d, h); }
        };
        auto b = std::make_unique<Borrow>();
        b->p = mPhone;
        return b;
    }
    std::string mOpened;

private:
    std::vector<Candidate> mPhones;
    Problem mProblem;
    FakePhone* mPhone;
};

Copier::Status wait_for(const Copier& c, Copier::Phase want) {
    for (int i = 0; i < 2000; ++i) {
        Copier::Status s = c.status();
        if (s.phase == want || s.phase == Copier::Phase::Done || s.phase == Copier::Phase::Stopped) return s;
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    return c.status();
}

// A phone that does not answer until the test lets it (its "allow access" prompt up): the call named by `blockAt`
// ("open" or "list") waits on the gate. The backend is the last thing a copy thread lets go of, so its destructor
// tells the test that the thread has ended.
struct Gate {
    std::mutex m;
    std::condition_variable cv;
    bool open = false;
    bool entered = false;  // a call is waiting
    bool ended = false;    // the thread has let go of the backend
    void wait() {
        std::unique_lock<std::mutex> lock(m);
        entered = true;
        cv.notify_all();
        cv.wait(lock, [&] { return open; });
    }
    void release() {
        std::lock_guard<std::mutex> lock(m);
        open = true;
        cv.notify_all();
    }
    bool wait_entered() {
        std::unique_lock<std::mutex> lock(m);
        return cv.wait_for(lock, std::chrono::seconds(5), [&] { return entered; });
    }
    bool wait_ended() {
        std::unique_lock<std::mutex> lock(m);
        return cv.wait_for(lock, std::chrono::seconds(5), [&] { return ended; });
    }
};

class GateBackend : public Backend {
public:
    GateBackend(std::shared_ptr<Gate> gate, std::shared_ptr<FakePhone> phone, std::string blockAt)
        : mGate(std::move(gate)), mPhone(std::move(phone)), mBlockAt(std::move(blockAt)) {}
    ~GateBackend() override {
        std::lock_guard<std::mutex> lock(mGate->m);
        mGate->ended = true;
        mGate->cv.notify_all();
    }
    Found find() override { return {Problem::None, {{"id1", "Test phone"}}}; }
    std::unique_ptr<Target> open(const std::string&) override {
        if (mBlockAt == "open") mGate->wait();
        auto t = std::make_unique<Held>();
        t->p = mPhone;
        t->gate = mBlockAt == "list" ? mGate : nullptr;
        return t;
    }

private:
    struct Held : Target {
        std::shared_ptr<FakePhone> p;
        std::shared_ptr<Gate> gate;  // (set when list() waits)
        uint64_t free_bytes() override { return p->free_bytes(); }
        bool list(const std::string& d, std::vector<Entry>& o) override {
            if (gate) gate->wait();
            return p->list(d, o);
        }
        bool make_folder(const std::string& d) override { return p->make_folder(d); }
        bool remove_file(const std::string& d) override { return p->remove_file(d); }
        bool put(const std::string& d, const fs::path& s, uint64_t n, const std::function<bool(uint64_t)>& f) override {
            return p->put(d, s, n, f);
        }
        bool read_head(const std::string& d, Head& h) override { return p->read_head(d, h); }
    };
    std::shared_ptr<Gate> mGate;
    std::shared_ptr<FakePhone> mPhone;
    std::string mBlockAt;
};

double seconds_since(std::chrono::steady_clock::time_point t) {
    return std::chrono::duration<double>(std::chrono::steady_clock::now() - t).count();
}

// A phone that waits on its player: the screen never waits for it, and what the thread touches outlives it.
void check_waiting(const fs::path& base, const char* blockAt) {
    const std::string at = blockAt;
    Source src = make_source(base / ("wait-" + at), {{"des_game.stamp", "NEW"}, {"m.so", bytes_of('m', 100)}});
    auto gate = std::make_shared<Gate>();
    auto phone = std::make_shared<FakePhone>();
    phone->folders.insert(kFolder);
    {
        Copier copier(std::make_unique<GateBackend>(gate, phone, at), src.root);
        copier.start();
        const bool entered = gate->wait_entered();
        Copier::Status s = copier.status();
        check(entered && s.phase == Copier::Phase::Copying && !s.answered && s.phone == "Test phone",
              ("wait: " + at + "() not answering: Copying, not answered, the phone's name shown").c_str());

        // start() again with the attempt blocked: returns at once (the old thread is let go).
        auto t0 = std::chrono::steady_clock::now();
        copier.start();
        const double again = seconds_since(t0);
        check(again < 1.0, ("wait: " + at + "(): start() again does not wait for the blocked call").c_str());
        gate->wait_entered();
    }  // (the Copier is destroyed here, with the call still blocked)
    check(!gate->ended, ("wait: " + at + "(): the thread is still waiting on the phone after the Copier is gone").c_str());
    gate->release();
    check(gate->wait_ended(), ("wait: " + at + "(): the thread ends once the call returns").c_str());
    bool wrote = false;
    for (const std::string& l : phone->log)
        if (l.rfind("put", 0) == 0 || l.rfind("remove", 0) == 0 || l.rfind("mkdir", 0) == 0) wrote = true;
    check(!wrote && phone->files.empty(), ("wait: " + at + "(): nothing written to the phone after the cancel").c_str());
}

// The destroying alone, timed.
void check_wait_destroy_time(const fs::path& base) {
    Source src = make_source(base / "wait-time", {{"des_game.stamp", "NEW"}, {"m.so", bytes_of('m', 100)}});
    auto gate = std::make_shared<Gate>();
    auto phone = std::make_shared<FakePhone>();
    auto copier = std::make_unique<Copier>(std::make_unique<GateBackend>(gate, phone, "open"), src.root);
    copier->start();
    gate->wait_entered();
    const auto t0 = std::chrono::steady_clock::now();
    copier.reset();
    const double took = seconds_since(t0);
    check(took < 1.0, "wait: destroying the Copier with open() blocked takes under a second");
    gate->release();
    check(gate->wait_ended(), "wait: the thread ended after the gate opened");
}

// A normal copy: answered, and the phone's name there.
void check_answered(const fs::path& base) {
    Source src = make_source(base / "answered", {{"des_game.stamp", "NEW"}, {"m.so", bytes_of('m', 100)}});
    FakePhone phone;
    Copier copier(std::make_unique<FakeBackend>(std::vector<Candidate>{{"id1", "Phone"}}, Problem::None, &phone), src.root);
    copier.start();
    Copier::Status s = wait_for(copier, Copier::Phase::Done);
    check(s.phase == Copier::Phase::Done && s.answered && s.phone == "Phone", "wait: a normal copy ends answered, with the phone's name");

    FakePhone phone2;
    Copier pick(std::make_unique<FakeBackend>(std::vector<Candidate>{{"a", "One"}, {"b", "Two"}}, Problem::None, &phone2), src.root);
    pick.start();
    wait_for(pick, Copier::Phase::Choosing);
    pick.choose(1);
    s = wait_for(pick, Copier::Phase::Done);
    check(s.phase == Copier::Phase::Done && s.answered && s.phone == "Two", "wait: the picked phone's name is shown");
}

void check_thread(const fs::path& base) {
    Source src = make_source(base / "thread", {{"des_game.stamp", "NEW"}, {"m.so", bytes_of('m', 100)}});
    {
        FakePhone phone;
        auto backend = std::make_unique<FakeBackend>(std::vector<Candidate>{{"id1", "Phone"}}, Problem::None, &phone);
        Copier copier(std::move(backend), src.root);
        copier.start();
        Copier::Status s = wait_for(copier, Copier::Phase::Done);
        check(s.phase == Copier::Phase::Done && s.result.problem == Problem::None && s.progress.files_done == 2 &&
                  s.progress.done == 103 && phone.files.count(std::string(kFolder) + "/des_game.stamp"),
              "thread: one phone is copied to at once, with its progress");
    }
    {
        FakePhone phone;
        auto backend = std::make_unique<FakeBackend>(std::vector<Candidate>{{"a", "One"}, {"b", "Two"}}, Problem::None, &phone);
        FakeBackend* raw = backend.get();
        Copier copier(std::move(backend), src.root);
        copier.start();
        Copier::Status s = wait_for(copier, Copier::Phase::Choosing);
        check(s.phase == Copier::Phase::Choosing && s.phones.size() == 2 && s.phones[1] == "Two" && phone.files.empty(),
              "thread: two phones wait for the player's pick");
        copier.choose(1);
        s = wait_for(copier, Copier::Phase::Done);
        check(s.phase == Copier::Phase::Done && raw->mOpened == "b", "thread: the picked phone is the one copied to");
    }
    {
        FakePhone phone;
        Copier copier(std::make_unique<FakeBackend>(std::vector<Candidate>{}, Problem::NoStorage, &phone), src.root);
        copier.start();
        Copier::Status s = wait_for(copier, Copier::Phase::Done);
        check(s.phase == Copier::Phase::Stopped && s.result.problem == Problem::NoStorage, "thread: a problem found is reported");
    }
    {
        FakePhone phone;
        Copier copier(std::make_unique<FakeBackend>(std::vector<Candidate>{{"a", "P"}}, Problem::None, &phone), base / "missing" / kFolder);
        copier.start();
        Copier::Status s = wait_for(copier, Copier::Phase::Done);
        check(s.phase == Copier::Phase::Stopped && s.result.problem == Problem::NoSource, "thread: no folder on the PC");
    }
}

void check_desktop(const fs::path& base) {
    const fs::path gvfs = base / "gvfs";
    fs::create_directories(gvfs / "mtp-host=Test_Phone_123" / "SD card" / "Music");
    fs::create_directories(gvfs / "mtp-host=Test_Phone_123" / "Internal shared storage" / "Download");
    fs::create_directories(gvfs / "other-thing");
    auto backend = desktop_backend(gvfs, "mtp-");
    Found found = backend->find();
    check(found.problem == Problem::None && found.phones.size() == 1 &&
              found.phones[0].name == "Test Phone 123" &&
              found.phones[0].id.find("Internal shared storage") != std::string::npos,
          "desktop: of two storages, the one with a Download folder, named after the phone");

    Source src = make_source(base / "desk", {{"des_game.stamp", "NEW"}, {"game-1.pack", part(1, 'S', 3000)},
                                            {"inputs/a.cfg", "a"}});
    Copier copier(std::move(backend), src.root);
    copier.start();
    Copier::Status s = wait_for(copier, Copier::Phase::Done);
    const fs::path dest = gvfs / "mtp-host=Test_Phone_123" / "Internal shared storage" / kFolder;
    check(s.phase == Copier::Phase::Done && fs::file_size(dest / "game-1.pack") == 3000 &&
              fs::exists(dest / "inputs" / "a.cfg") && fs::exists(dest / "des_game.stamp"),
          "desktop: the folder is copied through the mount");
    check(fs::exists(gvfs / "mtp-host=Test_Phone_123" / "SD card" / "Music"), "desktop: the other storage is left alone");

    // The same again, with a changed part header: copied again; unchanged: kept.
    const auto before = fs::last_write_time(dest / "game-1.pack");
    std::this_thread::sleep_for(std::chrono::milliseconds(30));
    Copier again(desktop_backend(gvfs, "mtp-"), src.root);
    again.start();
    wait_for(again, Copier::Phase::Done);
    check(fs::last_write_time(dest / "game-1.pack") == before, "desktop: a part with the same size and header is not written again");
    write(src.root / "game-1.pack", part(1, 'X', 3000));
    Copier changed(desktop_backend(gvfs, "mtp-"), src.root);
    changed.start();
    wait_for(changed, Copier::Phase::Done);
    std::ifstream in(dest / "game-1.pack", std::ios::binary);
    std::string head(64, '\0');
    in.read(head.data(), 64);
    check(head == part(1, 'X', 3000).substr(0, 64), "desktop: a part with another header is copied again");

    // Several storages and none with a Download folder: the player picks by name.
    const fs::path two = base / "gvfs2";
    fs::create_directories(two / "mtp-host=Phone%20B" / "Storage A" / "Music");
    fs::create_directories(two / "mtp-host=Phone%20B" / "Card" / "Music");
    Found f2 = desktop_backend(two, "mtp-")->find();
    check(f2.problem == Problem::None && f2.phones.size() == 2 && f2.phones[0].name == "Phone B, Card",
          "desktop: several storages, none with Download: each offered by name");

    // Two storages, both with a Download folder: the internal one alone, named by the phone.
    const fs::path both = base / "gvfs4";
    fs::create_directories(both / "mtp-host=Phone_C" / "Internal shared storage" / "Download");
    fs::create_directories(both / "mtp-host=Phone_C" / "disk" / "Download");
    Found f4 = desktop_backend(both, "mtp-")->find();
    check(f4.problem == Problem::None && f4.phones.size() == 1 && f4.phones[0].name == "Phone C" &&
              f4.phones[0].id.find("Internal shared storage") != std::string::npos,
          "desktop: of Internal shared storage and disk, both with Download: the internal one alone");

    // A phone mounted with nothing in it (locked).
    const fs::path locked = base / "gvfs3";
    fs::create_directories(locked / "mtp-host=Locked");
    Found f3 = desktop_backend(locked, "mtp-")->find();
    check(f3.phones.empty() && f3.problem == Problem::NoStorage, "desktop: a mount with no storage is a locked phone");
}

void check_gio() {
    check(gio_uri("mtp:host=Moore_Phone_123", "Internal shared storage", "My folder/My game.pack") ==
              "mtp://Moore_Phone_123/Internal%20shared%20storage/My%20folder/My%20game.pack",
          "gio: the mtp:// address from a mount folder, a storage and a path with spaces");
    check(gio_uri("mtp:host=P", "disk", "") == "mtp://P/disk" && gio_uri("other", "disk", "a").empty(),
          "gio: the address of the storage itself; no host, no address");

    uint64_t n = 0;
    check(parse_gio_progress("\x1b[KTransferred 314.6?MB out of 2.1 GB (3.4 MB/s)", n) && n == 314600000,
          "gio: a progress line (a '?' for the no-break space)");
    check(parse_gio_progress("Transferred 1.5 GB out of 2.1 GB (97.1 MB/s)", n) && n == 1500000000,
          "gio: a progress line in GB");
    check(parse_gio_progress("Transferred 512 bytes out of 2.1 GB (1 kB/s)", n) && n == 512, "gio: a progress line in bytes");
    check(!parse_gio_progress("", n) && !parse_gio_progress("gio: Error", n) && !parse_gio_progress("Transferred 1 XB", n),
          "gio: other lines are not progress");

    const std::map<std::string, std::string> names = parse_gio_volumes(
        {"Drive(0): Retroid Pocket 4 Pro", "  Type: GProxyDrive (GProxyVolumeMonitorMTP)", "  Volume(0): Retroid Pocket 4 Pro",
         "    Type: GProxyVolume (GProxyVolumeMonitorMTP)", "    activation_root=mtp://Moore_Phone_123/",
         "Volume(0): Other Phone", "    activation_root=mtp://Phone%20B/", "Mount(0): Card -> file:///x",
         "    activation_root=mtp://Ghost/"});
    check(names.size() == 2 && names.at("Moore_Phone_123") == "Retroid Pocket 4 Pro" && names.at("Phone B") == "Other Phone",
          "gio: each volume's name by the host of its activation_root");
}

}  // namespace

int main() {
    const fs::path base = fs::temp_directory_path() / ("android_copy_check_" + std::to_string(getpid()));
    std::error_code ec;
    fs::remove_all(base, ec);
    fs::create_directories(base);
    check_plan(base);
    check_run(base);
    check_stops(base);
    check_thread(base);
    check_answered(base);
    check_waiting(base, "open");
    check_waiting(base, "list");
    check_wait_destroy_time(base);
    check_desktop(base);
    check_gio();
    fs::remove_all(base, ec);
    std::printf("android_copy_check: %d passed, %d failed\n", gPassed, gFailed);
    return gFailed ? 1 : 0;
}
