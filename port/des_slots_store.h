/* des_slots_store.h: where the characters beyond the save's four slots are kept, and moving them in and out of the
 * slots (docs/205). No game memory here: des_slots.cpp hands in the four slots as the game's profile manager has them.
 *
 * The game's save folder (<root>/<TITLE_ID>DEMONSS005) stays an ordinary four-slot save, which a PS3 or an older
 * build can use. The other characters are beside it, in <root>-more/<TITLE_ID>DEMONSS005:
 *   C<id>/            one character: its slot files as slot 0's (<g>USER.DAT, g = "", "1", "2", as the game wrote
 *                     them), and SUMMARY.BIN, its entry in the game's slot list (0x140 bytes) and its in-use byte.
 *   INDEX.TXT         the list's order, one line a character: L<k> for the save's slot k, C<id> for a folder.
 * Moving a character in or out renames its files; nothing is copied or deleted. */
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace des::slots {

constexpr size_t kSummarySize = 0x140;   /* a slot's entry in the slot list (the profile manager's +0x20 + k * 0x140) */
using Summary = std::array<uint8_t, kSummarySize>;

struct Entry {
    uint8_t used = 0;      /* 1 when it holds a character (the slot list's in-use byte) */
    Summary summary{};     /* its name, level, area and looks, as the Load Game list shows them */
    int live = -1;         /* the save's slot (0 to 3) that holds it, else -1 */
    uint32_t id = 0;       /* else its folder, C<id>; 0 for a new free row, which has no files yet */
};

struct Store {
    std::filesystem::path save;   /* the game's save folder */
    std::filesystem::path more;   /* the folder beside it */
};

/* The store for a save root (PS3_SAVEDATA_ROOT, else cellSaveData.c's default) and the save folder's name. */
Store store_for(const std::string& root, const std::string& folder);

/* Removes the folders beside the save that hold no character and only zeros (a free slot's blank files, moved out
 * of the save's slots), as a free row never needs them: one is made again when needed. A free folder with anything
 * else in it (a deleted character's older copy) stays. Returns how many went. */
size_t drop_blank(const Store& st);

/* The whole list, in INDEX.TXT's order (else the four slots in order). slots[k] is the save's slot k as the game has
 * it (in-use byte and summary); the others' come from their SUMMARY.BIN. A slot missing from the index is added at
 * the end, and so is a folder with character files that the index doesn't name (a move a closed game didn't finish);
 * an index line whose folder has no files is dropped. */
std::vector<Entry> read_list(const Store& st, const Entry slots[4]);

/* Whether the list needs more than the save's four slots: a character beside the save. (With the four slots in use
 * and none beside, the list is the game's own; New Game makes room itself, des_slots.cpp's make_room.) */
bool needs_more(const std::vector<Entry>& list);

/* The list as the Load Game screen shows it: the characters first, in order, then the free rows, so a deleted
 * character's row closes up. Returns how many rows show: the characters, four at least (free rows show only to make
 * up the four, as in the game's own list). The list always keeps one free entry after the characters, for New Game:
 * a new free row (id 0, live -1) is added when there is none. */
size_t arrange(std::vector<Entry>& list);

/* Moves files so that list[first + k] is in the save's slot k (k = 0 to 3); a character in a slot that isn't one of
 * those four goes beside the save. Then INDEX.TXT, and the slot lists (<g>04USER.DAT) get the four slots' in-use bytes
 * and summaries. A new free row gets the two blank files the game makes for an empty slot. On failure, the moves made
 * are undone and list is as it was; why says what failed. A slot list that can't be written is only reported (why),
 * as the game writes it again with its next save. */
bool sync(const Store& st, std::vector<Entry>& list, size_t first, std::string* why);

} // namespace des::slots
