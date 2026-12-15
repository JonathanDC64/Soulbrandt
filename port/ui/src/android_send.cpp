// Written for Demon's Souls (android_send.hpp).
#include "android_send.hpp"

#ifndef __ANDROID__

#include "child_process.hpp"
#include "path_utf8.hpp"
#include "report.hpp"
#include "setup_engine.hpp"
#include "setup_http.hpp"
#include "setup_unzip.hpp"
#include "sha256.hpp"
#include "version.hpp"

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <mutex>
#include <sstream>
#include <system_error>
#include <thread>

#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#pragma comment(lib, "ws2_32.lib")
#else
#include <arpa/inet.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

namespace ui::android_send {
namespace {

namespace fs = std::filesystem;

constexpr char kPackage[] = "org.soulbrandt.app";
// Where on the phone: the app takes the module and the lists in from here, and reads the game and the prepared
// copies in place (GameActivity.java).
constexpr char kPhone[] = "/sdcard/Soulbrandt-Android";   // (the fixed folder name)

// Google's platform-tools, pinned (docs/203 section 7): the file in https://dl.google.com/android/repository/, its size
// and SHA-256. Google's own listing gives SHA-1s; these are of the same files.
struct Download {
    const char* zip;
    unsigned long long size;
    const char* sha256;
};
#if defined(_WIN32)
constexpr Download kTools = {"platform-tools_r37.0.3-win.zip", 8188601ull,
                             "89d108360a3bf2924d3bea837239edaccc22fd6ff5befd3787c4348a9fe4f09d"};
constexpr char kAdb[] = "adb.exe";
#elif defined(__APPLE__)
constexpr Download kTools = {"platform-tools_r37.0.3-darwin.zip", 16597626ull,
                             "df21339b9371fef9b19264404338dc686f59a88a1dce634b963da344909001d6"};
constexpr char kAdb[] = "adb";
#elif defined(__x86_64__)
constexpr Download kTools = {"platform-tools_r37.0.3-linux.zip", 9571024ull,
                             "214548146cadb2ca3508143d8a1d4be4c59de5bb837253e3ede89ed74cf450d1"};
constexpr char kAdb[] = "adb";
#else
constexpr Download kTools = {nullptr, 0, nullptr};  // (Google builds it for x86-64 Linux only: the system's adb here)
constexpr char kAdb[] = "adb";
#endif

fs::path env_path(const char* name) {
#ifdef _WIN32
    const wchar_t* v = _wgetenv(report::widen(name).c_str());
#else
    const char* v = std::getenv(name);
#endif
    return v && *v ? fs::path(v) : fs::path();
}

unsigned long long size_of(const fs::path& p) {
    std::error_code ec;
    const auto n = fs::file_size(p, ec);
    return ec ? 0 : n;
}

bool is_file(const fs::path& p) {
    std::error_code ec;
    return fs::is_regular_file(p, ec);
}

bool is_dir(const fs::path& p) {
    std::error_code ec;
    return fs::is_directory(p, ec);
}

// A folder's files: how many and their bytes.
struct Tally {
    unsigned long long files = 0, bytes = 0;
};
Tally tally(const fs::path& p) {
    Tally t;
    std::error_code ec;
    if (fs::is_regular_file(p, ec)) return {1, size_of(p)};
    for (fs::recursive_directory_iterator it(p, ec), end; !ec && it != end; it.increment(ec)) {
        if (!it->is_regular_file(ec)) continue;
        t.files++;
        t.bytes += it->file_size(ec);
    }
    return t;
}

std::string gigabytes(unsigned long long bytes) {
    char s[32];
    std::snprintf(s, sizeof s, "%.1f GB", double(bytes) / 1e9);
    return s;
}

// A path for the phone's shell, in single quotes.
std::string quoted(const std::string& s) {
    std::string out = "'";
    for (char c : s) out += c == '\'' ? std::string("'\\''") : std::string(1, c);
    return out + "'";
}

// Where the download goes: the player's data folder, as the upscalers' files (ffx_files.cpp).
fs::path tools_dir() {
    const fs::path& data = report::data_dir();
    return (data.empty() ? report::program_dir() : data) / "android-tools";
}

// The SDK's adb (ANDROID_HOME, ANDROID_SDK_ROOT, the SDK's usual folder), else the system's (not on Windows), else
// the one downloaded before. Empty when there is none.
fs::path find_adb() {
    std::vector<fs::path> sdks;
    for (const char* var : {"ANDROID_HOME", "ANDROID_SDK_ROOT"})
        if (fs::path p = env_path(var); !p.empty()) sdks.push_back(p);
#if defined(_WIN32)
    if (fs::path p = env_path("LOCALAPPDATA"); !p.empty()) sdks.push_back(p / "Android" / "Sdk");
#elif defined(__APPLE__)
    if (fs::path p = env_path("HOME"); !p.empty()) sdks.push_back(p / "Library" / "Android" / "sdk");
#else
    if (fs::path p = env_path("HOME"); !p.empty()) sdks.push_back(p / "Android" / "Sdk");
#endif
    for (const fs::path& sdk : sdks)
        if (is_file(sdk / "platform-tools" / kAdb)) return sdk / "platform-tools" / kAdb;
#ifndef _WIN32
    if (fs::path p = setup::path_tool("adb"); !p.empty()) return p;
#endif
    if (const fs::path ours = tools_dir() / "platform-tools" / kAdb; is_file(ours)) return ours;
    return {};
}

// adb's server port: ANDROID_ADB_SERVER_PORT, as adb reads it, else 5037.
int server_port() {
    const char* v = std::getenv("ANDROID_ADB_SERVER_PORT");
    const int port = v ? std::atoi(v) : 0;
    return port > 0 && port < 65536 ? port : 5037;
}

// Something listens on the server's port on this PC: a connection is taken at once (on Windows a refused one to this
// PC takes seconds of retries, so it is given 300 ms).
bool server_listening() {
#ifdef _WIN32
    static const bool started = [] {
        WSADATA data;
        return WSAStartup(MAKEWORD(2, 2), &data) == 0;
    }();
    if (!started) return false;
    SOCKET s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (s == INVALID_SOCKET) return false;
    u_long nonblocking = 1;
    ioctlsocket(s, FIONBIO, &nonblocking);
#else
    int s = socket(AF_INET, SOCK_STREAM, 0);
    if (s < 0) return false;
    fcntl(s, F_SETFL, fcntl(s, F_GETFL, 0) | O_NONBLOCK);
#endif
    sockaddr_in to{};
    to.sin_family = AF_INET;
    to.sin_port = htons(static_cast<unsigned short>(server_port()));
    to.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    bool up = connect(s, reinterpret_cast<const sockaddr*>(&to), sizeof to) == 0;
    if (!up) {
        fd_set writable, failed;
        FD_ZERO(&writable);
        FD_ZERO(&failed);
        FD_SET(s, &writable);
        FD_SET(s, &failed);
        timeval wait{0, 300 * 1000};
        if (select(static_cast<int>(s) + 1, nullptr, &writable, &failed, &wait) > 0 && FD_ISSET(s, &writable) &&
            !FD_ISSET(s, &failed)) {
            int error = 0;
            socklen_t len = sizeof error;
            up = getsockopt(s, SOL_SOCKET, SO_ERROR, reinterpret_cast<char*>(&error), &len) == 0 && error == 0;
        }
    }
#ifdef _WIN32
    closesocket(s);
#else
    close(s);
#endif
    return up;
}

// One adb run's end.
struct Run {
    bool started = false;
    int status = -1;
    std::vector<std::string> lines;  // its output, the last 50 lines
    bool ok() const { return started && status == 0; }
    std::string last() const {
        for (auto it = lines.rbegin(); it != lines.rend(); ++it)
            if (!it->empty()) return *it;
        return {};
    }
    bool says(const char* text) const {
        for (const std::string& l : lines)
            if (l.find(text) != std::string::npos) return true;
        return false;
    }
};

class Job {
public:
    ~Job() { stop(); }

