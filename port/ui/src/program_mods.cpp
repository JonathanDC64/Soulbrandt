// Mods that change the program's code (program_mods.hpp, docs/184 stage 5b): the engine's answer read, and this start's
// result kept for the screens. No process runs here (program_mods_run.cpp), so the mods tests can take this file.
#include "program_mods.hpp"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <mutex>

namespace ui::program_mods {

namespace {

std::mutex sLock;
Result sLast;

std::filesystem::path path_from(const std::string& s) {
    return std::filesystem::path(std::u8string(s.begin(), s.end()));
}

// A patch file as it is compared: '/' for '\', and on Windows no difference of case
std::string normal(std::string s) {
    for (char& c : s) {
        if (c == '\\') c = '/';
#ifdef _WIN32
        else c = char(std::tolower(static_cast<unsigned char>(c)));
#endif
    }
    return s;
}

std::vector<std::string> split_tabs(const std::string& s) {
    std::vector<std::string> parts;
    size_t from = 0;
    for (;;) {
        const size_t tab = s.find('\t', from);
        if (tab == std::string::npos) {
            parts.push_back(s.substr(from));
            return parts;
        }
        parts.push_back(s.substr(from, tab - from));
        from = tab + 1;
    }
}

}  // namespace

Result parse(const std::string& text) {
    Result r;
    size_t from = 0;
    while (from <= text.size()) {
        size_t end = text.find('\n', from);
        if (end == std::string::npos) end = text.size();
        std::string line = text.substr(from, end - from);
        from = end + 1;
        if (!line.empty() && line.back() == '\r') line.pop_back();
        const size_t eq = line.find('=');
        if (eq == std::string::npos || line[0] == '#') continue;
        const std::string key = line.substr(0, eq), value = line.substr(eq + 1);
        if (key == "error") {
            r.ran = true;
            r.error = value.empty() ? "the check failed" : value;
        } else if (key == "code") {
            r.ran = true;
            r.code = std::atoi(value.c_str());
        } else if (key == "set") {
            r.set = value;
        } else if (key == "id") {
            r.id = value;
        } else if (key == "built") {
            r.built = value == "1";
        } else if (key == "module") {
            r.module = path_from(value);
        } else if (key == "list") {
            r.list = path_from(value);
        } else if (key == "minutes") {
            r.low = std::atoi(value.c_str());
            const size_t space = value.find(' ');
            r.high = space == std::string::npos ? r.low : std::atoi(value.c_str() + space + 1);
        } else if (key == "patch") {
            const std::vector<std::string> p = split_tabs(value);
            r.patches.emplace_back(p[0], p.size() > 1 ? p[1] : std::string());
        } else if (key == "refused") {
            const std::vector<std::string> p = split_tabs(value);
            r.refused.push_back({p[0], p.size() > 1 ? p[1] : std::string(), p.size() > 2 ? p[2] : std::string()});
        }
    }
    return r;
}

const Result& last() {
    std::lock_guard<std::mutex> lock(sLock);
    return sLast;   // (written once at start, before anything reads it from another thread)
}

void remember(const Result& result) {
    std::lock_guard<std::mutex> lock(sLock);
    sLast = result;
}

bool changes_program(const std::string& patchFile) {
    const Result& r = last();
    if (r.patches.empty() || patchFile.empty()) return false;
    const std::string want = normal(patchFile);
    return std::any_of(r.patches.begin(), r.patches.end(),
                       [&](const std::pair<std::string, std::string>& p) { return normal(p.first) == want; });
}

std::string minutes_text(int low, int high) {
    if (low <= 0 && high <= 0) return "a few minutes";
    if (high <= low) return "about " + std::to_string(low) + (low == 1 ? " minute" : " minutes");
    return "about " + std::to_string(low) + " to " + std::to_string(high) + " minutes";
}

}  // namespace ui::program_mods
