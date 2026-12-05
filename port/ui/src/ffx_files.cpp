// Written for Demon's Souls (ffx_files.hpp).
#include "ffx_files.hpp"

#include "report.hpp"
#include "setup_http.hpp"
#include "sha256.hpp"

#include <atomic>
#include <cstdlib>
#include <mutex>
#include <string>
#include <system_error>
#include <thread>

namespace ui::ffx {
namespace {

namespace fs = std::filesystem;

// AMD's FidelityFX SDK on GitHub, at the commit these were taken from: its signed binaries for the D3D12 upscaler and for
// frame generation (the last file; every download takes it too, so the player downloads once).
constexpr char kCommit[] = "7539ae8b6568ad29ed78a753404351daf3b5cca7";
constexpr char kRepo[] = "GPUOpen-LibrariesAndSDKs/FidelityFX-SDK";
struct File {
    const char* name;
    unsigned long long size;
    const char* sha256;
};
constexpr File kFiles[] = {
    {"amd_fidelityfx_loader_dx12.dll", 39184ull, "e2191d3c0828be45eb8affd4e3ec0378f2293adc345b772a7170edcf3b021ecb"},
    {"amd_fidelityfx_upscaler_dx12.dll", 57664272ull,
        "aad4fccccb29084a655f9a4f9f613bd22c8c03fb4a0f8840148cc6543b4ccace"},
    {"amd_fidelityfx_framegeneration_dx12.dll", 29679376ull,
        "e6843252f58b0341a0d80f6a20bc0d840643ee95bc48c22cac08745344577bb6"},
};
constexpr int kUpscalerFiles = 2;  // the first two: what FSR 3.1 as the Upscaler needs

unsigned long long size_of(const fs::path& p) {
    std::error_code ec;
    const auto n = fs::file_size(p, ec);
    return ec ? 0 : static_cast<unsigned long long>(n);
}

fs::path from_utf8(const std::string& s) {
    return fs::path(std::u8string(s.begin(), s.end()));
}

// One download at a time, on a thread of its own; the UI reads the atomics.
class Job {
public:
    ~Job() { stop(); }

    void start() {
#ifdef _WIN32
        if (mState.load() == State::Running) return;
        join();
        mBytes = 0;
        mStopping = false;
        set_why({});
        mState = State::Running;
        mThread = std::thread([this, folder = dir()] { run(folder); });
#else
        set_why("Windows only");
        mState = State::Failed;
#endif
    }

    void stop() {
        mStopping = true;
        mHttp.stop();
        join();
        mStopping = false;
    }

    State state() const { return mState.load(); }
    unsigned long long progress() const { return mBytes.load(); }
    std::string why() {
        std::lock_guard<std::mutex> lock(mLock);
        return mWhy;
    }

private:
    void join() {
        if (mThread.joinable()) mThread.join();
    }

    void set_why(std::string why) {
        std::lock_guard<std::mutex> lock(mLock);
        mWhy = std::move(why);
    }

    void fail(std::string why) {
        set_why(std::move(why));
        mState = State::Failed;
    }

    // Each file in turn: skipped when it is in place and right, else downloaded to <name>.part, checked against its
    // pin and renamed into place. A wrong .part is deleted, nothing else is.
    void run(const fs::path& folder) {
        std::error_code ec;
        fs::create_directories(folder, ec);
        if (ec) return fail("the folder could not be made");
        unsigned long long done = 0;  // the files finished, in bytes
        for (const File& f : kFiles) {
            const fs::path file = folder / f.name;
            if (size_of(file) == f.size && sha256_file(file) == f.sha256) {
                done += f.size;
                mBytes = done;
                continue;
            }
            fs::path part = file;
            part += ".part";
            // A whole .part (a rename that failed, or an exit just before it) is checked and put in place: asking
            // the server for the bytes after its end would fail every time. A longer or wrong one is not ours.
            if (const unsigned long long have = size_of(part); have >= f.size) {
                if (have == f.size && sha256_file(part) == f.sha256 && report::replace_file(part, file)) {
                    done += f.size;
                    mBytes = done;
                    continue;
                }
                fs::remove(part, ec);
            }
            const std::string url = std::string("https://raw.githubusercontent.com/") + kRepo + "/" + kCommit +
                                    "/Kits/FidelityFX/signedbin/" + f.name;
            const setup::HttpDownload::Result got = mHttp.get(
                url.c_str(), part, [&] { mBytes = done + size_of(part); }, [this] { return mStopping.load(); });
            if (mStopping || got == setup::HttpDownload::Result::Stopped) {
                mState = State::Idle;
                return;
            }
            if (got != setup::HttpDownload::Result::Ok) return fail(mHttp.why().empty() ? "no answer" : mHttp.why());
            if (size_of(part) != f.size || sha256_file(part) != f.sha256) {
                fs::remove(part, ec);
                return fail("a file did not match its check");
            }
            if (!report::replace_file(part, file)) return fail("a file could not be saved");
            done += f.size;
            mBytes = done;
        }
        mState = State::Done;
    }

    std::atomic<State> mState{State::Idle};
    std::atomic<unsigned long long> mBytes{0};
    std::atomic<bool> mStopping{false};
    std::mutex mLock;  // mWhy
    std::string mWhy;
    std::thread mThread;
    setup::HttpDownload mHttp;
};

Job& job() {
    static Job j;  // (its end at exit joins the thread: no thread is left writing a file)
    return j;
}

}  // namespace

std::string pinned_commit() {
    return kCommit;
}

std::string licence_name() {
    return "AMD FidelityFX SDK licence";
}

std::string licence_url() {
    return std::string("https://github.com/") + kRepo + "/blob/" + kCommit + "/docs/license.md";
}

fs::path dir() {
    if (const char* given = std::getenv("RSX_FFX_DIR"); given && *given) return from_utf8(given);
    const fs::path& data = report::data_dir();
    if (!data.empty()) return data / "ffx";
    return report::program_dir() / "ffx";
}

static bool present_first(int count) {
#ifdef _WIN32
    const fs::path folder = dir();
    for (int i = 0; i < count; i++)
        if (size_of(folder / kFiles[i].name) != kFiles[i].size) return false;
    return true;
#else
    (void)count;
    return false;
#endif
}

bool present() {
    return present_first(kUpscalerFiles);
}

bool frame_generation_present() {
    return present_first(static_cast<int>(sizeof kFiles / sizeof kFiles[0]));
}

void start() {
    job().start();
}

State state() {
    return job().state();
}

unsigned long long progress() {
    return job().progress();
}

unsigned long long total() {
    unsigned long long sum = 0;
    for (const File& f : kFiles) sum += f.size;
    return sum;
}

std::string why() {
    return job().why();
}

void stop() {
    job().stop();
}

}  // namespace ui::ffx
