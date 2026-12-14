/* des_slots_store.cpp: the characters beyond the save's four slots, on disk (des_slots_store.h, docs/205). */
#include "des_slots_store.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <system_error>

namespace des::slots {
namespace {

namespace fs = std::filesystem;

constexpr int kListSlot = 4;   /* the slot list's files are named as a fifth slot's */
constexpr size_t kListUsed = 0x20C, kListSummary = 0x21C;   /* the slot list: the manager's +0x10 and +0x20, in the file */
constexpr uint32_t kListKind = 7, kCharacterKind = 0x19;   /* the files' first word */
constexpr size_t kFileSize = 0x40000;   /* every slot file, empty or not */
constexpr const char* kIndex = "INDEX.TXT";
constexpr const char* kSummaryFile = "SUMMARY.BIN";

std::string slot_file(int g, int k)
{
    static const char* const kGen[] = {"", "1", "2"};
    char kk[4] = "";
    if (k) std::snprintf(kk, sizeof kk, "%02d", k);
    return std::string(kGen[g]) + kk + "USER.DAT";
}

fs::path folder_of(const Store& st, uint32_t id) { return st.more / ("C" + std::to_string(id)); }

/* A folder named C<number> as its number, else 0 (whatever other names hold). */
uint32_t folder_id(const fs::path& p)
{
    const auto n = p.filename().native();
    if (n.size() < 2 || n.size() > 10 || n[0] != 'C' || n[1] == '0') return 0;
    uint32_t v = 0;
    for (size_t i = 1; i < n.size(); i++) {
        if (n[i] < '0' || n[i] > '9') return 0;
        v = v * 10 + (uint32_t)(n[i] - '0');
    }
    return v;
}

bool read_file(const fs::path& p, std::vector<uint8_t>* out)
{
    std::ifstream f(p, std::ios::binary);
    if (!f) return false;
    out->assign(std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>());
    return !f.bad();
}

/* Written beside the file under a name of its own, then renamed over it, so a game that ends during the write leaves
 * the old file. (Names starting with '.' are the save layer's files being written: des_seamless_save.cpp skips them.) */
bool write_file(const fs::path& p, const void* data, size_t size)
{
    const fs::path part = p.parent_path() / (".slots-" + p.filename().string());
    {
        std::ofstream f(part, std::ios::binary | std::ios::trunc);
        if (!f) return false;
        f.write(static_cast<const char*>(data), static_cast<std::streamsize>(size));
        if (!f.flush()) return false;
    }
    std::error_code ec;
    fs::rename(part, p, ec);
    if (ec) fs::remove(part, ec);
    return !ec;
}

uint32_t be32(const std::vector<uint8_t>& b, size_t at)
{
    if (at + 4 > b.size()) return 0;
    return uint32_t(b[at]) << 24 | uint32_t(b[at + 1]) << 16 | uint32_t(b[at + 2]) << 8 | b[at + 3];
}

bool there(const fs::path& p)
{
    std::error_code ec;
    return fs::exists(p, ec);
}

/* Whether a file holds nothing but zeros (an empty slot's file as the game makes it). */
bool all_zero(const fs::path& p)
{
    std::vector<uint8_t> b;
    if (!read_file(p, &b)) return false;
    return std::all_of(b.begin(), b.end(), [](uint8_t c) { return c == 0; });
}

/* Whether a folder or slot holds any of a slot's files (k = 0 for a folder beside the save). */
bool has_files(const fs::path& dir, int k)
{
    for (int g = 0; g < 3; g++)
        if (there(dir / slot_file(g, k))) return true;
    return false;
}

/* Whether the newer of a slot's files holds a character: the game keeps two of the three names and writes them in
 * turn ("" then "1" then "2"), so the newer is the one whose next name isn't there. */
bool holds_character(const fs::path& dir, int k)
{
    bool has[3];
    for (int g = 0; g < 3; g++) has[g] = there(dir / slot_file(g, k));
    for (int g = 0; g < 3; g++) {
        if (!has[g] || has[(g + 1) % 3]) continue;
        std::vector<uint8_t> b;
        return read_file(dir / slot_file(g, k), &b) && be32(b, 0) == kCharacterKind;
    }
    return false;
}

bool read_summary(const Store& st, Entry& e)
{
    std::vector<uint8_t> b;
    if (read_file(folder_of(st, e.id) / kSummaryFile, &b) && b.size() == kSummarySize + 1) {
        std::copy(b.begin(), b.begin() + kSummarySize, e.summary.begin());
        e.used = b[kSummarySize] ? 1 : 0;
        return true;
    }
    /* (no summary: a blank row, in use if the files hold a character, so none is ever hidden) */
    e.summary.fill(0);
    e.used = holds_character(folder_of(st, e.id), 0) ? 1 : 0;
    return false;
}

bool write_summary(const fs::path& dir, const Entry& e)
{
    std::vector<uint8_t> b(e.summary.begin(), e.summary.end());
    b.push_back(e.used);
    return write_file(dir / kSummaryFile, b.data(), b.size());
}

bool write_index(const Store& st, const std::vector<Entry>& list)
{
    std::string s = "# The order of the characters in the Load Game list (des_slots_store.h). L<k>: the save's slot k.\n";
    for (const Entry& e : list) {
        if (e.live >= 0) s += "L" + std::to_string(e.live) + "\n";
        else if (e.id) s += "C" + std::to_string(e.id) + "\n";
    }
    return write_file(st.more / kIndex, s.data(), s.size());
}

/* The save's slot lists (each of the names the game has there) with the four slots' in-use bytes and summaries. */
bool patch_slot_lists(const Store& st, const std::vector<Entry>& list, size_t first)
{
    bool ok = true;
    for (int g = 0; g < 3; g++) {
        const fs::path p = st.save / slot_file(g, kListSlot);
        std::vector<uint8_t> b;
        if (!there(p)) continue;
        if (!read_file(p, &b) || be32(b, 0) != kListKind || b.size() < kListSummary + 4 * kSummarySize) {
            ok = false;
            continue;
        }
        for (size_t k = 0; k < 4; k++) {
            const Entry& e = list[first + k];
            b[kListUsed + k] = e.used;
            std::copy(e.summary.begin(), e.summary.end(), b.begin() + (ptrdiff_t)(kListSummary + k * kSummarySize));
        }
        ok = write_file(p, b.data(), b.size()) && ok;
    }
    return ok;
}

} // namespace

Store store_for(const std::string& root, const std::string& folder)
{
    std::string r = root;
    while (r.size() > 1 && (r.back() == '/' || r.back() == '\\')) r.pop_back();
    const auto u = [](const std::string& s) { return fs::path(std::u8string(s.begin(), s.end())); };
    return Store{u(r) / u(folder), u(r + "-more") / u(folder)};
}

size_t drop_blank(const Store& st)
{
    std::error_code ec;
    std::vector<fs::path> dirs;
    for (const auto& d : fs::directory_iterator(st.more, ec)) {
        std::error_code e2;
        if (folder_id(d.path()) && d.is_directory(e2)) dirs.push_back(d.path());
    }
    size_t dropped = 0;
    for (const fs::path& dir : dirs) {
        Entry e;
        e.id = folder_id(dir);
        read_summary(st, e);
        if (e.used) continue;
        bool blank = true;
        for (int g = 0; g < 3 && blank; g++)
            if (there(dir / slot_file(g, 0)) && !all_zero(dir / slot_file(g, 0))) blank = false;
        if (!blank) continue;
        std::error_code e2;
        for (int g = 0; g < 3; g++) fs::remove(dir / slot_file(g, 0), e2);
        fs::remove(dir / kSummaryFile, e2);
        if (fs::remove(dir, e2)) dropped++;   /* (a folder with other files in it stays) */
    }
    return dropped;
}

std::vector<Entry> read_list(const Store& st, const Entry slots[4])
{
    std::vector<Entry> list;
    bool slot_seen[4] = {};
    std::vector<uint32_t> ids;
    std::vector<uint8_t> text;
    if (read_file(st.more / kIndex, &text)) {
        std::string line;
        text.push_back('\n');
        for (uint8_t c : text) {
            if (c != '\n') {
                if (c != '\r') line += (char)c;
                continue;
            }
            const char kind = line.empty() ? 0 : line[0];
            const unsigned long n = line.size() > 1 ? std::strtoul(line.c_str() + 1, nullptr, 10) : 0;
            line.clear();
            if (kind == 'L' && n < 4 && !slot_seen[n]) {
                slot_seen[n] = true;
                Entry e = slots[n];
                e.live = (int)n;
                e.id = 0;
                list.push_back(e);
            } else if (kind == 'C' && n > 0 && n < 0xFFFFFFFFu &&
                       std::find(ids.begin(), ids.end(), (uint32_t)n) == ids.end()) {
                ids.push_back((uint32_t)n);
                Entry e;
                e.id = (uint32_t)n;
                if (!has_files(folder_of(st, e.id), 0)) continue;   /* (moved in, or gone) */
                read_summary(st, e);
                list.push_back(e);
            }
        }
    }
    for (int k = 0; k < 4; k++) {
        if (slot_seen[k]) continue;
        Entry e = slots[k];
        e.live = k;
        e.id = 0;
        list.push_back(e);
    }
    /* Folders the index doesn't name: a move that a closed game didn't finish writing down. */
    std::error_code ec;
    std::vector<uint32_t> found;
    for (const auto& d : fs::directory_iterator(st.more, ec)) {
        std::error_code e2;
        const uint32_t n = folder_id(d.path());
        if (n && d.is_directory(e2) && std::find(ids.begin(), ids.end(), n) == ids.end() && has_files(d.path(), 0))
            found.push_back(n);
    }
    std::sort(found.begin(), found.end());
    for (uint32_t id : found) {
        Entry e;
        e.id = id;
        read_summary(st, e);
        list.push_back(e);
    }
    return list;
}

bool needs_more(const std::vector<Entry>& list)
{
    size_t used = 0;
    for (const Entry& e : list) {
        if (!e.used) continue;
        if (e.live < 0) return true;
        used++;
    }
    return used >= 4;
}

size_t arrange(std::vector<Entry>& list)
{
    std::stable_partition(list.begin(), list.end(), [](const Entry& e) { return e.used != 0; });
    size_t used = 0;
    while (used < list.size() && list[used].used) used++;
    const size_t rows = std::max<size_t>(4, used + 1);
    while (list.size() < rows) list.push_back(Entry{});
    return rows;
}

bool sync(const Store& st, std::vector<Entry>& list, size_t first, std::string* why)
{
    if (first + 4 > list.size()) {
        *why = "the window is past the list's end";
        return false;
    }
    const std::vector<Entry> before = list;
    std::vector<std::pair<fs::path, fs::path>> moved;   /* renames made, to undo */
    std::vector<fs::path> made_files, made_dirs, emptied;
    std::error_code ec;
    const auto undo = [&](const std::string& what) {
        std::error_code e2;
        for (auto it = moved.rbegin(); it != moved.rend(); ++it) fs::rename(it->second, it->first, e2);
        for (const fs::path& f : made_files) fs::remove(f, e2);
        for (auto it = made_dirs.rbegin(); it != made_dirs.rend(); ++it) fs::remove(*it, e2);
        list = before;
        *why = what;
        return false;
    };
    const auto move = [&](const fs::path& from, const fs::path& to) {
        std::error_code e2;
        if (there(to)) return false;   /* (never over another file) */
        fs::rename(from, to, e2);
        if (e2) return false;
        moved.emplace_back(from, to);
        return true;
    };

    uint32_t next = 1;
    for (const Entry& e : list) next = std::max(next, e.id + 1);
    for (const auto& d : fs::directory_iterator(st.more, ec)) next = std::max(next, folder_id(d.path()) + 1);
    ec.clear();
    if (!fs::is_directory(st.more, ec)) {
        fs::create_directories(st.more, ec);
        if (ec) return undo("the folder beside the save could not be made (" + ec.message() + ")");
    }

    /* Out: each slot's character that isn't one of the four goes to a folder of its own. */
    for (size_t i = 0; i < list.size(); i++) {
        Entry& e = list[i];
        if (e.live < 0 || (i >= first && i < first + 4 && (size_t)e.live == i - first)) continue;
        const fs::path dir = folder_of(st, next);
        if (there(dir) || !fs::create_directory(dir, ec) || ec) return undo("could not make " + dir.filename().string());
        made_dirs.push_back(dir);
        if (!write_summary(dir, e)) return undo("could not write " + dir.filename().string() + "'s summary");
        made_files.push_back(dir / kSummaryFile);
        for (int g = 0; g < 3; g++) {
            const fs::path from = st.save / slot_file(g, e.live);
            if (there(from) && !move(from, dir / slot_file(g, 0)))
                return undo("could not move " + slot_file(g, e.live) + " out of the save");
        }
        e.live = -1;
        e.id = next++;
    }
    /* In: the four, each to its slot. */
    for (int k = 0; k < 4; k++) {
        Entry& e = list[first + (size_t)k];
        if (e.live == k) continue;
        if (e.id) {
            const fs::path dir = folder_of(st, e.id);
            for (int g = 0; g < 3; g++) {
                const fs::path from = dir / slot_file(g, 0);
                if (there(from) && !move(from, st.save / slot_file(g, k)))
                    return undo("could not move " + dir.filename().string() + " into slot " + std::to_string(k));
            }
            emptied.push_back(dir);
        }
        if (!has_files(st.save, k)) {
            /* (a new free row: the two blank files the game has for a slot it never used) */
            static const std::vector<uint8_t> blank(kFileSize, 0);
            for (int g : {0, 2}) {
                const fs::path p = st.save / slot_file(g, k);
                if (!write_file(p, blank.data(), blank.size())) return undo("could not write " + slot_file(g, k));
                made_files.push_back(p);
            }
        }
        e.live = k;
        e.id = 0;
    }
    if (!write_index(st, list)) return undo("could not write the list's order");
    for (const fs::path& dir : emptied) {
        std::error_code e2;
        fs::remove(dir / kSummaryFile, e2);
        fs::remove(dir, e2);
    }
    if (!patch_slot_lists(st, list, first)) *why = "the save's slot list could not be written";
    return true;
}

} // namespace des::slots
