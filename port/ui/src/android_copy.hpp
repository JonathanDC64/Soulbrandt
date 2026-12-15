// Written for Demon's Souls. The "Copy to my phone" button (docs/203 sections 9 and 12): the folder that Prepare for
// Android made, android_send::kFolder, copied onto the phone's internal storage over the USB cable's file transfer
// (MTP). No adb, no USB debugging. The core here knows nothing of the phone's connection: it works through a Target
// (the phone's storage as folders and files) that a Backend finds and opens. The backends: Windows Portable Devices
// (android_copy_wpd.cpp); on Linux the desktop's own phone connection (android_copy_desktop.cpp: the gvfs mount, or
// KDE's kioclient). The player still taps the app on the phone to install it.
//
// What a copy does, in order: the phone's des_game.stamp goes first (a half-made copy never looks finished), then
// everything but the game pack, then the game pack's parts game-1.pack ... game-N.pack, then the stamp last. A part is
// not copied again when the phone has one of the same size with the same first 64 bytes (its header holds the part
// number and the pack's stamp). A part on the phone beyond the PC's last one is deleted. Nothing else on the phone is
// touched. A file that is copied again is deleted first, and a file left half-written by a stop or an error is
// deleted. Free space is checked before anything changes.
#pragma once

#include <array>
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace ui::android_copy {

inline constexpr uint64_t kUnknown = ~uint64_t(0);
inline constexpr size_t kHeadBytes = 64;
using Head = std::array<uint8_t, kHeadBytes>;

struct Entry {
    std::string name;
    uint64_t size = 0;
    bool folder = false;
};

// One storage on the phone. Paths are UTF-8, `/` between parts, relative to the storage's root ("<folder>/
// game-1.pack"). Every call can fail (the cable pulled, the phone locked): false, and the core stops.
class Target {
public:
    virtual ~Target() = default;
    virtual uint64_t free_bytes() = 0;  // kUnknown when the phone does not say
    // The folder's contents; false when there is no such folder.
    virtual bool list(const std::string& dir, std::vector<Entry>& out) = 0;
    // One folder, whose parent exists; true too when it is there already.
    virtual bool make_folder(const std::string& dir) = 0;
    virtual bool remove_file(const std::string& path) = 0;
    // `src` (`size` bytes) as `path`, which is not there. `step` gets the bytes written since its last call and
    // returns false to stop. False when it stopped or failed.
    virtual bool put(const std::string& path, const std::filesystem::path& src, uint64_t size,
                     const std::function<bool(uint64_t)>& step) = 0;
    // The file's first kHeadBytes bytes; false when it has fewer or cannot be read.
    virtual bool read_head(const std::string& path, Head& head) = 0;
};

enum class Problem {
    None,
    NoPhone,       // nothing plugged in, or the phone is on "Charging only"
    NoStorage,     // a phone is found, but shows no storage: locked, or access not allowed
    NoFolderView,  // Linux: the desktop does not show the phone as a folder
    NoSpace,
    Failed,        // the copy stopped on an error (cable pulled?)
    NoSource,      // the folder on this PC is not made
    Cancelled,
};

struct Candidate {
    std::string id;    // the backend's
    std::string name;  // the phone's name, as the player knows it
};

struct Found {
    Problem problem = Problem::None;
    std::vector<Candidate> phones;  // the storage to use for each phone (or each storage, when it cannot be told)
};

class Backend {
public:
    virtual ~Backend() = default;
    virtual Found find() = 0;
    virtual std::unique_ptr<Target> open(const std::string& id) = 0;
};

// The system's: Windows Portable Devices on Windows, the desktop's on Linux, none (null) elsewhere.
std::unique_ptr<Backend> system_backend();
// The Linux desktop's phone connection with the gvfs mounts' folder given (tests point it at a made-up folder).
std::unique_ptr<Backend> desktop_backend(const std::filesystem::path& gvfsRoot, const std::string& mountPrefix = "mtp:");
std::filesystem::path default_gvfs_root();  // $XDG_RUNTIME_DIR/gvfs, else /run/user/<uid>/gvfs

// The pieces of the desktop's `gio` copy, here so the check can reach them.
// "mtp://<host>/<storage>/<path>" for a path in a storage of a gvfs mount ("mtp:host=<host>"), each part
// percent-encoded; empty when the mount's name has no host.
std::string gio_uri(const std::string& mountFolder, const std::string& storage, const std::string& path);
// A `gio copy --progress` line ("Transferred 1.2 MB out of 2.0 GB (...)", in the C locale): the bytes done.
bool parse_gio_progress(const std::string& line, uint64_t& transferred);
// `gio mount -li`'s lines: each phone's name by its host (the "Volume(0): <name>" line, then its "activation_root").
std::map<std::string, std::string> parse_gio_volumes(const std::vector<std::string>& lines);

struct Result {
    Problem problem = Problem::None;
    uint64_t need = 0;  // NoSpace: what the copy needs, and what the phone has
    uint64_t have = 0;
    std::string stopped_at;  // Failed: the file
};
// One plain line for the player.
std::string problem_text(const Result& result);

// The folder on this PC, as files: a path relative to it (`/`), where it is, and its size.
struct SrcFile {
    std::string rel;
    std::filesystem::path path;
    uint64_t size = 0;
};
// Every file under `folder`, sorted by name. False when the folder is not there.
bool scan_source(const std::filesystem::path& folder, std::vector<SrcFile>& out);

struct Step {
    enum class Kind { DeleteStamp, DeleteStale, Copy, Skip, CopyStamp } kind = Kind::Copy;
    std::string rel;  // below the phone's android_send::kFolder
    std::filesystem::path src;
    uint64_t size = 0;
};
struct Plan {
    std::vector<Step> steps;
    uint64_t bytes = 0;  // to copy
    int files = 0;       // to copy
    uint64_t freed = 0;  // what the phone gives back by deleting what is replaced at the top (stale parts, the old stamp)
    bool target_has_folder = false;
};
// The order above, from the PC's files and the phone's folder. `folder` is the folder's name on the phone.
Plan make_plan(const std::vector<SrcFile>& source, Target& phone, const std::string& folder);

struct Progress {
    uint64_t done = 0, total = 0;
    int files_done = 0, files_total = 0;
    std::string current;
};
using ProgressFn = std::function<void(const Progress&)>;
// The copy, here on the calling thread. `cancel` is looked at between steps and while a file is written.
Result run(Target& phone, const std::vector<SrcFile>& source, const std::string& folder, const ProgressFn& progress,
           const std::atomic<bool>& cancel);

// The copy on a thread of its own, for the screen. A call to the phone can wait on the phone for good (its "allow
// access" prompt unanswered), so nothing on the caller's thread ever waits for the thread: the thread's state is shared
// with it, a stopped Copier lets it go, and it ends by itself when its call returns and sees the stop.
class Copier {
public:
    enum class Phase { Idle, Finding, Choosing, Copying, Done, Stopped };
    struct Status {
        Phase phase = Phase::Idle;
        std::vector<std::string> phones;  // Choosing: the names to pick from
        std::string phone;                // Copying: the shown name of the phone copied to
        bool answered = false;            // Copying: the phone has answered the first look at its folder and space
        Progress progress;
        Result result;  // Done (problem None) or Stopped
    };

    // `source`: the folder to copy (its name is android_send::kFolder's).
    Copier(std::unique_ptr<Backend> backend, std::filesystem::path source);
    ~Copier();  // stops the copy and lets its thread go; does not wait for it
    Copier(const Copier&) = delete;
    Copier& operator=(const Copier&) = delete;

    void start();  // find the phone; with one, copy at once, with more, wait in Choosing. A thread still on an earlier
                   // start is stopped and let go
    void choose(size_t index);
    void cancel();
    Status status() const;

private:
    struct State;  // what the thread works on, shared with it
    static void find_thread(std::shared_ptr<State> state);
    static void copy_thread(std::shared_ptr<State> state, std::string id);

    std::shared_ptr<State> mState;
    std::thread mThread;
};

}  // namespace ui::android_copy