    void start() {
        if (mState == State::Running) return;
        join();
        {
            std::lock_guard<std::mutex> lock(mLock);
            mLines.clear();
        }
        mState = State::Running;
        mThread = std::thread([this] { run(); });
    }

    void stop() {
        mStopping = true;
        {
            std::lock_guard<std::mutex> lock(mLock);
            if (mChild) mChild->stop();
        }
        mHttp.stop();
        join();
        mServer.reset();  // (ends the server this page started; one that was there before is left alone)
        mStopping = false;
        if (mState == State::Running) mState = State::Idle;
    }

    Status status() {
        std::lock_guard<std::mutex> lock(mLock);
        return Status{mState.load(), mLines};
    }

private:
    void join() {
        if (mThread.joinable()) mThread.join();
    }

    void line(std::string text) {
        std::fprintf(stderr, "[android] %s\n", text.c_str());
        std::lock_guard<std::mutex> lock(mLock);
        mLines.push_back(std::move(text));
    }
    // The last line again: the step running says how far it has got.
    void relines(std::string text) {
        std::lock_guard<std::mutex> lock(mLock);
        if (mLines.empty()) mLines.push_back(std::move(text));
        else mLines.back() = std::move(text);
    }
    bool fail(std::string why) {
        if (stopping()) return false;  // (what a stop() broke is no failure)
        line(std::move(why));
        mState = State::Failed;
        return false;
    }
    bool stopping() const { return mStopping.load(); }

