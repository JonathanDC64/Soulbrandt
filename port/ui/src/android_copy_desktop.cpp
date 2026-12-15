// Written for Demon's Souls (android_copy.hpp): the Linux desktop's own phone connection, no libmtp. GNOME and most
// others (gvfs) mount the phone as folders under $XDG_RUNTIME_DIR/gvfs/mtp:host=..., one folder for each storage; the
// copy there is plain file I/O. `gio mount` mounts a phone the desktop lists but has not mounted. KDE has no such
// mount: its kioclient copies a file at a time (no sizes, no reading of a file's start: parts of the game pack are
// copied again each time). The file I/O part builds everywhere, so a made-up folder can pose as a mount in a test; the
// tools run on Linux only. Nothing here installs anything.
#include "android_copy.hpp"

#include "child_process.hpp"
#include "path_utf8.hpp"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdlib>
#include <fstream>
#include <mutex>
#include <system_error>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <unistd.h>
#endif

namespace ui::android_copy {

namespace fs = std::filesystem;

namespace {

fs::path from_utf8(const std::string& s) {
#ifdef _WIN32
    if (s.empty()) return {};
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), int(s.size()), nullptr, 0);
    std::wstring w(size_t(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), int(s.size()), w.data(), n);
    return fs::path(w);
#else
    return fs::path(s);
#endif
}

std::string lower(std::string s) {
    for (char& c : s) c = char(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

std::string percent_decode(const std::string& s) {
    std::string out;
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] == '%' && i + 2 < s.size() && std::isxdigit(static_cast<unsigned char>(s[i + 1])) &&
            std::isxdigit(static_cast<unsigned char>(s[i + 2]))) {
            out += char(std::stoi(s.substr(i + 1, 2), nullptr, 16));
            i += 2;
        } else {
            out += s[i];
        }
    }
    return out;
}

// "mtp:host=Google_Pixel_7_0123" as the player knows the phone: "Google Pixel 7 0123".
std::string phone_name(const std::string& mount) {
    std::string name = mount;
    if (const size_t host = name.find("host="); host != std::string::npos) name = name.substr(host + 5);
    name = percent_decode(name);
    std::replace(name.begin(), name.end(), '_', ' ');
    return name;
}

// ---- the mounted phone as folders ----

class FileTarget : public Target {
public:
    explicit FileTarget(fs::path root) : mRoot(std::move(root)) {}

    uint64_t free_bytes() override {
        std::error_code ec;
        const auto info = fs::space(mRoot, ec);
        return ec || info.available == 0 ? kUnknown : uint64_t(info.available);
    }
    bool list(const std::string& dir, std::vector<Entry>& out) override {
        std::error_code ec;
        out.clear();
        fs::directory_iterator it(mRoot / from_utf8(dir), ec), end;
        if (ec) return false;
        for (; it != end; it.increment(ec)) {
            if (ec) return false;
            std::error_code e2;
            Entry e;
            e.name = path_utf8(it->path().filename());
            e.folder = it->is_directory(e2);
            e.size = e.folder ? 0 : uint64_t(it->file_size(e2));
            out.push_back(std::move(e));
        }
        return !ec;
    }
    bool make_folder(const std::string& dir) override {
        std::error_code ec;
        fs::create_directory(mRoot / from_utf8(dir), ec);
        return !ec && fs::is_directory(mRoot / from_utf8(dir), ec);
    }
    bool remove_file(const std::string& path) override {
        std::error_code ec;
        return fs::remove(mRoot / from_utf8(path), ec) && !ec;
    }
    bool put(const std::string& path, const fs::path& src, uint64_t size, const std::function<bool(uint64_t)>& step) override {
        std::ifstream in(src, std::ios::binary);
        std::ofstream out(mRoot / from_utf8(path), std::ios::binary | std::ios::trunc);
        if (!in || !out) return false;
        std::vector<char> buf(1u << 20);
        uint64_t left = size;
        while (left) {
            const std::streamsize want = std::streamsize(std::min<uint64_t>(left, buf.size()));
            in.read(buf.data(), want);
            if (in.gcount() != want) return false;
            out.write(buf.data(), want);
            if (!out) return false;
            left -= uint64_t(want);
            if (!step(uint64_t(want))) return false;
        }
        out.close();
        return !out.fail();
    }
    bool read_head(const std::string& path, Head& head) override {
        std::ifstream in(mRoot / from_utf8(path), std::ios::binary);
        if (!in) return false;
        in.read(reinterpret_cast<char*>(head.data()), std::streamsize(head.size()));
        return size_t(in.gcount()) == head.size();
    }

private:
    fs::path mRoot;
};

// ---- the tools ----

