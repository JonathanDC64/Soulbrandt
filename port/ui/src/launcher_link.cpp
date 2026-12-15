// RecompLauncher's achievements channel (docs/206): see launcher_link.hpp.
#include "launcher_link.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstring>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>
#include <windows.h>
#ifdef _MSC_VER
#pragma comment(lib, "ws2_32.lib")
#endif
#else
#include <cerrno>
#include <fcntl.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>
#endif

namespace ui::launcher {

// ---- RL_SESSION ----

bool parse_session(std::string_view text, Session& out) {
    out = Session{};
    while (!text.empty() && (text.back() == '\r' || text.back() == '\n' || text.back() == ' ')) text.remove_suffix(1);
    while (!text.empty() && text.front() == ' ') text.remove_prefix(1);
    if (text.empty()) return false;
    if (text.substr(0, 4) == "tcp:") {
        const std::string_view rest = text.substr(4);
        const size_t colon = rest.find(':');
        if (colon == std::string_view::npos || colon == 0 || colon > 5 || colon + 1 >= rest.size()) return false;
        int port = 0;
        for (const char c : rest.substr(0, colon)) {
            if (c < '0' || c > '9') return false;
            port = port * 10 + (c - '0');
        }
        if (port < 1 || port > 65535) return false;
        out.kind = Session::kTcp;
        out.port = port;
        out.key = std::string(rest.substr(colon + 1));
        return true;
    }
    // A pipe: \\.\pipe\<name>, or the same with forward slashes.
    static const char* const kPrefixes[] = {"\\\\.\\pipe\\", "//./pipe/"};
    for (const char* prefix : kPrefixes) {
        const size_t n = std::strlen(prefix);
        if (text.size() > n && text.substr(0, n) == prefix) {
            out.kind = Session::kPipe;
            out.path = "\\\\.\\pipe\\" + std::string(text.substr(n));
            return true;
        }
    }
    out.kind = Session::kSocket;
    out.path = std::string(text);
    return true;
}

// ---- The lines ----

std::string json_escape(std::string_view s) {
    std::string out;
    out.reserve(s.size() + 8);
    for (const char ch : s) {
        const unsigned char c = static_cast<unsigned char>(ch);
        switch (c) {
        case '"': out += "\\\""; break;
        case '\\': out += "\\\\"; break;
        case '\n': out += "\\n"; break;
        case '\r': out += "\\r"; break;
        case '\t': out += "\\t"; break;
        default:
            if (c < 0x20) {
                char hex[8];
                std::snprintf(hex, sizeof hex, "\\u%04x", c);
                out += hex;
            } else {
                out += ch;
            }
        }
    }
    return out;
}

std::string hello_json(std::string_view version) {
    return "{\"t\":\"hello\",\"sdk\":1,\"console\":\"ps3\",\"memory\":false,\"game\":\"soulbrandt\",\"version\":\"" +
           json_escape(version) + "\"}";
}

std::string native_list_json(const std::vector<NativeTrophy>& trophies) {
    std::vector<const NativeTrophy*> sorted;
    for (const NativeTrophy& t : trophies)
        if (t.grade != 1) sorted.push_back(&t);  // (the platinum is not on the list: finishing it earns Mastered)
    std::stable_sort(sorted.begin(), sorted.end(),
                     [](const NativeTrophy* a, const NativeTrophy* b) { return a->id < b->id; });
    std::string out = "{\"t\":\"native_list\",\"achievements\":[";
    bool first = true;
    for (const NativeTrophy* t : sorted) {
        if (!first) out += ',';
        first = false;
        const int score = t->grade == 2 ? 90 : t->grade == 3 ? 30 : 15;  // (PSN's own values: the launcher buckets them)
        out += "{\"id\":" + std::to_string(t->id) + ",\"title\":\"" + json_escape(t->title) + "\",\"description\":\"" +
               json_escape(t->description) + "\",\"gamerscore\":" + std::to_string(score) + "}";
    }
    out += "]}";
    return out;
}

std::string native_json(int id, bool earlier) {
    return "{\"t\":\"native\",\"id\":" + std::to_string(id) + (earlier ? ",\"earlier\":true}" : "}");
}

std::string casual_json(std::string_view reason) {
    return "{\"t\":\"casual\",\"reason\":\"" + json_escape(reason) + "\"}";
}

std::vector<int> earlier_ids(const std::vector<NativeTrophy>& trophies, const std::vector<int>& live) {
    std::vector<int> out;
    for (const NativeTrophy& t : trophies) {
        if (!t.unlocked || t.grade == 1) continue;
        if (std::find(live.begin(), live.end(), t.id) != live.end()) continue;
        out.push_back(t.id);
    }
    std::sort(out.begin(), out.end());
    return out;
}

// ---- One connection, never waiting for long ----

namespace {

constexpr size_t kMaxQueued = 4096;      // (lines kept while the launcher is away; a set has at most 128 trophies)
constexpr size_t kMaxLine = 1 << 20;     // the longest line read (a list can be long); longer ones are skipped
constexpr int kRetryMs = 2000;           // between looks for the launcher
constexpr int kTickMs = 20;              // the worker's wait while a line waits for room in the connection
constexpr int kIdleMs = 100;             // its wait with nothing to write (a new line wakes it at once)
constexpr int kConnectMs = 500;          // the longest one look for the launcher may take
constexpr unsigned kLoggedLosses = 3;    // a launcher that keeps closing the connection fills no log: lines stop here

#ifdef _WIN32
using Sock = SOCKET;
const Sock kNoSock = INVALID_SOCKET;
#else
using Sock = int;
const Sock kNoSock = -1;
#endif

void close_sock(Sock s) {
#ifdef _WIN32
    closesocket(s);
#else
    ::close(s);
#endif
}

void make_nonblocking(Sock s) {
#ifdef _WIN32
    u_long on = 1;
    ioctlsocket(s, FIONBIO, &on);
#else
    const int flags = fcntl(s, F_GETFL, 0);
    if (flags >= 0) fcntl(s, F_SETFL, flags | O_NONBLOCK);
#endif
}

// connect() that never holds the worker long: the socket is non-blocking first, and a connection still being made
// gets kConnectMs. A refused one fails at once, and a Unix socket whose launcher has no room for it yet (EAGAIN) is
// a miss like any other: the next look comes kRetryMs later.
bool connect_soon(Sock s, const sockaddr* a, int len) {
    make_nonblocking(s);
    if (::connect(s, a, len) == 0) return true;
#ifdef _WIN32
    if (WSAGetLastError() != WSAEWOULDBLOCK) return false;
    fd_set w, e;
    FD_ZERO(&w);
    FD_ZERO(&e);
    FD_SET(s, &w);
    FD_SET(s, &e);
    timeval tv{};
    tv.tv_usec = kConnectMs * 1000;
    if (select(0, nullptr, &w, &e, &tv) != 1 || FD_ISSET(s, &e)) return false;
#else
    if (errno != EINPROGRESS && errno != EINTR) return false;
    pollfd p{};
    p.fd = s;
    p.events = POLLOUT;
    if (::poll(&p, 1, kConnectMs) != 1) return false;
#endif
    int err = 0;
#ifdef _WIN32
    int elen = sizeof err;
#else
    socklen_t elen = sizeof err;
#endif
    return getsockopt(s, SOL_SOCKET, SO_ERROR, reinterpret_cast<char*>(&err), &elen) == 0 && err == 0;
}

#ifdef _WIN32
bool wsa_ready() {
    static const bool ok = [] {
        WSADATA d;
        return WSAStartup(MAKEWORD(2, 2), &d) == 0;
    }();
    return ok;
}
#endif

class Conn {
public:
    Conn() = default;
    Conn(const Conn&) = delete;
    Conn& operator=(const Conn&) = delete;
    ~Conn() { close(); }

