// What dlss_jobs_check (dlss_jobs_check.cpp) takes from the rest of the UI: the program's folders and settings, made up.
#include "report.hpp"
#include "settings.hpp"
#include "setup_python.hpp"

#include "dlss_jobs_check_stubs.hpp"

#include <filesystem>
#include <map>

namespace ui::report {

const std::filesystem::path& data_dir() {
    static const std::filesystem::path none;
    return none;
}
bool replace_file(const std::filesystem::path&, const std::filesystem::path&) {
    return false;
}

setup::UserFolders user_folders() {
    return {};
}
bool portable() {
    return false;
}
std::filesystem::path portable_dir() {
    return {};
}
bool launcher_data() {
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
const char* renderer_name(const char** why) {  // (none started: ffx_files.cpp goes by the Renderer setting)
    if (why) *why = nullptr;
    return nullptr;
}

}  // namespace ui::report

namespace ui::settings {

// The settings the check reads and writes: a map, nothing on disk.
std::map<std::string, std::string>& stub_settings() {
    static std::map<std::string, std::string> values;
    return values;
}
std::string get(std::string_view key) {
    const auto it = stub_settings().find(std::string(key));
    return it == stub_settings().end() ? std::string() : it->second;
}
void set(std::string_view key, const std::string& value) {
    stub_settings()[std::string(key)] = value;
}
void store(std::string_view key, const std::string& value) {
    stub_settings()[std::string(key)] = value;
}
std::string in_use(std::string_view key) {
    return get(key);
}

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