    // adb with `args`, to its end (or stop()'s): its exit status and output.
    Run adb(const std::vector<std::string>& args) {
        Run r;
        // (the waits' state is made before the process, so it outlives the process's reading thread)
        std::mutex m;
        std::condition_variable wake;
        bool ended = false;
        ChildProcess child;
        {
            std::lock_guard<std::mutex> lock(mLock);
            if (stopping()) return r;
            mChild = &child;
        }
        r.started = child.start(
            mAdb, args,
            [&](std::string l) {
                std::lock_guard<std::mutex> lock(m);
                r.lines.push_back(std::move(l));
                if (r.lines.size() > 50) r.lines.erase(r.lines.begin());
            },
            [&](int s, bool) {
                {
                    std::lock_guard<std::mutex> lock(m);
                    ended = true;
                    r.status = s;
                }
                wake.notify_all();
            });
        if (r.started) {
            if (stopping()) child.stop();  // (a stop() that came while it started)
            std::unique_lock<std::mutex> lock(m);
            wake.wait(lock, [&] { return ended; });
        } else {
            r.lines.push_back(child.why());
        }
        {
            std::lock_guard<std::mutex> lock(mLock);
            mChild = nullptr;
        }
        return r;
    }

    // Google's platform-tools into tools_dir(), checked against the pin before it is unpacked.
    bool download_adb() {
        if (!kTools.zip) return fail("No adb on this PC. Install your system's adb package, then try again.");
        line("Downloading adb from Google (" + std::to_string((kTools.size + 500000) / 1000000) + " MB)");
        const fs::path dir = tools_dir();
        std::error_code ec;
        fs::create_directories(dir, ec);
        const fs::path zip = dir / kTools.zip;
        fs::path part = zip;
        part += ".part";
        if (!(size_of(zip) == kTools.size && sha256_file(zip) == kTools.sha256)) {
            if (size_of(part) >= kTools.size) fs::remove(part, ec);  // (a whole or longer .part: not resumable)
            const std::string url = std::string("https://dl.google.com/android/repository/") + kTools.zip;
            const auto got = mHttp.get(url.c_str(), part, {}, [this] { return stopping(); });
            if (stopping() || got == setup::HttpDownload::Result::Stopped) return false;
            if (got != setup::HttpDownload::Result::Ok)
                return fail("adb could not be downloaded: " + (mHttp.why().empty() ? "no answer" : mHttp.why()));
            if (size_of(part) != kTools.size || sha256_file(part) != kTools.sha256) {
                fs::remove(part, ec);
                return fail("The adb download did not match its check. Try again.");
            }
            if (!report::replace_file(part, zip)) return fail("adb could not be saved in " + path_utf8(dir));
        }
        std::string why;
        if (!setup::zip_unpack(zip, dir, why)) return fail("adb could not be unpacked: " + why);
        mAdb = dir / "platform-tools" / kAdb;
#ifndef _WIN32
        fs::permissions(mAdb, fs::perms::owner_exec | fs::perms::group_exec | fs::perms::others_exec,
                        fs::perm_options::add, ec);
#endif
        if (!is_file(mAdb)) return fail("The adb download had no " + std::string(kAdb) + " in it.");
        return true;
    }