    bool is_open() const {
#ifdef _WIN32
        return mPipe != INVALID_HANDLE_VALUE || mSock != kNoSock;
#else
        return mSock != kNoSock;
#endif
    }

    bool open(const Session& s) {
        close();
        if (s.kind == Session::kTcp) return open_tcp(s.port);
#ifdef _WIN32
        if (s.kind == Session::kPipe) return open_pipe(s.path);
#else
        if (s.kind == Session::kSocket) return open_unix(s.path);
#endif
        return false;
    }

    // Bytes written, 0 when it would wait, -1 when the connection is gone.
    int write_some(const char* p, size_t n) {
#ifdef _WIN32
        if (mPipe != INVALID_HANDLE_VALUE) return pipe_io(true, const_cast<char*>(p), n);
        const int r = ::send(mSock, p, static_cast<int>(n), 0);
        if (r == SOCKET_ERROR) return WSAGetLastError() == WSAEWOULDBLOCK ? 0 : -1;
        return r;
#else
#ifdef MSG_NOSIGNAL
        const int flags = MSG_NOSIGNAL;
#else
        const int flags = 0;  // (the Mac: SO_NOSIGPIPE on the socket)
#endif
        const ssize_t r = ::send(mSock, p, n, flags);
        if (r < 0) return (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR) ? 0 : -1;
        return static_cast<int>(r);
#endif
    }

