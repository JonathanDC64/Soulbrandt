// slots_store_check: des_slots_store.cpp's moves (docs/205), in a program of its own that runs no game, on made-up
// save folders in a temporary folder.
//   cmake --build <build> --target slots_store_check, then slots_store_check
// What it checks: the list's order (index, slots, folders the index doesn't name); when the list needs more than the
// four slots; the order shown (characters first, one free row); a move of a window into the slots, with every file
// where it should be, the index and the slot lists written, and a new free row's blank files; moving back; a move
// that fails at its last step, undone file by file; and blank free folders beside the save removed, others kept.
#include "../des_slots_store.h"

#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

namespace fs = std::filesystem;
using des::slots::Entry;

namespace {

int g_failed = 0;

// Always on, unlike assert(): a build with NDEBUG still runs every call inside it and still fails.
#define CHECK(x)                                                                       \
    do {                                                                               \
        if (!(x)) {                                                                    \
            fprintf(stderr, "slots_store_check: line %d failed: %s\n", __LINE__, #x); \
            ++g_failed;                                                                \
        }                                                                              \
    } while (0)

std::string slot_file(int g, int k)
{
    static const char* const kGen[] = {"", "1", "2"};
    char kk[4] = "";
    if (k) std::snprintf(kk, sizeof kk, "%02d", k);
    return std::string(kGen[g]) + kk + "USER.DAT";
}

void write(const fs::path& p, const std::vector<uint8_t>& b)
{
    std::ofstream f(p, std::ios::binary | std::ios::trunc);
    f.write(reinterpret_cast<const char*>(b.data()), (std::streamsize)b.size());
}

std::vector<uint8_t> read(const fs::path& p)
{
    std::ifstream f(p, std::ios::binary);
    return std::vector<uint8_t>(std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>());
}

// A character's file: the game's first word for one (0x19) and a mark, so each can be told apart.
std::vector<uint8_t> character(uint8_t mark)
{
    std::vector<uint8_t> b(64, 0);
    b[3] = 0x19;
    b[4] = mark;
    return b;
}
uint8_t mark_of(const fs::path& p)
{
    const std::vector<uint8_t> b = read(p);
    return b.size() > 4 && b[3] == 0x19 ? b[4] : 0;
}
bool blank(const fs::path& p, size_t size)
{
    const std::vector<uint8_t> b = read(p);
    if (b.size() != size) return false;
    for (uint8_t c : b)
        if (c) return false;
    return true;
}

Entry entry(uint8_t used, char name)
{
    Entry e;
    e.used = used;
    e.summary[1] = (uint8_t)name;   // (a UTF-16 name's first character)
    return e;
}

std::string index_of(const fs::path& more)
{
    const std::vector<uint8_t> b = read(more / "INDEX.TXT");
    std::string out, line;
    for (uint8_t c : b) {
        if (c != '\n') {
            line += (char)c;
            continue;
        }
        if (!line.empty() && line[0] != '#') out += (out.empty() ? "" : " ") + line;
        line.clear();
    }
    return out;
}

// The slot list as the game writes it: its first word 7, the in-use bytes at 0x20C, the entries at 0x21C.
void write_list(const fs::path& p, const Entry slots[4])
{
    std::vector<uint8_t> b(0x800, 0);
    b[3] = 7;
    for (int k = 0; k < 4; k++) {
        b[0x20C + k] = slots[k].used;
        std::memcpy(&b[0x21C + k * 0x140], slots[k].summary.data(), 0x140);
    }
    write(p, b);
}

// The four slots as the save's newer slot list has them (as the game's manager would after a start).
void slots_from_list(const fs::path& save, Entry slots[4])
{
    const std::vector<uint8_t> b = read(save / slot_file(0, 4));
    for (int k = 0; k < 4; k++) {
        slots[k] = Entry{};
        slots[k].used = b[0x20C + k];
        std::memcpy(slots[k].summary.data(), &b[0x21C + k * 0x140], 0x140);
    }
}

std::string names(const std::vector<Entry>& list, size_t rows)
{
    std::string s;
    for (size_t i = 0; i < rows && i < list.size(); i++) s += list[i].summary[1] ? (char)list[i].summary[1] : '.';
    return s;
}

} // namespace

int main()
{
    const fs::path root = fs::temp_directory_path() / "slots_store_check";
    std::error_code ec;
    fs::remove_all(root, ec);
    fs::remove_all(root.string() + "-more", ec);
    const des::slots::Store st = des::slots::store_for(root.string(), "BLUS30443DEMONSS005");
    CHECK(st.save == root / "BLUS30443DEMONSS005");
    CHECK(st.more == fs::path(root.string() + "-more") / "BLUS30443DEMONSS005");
    fs::create_directories(st.save);

    // Four characters in the save, A to D, two copies each ("" and "2"); the list file in both names.
    Entry slots[4] = {entry(1, 'A'), entry(1, 'B'), entry(1, 'C'), entry(1, 'D')};
    for (int k = 0; k < 4; k++) {
        write(st.save / slot_file(0, k), character((uint8_t)('A' + k)));
        write(st.save / slot_file(2, k), character((uint8_t)('a' + k)));
    }
    write_list(st.save / slot_file(0, 4), slots);
    write_list(st.save / slot_file(2, 4), slots);

    // No index yet: the four slots in order. Two characters and a free slot: the game's own list.
    {
        Entry two[4] = {entry(1, 'A'), entry(0, 'B'), entry(1, 'C'), entry(0, 0)};
        std::vector<Entry> list = des::slots::read_list(st, two);
        CHECK(list.size() == 4);
        for (int k = 0; k < 4 && k < (int)list.size(); k++) CHECK(list[(size_t)k].live == k);
        CHECK(!des::slots::needs_more(list));
    }

    // The rows: the characters, four at least, with the free entry after them kept but not shown.
    {
        std::vector<Entry> five = {entry(1, 'A'), entry(0, 0), entry(1, 'B'), entry(1, 'C'), entry(1, 'D'), entry(1, 'E')};
        CHECK(des::slots::arrange(five) == 5 && five.size() == 6 && names(five, five.size()) == "ABCDE.");
        std::vector<Entry> two = {entry(0, 0), entry(1, 'A'), entry(1, 'B')};
        CHECK(des::slots::arrange(two) == 4 && two.size() == 4 && names(two, two.size()) == "AB..");
    }

    // Four characters in the save and none beside it: the game's own list. Four rows show; a fifth entry, free and not
    // shown, is there for New Game.
    std::vector<Entry> list = des::slots::read_list(st, slots);
    CHECK(!des::slots::needs_more(list));
    size_t rows = des::slots::arrange(list);
    CHECK(rows == 4 && list.size() == 5);
    CHECK(names(list, rows) == "ABCD");
    CHECK(list[4].live == -1 && list[4].id == 0 && !list[4].used);

    // Rows 2-5 into the slots: A goes beside the save, B to D move up a slot, the free row gets blank files.
    std::string why;
    CHECK(des::slots::sync(st, list, 1, &why));
    CHECK(why.empty());
    CHECK(mark_of(st.save / slot_file(0, 0)) == 'B' && mark_of(st.save / slot_file(2, 0)) == 'b');
    CHECK(mark_of(st.save / slot_file(0, 1)) == 'C' && mark_of(st.save / slot_file(2, 1)) == 'c');
    CHECK(mark_of(st.save / slot_file(0, 2)) == 'D' && mark_of(st.save / slot_file(2, 2)) == 'd');
    CHECK(blank(st.save / slot_file(0, 3), 0x40000) && blank(st.save / slot_file(2, 3), 0x40000));
    CHECK(!fs::exists(st.save / slot_file(1, 3)));
    CHECK(index_of(st.more) == "C1 L0 L1 L2 L3");
    CHECK(mark_of(st.more / "C1" / slot_file(0, 0)) == 'A' && mark_of(st.more / "C1" / slot_file(2, 0)) == 'a');
    CHECK(read(st.more / "C1" / "SUMMARY.BIN").size() == 0x141);
    for (const char* gone : {"C2", "C3", "C4", "C5"}) CHECK(!fs::exists(st.more / gone));
    for (int g : {0, 2}) {
        const std::vector<uint8_t> b = read(st.save / slot_file(g, 4));
        CHECK(b[0x20C] == 1 && b[0x20D] == 1 && b[0x20E] == 1 && b[0x20F] == 0);
        CHECK(b[0x21C + 1] == 'B' && b[0x21C + 0x140 + 1] == 'C' && b[0x21C + 0x280 + 1] == 'D' &&
              b[0x21C + 0x3C0 + 1] == 0);
    }
    for (const auto& f : fs::directory_iterator(st.save)) CHECK(f.path().filename().string()[0] != '.');

    // Read again (the slots as the list file now has them): A first, as the index says. A is beside the save now, so
    // the list needs more than the four slots.
    slots_from_list(st.save, slots);
    list = des::slots::read_list(st, slots);
    CHECK(des::slots::needs_more(list));
    rows = des::slots::arrange(list);
    CHECK(rows == 4 && names(list, list.size()) == "ABCD.");
    CHECK(list[0].live == -1 && list[0].id == 1 && list[0].used == 1);

    // Back to rows 1-4: A to D in slots 0 to 3 again, the free slot's blank files beside the save.
    CHECK(des::slots::sync(st, list, 0, &why));
    for (int k = 0; k < 4; k++) {
        CHECK(mark_of(st.save / slot_file(0, k)) == 'A' + k);
        CHECK(mark_of(st.save / slot_file(2, k)) == 'a' + k);
    }
    CHECK(!fs::exists(st.more / "C1"));
    const std::string idx = index_of(st.more);
    CHECK(idx.rfind("L0 L1 L2 L3 C", 0) == 0);
    const fs::path free_dir = st.more / idx.substr(12);
    CHECK(blank(free_dir / slot_file(0, 0), 0x40000) && blank(free_dir / slot_file(2, 0), 0x40000));
    CHECK(read(free_dir / "SUMMARY.BIN").size() == 0x141 && read(free_dir / "SUMMARY.BIN")[0x140] == 0);

    // The free row comes from that folder now, not a new one.
    slots_from_list(st.save, slots);
    list = des::slots::read_list(st, slots);
    rows = des::slots::arrange(list);
    CHECK(rows == 4 && list.size() == 5 && list[4].id != 0);

    // A move that fails at its last step (the index can't be written): every file goes back where it was.
    fs::create_directory(st.more / ".slots-INDEX.TXT");   // (in the way of the index's new copy)
    const std::vector<Entry> before = list;
    CHECK(!des::slots::sync(st, list, 1, &why));
    CHECK(!why.empty());
    for (int k = 0; k < 4; k++) {
        CHECK(mark_of(st.save / slot_file(0, k)) == 'A' + k);
        CHECK(mark_of(st.save / slot_file(2, k)) == 'a' + k);
    }
    CHECK(index_of(st.more) == idx);
    CHECK(blank(free_dir / slot_file(0, 0), 0x40000));
    size_t folders = 0;
    for (const auto& f : fs::directory_iterator(st.more)) folders += f.is_directory() && f.path().filename() != ".slots-INDEX.TXT";
    CHECK(folders == 1);
    CHECK(list.size() == before.size());
    for (size_t i = 0; i < list.size() && i < before.size(); i++)
        CHECK(list[i].live == before[i].live && list[i].id == before[i].id);
    fs::remove(st.more / ".slots-INDEX.TXT", ec);

    // A folder the index doesn't name (a move a closed game didn't finish) is added at the end; an index line whose
    // folder has no files is dropped. Without SUMMARY.BIN, a folder whose newer file holds a character is in use.
    fs::create_directory(st.more / "C40");
    write(st.more / "C40" / slot_file(0, 0), character('Z'));
    {
        std::ofstream f(st.more / "INDEX.TXT", std::ios::app);
        f << "C77\n";
    }
    list = des::slots::read_list(st, slots);
    CHECK(!list.empty() && list.back().id == 40 && list.back().used == 1);
    for (const Entry& e : list) CHECK(e.id != 77);

    // Free folders: the one with only zeros goes; one with a deleted character's older copy stays, and so does a
    // character's.
    fs::create_directory(st.more / "C41");
    write(st.more / "C41" / slot_file(0, 0), std::vector<uint8_t>(0x40000, 0));
    write(st.more / "C41" / slot_file(2, 0), character('Y'));
    write(st.more / "C41" / "SUMMARY.BIN", std::vector<uint8_t>(0x141, 0));
    CHECK(des::slots::drop_blank(st) == 1);
    CHECK(!fs::exists(free_dir));
    CHECK(fs::exists(st.more / "C41" / slot_file(2, 0)) && fs::exists(st.more / "C40" / slot_file(0, 0)));
    list = des::slots::read_list(st, slots);
    for (const Entry& e : list) CHECK(st.more / ("C" + std::to_string(e.id)) != free_dir);

    fs::remove_all(root, ec);
    fs::remove_all(root.string() + "-more", ec);
    if (g_failed) {
        fprintf(stderr, "slots_store_check: %d failed\n", g_failed);
        return 1;
    }
    printf("slots_store_check: all passed\n");
    return 0;
}