#ifndef _WIN32
// Runs `program` with `args` (no shell), collecting its lines. false: it did not start or it did not end in
// `timeoutMs`. `stop` (may be empty) is polled: true ends it. `status`: its exit status.
bool run_tool(const std::string& program, const std::vector<std::string>& args, int timeoutMs,
              std::vector<std::string>& lines, int& status, const std::function<bool()>& stop = {}) {
    std::mutex lock;
    std::condition_variable done;
    bool ended = false;
    status = -1;
    lines.clear();
    ChildProcess child;
    const bool started = child.start(
        program, args,
        [&](std::string line) {
            std::lock_guard<std::mutex> l(lock);
            lines.push_back(std::move(line));
        },
        [&](int s, bool) {
            std::lock_guard<std::mutex> l(lock);
            status = s;
            ended = true;
            done.notify_all();
        });
    if (!started) return false;
    std::unique_lock<std::mutex> l(lock);
    for (int waited = 0; !ended; waited += 100) {
        if (waited >= timeoutMs || (stop && stop())) {
            l.unlock();
            child.stop();
            return false;
        }
        done.wait_for(l, std::chrono::milliseconds(100), [&] { return ended; });
    }
    return true;
}

// ---- KDE ----

std::string url_encode(const std::string& s) {
    static const char* const hex = "0123456789ABCDEF";
    std::string out;
    for (unsigned char c : s) {
        if (std::isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~' || c == '/' || c == ':') {
            out += char(c);
        } else {
            out += '%';
            out += hex[c >> 4];
            out += hex[c & 15];
        }
    }
    return out;
}

class KioTarget : public Target {
public:
    KioTarget(std::string tool, std::string base) : mTool(std::move(tool)), mBase(std::move(base)) {}

    uint64_t free_bytes() override { return kUnknown; }
    bool list(const std::string& dir, std::vector<Entry>& out) override {
        std::vector<std::string> lines;
        int status = 0;
        out.clear();
        if (!run_tool(mTool, {"ls", url(dir)}, 60000, lines, status) || status != 0) return false;
        for (const std::string& l : lines)
            if (!l.empty()) out.push_back({l, 0, false});  // (no size or kind in the listing)
        return true;
    }
    bool make_folder(const std::string& dir) override {
        const size_t slash = dir.rfind('/');
        const std::string leaf = slash == std::string::npos ? dir : dir.substr(slash + 1);
        const std::string parent = slash == std::string::npos ? "" : dir.substr(0, slash);
        std::error_code ec;
        const fs::path temp = fs::temp_directory_path(ec) / ("sb-copy-" + std::to_string(getpid())) / from_utf8(leaf);
        fs::create_directories(temp, ec);
        std::vector<std::string> lines;
        int status = 0;
        const bool ok = run_tool(mTool, {"copy", "--overwrite", "--noninteractive", path_utf8(temp), url(parent) + "/"},
                                 60000, lines, status) && status == 0;
        fs::remove_all(temp.parent_path(), ec);
        return ok;
    }
    bool remove_file(const std::string& path) override {
        std::vector<std::string> lines;
        int status = 0;
        return run_tool(mTool, {"remove", url(path)}, 60000, lines, status) && status == 0;
    }
    bool put(const std::string& path, const fs::path& src, uint64_t size, const std::function<bool(uint64_t)>& step) override {
        std::vector<std::string> lines;
        int status = 0;
        const bool ok = run_tool(mTool, {"copy", "--overwrite", "--noninteractive", path_utf8(src), url(path)},
                                 24 * 3600 * 1000, lines, status, [&] { return !step(0); });
        return ok && status == 0 && step(size);
    }
    bool read_head(const std::string&, Head&) override { return false; }  // (so a part is copied again)

private:
    std::string url(const std::string& path) const { return mBase + (path.empty() ? "" : "/" + url_encode(path)); }
    std::string mTool, mBase;
};
#endif  // !_WIN32

class DesktopBackend : public Backend {
public:
    DesktopBackend(fs::path gvfs, std::string prefix) : mGvfs(std::move(gvfs)), mPrefix(std::move(prefix)) {}