    // Bytes read, 0 when there is nothing yet, -1 when the connection is gone.
    int read_some(char* p, size_t n) {
#ifdef _WIN32
        if (mPipe != INVALID_HANDLE_VALUE) {
            DWORD avail = 0;
            if (!PeekNamedPipe(mPipe, nullptr, 0, nullptr, &avail, nullptr)) return -1;
            if (avail == 0) return 0;
            return pipe_io(false, p, avail < n ? avail : n);
        }
        const int r = ::recv(mSock, p, static_cast<int>(n), 0);
        if (r == 0) return -1;
        if (r == SOCKET_ERROR) return WSAGetLastError() == WSAEWOULDBLOCK ? 0 : -1;
        return r;
#else
        const ssize_t r = ::recv(mSock, p, n, 0);
        if (r == 0) return -1;
        if (r < 0) return (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR) ? 0 : -1;
        return static_cast<int>(r);
#endif
    }

    void close() {
#ifdef _WIN32
        if (mPipe != INVALID_HANDLE_VALUE) CloseHandle(mPipe);
        mPipe = INVALID_HANDLE_VALUE;
        if (mEvent) CloseHandle(mEvent);
        mEvent = nullptr;
#endif
        if (mSock != kNoSock) close_sock(mSock);
        mSock = kNoSock;
    }

private:
    bool open_tcp(int port) {
#ifdef _WIN32
        if (!wsa_ready()) return false;
#endif
        const Sock s = ::socket(AF_INET, SOCK_STREAM, 0);
        if (s == kNoSock) return false;
        sockaddr_in a{};
        a.sin_family = AF_INET;
        a.sin_port = htons(static_cast<unsigned short>(port));
        a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        if (!connect_soon(s, reinterpret_cast<const sockaddr*>(&a), static_cast<int>(sizeof a))) {
            close_sock(s);
            return false;
        }
        no_sigpipe(s);
        mSock = s;
        return true;
    }

    static void no_sigpipe(Sock s) {
#ifdef SO_NOSIGPIPE
        const int on = 1;
        setsockopt(s, SOL_SOCKET, SO_NOSIGPIPE, reinterpret_cast<const char*>(&on), sizeof on);
#else
        (void)s;
#endif
    }

#ifdef _WIN32
    bool open_pipe(const std::string& path) {
        const std::wstring w(path.begin(), path.end());  // (the pipe names are ASCII)
        // A busy pipe gets three looks, each after a wait of at most 500 ms for a free instance (the launcher keeps a
        // spare one, made a moment after the last was taken). Identification only: the launcher cannot act as us.
        HANDLE h = INVALID_HANDLE_VALUE;
        for (int tries = 0;; tries++) {
            h = CreateFileW(w.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING,
                            FILE_FLAG_OVERLAPPED | SECURITY_SQOS_PRESENT | SECURITY_IDENTIFICATION, nullptr);
            if (h != INVALID_HANDLE_VALUE || GetLastError() != ERROR_PIPE_BUSY || tries == 2) break;
            WaitNamedPipeW(w.c_str(), 500);
        }
        if (h == INVALID_HANDLE_VALUE) return false;
        mEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        if (!mEvent) {
            CloseHandle(h);
            return false;
        }
        mPipe = h;
        return true;
    }

