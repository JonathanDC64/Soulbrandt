// Written for Demon's Souls. The host's own downloads: the first Python's, for a Windows with no curl.exe in its System
// folder (Wine and CrossOver have none), setup_python.cpp; and the menu's pinned files (ffx_files.cpp, the FSR files).
// On Windows WinHTTP, which Windows and Wine both have, doing what the curl line does: https only, TLS 1.2 or later,
// redirects followed but never from https to http, a try that gets nothing for a minute ends, and a stopped try's .part
// file carried on with a Range request (a server that sends the whole file instead starts the file over).
// Elsewhere the system's curl, else wget, else python3 (the first on PATH), with the same options as the first Python's
// download there (setup_python.cpp download, download_other); library() is null there, so that download keeps its own
// order and its own lines.
#pragma once

#include <filesystem>
#include <functional>
#include <mutex>
#include <string>

namespace ui {
class ChildProcess;
}

namespace ui::setup {

#ifndef _WIN32
// A system tool by name, the first on PATH: its absolute folders only (an empty or relative entry means the working
// folder). Without PATH, /usr/bin and /bin. Empty when there is none.
std::filesystem::path path_tool(const char* name);
// The download as the system's own python3 (3.7 or later) does it: python3 -I -c <this> <url> <file>. What the curl
// line does: https only (a redirect elsewhere is refused), TLS 1.2 or later, a minute with no data ends the try, and
// the file carried on from its size with a Range request (a server that sends the whole file instead starts the file
// over). Each piece is flushed, so a bar can follow the file's size. Exit 0 done, 3 the file could not be written, 1
// anything else, with one line on stderr saying what.
extern const char* const kPythonGet;
#endif

class HttpDownload {
public:
    enum class Result { Ok, Failed, Stopped };

    // The library's name for a line ("WinHTTP"), or null where the host has none of its own.
    static const char* library();

    // `url` into `part`, carrying on from the size it has. `each` runs after each piece is written. `stopping` is the
    // caller's stop flag, read once the connection's handles are open, so a stop() just before them is not missed.
    // Runs to its end on the caller's thread.
    Result get(const char* url, const std::filesystem::path& part, const std::function<void()>& each,
               const std::function<bool()>& stopping);
    // Ends a get() at once, from any thread: WinHTTP fails the call it is in when its handle is closed; elsewhere the
    // tool is ended.
    void stop();

    // About the last get(): why it failed, for a FIX line ("HTTP 404", "WinHttpSendRequest: error 12007"); whether the
    // file could not be written (a full disk, most likely); whether it carried on from the .part file.
    const std::string& why() const { return mWhy; }
    bool write_failed() const { return mWriteFailed; }
    bool resumed() const { return mResumed; }

private:
    void close_handles();

    std::mutex mLock;  // the open handles, which stop() closes; the running tool, which stop() ends
    void* mSession = nullptr;  // (HINTERNETs)
    void* mConnect = nullptr;
    void* mRequest = nullptr;
    ChildProcess* mTool = nullptr;  // (off Windows: the curl, wget or python3 a get() is running)
    std::string mWhy;
    bool mWriteFailed = false;
    bool mResumed = false;
};

}  // namespace ui::setup
