// Written for Demon's Souls (android_copy.hpp): the Linux desktop's own phone connection, no libmtp. GNOME and most
// others (gvfs) mount the phone as folders under $XDG_RUNTIME_DIR/gvfs/mtp:host=..., one folder for each storage; the
// listing and reading there is plain file I/O, the writing of a file is `gio copy` (a big file fails through the
// mount; a made-up folder in a test has plain writing). `gio mount` mounts a phone the desktop lists but has not mounted. KDE has no such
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

protected:
    fs::path mRoot;
};

// ---- the tools ----

#ifndef _WIN32
// Runs `program` with `args` (no shell), collecting its lines. false: it did not start or it did not end in
// `timeoutMs`. `stop` (may be empty) is polled: true ends it. `status`: its exit status. `onLine` (may be empty)
// takes each line instead of `lines`, and a lone '\r' ends a line too; `onLine` and `stop` run under one lock.
bool run_tool(const std::string& program, const std::vector<std::string>& args, int timeoutMs,
              std::vector<std::string>& lines, int& status, const std::function<bool()>& stop = {},
              const std::function<void(const std::string&)>& onLine = {}) {
    std::mutex lock;
    std::condition_variable done;
    bool ended = false;
    status = -1;
    lines.clear();
    ChildProcess child;
    child.split_on_cr(bool(onLine));
    const bool started = child.start(
        program, args,
        [&](std::string line) {
            std::lock_guard<std::mutex> l(lock);
            if (onLine) onLine(line);
            else lines.push_back(std::move(line));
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

// A real gvfs mount: its folders as above, but a file goes through `gio copy`. Writing a big file through the FUSE
// mount fails; gio talks to the phone itself and reports its progress.
class GioTarget : public FileTarget {
public:
    GioTarget(fs::path root, std::string mount, std::string storage)
        : FileTarget(std::move(root)), mMount(std::move(mount)), mStorage(std::move(storage)) {}

    bool put(const std::string& path, const fs::path& src, uint64_t size, const std::function<bool(uint64_t)>& step) override {
        std::vector<std::string> lines;
        int status = 0;
        uint64_t seen = 0, reported = 0;  // (the bytes gio says it has sent, and what step() has been told)
        const bool ok = run_tool("env", {"LC_ALL=C", "gio", "copy", "--progress", path_utf8(src), gio_uri(mMount, mStorage, path)},
                                 24 * 3600 * 1000, lines, status,
                                 [&] {
                                     const uint64_t delta = seen - reported;
                                     reported = seen;
                                     return !step(delta);  // (also the stop: step() says no)
                                 },
                                 [&](const std::string& line) {
                                     uint64_t bytes = 0;
                                     if (parse_gio_progress(line, bytes)) seen = std::max(seen, std::min(bytes, size));
                                 });
        return ok && status == 0 && step(size - reported);
    }

private:
    std::string mMount, mStorage;
};
#endif  // !_WIN32

class DesktopBackend : public Backend {
public:
    // `useGio`: the folder is the system's real gvfs one, so files are copied with gio (a made-up one in a test is not).
    DesktopBackend(fs::path gvfs, std::string prefix, bool useGio)
        : mGvfs(std::move(gvfs)), mPrefix(std::move(prefix)), mUseGio(useGio) {}

    Found find() override {
        Found found;
        mNamesLoaded = false;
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
                std::vector<std::string> internal;
                for (const std::string& s : storages)
                    if (lower(s).find("internal") != std::string::npos) internal.push_back(s);
                if (storages.size() > 1 && internal.size() == 1) chosen = internal;  // (the one called internal)
                for (const std::string& s : storages) {  // (else the one with a Download folder)
                    std::vector<std::string> inside;
                    if (chosen.size() > 1 && run_tool(tool, {"ls", "mtp:/" + url_encode(device) + "/" + url_encode(s) + "/"},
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
        if (mUseGio && have_gio()) {
            const fs::path root = from_utf8(id);
            const std::string mount = path_utf8(root.parent_path().filename());
            if (mount.find("host=") != std::string::npos)
                return std::make_unique<GioTarget>(root, mount, path_utf8(root.filename()));
        }
#endif
        return std::make_unique<FileTarget>(from_utf8(id));
    }

private:
#ifndef _WIN32
    bool have_gio() {
        if (mHaveGio < 0) {
            std::vector<std::string> lines;
            int status = 0;
            mHaveGio = run_tool("gio", {"version"}, 10000, lines, status) && status == 0 ? 1 : 0;
        }
        return mHaveGio > 0;
    }
#endif
    // The phone's name as the desktop shows it ("Retroid Pocket 4 Pro"), by the mount's host; the one from the folder's
    // name when gio does not know it.
    std::string name_of(const std::string& mount) {
        const size_t at = mount.find("host=");
#ifndef _WIN32
        if (mUseGio && at != std::string::npos) {
            if (!mNamesLoaded) {
                std::vector<std::string> lines;
                int status = 0;
                mNames.clear();
                if (run_tool("gio", {"mount", "-li"}, 20000, lines, status) && status == 0) mNames = parse_gio_volumes(lines);
                mNamesLoaded = true;
            }
            const auto it = mNames.find(percent_decode(mount.substr(at + 5)));
            if (it != mNames.end() && !it->second.empty()) return it->second;
        }
#endif
        return phone_name(mount);
    }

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
            std::vector<fs::path> internal;
            for (const fs::path& s : storages)
                if (lower(path_utf8(s.filename())).find("internal") != std::string::npos) internal.push_back(s);
            if (storages.size() > 1 && internal.size() == 1) {
                chosen = internal;  // (the one called internal)
            } else if (storages.size() > 1) {  // (the one with a Download folder, else the player picks by name)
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
            const std::string phone = name_of(path_utf8(m.filename()));
            for (const fs::path& s : chosen)
                found.phones.push_back({path_utf8(s), chosen.size() > 1 ? phone + ", " + path_utf8(s.filename()) : phone});
        }
        return any;
    }

    fs::path mGvfs;
    std::string mPrefix;  // (the mounts' names start with it)
    bool mUseGio;
    int mHaveGio = -1;  // (-1: not asked yet)
    std::map<std::string, std::string> mNames;  // (gio's names for the phones, by host)
    bool mNamesLoaded = false;
};

}  // namespace

std::string gio_uri(const std::string& mountFolder, const std::string& storage, const std::string& path) {
    const size_t at = mountFolder.find("host=");
    if (at == std::string::npos) return {};
    return "mtp://" + mountFolder.substr(at + 5) + "/" + url_encode(storage) + (path.empty() ? "" : "/" + url_encode(path));
}

bool parse_gio_progress(const std::string& line, uint64_t& transferred) {
    static const char key[] = "Transferred ";
    const size_t at = line.find(key);
    if (at == std::string::npos) return false;
    size_t i = at + sizeof key - 1;
    const size_t numStart = i;
    while (i < line.size() && (std::isdigit(static_cast<unsigned char>(line[i])) || line[i] == '.')) ++i;
    if (i == numStart) return false;
    const double value = std::strtod(line.substr(numStart, i - numStart).c_str(), nullptr);
    while (i < line.size() && !std::isalpha(static_cast<unsigned char>(line[i]))) ++i;  // (a space, or a '?' for a no-break one)
    std::string unit;
    while (i < line.size() && std::isalpha(static_cast<unsigned char>(line[i]))) unit += line[i++];
    double scale = 0;
    if (unit == "byte" || unit == "bytes") scale = 1;
    else if (unit == "kB") scale = 1e3;
    else if (unit == "MB") scale = 1e6;
    else if (unit == "GB") scale = 1e9;
    else if (unit == "TB") scale = 1e12;
    else if (unit == "PB") scale = 1e15;
    if (scale == 0) return false;
    transferred = uint64_t(value * scale);
    return true;
}

std::map<std::string, std::string> parse_gio_volumes(const std::vector<std::string>& lines) {
    std::map<std::string, std::string> names;
    std::string current;
    for (const std::string& raw : lines) {
        const size_t first = raw.find_first_not_of(" \t");
        const std::string l = first == std::string::npos ? std::string() : raw.substr(first);
        if (l.rfind("Volume(", 0) == 0) {
            const size_t colon = l.find(": ");
            current = colon == std::string::npos ? std::string() : l.substr(colon + 2);
        } else if (l.rfind("Mount(", 0) == 0 || l.rfind("Drive(", 0) == 0) {
            current.clear();
        } else if (l.rfind("activation_root=mtp://", 0) == 0 && !current.empty()) {
            std::string host = l.substr(sizeof "activation_root=mtp://" - 1);
            const size_t slash = host.find('/');
            if (slash != std::string::npos) host.resize(slash);
            names[percent_decode(host)] = current;
        }
    }
    return names;
}

fs::path default_gvfs_root() {
#ifdef _WIN32
    return {};
#else
    if (const char* run = std::getenv("XDG_RUNTIME_DIR"); run && *run) return fs::path(run) / "gvfs";
    return fs::path("/run/user") / std::to_string(getuid()) / "gvfs";
#endif
}

std::unique_ptr<Backend> desktop_backend(const fs::path& gvfsRoot, const std::string& mountPrefix) {
    return std::make_unique<DesktopBackend>(gvfsRoot, mountPrefix, false);
}

#ifndef _WIN32
std::unique_ptr<Backend> system_backend() {
    return std::make_unique<DesktopBackend>(default_gvfs_root(), "mtp:", true);
}
#endif

}  // namespace ui::android_copy