    // One overlapped read or write, given 200 ms: bytes done (0 when it did not finish), -1 when the pipe is gone.
    int pipe_io(bool write, char* p, size_t n) {
        OVERLAPPED ov{};
        ov.hEvent = mEvent;
        ResetEvent(mEvent);
        const DWORD len = static_cast<DWORD>(n);
        const BOOL ok = write ? WriteFile(mPipe, p, len, nullptr, &ov) : ReadFile(mPipe, p, len, nullptr, &ov);
        DWORD got = 0;
        if (!ok) {
            if (GetLastError() != ERROR_IO_PENDING) return -1;
            if (WaitForSingleObject(mEvent, 200) != WAIT_OBJECT_0) {
                CancelIoEx(mPipe, &ov);
                GetOverlappedResult(mPipe, &ov, &got, TRUE);
                return static_cast<int>(got);
            }
        }
        if (!GetOverlappedResult(mPipe, &ov, &got, FALSE)) return -1;
        return static_cast<int>(got);
    }
#else
    bool open_unix(const std::string& path) {
        sockaddr_un a{};
        if (path.size() >= sizeof a.sun_path) return false;
        const Sock s = ::socket(AF_UNIX, SOCK_STREAM, 0);
        if (s < 0) return false;
        a.sun_family = AF_UNIX;
        std::memcpy(a.sun_path, path.c_str(), path.size() + 1);
        if (!connect_soon(s, reinterpret_cast<const sockaddr*>(&a), static_cast<int>(sizeof a))) {
            close_sock(s);
            return false;
        }
        no_sigpipe(s);
        mSock = s;
        return true;
    }
#endif