    Found find() override {
        Found found;
        bool mounts = scan_gvfs(found);
        if (!found.phones.empty()) return found;
#ifndef _WIN32
        // Listed by the desktop but not mounted: mount it, then look again.
        bool listed = false, haveGio = false;
        {
            std::vector<std::string> lines;
            int status = 0;
            if (run_tool("gio", {"mount", "-li"}, 20000, lines, status) && status == 0) {
                haveGio = true;
                std::vector<std::string> uris;
                for (const std::string& l : lines) {
                    const size_t at = l.find("mtp://");
                    if (at == std::string::npos || l.find("Mount(") != std::string::npos) continue;
                    size_t end = l.find_first_of(" \t", at);
                    std::string uri = l.substr(at, end == std::string::npos ? std::string::npos : end - at);
                    if (std::find(uris.begin(), uris.end(), uri) == uris.end()) uris.push_back(uri);
                }
                listed = !uris.empty();
                for (const std::string& uri : uris) {
                    std::vector<std::string> out;
                    int s = 0;
                    run_tool("gio", {"mount", uri}, 30000, out, s);
                }
            }
        }
        if (listed) {
            mounts = scan_gvfs(found) || mounts;
            if (!found.phones.empty()) return found;
            found.problem = Problem::NoStorage;  // (listed and not mounted: locked, or access not allowed)
            return found;
        }
        if (mounts) {
            found.problem = Problem::NoStorage;
            return found;
        }
        // KDE.
        for (const char* tool : {"kioclient6", "kioclient5", "kioclient"}) {
            std::vector<std::string> devices;
            int status = 0;
            if (!run_tool(tool, {"ls", "mtp:/"}, 30000, devices, status) || status != 0) continue;
            for (const std::string& device : devices) {
                if (device.empty()) continue;
                std::vector<std::string> storages;
                if (!run_tool(tool, {"ls", "mtp:/" + url_encode(device) + "/"}, 30000, storages, status) || status != 0)
                    continue;
                storages.erase(std::remove(storages.begin(), storages.end(), std::string()), storages.end());
                std::vector<std::string> chosen = storages;
                for (const std::string& s : storages) {  // (several: the one with a Download folder)
                    std::vector<std::string> inside;
                    if (storages.size() > 1 && run_tool(tool, {"ls", "mtp:/" + url_encode(device) + "/" + url_encode(s) + "/"},
                                                       30000, inside, status) && status == 0 &&
                        std::find(inside.begin(), inside.end(), "Download") != inside.end()) {
                        chosen = {s};
                        break;
                    }
                }
                for (const std::string& s : chosen)
                    found.phones.push_back({std::string(tool) + "\n" + "mtp:/" + url_encode(device) + "/" + url_encode(s),
                                            chosen.size() > 1 ? device + ", " + s : device});
            }
            if (!found.phones.empty()) return found;
            found.problem = devices.empty() ? Problem::NoPhone : Problem::NoStorage;
            return found;
        }
        found.problem = haveGio ? Problem::NoPhone : Problem::NoFolderView;
        return found;
#else
        found.problem = mounts ? Problem::NoStorage : Problem::NoFolderView;
        return found;
#endif
    }

    std::unique_ptr<Target> open(const std::string& id) override {
#ifndef _WIN32
        if (const size_t nl = id.find('\n'); nl != std::string::npos)
            return std::make_unique<KioTarget>(id.substr(0, nl), id.substr(nl + 1));
#endif
        return std::make_unique<FileTarget>(from_utf8(id));
    }

private:
    // Each mounted phone's storage, as a candidate. True when a phone is mounted (with or without a storage).
    bool scan_gvfs(Found& found) {
        found.phones.clear();
        std::error_code ec;
        bool any = false;
        fs::directory_iterator mount(mGvfs, ec), end;
        if (ec) return false;
        std::vector<fs::path> mounts;
        for (; mount != end; mount.increment(ec)) {
            if (ec) break;
            if (path_utf8(mount->path().filename()).rfind(mPrefix, 0) == 0) mounts.push_back(mount->path());
        }
        std::sort(mounts.begin(), mounts.end());
        for (const fs::path& m : mounts) {
            any = true;
            std::vector<fs::path> storages;
            std::error_code e2;
            for (fs::directory_iterator it(m, e2); !e2 && it != end; it.increment(e2)) {
                std::error_code e3;
                if (it->is_directory(e3)) storages.push_back(it->path());
            }
            std::sort(storages.begin(), storages.end());
            std::vector<fs::path> chosen = storages;
            if (storages.size() > 1) {  // (the one with a Download folder, else the player picks by name)
                std::vector<fs::path> withDownload;
                for (const fs::path& s : storages) {
                    std::error_code e4;
                    for (fs::directory_iterator it(s, e4); !e4 && it != end; it.increment(e4))
                        if (lower(path_utf8(it->path().filename())) == "download") {
                            withDownload.push_back(s);
                            break;
                        }
                }
                if (!withDownload.empty()) chosen = withDownload;
            }
            const std::string phone = phone_name(path_utf8(m.filename()));
            for (const fs::path& s : chosen)
                found.phones.push_back({path_utf8(s), chosen.size() > 1 ? phone + ", " + path_utf8(s.filename()) : phone});
        }
        return any;
    }

    fs::path mGvfs;
    std::string mPrefix;  // (the mounts' names start with it)
};

}  // namespace

fs::path default_gvfs_root() {
#ifdef _WIN32
    return {};
#else
    if (const char* run = std::getenv("XDG_RUNTIME_DIR"); run && *run) return fs::path(run) / "gvfs";
    return fs::path("/run/user") / std::to_string(getuid()) / "gvfs";
#endif
}

std::unique_ptr<Backend> desktop_backend(const fs::path& gvfsRoot, const std::string& mountPrefix) {
    return std::make_unique<DesktopBackend>(gvfsRoot, mountPrefix);
}

#ifndef _WIN32
std::unique_ptr<Backend> system_backend() {
    return desktop_backend(default_gvfs_root());
}
#endif

}  // namespace ui::android_copy