    // adb's server for this page: one there already (Android Studio's, or one left running), or ours, started here
    // and kept until the page closes. A server started by a client ends with that client: each process this program
    // starts runs in a group of its own that ends with it (child_process.hpp).
    bool start_server() {
        if (mServer && mServer->running() && server_listening()) return true;
        if (server_listening()) {
            // One of another version is ended by the first client that talks to it; the one that client then starts
            // ends with it, so ours takes over.
            const Run r = adb({"devices"});
            if (!r.says("doesn't match")) return true;
        }
        for (int attempt = 0; attempt < 2; attempt++) {
            auto server = std::make_unique<ChildProcess>();
            auto last = std::make_shared<std::string>();
            auto lock = std::make_shared<std::mutex>();
            if (!server->start(
                    mAdb, {"nodaemon", "server"},
                    [last, lock](std::string l) {
                        std::lock_guard<std::mutex> g(*lock);
                        if (!l.empty()) *last = std::move(l);
                    },
                    [](int, bool) {}))
                return fail("adb could not start: " + server->why());
            for (int i = 0; i < 100 && !stopping(); i++) {  // (10 seconds)
                if (server_listening()) {
                    mServer = std::move(server);
                    return true;
                }
                if (!server->running()) break;
                std::this_thread::sleep_for(std::chrono::milliseconds(100));
            }
            if (stopping()) return false;
            std::lock_guard<std::mutex> g(*lock);
            if (attempt == 1 || server->running())
                return fail("adb's server did not start" + (last->empty() ? std::string(".") : ": " + *last));
            std::this_thread::sleep_for(std::chrono::milliseconds(500));  // (the port the old one had, let go)
        }
        return false;
    }

    // The one phone plugged in and allowed: its serial, and its model in words.
    bool find_phone(std::string& serial, std::string& model) {
        line("Looking for your phone");
        const Run r = adb({"devices", "-l"});
        if (!r.ok()) return fail("adb could not list the phones: " + r.last());
        int ready = 0, waiting = 0, offline = 0;
        for (const std::string& l : r.lines) {
            std::istringstream in(l);
            std::string id, state, word;
            if (!(in >> id >> state) || id == "List" || id[0] == '*') continue;
            if (state == "device") {
                ready++;
                serial = id;
                model.clear();
                while (in >> word)
                    if (word.rfind("model:", 0) == 0) model = word.substr(6);
                for (char& c : model)
                    if (c == '_') c = ' ';
            } else if (state == "unauthorized") {
                waiting++;
            } else {
                offline++;
            }
        }
        if (ready > 1) return fail("More than one phone is plugged in. Unplug the others, then try again.");
        if (ready == 0 && waiting > 0)
            return fail("Your phone asks \"Allow USB debugging?\": tap Allow on it, then try again.");
        if (ready == 0 && offline > 0)
            return fail("Your phone does not answer. Unplug it and plug it in again, then try again.");
#ifdef _WIN32
        const char* driver = " Some phones also need their maker's USB driver on Windows.";
#else
        const char* driver = "";
#endif
        if (ready == 0)
            return fail("No phone found. Plug it in with a USB cable and turn on USB debugging (Settings, About "
                        "phone: tap Build number 7 times; then Developer options, USB debugging), then try again." +
                        std::string(driver));
        relines("Found " + (model.empty() ? serial : model));
        return true;
    }

    // The app, with its permissions; files access too (Android 11 and later ask for it on a page of their own).
    bool install(const std::string& serial, const fs::path& apk) {
        line("Installing the app");
        const Run r = adb({"-s", serial, "install", "-r", "-g", path_utf8(apk)});
        if (!r.ok() || !r.says("Success")) {
            if (r.says("INSTALL_FAILED_UPDATE_INCOMPATIBLE"))
                return fail("Another build of the app is on your phone. Uninstall " DES_PRODUCT_NAME
                            " there (your saves stay), then try again.");
            if (r.says("INSTALL_FAILED_INSUFFICIENT_STORAGE"))
                return fail("Your phone has no room for the app. Free some space, then try again.");
            if (r.says("INSTALL_FAILED_USER_RESTRICTED") || r.says("INSTALL_FAILED_ABORTED"))
                return fail("Your phone refused the install. Some phones (Xiaomi's) also need \"Install via USB\" "
                            "turned on in Developer options; or tap Install on the phone if it asks. Then try again.");
            return fail("The app could not be installed: " + r.last());
        }
        adb({"-s", serial, "shell", "appops", "set", "--uid", kPackage, "MANAGE_EXTERNAL_STORAGE", "allow"});
        return true;
    }

