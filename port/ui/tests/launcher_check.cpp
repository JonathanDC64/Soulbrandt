// launcher_link.cpp on its own (docs/206): the lines it builds and RL_SESSION's forms, then whole exchanges with a
// stand-in for RecompLauncher on a pipe (Windows), a Unix socket (elsewhere) and 127.0.0.1 (Android's tcp form, on every
// platform), all of this test's own: hello first, the tcp key before it, the lines in order, "quiet", and the
// connection dropped and found again with nothing lost or sent twice. Then the edges: "quiet" split over two reads, a
// line over the read limit, a launcher that is not there yet, a line cut off by a lost connection (it must come again
// whole) and, on Windows, a pipe that is busy. Prints each check; exits 1 if one fails.
//   cmake --build <build> --target launcher_check, then launcher_check
#include "launcher_link.hpp"

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>
#include <windows.h>
#else
#include <csignal>
#include <netinet/in.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>
#endif

using namespace ui::launcher;

namespace {

int sFailed = 0;

void check(bool ok, const char* what) {
    std::printf("%s %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) sFailed++;
}

bool has(const std::string& s, const char* part) { return s.find(part) != std::string::npos; }

// Polls cond until it holds or ms pass.
bool wait_until(const std::function<bool()>& cond, int ms = 3000) {
    const auto end = std::chrono::steady_clock::now() + std::chrono::milliseconds(ms);
    while (!cond()) {
        if (std::chrono::steady_clock::now() > end) return false;
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    return true;
}

#ifdef _WIN32
using Sock = SOCKET;
const Sock kNoSock = INVALID_SOCKET;
void close_sock(Sock s) { closesocket(s); }
#else
using Sock = int;
const Sock kNoSock = -1;
void close_sock(Sock s) { ::close(s); }
#endif

bool wait_readable(Sock s, int ms) {
    fd_set set;
    FD_ZERO(&set);
    FD_SET(s, &set);
    timeval tv{};
    tv.tv_sec = ms / 1000;
    tv.tv_usec = (ms % 1000) * 1000;
    return select(static_cast<int>(s) + 1, &set, nullptr, nullptr, &tv) > 0;
}

struct Got {
    int conn;  // which connection (1, 2, ...) it came on
    std::string line;
};

// The stand-in for the launcher: one client at a time, its lines noted with the connection they came on.
class Server {
public:
    enum Kind { kPipe, kUnix, kTcp };

    ~Server() { shut(); }

    // Before listen_on: small transport buffers, so a big write stays pending (the pipe's, and the tcp receive side's).
    void small_buffers() { mSmall = true; }
    // Ends connection 1 once this many bytes have come on it (a client cut off in the middle of a line).
    void cut_first_after(size_t bytes) { mCutAt = bytes; }

    // The RL_SESSION value to give the client; empty if it could not listen. port: a tcp port to take (0 = any).
    std::string listen_on(Kind kind, const std::string& key, int port = 0) {
        mKind = kind;
        const std::string unique = std::to_string(static_cast<unsigned long>(
#ifdef _WIN32
            GetCurrentProcessId()
#else
            getpid()
#endif
            ));
        std::string session;
        if (kind == kPipe) {
#ifdef _WIN32
            mName = "\\\\.\\pipe\\des-launcher-check-" + unique;
            const std::wstring w(mName.begin(), mName.end());
            mPipe = CreateNamedPipeW(w.c_str(), PIPE_ACCESS_DUPLEX | FILE_FLAG_OVERLAPPED,
                                     PIPE_TYPE_BYTE | PIPE_READMODE_BYTE | PIPE_WAIT, 1, mSmall ? 4096 : 65536,
                                     mSmall ? 4096 : 65536, 0, nullptr);
            mEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
            if (mPipe == INVALID_HANDLE_VALUE || !mEvent) return {};
            session = "//./pipe/des-launcher-check-" + unique;  // (the forward-slash form: the client turns it back)
#endif
        } else if (kind == kUnix) {
#ifndef _WIN32
            const char* tmp = std::getenv("TMPDIR");
            std::string dir = tmp && *tmp ? tmp : "/tmp";
            if (dir.back() != '/') dir += '/';
            mName = dir + "dlc-" + unique + ".sock";
            ::unlink(mName.c_str());
            mListen = ::socket(AF_UNIX, SOCK_STREAM, 0);
            sockaddr_un a{};
            a.sun_family = AF_UNIX;
            if (mName.size() >= sizeof a.sun_path) return {};
            std::snprintf(a.sun_path, sizeof a.sun_path, "%s", mName.c_str());
            if (mListen < 0 || ::bind(mListen, reinterpret_cast<sockaddr*>(&a), sizeof a) != 0 ||
                ::listen(mListen, 1) != 0)
                return {};
            session = mName;
#endif
        } else {
            mListen = ::socket(AF_INET, SOCK_STREAM, 0);
            sockaddr_in a{};
            a.sin_family = AF_INET;
            a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
            a.sin_port = htons(static_cast<unsigned short>(port));
#ifndef _WIN32
            if (port) {
                const int on = 1;
                setsockopt(mListen, SOL_SOCKET, SO_REUSEADDR, &on, sizeof on);
            }
#endif
            if (mSmall) tune(mListen);
            if (mListen == kNoSock || ::bind(mListen, reinterpret_cast<sockaddr*>(&a), sizeof a) != 0 ||
                ::listen(mListen, 1) != 0)
                return {};
#ifdef _WIN32
            int len = sizeof a;
#else
            socklen_t len = sizeof a;
#endif
            if (::getsockname(mListen, reinterpret_cast<sockaddr*>(&a), &len) != 0) return {};
            session = "tcp:" + std::to_string(ntohs(a.sin_port)) + ":" + key;
        }
        mThread = std::thread([this] { loop(); });
        return session;
    }

    void shut() {
        mStop = true;
        if (mThread.joinable()) mThread.join();
        close_all();
        mStop = false;
    }

    void drop() { mDrop = true; }  // ends the connection now (a client is connected)
    void send(const std::string& line) { send_raw(line + "\n"); }
    void send_raw(const std::string& bytes) {  // as it is: no newline added
        std::lock_guard<std::mutex> lock(mLock);
        mOutbox += bytes;
    }
    int connections() const { return mConns; }

    std::vector<Got> lines() {
        std::lock_guard<std::mutex> lock(mLock);
        return mGot;
    }
    // The lines that came on connection conn.
    std::vector<std::string> on(int conn) {
        std::vector<std::string> out;
        for (const Got& g : lines())
            if (g.conn == conn) out.push_back(g.line);
        return out;
    }
    bool wait_lines(int conn, size_t n, int ms = 3000) {
        return wait_until([&] { return on(conn).size() >= n; }, ms);
    }

private:
    void loop() {
        while (!mStop) {
            if (!accept_client(20)) continue;
            const int n = ++mConns;
            if (mSmall && mKind == kTcp) tune(mClient, n == 1 ? 4096 : 1 << 20);  // (later connections: room again)
            std::string buf;
            std::vector<char> tmp(65536);
            size_t total = 0;  // bytes that came on this connection
            size_t from = 0;   // where buf was last searched up to
            while (!mStop && !mDrop) {
                std::string out;
                {
                    std::lock_guard<std::mutex> lock(mLock);
                    out.swap(mOutbox);
                }
                if (!out.empty() && !write_all(out)) break;
                const int r = read_some(tmp.data(), tmp.size(), 10);
                if (r < 0) break;
                buf.append(tmp.data(), static_cast<size_t>(r));
                total += static_cast<size_t>(r);
                size_t p;
                while ((p = buf.find('\n', from)) != std::string::npos) {
                    std::lock_guard<std::mutex> lock(mLock);
                    mGot.push_back({n, buf.substr(0, p)});
                    buf.erase(0, p + 1);
                    from = 0;
                }
                from = buf.size();
                if (n == 1 && mCutAt && total >= mCutAt) break;  // (what is in buf is half a line: gone with it)
            }
            mDrop = false;
            close_client();
        }
    }

#ifdef _WIN32
    bool accept_client(int ms) {
        if (mKind == kPipe) {
            OVERLAPPED ov{};
            ov.hEvent = mEvent;
            ResetEvent(mEvent);
            if (ConnectNamedPipe(mPipe, &ov)) return true;
            const DWORD err = GetLastError();
            if (err == ERROR_PIPE_CONNECTED) return true;
            if (err != ERROR_IO_PENDING) {
                Sleep(ms);
                return false;
            }
            if (WaitForSingleObject(mEvent, ms) == WAIT_OBJECT_0) return true;
            CancelIoEx(mPipe, &ov);
            DWORD got = 0;
            GetOverlappedResult(mPipe, &ov, &got, TRUE);
            return false;
        }
        if (!wait_readable(mListen, ms)) return false;
        mClient = ::accept(mListen, nullptr, nullptr);
        return mClient != kNoSock;
    }
    int read_some(char* p, size_t n, int ms) {  // bytes, 0 for none yet, -1 gone
        if (mKind == kPipe) {
            DWORD avail = 0;
            if (!PeekNamedPipe(mPipe, nullptr, 0, nullptr, &avail, nullptr)) return -1;
            if (avail == 0) {
                Sleep(ms);
                return 0;
            }
            OVERLAPPED ov{};
            ov.hEvent = mEvent;
            ResetEvent(mEvent);
            DWORD got = 0;
            if (!ReadFile(mPipe, p, static_cast<DWORD>(avail < n ? avail : n), nullptr, &ov) &&
                GetLastError() != ERROR_IO_PENDING)
                return -1;
            if (!GetOverlappedResult(mPipe, &ov, &got, TRUE)) return -1;
            return static_cast<int>(got);
        }
        if (!wait_readable(mClient, ms)) return 0;
        const int r = ::recv(mClient, p, static_cast<int>(n), 0);
        return r > 0 ? r : -1;
    }
    bool write_all(const std::string& s) {
        if (mKind == kPipe) {
            OVERLAPPED ov{};
            ov.hEvent = mEvent;
            ResetEvent(mEvent);
            DWORD put = 0;
            if (!WriteFile(mPipe, s.data(), static_cast<DWORD>(s.size()), nullptr, &ov) &&
                GetLastError() != ERROR_IO_PENDING)
                return false;
            return GetOverlappedResult(mPipe, &ov, &put, TRUE) && put == s.size();
        }
        return ::send(mClient, s.data(), static_cast<int>(s.size()), 0) == static_cast<int>(s.size());
    }
    void close_client() {
        if (mKind == kPipe) {
            DisconnectNamedPipe(mPipe);  // (the instance stays for the next connection)
        } else if (mClient != kNoSock) {
            close_sock(mClient);
            mClient = kNoSock;
        }
    }
    void close_all() {
        if (mPipe != INVALID_HANDLE_VALUE) CloseHandle(mPipe);
        mPipe = INVALID_HANDLE_VALUE;
        if (mEvent) CloseHandle(mEvent);
        mEvent = nullptr;
        if (mListen != kNoSock) close_sock(mListen);
        mListen = kNoSock;
        if (mClient != kNoSock) close_sock(mClient);
        mClient = kNoSock;
    }
    HANDLE mPipe = INVALID_HANDLE_VALUE;
    HANDLE mEvent = nullptr;
#else
    bool accept_client(int ms) {
        if (!wait_readable(mListen, ms)) return false;
        mClient = ::accept(mListen, nullptr, nullptr);
        return mClient >= 0;
    }
    int read_some(char* p, size_t n, int ms) {
        if (!wait_readable(mClient, ms)) return 0;
        const ssize_t r = ::recv(mClient, p, n, 0);
        return r > 0 ? static_cast<int>(r) : -1;
    }
    bool write_all(const std::string& s) { return ::send(mClient, s.data(), s.size(), 0) == static_cast<ssize_t>(s.size()); }
    void close_client() {
        if (mClient >= 0) ::close(mClient);
        mClient = -1;
    }
    void close_all() {
        close_client();
        if (mListen >= 0) ::close(mListen);
        mListen = -1;
        if (!mName.empty()) ::unlink(mName.c_str());
    }
#endif

    static void tune(Sock s, int bytes = 4096) {
        setsockopt(s, SOL_SOCKET, SO_RCVBUF, reinterpret_cast<const char*>(&bytes), sizeof bytes);
    }

    Kind mKind = kTcp;
    bool mSmall = false;
    size_t mCutAt = 0;
    std::string mName;
    Sock mListen = kNoSock;
    Sock mClient = kNoSock;
    std::thread mThread;
    std::atomic<bool> mStop{false};
    std::atomic<bool> mDrop{false};
    std::atomic<int> mConns{0};
    std::mutex mLock;
    std::vector<Got> mGot;
    std::string mOutbox;
};

bool contains_line(const std::vector<std::string>& lines, const std::string& line) {
    for (const std::string& l : lines)
        if (l == line) return true;
    return false;
}

int count_lines(const std::vector<std::string>& lines, const std::string& line) {
    int n = 0;
    for (const std::string& l : lines) n += l == line;
    return n;
}

// A whole exchange on one kind of connection.
void exchange(Server::Kind kind, const char* label) {
    std::printf("-- %s --\n", label);
    const std::string key = "k3y-" + std::string(label);
    Server server;
    const std::string text = server.listen_on(kind, key);
    check(!text.empty(), "the stand-in listens");
    if (text.empty()) return;
    Session session;
    check(parse_session(text, session), "RL_SESSION parses");
    Link link;
    check(link.start(session, hello_json("0.9.1-dev")), "the link starts");

    // The first connection: the key (tcp), hello, and the lines in order.
    const size_t first = kind == Server::kTcp ? 1 : 0;  // index of hello
    link.send_important(native_json(10, true));
    link.send_important(casual_json("debug"));
    link.send_important(native_json(11, false));
    check(server.wait_lines(1, first + 4), "the first connection brings its lines");
    std::vector<std::string> one = server.on(1);
    if (kind == Server::kTcp) check(!one.empty() && one[0] == key, "the tcp key is the first line");
    check(one.size() > first && has(one[first], "\"t\":\"hello\"") && has(one[first], "\"sdk\":1") &&
              has(one[first], "\"console\":\"ps3\"") && has(one[first], "\"memory\":false") &&
              has(one[first], "\"game\":\"soulbrandt\"") && has(one[first], "\"version\":\"0.9.1-dev\""),
          "hello comes first, with its fields");
    check(one.size() >= first + 4 && one[first + 1] == native_json(10, true) &&
              one[first + 2] == casual_json("debug") && one[first + 3] == native_json(11, false),
          "important lines arrive in order, after hello");
    check(link.connected(), "the link says it is connected");

    // The list goes right after hello, and again on a live connection when it changes.
    const std::string list1 = native_list_json({{1, 4, "A", "a", false}});
    link.set_native_list(list1);
    check(wait_until([&] { return contains_line(server.on(1), list1); }), "a list goes out on a live connection");

    // quiet, and what is ignored.
    check(!link.quiet(), "not quiet before the launcher says so");
    server.send("{\"t\":\"list\",\"achievements\":[],\"unlocked\":[]}");
    server.send("{\"t\":\"peek\",\"address\":16,\"size\":4,\"seq\":1}");
    server.send("{\"t\":\"something_new\",\"x\":1}");
    server.send("not json at all");
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
    check(!link.quiet() && link.connected(), "list, peek, unknown and garbage lines change nothing");
    server.send("{\"t\":\"quiet\"}");
    check(wait_until([&] { return link.quiet(); }), "quiet sets quiet()");

    // The server drops the connection.
    server.drop();
    check(wait_until([&] { return link.losses() == 1; }), "a dropped connection is seen");
    check(!link.quiet(), "quiet is off again once the connection is gone");
    link.send_important(native_json(12, false));
    link.send_important(native_json(13, false));
    const auto dropped = std::chrono::steady_clock::now();
    check(wait_until([&] { return server.connections() >= 2; }, 3500), "the link connects again");
    const auto took = std::chrono::steady_clock::now() - dropped;
    check(took < std::chrono::milliseconds(3500), "within about 3 s");
    check(server.wait_lines(2, first + 4), "the second connection brings its lines");
    const std::vector<std::string> two = server.on(2);
    if (kind == Server::kTcp) check(!two.empty() && two[0] == key, "the tcp key comes again");
    check(two.size() > first && has(two[first], "\"t\":\"hello\""), "hello comes again, first");
    check(two.size() > first + 1 && two[first + 1] == list1, "then the list again");
    check(two.size() >= first + 4 && two[first + 2] == native_json(12, false) && two[first + 3] == native_json(13, false),
          "then the lines queued meanwhile, in order");
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
    std::vector<std::string> both = server.on(1);
    const std::vector<std::string> again = server.on(2);
    both.insert(both.end(), again.begin(), again.end());
    check(count_lines(both, native_json(10, true)) == 1 && count_lines(both, casual_json("debug")) == 1 &&
              count_lines(both, native_json(11, false)) == 1 && count_lines(both, native_json(12, false)) == 1 &&
              count_lines(both, native_json(13, false)) == 1,
          "no line lost, none sent twice");
    check(link.connected() && !link.quiet(), "connected again, and quiet waits for the new hello's answer");
    link.stop();
    check(!link.connected(), "stop() ends the link");
}

Server::Kind native_kind() {
#ifdef _WIN32
    return Server::kPipe;
#else
    return Server::kUnix;
#endif
}

// The kinds a test runs on, with their names.
struct KindName {
    Server::Kind kind;
    const char* name;
};
const KindName kKinds[] = {{native_kind(), "native"}, {Server::kTcp, "tcp"}};

// Listens, starts the link on it and waits for the first connection. False if any step failed (already reported).
bool open_pair(Server& server, Link& link, Server::Kind kind, const std::string& key) {
    const std::string text = server.listen_on(kind, key);
    Session session;
    const bool ok = !text.empty() && parse_session(text, session) && link.start(session, hello_json("t"));
    check(ok, "the stand-in listens and the link starts");
    if (!ok) return false;
    const bool up = wait_until([&] { return server.connections() >= 1 && link.connected(); });
    check(up, "the link connects");
    return up;
}

// "quiet" cut in two by the transport, with a CRLF ending.
void quiet_split() {
    std::printf("-- quiet in two parts --\n");
    for (const KindName& k : kKinds) {
        Server server;
        Link link;
        if (!open_pair(server, link, k.kind, "k-split")) continue;
        server.send_raw("{\"t\":\"quiet\"");
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
        check(!link.quiet(), "half a quiet line is not quiet yet");
        server.send_raw("}\r\n");
        check(wait_until([&] { return link.quiet(); }), "quiet split over two reads, ending in CRLF, sets quiet()");
        check(link.connected() && link.losses() == 0, "still connected");
        link.stop();
    }
}

// A line over the read limit is skipped (even one that starts like quiet), and the next line still counts.
void long_line() {
    std::printf("-- a line over the limit --\n");
    for (const KindName& k : kKinds) {
        Server server;
        Link link;
        if (!open_pair(server, link, k.kind, "k-long")) continue;
        server.send_raw("{\"t\":\"quiet\",\"pad\":\"" + std::string(size_t(1536) * 1024, 'a') + "\"}\n");
        std::this_thread::sleep_for(std::chrono::milliseconds(150));
        check(!link.quiet(), "the over-long line is skipped, not read");
        server.send("{\"t\":\"quiet\"}");
        check(wait_until([&] { return link.quiet(); }), "the line after it is read: quiet");
        check(link.connected() && link.losses() == 0, "still connected, nothing lost");
        link.stop();
    }
}

// The launcher is not there at first (the port refuses), and then it is.
void late_launcher() {
    std::printf("-- the launcher comes later --\n");
    int port = 0;
    {
        const Sock s = ::socket(AF_INET, SOCK_STREAM, 0);
        sockaddr_in a{};
        a.sin_family = AF_INET;
        a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        a.sin_port = 0;
#ifdef _WIN32
        int len = sizeof a;
#else
        socklen_t len = sizeof a;
#endif
        if (s != kNoSock && ::bind(s, reinterpret_cast<sockaddr*>(&a), sizeof a) == 0 &&
            ::getsockname(s, reinterpret_cast<sockaddr*>(&a), &len) == 0)
            port = ntohs(a.sin_port);
        if (s != kNoSock) close_sock(s);
    }
    check(port != 0, "a free port");
    if (!port) return;
    Session session;
    session.kind = Session::kTcp;
    session.port = port;
    session.key = "k-late";
    Link link;
    check(link.start(session, hello_json("t")), "the link starts");
    std::this_thread::sleep_for(std::chrono::milliseconds(300));
    check(!link.connected() && link.losses() == 0, "refused: not connected, and no loss to report");
    Server server;
    check(!server.listen_on(Server::kTcp, session.key, port).empty(), "the launcher appears on that port");
    // (On Windows a refused connect keeps sending its SYN for about 2 s, so the try under way when the port opens can
    // reach the launcher and then end at the link's 500 ms cap: an empty connection before the one with the lines.)
    int conn = 0;
    check(wait_until(
              [&] {
                  for (int c = 1; c <= server.connections(); c++)
                      if (server.on(c).size() >= 2) {
                          conn = c;
                          return true;
                      }
                  return false;
              },
              4000),
          "the link finds it within its retry");
    const std::vector<std::string> one = server.on(conn);
    check(one.size() >= 2 && one[0] == session.key && has(one[1], "\"t\":\"hello\""), "key first, then hello");
    check(wait_until([&] { return link.connected(); }), "connected");
    link.stop();
}

// A line cut off by a lost connection comes again whole, from its first byte, with nothing of it left over.
void cut_line_again() {
    std::printf("-- a cut-off line goes again whole --\n");
    for (const KindName& k : kKinds) {
#ifdef _WIN32
        // (Windows takes even 8 MiB into a tcp socket at once, so the line counts as written and the cut loses it for
        // good: no way to hold a write pending there. The pipe holds it.)
        if (k.kind == Server::kTcp) continue;
#endif
        const size_t first = k.kind == Server::kTcp ? 1 : 0;  // index of hello
        const std::string key = "k-cut";
        Server server;
        server.small_buffers();
        server.cut_first_after(64 * 1024);
        const std::string text = server.listen_on(k.kind, key);
        Session session;
        Link link;
        const bool ok = !text.empty() && parse_session(text, session) && link.start(session, hello_json("t"));
        check(ok, "the stand-in listens and the link starts");
        if (!ok) continue;
        // (8 MiB: more than the buffers of the connection can swallow before the cut)
        const std::string big = casual_json(std::string(size_t(8) << 20, 'a'));
        const std::string tail = native_json(21, false);
        const std::string list = native_list_json({{1, 4, "A", "a", false}});
        link.set_native_list(list);
        link.send_important(big);
        link.send_important(tail);
        check(wait_until([&] { return link.losses() >= 1; }, 4000), "the cut is seen");
        check(server.wait_lines(2, first + 4, 6000), "the next connection brings its lines");
        // Everything that can still arrive has: the last line is the small one.
        const std::vector<std::string> one = server.on(1);
        const std::vector<std::string> two = server.on(2);
        bool nothing_big_before = true;
        for (const std::string& l : one) nothing_big_before = nothing_big_before && l.size() < 4096;
        check(nothing_big_before, "the first connection never had a whole big line, nor a piece as a line");
        check(two.size() == first + 4, "the second connection has the prelude, the list, the big line and the small one");
        if (two.size() == first + 4) {
            check(first == 0 || two[0] == key, "key first (tcp)");
            check(has(two[first], "\"t\":\"hello\""), "hello first");
            check(two[first + 1] == list, "then the list");
            check(two[first + 2] == big, "the big line, whole and exactly as queued");
            check(two[first + 3] == tail, "then the small line, after it");
        }
        link.stop();
    }
}

#ifdef _WIN32
// The pipe's only instance is taken when the link looks: it waits for it and gets in.
void busy_pipe() {
    std::printf("-- a busy pipe --\n");
    Server server;
    const std::string text = server.listen_on(Server::kPipe, "");
    check(!text.empty(), "the stand-in listens");
    if (text.empty()) return;
    Session session;
    check(parse_session(text, session), "RL_SESSION parses");
    const std::wstring w(session.path.begin(), session.path.end());
    HANDLE dummy = CreateFileW(w.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, 0, nullptr);
    check(dummy != INVALID_HANDLE_VALUE, "a dummy client holds the instance");
    if (dummy == INVALID_HANDLE_VALUE) return;
    check(wait_until([&] { return server.connections() >= 1; }), "the stand-in has taken it");
    Link link;
    check(link.start(session, hello_json("t")), "the link starts");
    std::this_thread::sleep_for(std::chrono::milliseconds(150));
    check(!link.connected(), "busy: not connected yet");
    CloseHandle(dummy);
    check(wait_until([&] { return link.connected() && server.wait_lines(2, 1, 1); }, 3500),
          "the link gets in once the instance is free");
    link.stop();
}
#endif

void builders() {
    std::printf("-- the lines --\n");
    check(json_escape("a\"b\\c\nd\x01") == "a\\\"b\\\\c\\nd\\u0001", "quotes, backslashes, control characters");
    check(json_escape("\xC3\x9Cn\xC3\xAF \xE2\x9C\x93") == "\xC3\x9Cn\xC3\xAF \xE2\x9C\x93", "UTF-8 passes through");
    check(hello_json("1.2") ==
              "{\"t\":\"hello\",\"sdk\":1,\"console\":\"ps3\",\"memory\":false,\"game\":\"soulbrandt\",\"version\":\"1.2\"}",
          "hello");
    check(native_json(5, false) == "{\"t\":\"native\",\"id\":5}", "native");
    check(native_json(5, true) == "{\"t\":\"native\",\"id\":5,\"earlier\":true}", "native, earlier");
    check(casual_json("cheats") == "{\"t\":\"casual\",\"reason\":\"cheats\"}", "casual");

    const std::vector<NativeTrophy> set = {
        {3, 4, "Third \"one\"", "line\nbreak", true},
        {0, 1, "Platinum", "all", false},
        {2, 3, "Second", "s", false},
        {1, 2, "First", "f", true},
    };
    const std::string list = native_list_json(set);
    check(list == "{\"t\":\"native_list\",\"achievements\":["
                  "{\"id\":1,\"title\":\"First\",\"description\":\"f\",\"gamerscore\":90},"
                  "{\"id\":2,\"title\":\"Second\",\"description\":\"s\",\"gamerscore\":30},"
                  "{\"id\":3,\"title\":\"Third \\\"one\\\"\",\"description\":\"line\\nbreak\",\"gamerscore\":15}]}",
          "the list: no platinum, trophy values (gold 90, silver 30, bronze 15), by id, escaped");
    check(native_list_json({}) == "{\"t\":\"native_list\",\"achievements\":[]}", "an empty list");

    // Before the list: 1 and 3 were unlocked; 3 came through the hook in this session; the platinum never goes.
    std::vector<NativeTrophy> split = set;
    split[1].unlocked = true;
    const std::vector<int> earlier = earlier_ids(split, {3});
    check(earlier.size() == 1 && earlier[0] == 1, "earlier: unlocked before, not the live ones, not the platinum");
    check(earlier_ids(set, {}).size() == 2, "earlier: with no live ones, both unlocked trophies");

    Session s;
    check(parse_session("\\\\.\\pipe\\RecompLauncher-ab12", s) && s.kind == Session::kPipe &&
              s.path == "\\\\.\\pipe\\RecompLauncher-ab12",
          "session: a pipe name");
    check(parse_session("//./pipe/RecompLauncher-ab12", s) && s.kind == Session::kPipe &&
              s.path == "\\\\.\\pipe\\RecompLauncher-ab12",
          "session: a pipe name with slashes");
    check(parse_session("/run/user/1000/RecompLauncher-ab12.sock\n", s) && s.kind == Session::kSocket &&
              s.path == "/run/user/1000/RecompLauncher-ab12.sock",
          "session: a socket path");
    check(parse_session("tcp:45821:s3cr:et", s) && s.kind == Session::kTcp && s.port == 45821 && s.key == "s3cr:et",
          "session: tcp, port and key");
    check(!parse_session("", s) && s.kind == Session::kNone, "session: empty");
    check(!parse_session("tcp:0:k", s) && !parse_session("tcp:70000:k", s) && !parse_session("tcp:abc:k", s) &&
              !parse_session("tcp:123", s) && !parse_session("tcp:123:", s),
          "session: broken tcp forms");
}

}  // namespace

int main() {
#ifdef _WIN32
    WSADATA wsa;
    WSAStartup(MAKEWORD(2, 2), &wsa);
#else
    std::signal(SIGPIPE, SIG_IGN);
#endif
    builders();
#ifdef _WIN32
    exchange(Server::kPipe, "pipe");
#else
    exchange(Server::kUnix, "socket");
#endif
    exchange(Server::kTcp, "tcp");
    quiet_split();
    long_line();
    late_launcher();
    cut_line_again();
#ifdef _WIN32
    busy_pipe();
#endif
    std::printf("%s\n", sFailed ? "launcher_check: FAILED" : "launcher_check: all passed");
    return sFailed ? 1 : 0;
}
