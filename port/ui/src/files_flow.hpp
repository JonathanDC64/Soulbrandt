// Written for Demon's Souls. What the three engines' files have in common, for the window that says what is going on
// (get_files_window.hpp), the rows' notes (settings_hooks.cpp) and setup's optional "NVIDIA and AMD files" page
// (setup_vendor_window.hpp): the jobs that fetch them (dlss_files.hpp, dlssg_files.hpp, ffx_files.hpp) read the same
// way, the words for what went wrong, and the pick a download is for, which can be hidden (the job goes on) or cancelled
// (the job stops and the setting goes back).
//
// Nothing here starts on its own: start() is called once the player has said yes (and, for NVIDIA's files, accepted the
// licences: nvidia_licence.hpp).
#pragma once

#include <string>
#include <utility>
#include <vector>

namespace ui::files {

// DlssFg: DLSS frame generation on the D3D12 renderer (Streamline's files, dlssg_files.hpp). DlssFgVk: on the Vulkan
// renderer, which loads DLSS's own bridge and NVIDIA's frame generation model beside it: DLSS's job brings both
// (dlss_files.hpp), so it is that job, done once the model is there too.
enum class Kind { Dlss, DlssFg, Fsr, DlssFgVk };

const char* engine_name(Kind kind);    // "DLSS", "DLSS Frame Generation", "FSR 3.1"
const char* window_title(Kind kind);   // "Getting DLSS ready"
const char* window_body(Kind kind);    // the one line under it
bool nvidia(Kind kind);                // NVIDIA's files (their licences come first)

// The job's files are in place / a job for them runs (or waits for the other setup job).
bool present(Kind kind);
bool busy(Kind kind);
// Starts the job. NVIDIA's: the licences are accepted already (nvidia::accepted); the job is given the pinned sum. False
// with `why` (the raw reason, for the log) when it cannot start.
bool start(Kind kind, std::string& why);
// Ends the job. What it fetched stays, and a part file, so the next try carries on from it.
void stop(Kind kind);

struct Progress {
    float fraction = 0;    // 0 to 1
    std::string megabytes; // "23 of 63 MB"
    std::string step;      // "Downloading NVIDIA's files", "Building a small part on this PC"
    bool building = false;
};
Progress progress(Kind kind);
// The line a row's note carries: "23 of 63 MB", then "building a small part on this PC".
std::string row_progress(Kind kind);

// One sentence for the player for whatever went wrong, from the job's own words (which go to the log only). A handful:
// the server could not be reached, a file failed its check, the part built on this PC failed, the disk is full or the
// folder cannot be written to, and one for the rest.
std::string plain_failure(const std::string& raw);

// What the window shows.
struct View {
    enum class State { Running, Done, Failed } state = State::Running;
    Progress progress;
    std::string failure;  // Failed: plain_failure's sentence
};

// A pick of an engine that needs files, from the moment it is made until its job ends. One for each Kind.
class Pick {
public:
    explicit Pick(Kind kind) : mKind(kind) {}

    Kind kind() const { return mKind; }
    // The pick was made (the setting is already changed) while `key` held `before`: Cancel puts that back, but only while
    // the setting still holds what the pick made it; a value the player has chosen since wins. (A second pick of the same
    // files, FSR for the Upscaler and for frame generation, adds its own setting; the job is one.)
    void begin(const std::string& key, const std::string& before);
    // The job ended well, or failed with this sentence (plain_failure's).
    void done();
    void failed(std::string sentence);
    // Nothing is going on for it now: the next pick starts again.
    void reset();

    bool running() const { return mState == State::Running; }
    bool failure_shown() const { return mState == State::Failed; }
    const std::string& failure() const { return mFailure; }
    View view() const;

    // The window asks to be pushed (a pick began and no window is up or was hidden), once the UI is awake.
    bool window_wanted() const { return mWanted && !mUp; }
    void window_opened() { mUp = true; mWanted = false; }
    void window_closed() { mUp = false; }
    bool window_up() const { return mUp; }

    // Hide: the window closes and the job goes on; its note is in the row, and the end in a toast.
    void hide();
    // Cancel: the job stops and each setting the pick changed goes back to what it was. Files already fetched stay, and so
    // does a part file. False when no job was running for it.
    bool cancel();

private:
    enum class State { Idle, Running, Done, Failed };
    Kind mKind;
    State mState = State::Idle;
    struct Restore {
        std::string key, before, mine;  // the value before the pick, and the value the pick made it
    };
    std::vector<Restore> mRestore;
    std::string mFailure;
    bool mWanted = false, mUp = false;
};

Pick& pick(Kind kind);

// Setup's page owns the jobs while it is up: the game's own hooks (settings_hooks.cpp) leave their ends alone.
bool& setup_page_up();

enum class End { None, Done, Failed };
// The job's end, once, as setup's page reads it (dlss::poll, dlssg::poll, ffx::state). `failure`: the sentence.
End poll_end(Kind kind, std::string& failure);

}  // namespace ui::files