    // `local`'s entries into `remote` (made first), each on its own; folders `depth` levels further down too, so a
    // big folder shows how far it has got. `what` names it in the line; `done` counts the bytes sent.
    bool push_tree(const std::string& serial, const fs::path& local, const std::string& remote, int depth,
                   const std::string& what, unsigned long long total, unsigned long long& done) {
        if (!adb({"-s", serial, "shell", "mkdir -p " + quoted(remote)}).ok())
            return fail("A folder could not be made on your phone: " + remote);
        std::error_code ec;
        std::vector<fs::directory_entry> entries;
        for (fs::directory_iterator it(local, ec), end; !ec && it != end; it.increment(ec)) entries.push_back(*it);
        for (const fs::directory_entry& e : entries) {
            if (stopping()) return false;
            const std::string name = path_generic_utf8(e.path().filename());
            if (depth > 0 && e.is_directory(ec)) {
                if (!push_tree(serial, e.path(), remote + "/" + name, depth - 1, what, total, done)) return false;
                continue;
            }
            const Run r = adb({"-s", serial, "push", path_utf8(e.path()), remote + "/"});
            if (stopping()) return false;
            if (!r.ok()) {
                if (r.says("No space left")) return fail("Your phone is full. Free some space, then try again.");
                return fail(what + " could not be copied: " + r.last());
            }
            done += tally(e.path()).bytes;
            if (total > 500000000ull) relines(what + ": " + gigabytes(done) + " of " + gigabytes(total));
        }
        return true;
    }

    // The game's PS3_GAME is on the phone already: the same PARAM.SFO and as many files.
    bool game_there(const std::string& serial, const fs::path& disc, const Tally& t) {
        const std::string there = std::string(kPhone) + "/game/PS3_GAME";
        const Run r = adb({"-s", serial, "shell",
                           "echo size=$(stat -c %s " + quoted(there + "/PARAM.SFO") +
                               " 2>/dev/null) files=$(find " + quoted(there) + " -type f 2>/dev/null | wc -l)"});
        const std::string want =
            "size=" + std::to_string(size_of(disc / "PARAM.SFO")) + " files=" + std::to_string(t.files);
        return r.ok() && r.last() == want;
    }

    void run() {
        if (const std::vector<std::string> need = missing(); !need.empty()) {
            std::string all;
            for (const std::string& n : need) all += (all.empty() ? "" : ", ") + n;
            fail("Not found: " + all + ".");
            return;
        }
        const fs::path dir = folder();
        const fs::path inputs = setup::data_dir() / "inputs";
        const fs::path game = setup::launch_state().game;

        line("Looking for adb");
        mAdb = find_adb();
        if (mAdb.empty() && !download_adb()) return idle_if_stopped();
        // (the path in the log only: on the page it would show the account's name in a shared screenshot)
        std::fprintf(stderr, "[android] adb: %s\n", path_utf8(mAdb).c_str());
        relines(mAdb == tools_dir() / "platform-tools" / kAdb ? "Using adb (Google's, downloaded by setup)"
                                                             : "Using the adb already on this PC");
        if (!start_server()) return idle_if_stopped();

        std::string serial, model;
        if (!find_phone(serial, model) || !install(serial, dir / "des_app.apk")) return idle_if_stopped();

        unsigned long long done = 0;
        line("Copying the game's code for phones");
        const std::string phone = kPhone;
        if (!adb({"-s", serial, "shell", "mkdir -p " + quoted(phone)}).ok())
            return (void)fail("A folder could not be made on your phone: " + phone);
        // The module's stamp (des_game.stamp, docs/203 s10) goes after the module, and the old one is removed first:
        // a send cut off in between leaves a module without a stamp, which the app refuses (moduleProblem) rather
        // than run it with another version's.
        if (const Run r = adb({"-s", serial, "shell", "rm -f " + quoted(phone + "/des_game.stamp")}); !r.ok())
            return (void)fail("The game's code could not be copied: " + r.last());
        if (const Run r = adb({"-s", serial, "push", path_utf8(dir / "des_game.so"), phone + "/des_game.so"});
            !r.ok())
            return (void)fail("The game's code could not be copied: " + r.last());
        if (const Run r = adb({"-s", serial, "push", path_utf8(dir / "des_game.stamp"), phone + "/des_game.stamp"});
            !r.ok())
            return (void)fail("The game's code could not be copied: " + r.last());
        if (is_dir(dir / "pso_index") &&
            !push_tree(serial, dir / "pso_index", phone + "/pso_index", 0, "The pipeline lists", 0, done))
            return idle_if_stopped();
        // The shaders are one compressed file (thousands of small ones cost about 20 ms each over USB); the app
        // unpacks it into its own folder when it changes.
        if (is_file(dir / "spv.zip")) {
            line("Copying the shaders");
            if (const Run r = adb({"-s", serial, "push", path_utf8(dir / "spv.zip"), phone + "/spv.zip"}); !r.ok()) {
                if (stopping()) return idle_if_stopped();
                if (r.says("No space left")) return (void)fail("Your phone is full. Free some space, then try again.");
                return (void)fail("The shaders could not be copied: " + r.last());
            }
            done += size_of(dir / "spv.zip");
        }
        line("Copying setup's prepared files");
        if (!push_tree(serial, inputs, phone + "/inputs", 0, "Setup's prepared files", 0, done))
            return idle_if_stopped();

        // Only what the game reads: PS3_GAME, and PS3_DISC.SFB when the copy has it (not whatever else the player's
        // folder holds).
        line("Checking the game on your phone");
        const fs::path disc = game / "PS3_GAME";
        const Tally t = tally(disc);
        if (game_there(serial, disc, t)) {
            relines("The game is on your phone already");
        } else {
            done = 0;
            relines("Copying the game: " + gigabytes(0) + " of " + gigabytes(t.bytes));
            // (each of PS3_GAME's entries and of its folders' on its own: one push of the whole 13,000-file folder
            // says nothing until its end)
            if (!push_tree(serial, disc, phone + "/game/PS3_GAME", 1, "Copying the game", t.bytes, done))
                return idle_if_stopped();
            if (is_file(game / "PS3_DISC.SFB")) {
                if (const Run r = adb({"-s", serial, "push", path_utf8(game / "PS3_DISC.SFB"), phone + "/game/"});
                    !r.ok())
                    return (void)fail("Copying the game could not be finished: " + r.last());
            }
            relines("Copied the game (" + gigabytes(t.bytes) + ")");
        }

        line("Starting the app on your phone");
        const Run a = adb({"-s", serial, "shell", "cmd", "package", "resolve-activity", "--brief", kPackage});
        std::string activity = a.last();
        if (!a.ok() || activity.find('/') == std::string::npos) activity = std::string(kPackage) + "/.GameActivity";
        adb({"-s", serial, "shell", "am", "start", "-n", activity});
        relines("Done. The game starts on your phone; you can unplug it.");
        mState = State::Done;
    }