    Sock mSock = kNoSock;
#ifdef _WIN32
    HANDLE mPipe = INVALID_HANDLE_VALUE;
    HANDLE mEvent = nullptr;
#endif
};

// "quiet" and the like: the value of a line's "t". Empty when it has none.
std::string line_type(const std::string& line) {
    size_t at = 0;
    while ((at = line.find("\"t\"", at)) != std::string::npos) {
        if (at > 0 && line[at - 1] == '\\') {
            at += 3;
            continue;
        }
        size_t i = at + 3;
        while (i < line.size() && line[i] == ' ') i++;
        if (i >= line.size() || line[i] != ':') {
            at += 3;
            continue;
        }
        i++;
        while (i < line.size() && line[i] == ' ') i++;
        if (i >= line.size() || line[i] != '"') return {};
        const size_t end = line.find('"', i + 1);
        return end == std::string::npos ? std::string() : line.substr(i + 1, end - i - 1);
    }
    return {};
}

}  // namespace

// ---- The link ----

struct Link::State {
    std::mutex m;
    std::condition_variable cv;
    std::deque<std::string> queue;  // the important lines, oldest first
    std::string list;               // the latest native_list
    uint64_t listGen = 0;           // counts the lists set
    bool stop = false;
    std::atomic<bool> connected{false};
    std::atomic<bool> quiet{false};
    std::atomic<unsigned> losses{0};
    Session session;
    std::string hello;
};

bool Link::start(const Session& session, std::string hello) {
    if (mThread.joinable()) return false;
#ifdef _WIN32
    if (session.kind != Session::kPipe && session.kind != Session::kTcp) return false;
#else
    if (session.kind != Session::kSocket && session.kind != Session::kTcp) return false;
#endif
    auto st = std::make_shared<State>();
    st->session = session;
    st->hello = std::move(hello);
    mState = st;
    mThread = std::thread(&Link::run, st);
    return true;
}

void Link::stop() {
    if (mState) {
        {
            std::lock_guard<std::mutex> lock(mState->m);
            mState->stop = true;
        }
        mState->cv.notify_all();
    }
    if (mThread.joinable()) mThread.join();
}

void Link::send_important(std::string line) {
    if (!mState) return;
    {
        std::lock_guard<std::mutex> lock(mState->m);
        if (mState->queue.size() >= kMaxQueued) return;
        mState->queue.push_back(std::move(line));
    }
    mState->cv.notify_all();
}

void Link::set_native_list(std::string line) {
    if (!mState || line.empty()) return;
    {
        std::lock_guard<std::mutex> lock(mState->m);
        mState->list = std::move(line);
        mState->listGen++;
    }
    mState->cv.notify_all();
}

bool Link::connected() const {
    return mState && mState->connected.load(std::memory_order_acquire);
}

bool Link::quiet() const {
    return mState && mState->quiet.load(std::memory_order_acquire);
}

unsigned Link::losses() const {
    return mState ? mState->losses.load(std::memory_order_acquire) : 0;
}

// The worker: connect, write what is waiting (never longer than a moment on one write), read what came, repeat.
void Link::run(std::shared_ptr<State> st) {
    Conn conn;
    std::deque<std::string> prelude;  // this connection's key and hello
    std::string cur;                  // the line being written, with its newline
    size_t off = 0;                   // how much of cur is written
    bool curFromQueue = false;
    uint64_t listSent = 0;
    std::string rbuf;
    bool skipping = false;  // inside a line longer than kMaxLine: dropped up to its newline

    // The next line to write into cur: this connection's own first, then a new list, then the queue's front. A queue
    // line stays in the queue until it is written whole.
    auto next_line = [&]() -> bool {
        if (!prelude.empty()) {
            cur = prelude.front() + "\n";
            prelude.pop_front();
            curFromQueue = false;
            off = 0;
            return true;
        }
        std::lock_guard<std::mutex> lock(st->m);
        if (st->listGen != listSent) {
            cur = st->list + "\n";
            listSent = st->listGen;
            curFromQueue = false;
            off = 0;
            return true;
        }
        if (!st->queue.empty()) {
            cur = st->queue.front() + "\n";
            curFromQueue = true;
            off = 0;
            return true;
        }
        return false;
    };

    for (;;) {
        {
            std::lock_guard<std::mutex> lock(st->m);
            if (st->stop) break;
        }
        if (!conn.is_open()) {
            if (!conn.open(st->session)) {
                std::unique_lock<std::mutex> lock(st->m);
                st->cv.wait_for(lock, std::chrono::milliseconds(kRetryMs), [&] { return st->stop; });
                continue;
            }
            prelude.clear();
            if (st->session.kind == Session::kTcp) prelude.push_back(st->session.key);
            prelude.push_back(st->hello);
            cur.clear();
            off = 0;
            listSent = 0;  // (the launcher sends its list again after each hello, and wants ours again too)
            rbuf.clear();
            skipping = false;
            st->connected.store(true, std::memory_order_release);
            if (st->losses.load(std::memory_order_acquire) < kLoggedLosses)
                std::fprintf(stderr, "[launcher] connected\n");
        }

        bool lost = false;
        bool wrote = false;
        for (int guard = 0; guard < 256 && !lost; guard++) {
            if (cur.empty() && !next_line()) break;
            const int n = conn.write_some(cur.data() + off, cur.size() - off);
            if (n < 0) {
                lost = true;
                break;
            }
            off += static_cast<size_t>(n);
            if (n > 0) wrote = true;
            if (off < cur.size()) break;  // (it would wait: the rest on a later turn)
            if (curFromQueue) {
                std::lock_guard<std::mutex> lock(st->m);
                if (!st->queue.empty()) st->queue.pop_front();
            }
            cur.clear();
            off = 0;
        }

        char tmp[4096];
        while (!lost) {
            const int n = conn.read_some(tmp, sizeof tmp);
            if (n < 0) {
                lost = true;
                break;
            }
            if (n == 0) break;
            for (int i = 0; i < n; i++) {
                const char c = tmp[i];
                if (c == '\n') {
                    if (!skipping && line_type(rbuf) == "quiet") st->quiet.store(true, std::memory_order_release);
                    rbuf.clear();
                    skipping = false;
                } else if (!skipping) {
                    rbuf += c;
                    if (rbuf.size() > kMaxLine) {
                        rbuf.clear();
                        skipping = true;
                    }
                }
            }
        }

        if (lost) {
            conn.close();
            st->connected.store(false, std::memory_order_release);
            st->quiet.store(false, std::memory_order_release);
            const unsigned n = st->losses.fetch_add(1, std::memory_order_acq_rel) + 1;
            if (n <= kLoggedLosses)
                std::fprintf(stderr, "[launcher] connection lost, looking for it again every 2 s%s\n",
                             n == kLoggedLosses ? " (from now on without a line each time)" : "");
            continue;  // (one look at once; a miss waits kRetryMs)
        }
        if (!cur.empty()) {
            // A line waits for room in the connection: look again in a moment.
            std::unique_lock<std::mutex> lock(st->m);
            st->cv.wait_for(lock, std::chrono::milliseconds(kTickMs), [&] { return st->stop; });
        } else if (!wrote) {
            // Nothing to write: sleep until a line comes, or for kIdleMs, then read what the launcher sent.
            std::unique_lock<std::mutex> lock(st->m);
            st->cv.wait_for(lock, std::chrono::milliseconds(kIdleMs),
                            [&] { return st->stop || !st->queue.empty() || st->listGen != listSent; });
        }
    }
    conn.close();
    st->connected.store(false, std::memory_order_release);
    st->quiet.store(false, std::memory_order_release);
}

}  // namespace ui::launcher
