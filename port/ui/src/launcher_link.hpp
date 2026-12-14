// RecompLauncher's achievements channel (docs/206): the connection the launcher opens for a game it started, and the
// lines that go over it. RL_SESSION names where it is: a named pipe on Windows, a Unix socket on Linux and the Mac, or
// "tcp:<port>:<key>" (Android, where the game is an app of its own: 127.0.0.1, the key as the first line). Each message
// is one JSON object on a line, both ways. No trophies and no runtime in this file: tests/launcher_check.cpp links it
// alone against a stand-in for the launcher.
#pragma once

#include <condition_variable>
#include <cstdint>
#include <deque>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace ui::launcher {

// ---- RL_SESSION ----

struct Session {
    enum Kind { kNone, kPipe, kSocket, kTcp };
    Kind kind = kNone;
    std::string path;  // kPipe: \\.\pipe\<name> (a "//./pipe/<name>" is turned into it); kSocket: the socket's path
    int port = 0;      // kTcp
    std::string key;   // kTcp: the first line sent
};
// False for an empty or broken string (out is left kNone).
bool parse_session(std::string_view text, Session& out);

// ---- The lines (no newline at the end) ----

// A JSON string's contents for s: quotes, backslashes and control characters escaped; UTF-8 passes through.
std::string json_escape(std::string_view s);

struct NativeTrophy {
    int id = 0;
    unsigned grade = 4;  // 1 platinum, 2 gold, 3 silver, else bronze
    std::string title;
    std::string description;
    bool unlocked = false;
};

std::string hello_json(std::string_view version);
// The game's trophies, sorted by id, with no platinum (finishing the list earns Mastered); gamerscore is the
// trophy's own PSN value: bronze 15, silver 30, gold 90 (the launcher buckets it to its own scale).
std::string native_list_json(const std::vector<NativeTrophy>& trophies);
std::string native_json(int id, bool earlier);
std::string casual_json(std::string_view reason);
// The ids to send as "earlier": unlocked in the list before it was sent, platinum left out, and not one of live (the
// ids that came through the unlock hook in this session: those go out as plain "native" after the list). By id.
std::vector<int> earlier_ids(const std::vector<NativeTrophy>& trophies, const std::vector<int>& live);

// ---- The connection ----

// One worker thread does all the I/O; the callers (the game's thread, the render thread) only lock a mutex and queue.
// It connects, starts each connection with the key (tcp), hello, the latest native list, then the queued lines in order,
// and looks for the launcher again about every 2 s when the connection is gone. A queued line leaves the queue only
// after it was written whole: one cut off by a broken connection goes again whole on the next.
class Link {
public:
    Link() = default;
    Link(const Link&) = delete;
    Link& operator=(const Link&) = delete;
    ~Link() { stop(); }

    // Starts the worker. False for a session this platform cannot reach (a pipe off Windows, a socket on Windows).
    bool start(const Session& session, std::string hello);
    // Ends the worker and waits for it (tests; the game's link is never stopped: it ends with the process).
    void stop();

    // A line that must arrive (native, casual): kept until written, oldest first.
    void send_important(std::string line);
    // The list sent after each hello, replacing the one before it. Sent at once on a live connection.
    void set_native_list(std::string line);

    bool connected() const;
    // The launcher said "quiet": it shows the toast, so the game hides its own. False again once the connection drops.
    bool quiet() const;
    // How many live connections were lost so far (the test's view of a drop: the link may be back before it looks).
    unsigned losses() const;

private:
    struct State;
    static void run(std::shared_ptr<State> state);
    std::shared_ptr<State> mState;  // (the worker holds it too: nothing it uses dies under it)
    std::thread mThread;
};

}  // namespace ui::launcher