    void idle_if_stopped() {
        if (stopping()) mState = State::Idle;
    }

    std::atomic<State> mState{State::Idle};
    std::atomic<bool> mStopping{false};
    std::mutex mLock;  // mLines, mChild
    std::vector<std::string> mLines;
    ChildProcess* mChild = nullptr;  // the adb run on the thread, which stop() ends
    std::unique_ptr<ChildProcess> mServer;  // adb's server when this page started it
    fs::path mAdb;
    setup::HttpDownload mHttp;
    std::thread mThread;
};

Job& job() {
    static Job j;  // (its end at exit ends the server and joins the thread)
    return j;
}

}  // namespace

fs::path folder() {
    const fs::path& data = setup::data_dir();
    return data.empty() ? fs::path() : data / "android";
}

bool available() {
    const fs::path f = folder();
    return !f.empty() && is_dir(f);
}

std::vector<std::string> missing() {
    std::vector<std::string> out;
    const fs::path f = folder();
    if (!is_file(f / "des_app.apk")) out.push_back("the Android app (des_app.apk)");
    if (!is_file(f / "des_game.so")) out.push_back("the game's code for phones (des_game.so)");
    if (!is_file(f / "des_game.stamp"))
        out.push_back("the version of the game's code for phones (des_game.stamp; run setup again)");
    if (!is_file(setup::data_dir() / "inputs" / "PS3_GAME" / "USRDIR" / "EBOOT.elf"))
        out.push_back("setup's prepared files (run setup first)");
    const fs::path game = setup::launch_state().game;
    if (game.empty() || !is_file(game / "PS3_GAME" / "PARAM.SFO")) out.push_back("the game folder setup was given");
    return out;
}

void start() {
    job().start();
}

void stop() {
    job().stop();
}

Status status() {
    return job().status();
}

}  // namespace ui::android_send

#else  // (Android: the phone is where it goes)

namespace ui::android_send {
std::filesystem::path folder() {
    return {};
}
bool available() {
    return false;
}
std::vector<std::string> missing() {
    return {};
}
void start() {}
void stop() {}
Status status() {
    return {};
}
}  // namespace ui::android_send

#endif
