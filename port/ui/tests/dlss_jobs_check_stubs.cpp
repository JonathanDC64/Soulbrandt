// What dlss_jobs_check (dlss_jobs_check.cpp) takes from the rest of the UI: the program's folders and settings, made up.
#include "report.hpp"
#include "settings.hpp"
#include "setup_python.hpp"

#include <filesystem>

namespace ui::report {

setup::UserFolders user_folders() {
    return {};
}
bool portable() {
    return false;
}
setup::Pick saves_pick() {
    return {};
}
std::filesystem::path program_dir() {
    return {};
}
std::filesystem::path program_path() {
    return {};
}
std::wstring widen(const std::string& s) {
    return std::wstring(s.begin(), s.end());
}

}  // namespace ui::report

namespace ui::settings {

bool harness_run() {
    return false;
}
bool dlss_dir_given() {
    return false;
}
bool sl_dir_given() {
    return false;
}

}  // namespace ui::settings

// The first Python's download is never asked for here (DES_SETUP_PYTHON names one).
namespace ui::setup {

PythonFetch::~PythonFetch() {}
void PythonFetch::start(LineFn, EndFn) {}
void PythonFetch::stop() {}
std::filesystem::path python_archive() {
    return {};
}
std::filesystem::path python_folder() {
    return {};
}
bool python_unpacked() {
    return false;
}

}  // namespace ui::setup
