// Written for Demon's Souls (android_send.hpp).
#include "android_send.hpp"

#include "path_utf8.hpp"
#include "report.hpp"
#include "setup_engine.hpp"
#include "version.hpp"

#include <system_error>

namespace ui::android_send {

namespace fs = std::filesystem;

bool offered() {
#if defined(_WIN32) || (defined(__linux__) && !defined(__ANDROID__))
    return true;
#else
    return false;
#endif
}

fs::path copy_folder() {
    const fs::path& data = setup::data_dir();
    return data.empty() ? fs::path() : data / "android" / "copy-to-phone";
}

bool ready() {
    const fs::path folder = copy_folder();
    std::error_code ec;
    return !folder.empty() && fs::is_regular_file(folder / kFolder / "des_game.stamp", ec);
}

std::vector<std::string> prepare_command() {
    std::vector<std::string> args = {"android", "--data", path_utf8(setup::data_dir())};
    // The shader pass starts this program again, with no window (`--shaders`), as the build's own does.
    if (const fs::path self = report::program_path(); !self.empty()) args.insert(args.end(), {"--host", path_utf8(self)});
    return args;
}

std::vector<std::string> steps() {
    const std::string folder = kFolder;
    const fs::path game = setup::launch_state().game;
    return {
        "Plug the phone into this PC with a USB cable, and pick File transfer on the phone.",
        "Copy the " + folder + " folder onto the phone's internal storage, not an SD card.",
        "Copy your game folder" + (game.empty() ? std::string(", the one with PS3_GAME in it,") : " (" + path_utf8(game) + ")") +
            " into " + folder + " on the phone.",
        "On the phone, open " + folder + " in the Files app and tap " + folder + ".apk to install the app.",
        "Start " + std::string(kProductName) + " on the phone and allow access to your files.",
    };
}

}  // namespace ui::android_send
