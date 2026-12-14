/* des_slots.cpp: more than four characters in the game's own Load Game list (docs/205).
 *
 * The list keeps its four rows; they become a window onto the whole list. The game's profile manager holds the
 * four characters the window shows, and the list draws them as it always does: each frame it fills its rows from
 * the manager (0x00815EC4 sends each row's fill event). Down on the last row moves the window down one, Up on the
 * first row moves it up one; a press past either end wraps around, as the game's own four rows do, and a held
 * button stops at the ends, as it does too.
 *
 * DES_MORE_CHARACTERS=1 (Settings > Game; off by default, as in the original game) turns it on. The characters
 * beyond the save's four slots are kept beside the save (des_slots_store.h). The window is only shown: when a row is
 * chosen or about to be deleted, the window's four characters are moved into the save's four slots first, so the
 * game acts on the files the rows show, and the save stays an ordinary four-slot save. The rows are the characters,
 * four at least: a free row shows only to make up the four, as in the game's own list. New Game shows no list: with
 * the save's four slots in use, the list's last three characters and a free row after them are moved into them before
 * the game looks for a free slot (new_game_check). With nothing beside the save, the list is the game's own. While
 * the rows are a window, a scrollbar like the game's other lists' shows beside them (The scrollbar, below).
 *
 * Each move of files, and each delete the list closes up after, is one "[des] slots:" line in the log. DES_SLOTS_LOG=1
 * (a diagnostic knob, no settings row) also logs the Load Game list as the game draws it: the cursor's row, the
 * list's mode and in-use bytes, each row's preview (its shown byte, and m when it has a model) and picture (p shown,
 * . hidden), the title's menu variables, and the profile manager's four slots (in-use byte, name, level) whenever one of them changes, and the
 * window as it moves. =2 also logs each dialog class the
 * first time it is drawn, and the variables while any dialog is up. The save files' reads and writes are in
 * cellSaveData's own "[cellSaveData] file op=" lines. */

#include "ps3emu/ppu_lift.h"
#include "des_region.h"      /* DES_AT: the running disc's addresses */
#include "des_game_calls.h"
#include "ps3emu/ps3_knob.h"
#include "des_slots_store.h"
#include "des_guest.h"       /* des_guest_data */
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <initializer_list>
#include <string>
#include <vector>

#ifndef PS3_GAME_SPLIT   /* DES_SPLIT: the game DLL's (ps3emu/game_split.h) */
extern "C" PPU_THREAD_LOCAL void (*g_trampoline_fn)(void*);
#endif
extern "C" void ds_malloc(ppu_context* ctx);   /* des_heap.cpp: the guest heap */

namespace {

constexpr uint32_t kToc = 0x019B5040u;
constexpr uint32_t kCallReturn = 0x00724E40u;   /* where the port's calls into the game return (des_respec.cpp) */

/* DsMenuDlgSelectProfile, the Load Game list (des_menu_mouse.cpp's kProfileVt). */
constexpr uint32_t kProfileVt = 0x0186BE58u;
constexpr uint32_t kProfileUpdate = 0x008161F8u;  /* its update, vtable +0x44: r3 = the dialog, f1 = the frame's time */
constexpr uint32_t kRow = 0xF8u;        /* the cursor's row, 0 to 3 (its step: 0x00812678) */
constexpr uint32_t kBusy = 0xFCu;       /* two bytes; the step runs only while both are 0 */
constexpr uint32_t kOpening = 0xFDu;    /* (the second) 1 while the list opens */
constexpr uint32_t kRowUsed = 0xFEu;    /* four bytes: 1 for a row that can be loaded (0x008150E8, at the opening) */
constexpr uint32_t kMode = 0x104u;      /* 0, 1 or 2, from menu variable 0x14 (5, 6, 0) */
constexpr uint32_t kLooks = 0x108u;     /* four 0x10-byte entries: the row's preview (0x520 bytes, 0x00814E5C), its
                                         * model, a fade, and at +0xC the byte that shows it (0x00810EFC) */
constexpr uint32_t kLookShown = 0xCu;
/* Each row's picture is one of the dialog's layout pieces (their array at +0xC, the count at +0x10; a piece's +0x1C
 * holds a record whose +0 is the piece's UTF-16 name; 0x00F50818 finds a piece by name): "SYSTEX_MENU_PROF00" to
 * "SYSTEX_MENU_PROF03". The list's opening shows a row's picture for a row in use and hides it for a free one
 * (0x00F62C40: bit 0x40000000 of the piece's +0x18), and nothing changes it after: a row keeps the last face drawn in
 * it, whatever the row holds now. */
constexpr uint32_t kPieces = 0xCu, kPieceCount = 0x10u, kPieceName = 0x1Cu, kPieceFlags = 0x18u;
constexpr uint32_t kPieceShown = 0x40000000u;
/* The step asks 0x00F55A18(dlg, code) for the menu's inputs; the first of these that is on wins. */
constexpr uint32_t kDownPressed = 0x81u, kDownHeld = 0x79u, kUpPressed = 0x80u, kUpHeld = 0x78u;

/* The menus' object, *(*(*(TOC - 0x72F0) - 0x8000)), and its variables at +0x14 + 4n (des_respec.cpp's menus()). */
constexpr uint32_t kMenusRoot = 0x019ADD50u;
/* The profile manager, *(*(*(*(TOC - 0x6FCC) - 0x8000)) + 0x2C) (0x0090BD10; the Japanese and Asian programs' slot is
 * TOC - 0x6FD0). */
constexpr uint32_t kProfilesRoot = 0x019AE074u;
constexpr uint32_t kProfUsed = 0x10u, kProfSummary = 0x20u, kSummarySize = 0x140u, kSummaryLevel = 0x24u;
constexpr uint32_t kNameChars = 16;

bool guest_ok(uint32_t a) { return a >= 0x00010000u && a < 0xD0000000u && !(a & 3u); }

int log_level()
{
    static int s_log = 0;
    PS3_KNOB(s_log, ps3_env_int("DES_SLOTS_LOG", 0));
    return s_log;
}
bool logging() { return log_level() != 0; }

uint32_t deref(uint32_t a) { return guest_ok(a) ? vm_read32(a) : 0u; }

uint32_t menus()
{
    const uint32_t h = deref(DES_AT(kMenusRoot));
    const uint32_t m = guest_ok(h) ? deref(h - 0x8000u) : 0u;
    return guest_ok(m) ? deref(m) : 0u;
}

uint32_t profiles()
{
    const uint32_t h = deref(DES_AT(kProfilesRoot));
    const uint32_t m = guest_ok(h) ? deref(deref(h - 0x8000u)) : 0u;
    const uint32_t p = guest_ok(m) ? deref(m + 0x2Cu) : 0u;
    return guest_ok(p) ? p : 0u;
}

int32_t var(uint32_t m, uint32_t n) { return m ? (int32_t)vm_read32(m + 0x14u + 4u * n) : -99; }

std::string name_at(uint32_t a)
{
    std::string s;
    for (uint32_t i = 0; i < kNameChars; i++) {
        const uint16_t c = vm_read16(a + 2u * i);
        if (!c) break;
        s += c < 0x80 ? (char)c : '?';
    }
    return s;
}

std::string manager_line(uint32_t p)
{
    if (!p) return "no manager";
    std::string out;
    char b[96];
    for (uint32_t k = 0; k < 4; k++) {
        const uint32_t s = p + kProfSummary + k * kSummarySize;
        snprintf(b, sizeof b, "%s[%u] %u '%s' lv %u", k ? ", " : "", k, vm_read8(p + kProfUsed + k), name_at(s).c_str(),
                 vm_read32(s + kSummaryLevel));
        out += b;
    }
    return out;
}

/* Calls into the game, as des_respec.cpp's: the caller's registers are kept. */
void drain(ppu_context* ctx)
{
    while (g_trampoline_fn) {
        void (*tf)(void*) = g_trampoline_fn;
        g_trampoline_fn = nullptr;
        tf(ctx);
    }
}

uint32_t call_game(ppu_context* ctx, void (*fn)(ppu_context*), std::initializer_list<int64_t> a)
{
    uint64_t g[32]; double f[32]; uint8_t v[32][16];
    memcpy(g, ctx->gpr, sizeof g); memcpy(f, ctx->fpr, sizeof f); memcpy(v, ctx->vr, sizeof v);
    const uint64_t lr = ctx->lr, ctr = ctx->ctr;
    const uint32_t cr = ppu_cr_pack(ctx), xer = ctx->xer;
    ctx->gpr[1] -= 0x1000; ctx->gpr[2] = DES_AT(kToc);
    int i = 0;
    for (int64_t x : a) if (i < 8) ctx->gpr[3 + i++] = (uint64_t)x;
    ctx->lr = DES_AT(kCallReturn);
    fn(ctx);
    drain(ctx);
    const uint32_t r3 = (uint32_t)ctx->gpr[3];
    memcpy(ctx->gpr, g, sizeof g); memcpy(ctx->fpr, f, sizeof f); memcpy(ctx->vr, v, sizeof v);
    ctx->lr = lr; ctx->ctr = ctr; ppu_cr_unpack(ctx, cr); ctx->xer = xer;
    return r3;
}

/* ---- The window ---- */

using des::slots::Entry;

struct Window {
    bool active = false;    /* the list is longer than the save's four slots: the rows are a window onto it */
    uint32_t first = 0;     /* the list's character in the first row */
    uint32_t rows = 0;      /* how many rows the list shows (free rows after those aren't shown) */
    int synced = -1;        /* the window whose characters are in the save's slots, else -1 */
    uint32_t reshow = 0;    /* rows whose preview is hidden for this frame, to be built again from the next */
    uint8_t shown[4] = {};  /* those rows' in-use bytes */
    std::vector<Entry> list;
    des::slots::Store store;
};
Window* s_win;              /* the game's main thread only: the list's update */

/* The rows' picture pieces, found when the list opens (the game's main thread only). */
uint32_t s_pic_dlg, s_pic_items, s_pic[4];

/* The layout's names are UTF-16 (big-endian). */
bool name_is(uint32_t a, const char* want)
{
    if (!des_guest_data(a) || (a & 1u)) return false;
    uint32_t c = 0;
    for (; want[c]; c++)
        if (vm_read16(a + 2u * c) != (uint8_t)want[c]) return false;
    return vm_read16(a + 2u * c) == 0;
}

uint32_t find_picture(uint32_t dlg, uint32_t k)
{
    const uint32_t items = vm_read32(dlg + kPieces), n = vm_read32(dlg + kPieceCount);
    if (!guest_ok(items) || n > 1024) return 0;
    char want[] = "SYSTEX_MENU_PROF00";
    want[sizeof want - 2] = (char)('0' + k);
    for (uint32_t i = 0; i < n; i++) {
        const uint32_t piece = deref(items + 4u * i);
        if (guest_ok(piece) && name_is(deref(deref(piece + kPieceName)), want)) return piece;
    }
    return 0;
}

void find_pictures(uint32_t dlg)
{
    s_pic_dlg = dlg;
    s_pic_items = vm_read32(dlg + kPieces);
    for (uint32_t k = 0; k < 4; k++) s_pic[k] = find_picture(dlg, k);
    if (logging())
        fprintf(stderr, "[des] slots: row pictures %08x %08x %08x %08x\n", s_pic[0], s_pic[1], s_pic[2], s_pic[3]);
}

uint32_t picture(uint32_t dlg, uint32_t k)
{
    return dlg == s_pic_dlg && vm_read32(dlg + kPieces) == s_pic_items ? s_pic[k] : 0u;
}

/* Row k's picture shown for a row in use and hidden for a free one, as the list's opening does. */
void show_picture(uint32_t dlg, uint32_t k, bool on)
{
    const uint32_t piece = picture(dlg, k);
    if (!piece) return;
    const uint32_t f = vm_read32(piece + kPieceFlags);
    const uint32_t g = on ? f | kPieceShown : f & ~kPieceShown;
    if (g != f) vm_write32(piece + kPieceFlags, g);
}

bool more_on()
{
    static int s_on = 0;
    PS3_KNOB(s_on, ps3_env_int("DES_MORE_CHARACTERS", 0));
    return s_on != 0;
}

/* The save root as cellSaveData.c takes it: PS3_SAVEDATA_ROOT, else its default, relative to the working folder. */
std::string save_root()
{
    const char* given = std::getenv("PS3_SAVEDATA_ROOT");
    return given && *given ? given : "./gamedata/dev_hdd0/home/00000001/savedata";
}

des::slots::Store the_store()
{
    return des::slots::store_for(save_root(), std::string(des_region_title_id(des_region())) + "DEMONSS005");
}

void read_slot(uint32_t p, uint32_t k, Entry& e)
{
    e.used = vm_read8(p + kProfUsed + k);
    for (uint32_t i = 0; i < kSummarySize; i++) e.summary[i] = vm_read8(p + kProfSummary + k * kSummarySize + i);
}

void write_slot(uint32_t p, uint32_t k, const Entry& e)
{
    vm_write8(p + kProfUsed + k, e.used);
    for (uint32_t i = 0; i < kSummarySize; i++) vm_write8(p + kProfSummary + k * kSummarySize + i, e.summary[i]);
}

/* Row k shows e: the manager's slot k takes it (the row draws it from the next frame), the row's in-use byte
 * follows (what lets the row be loaded or deleted), and the row's preview is built again: its look from the summary
 * now, and its model dropped for this frame (0x00810EFC frees it when the row isn't shown), to be made again on the
 * next. */
void show_row(ppu_context* ctx, uint32_t dlg, uint32_t p, uint32_t k, const Entry& e)
{
    Window& w = *s_win;
    write_slot(p, k, e);
    vm_write8(dlg + kRowUsed + k, e.used);
    const uint32_t look_at = dlg + kLooks + 0x10u * k;
    const uint32_t look = vm_read32(look_at);
    if (guest_ok(look)) call_game(ctx, func_0091A728, {look, p + kProfSummary + k * kSummarySize});
    vm_write8(look_at + kLookShown, 0);
    w.reshow |= 1u << k;
    w.shown[k] = e.used;
    show_picture(dlg, k, e.used != 0);
}

void show_window(ppu_context* ctx, uint32_t dlg, uint32_t p)
{
    Window& w = *s_win;
    for (uint32_t k = 0; k < 4; k++) show_row(ctx, dlg, p, k, w.list[w.first + k]);
    if (logging())
        fprintf(stderr, "[des] slots: window %u-%u of %u (row %u)\n", w.first + 1, w.first + 4, w.rows,
                vm_read32(dlg + kRow));
}

/* The rows show what the save's slots hold, as when the list opened: for leaving the list, so the title's other steps
 * see the save as it is. */
void show_slots(ppu_context* ctx, uint32_t dlg, uint32_t p)
{
    Window& w = *s_win;
    for (uint32_t k = 0; k < 4; k++)
        for (const Entry& e : w.list)
            if (e.live == (int)k) show_row(ctx, dlg, p, k, e);
    if (logging()) fprintf(stderr, "[des] slots: the save's own four shown again\n");
}

/* While the window's characters are the save's slots, the game may change them (a delete): the list takes them back
 * before the window moves on. */
void take_back(uint32_t p)
{
    Window& w = *s_win;
    if (w.synced != (int)w.first) return;
    for (uint32_t k = 0; k < 4; k++) read_slot(p, k, w.list[w.first + k]);
}

/* The list opens: it is read again (the index beside the save, and the save's four slots as the manager has them),
 * and the rows show its first four. With no more than the save's four slots hold, the window stays off and the list
 * is the game's own. */
void list_opening(ppu_context* ctx, uint32_t dlg, uint32_t p)
{
    if (!s_win) s_win = new Window();
    Window& w = *s_win;
    if (w.active && w.synced != (int)w.first)   /* (a window still shown: the manager gets the slots back first) */
        for (uint32_t k = 0; k < 4; k++)
            for (const Entry& e : w.list)
                if (e.live == (int)k) write_slot(p, k, e);
    w.active = false;
    w.reshow = 0;
    if (!more_on()) return;
    Entry slots[4];
    for (uint32_t k = 0; k < 4; k++) read_slot(p, k, slots[k]);
    w.store = the_store();
    const size_t dropped = des::slots::drop_blank(w.store);
    if (dropped && logging()) fprintf(stderr, "[des] slots: %zu blank free entries beside the save removed\n", dropped);
    w.list = des::slots::read_list(w.store, slots);
    if (!des::slots::needs_more(w.list)) {
        if (logging()) fprintf(stderr, "[des] slots: the list fits the save's four slots\n");
        return;
    }
    w.rows = (uint32_t)des::slots::arrange(w.list);
    w.first = 0;
    w.synced = 0;
    for (int k = 0; k < 4; k++)
        if (w.list[(size_t)k].live != k) w.synced = -1;
    w.active = true;
    uint32_t used = 0, beside = 0;
    for (const Entry& e : w.list) {
        used += e.used;
        beside += e.live < 0 && e.id;
    }
    fprintf(stderr, "[des] slots: list of %u characters in %u rows (%u entries beside the save)\n", used, w.rows,
            beside);
    show_window(ctx, dlg, p);
}

/* A row was chosen (Load, New Game) or is about to be deleted: the game acts on the save's slot of that row, so the
 * window's four characters go into the save's slots first. If the files can't be moved, the rows show the slots as
 * they are, and the window is off until the list opens again. */
void bring_in(ppu_context* ctx, uint32_t dlg, uint32_t p)
{
    Window& w = *s_win;
    if (w.synced == (int)w.first) return;
    std::string why;
    if (des::slots::sync(w.store, w.list, w.first, &why)) {
        w.synced = (int)w.first;
        if (!why.empty()) fprintf(stderr, "[des] slots: %s\n", why.c_str());
        fprintf(stderr, "[des] slots: characters %u-%u moved into the save's slots (row %u chosen)\n", w.first + 1,
                w.first + 4, vm_read32(dlg + kRow));
        return;
    }
    fprintf(stderr, "[des] slots: could not move characters %u-%u into the save's slots: %s\n", w.first + 1,
            w.first + 4, why.c_str());
    show_slots(ctx, dlg, p);
    w.active = false;
}

/* A delete went through (the game freed a slot of the window's and saved): the list takes the slots back and closes
 * the gap, the characters below moving up and the free row going to the end, as when the list opens. */
bool deleted_one(uint32_t p)
{
    const Window& w = *s_win;
    if (w.synced != (int)w.first) return false;
    for (uint32_t k = 0; k < 4; k++)
        if (w.list[w.first + k].used && !vm_read8(p + kProfUsed + k)) return true;
    return false;
}

void close_gap(ppu_context* ctx, uint32_t dlg, uint32_t p)
{
    Window& w = *s_win;
    take_back(p);
    w.rows = (uint32_t)des::slots::arrange(w.list);
    if (w.first + 4 > w.rows) w.first = w.rows - 4;
    w.synced = (int)w.first;
    for (uint32_t k = 0; k < 4; k++)
        if (w.list[w.first + k].live != (int)k) w.synced = -1;
    fprintf(stderr, "[des] slots: a character was deleted, the list closes up (%u rows)\n", w.rows);
    show_window(ctx, dlg, p);
}

/* The list is left with none of the save's slots in use while characters are beside it (each of the four deleted in
 * turn): the list's first four go into the slots, so the title still offers Load Game (0x007DA2B8 greys it out when
 * the manager's count is 0). */
void fill_empty_save(uint32_t p)
{
    Window& w = *s_win;
    for (uint32_t k = 0; k < 4; k++)
        if (vm_read8(p + kProfUsed + k)) return;
    bool any = false;
    for (const Entry& e : w.list) any = any || e.used;
    if (!any) return;
    std::string why;
    if (!des::slots::sync(w.store, w.list, 0, &why)) {
        fprintf(stderr, "[des] slots: could not move characters 1-4 into the empty save's slots: %s\n", why.c_str());
        return;
    }
    if (!why.empty()) fprintf(stderr, "[des] slots: %s\n", why.c_str());
    for (uint32_t k = 0; k < 4; k++) write_slot(p, k, w.list[k]);
    w.first = 0;
    w.synced = 0;
    fprintf(stderr, "[des] slots: the save's slots were all free: characters 1-4 moved in\n");
}

bool input_on(ppu_context* ctx, uint32_t dlg, uint32_t code)
{
    return (call_game(ctx, func_00F55A18, {dlg, code}) & 0xFFu) != 0;
}

/* ---- The scrollbar ----
 *
 * The game's other long lists have a scrollbar: a track ("Scrollbar_BG", a black rectangle) and a thumb
 * ("scrollbar", a sprite of the menus' texture Menu00). The Load Game list's layout has none: its dialog "T01-00"
 * in menu.drb has 21 pieces. The layout file stays in memory as it was loaded (0x00F99438 checks its magic, turns the
 * offsets of each section into pointers in place and writes "\0brd" over the magic), and a dialog's pieces are made
 * from its records each time it opens. With the setting on, T01-00's record points at a longer list of records: its
 * own 21, then copies of the track and the thumb with shapes of their own, to the right of the rows. The list shows
 * them only while it scrolls (rows > 4) and moves the thumb with the window (in the piece's rect: a piece takes its
 * shape's when it is made).
 *
 * The layout is found from a dialog drawn before the list opens (the title's): a piece's record (+0x1C) is in the
 * file, which starts at the loaded magic before it. The port never frees what it adds; with the setting off, the
 * record gets its own words back. */
/* (four characters as the loaded file holds them, as a big-endian word: written as text, not as a number that reads
 * like a game address) */
constexpr uint32_t tag4(char a, char b, char c, char d) {
    return uint32_t(uint8_t(a)) << 24 | uint32_t(uint8_t(b)) << 16 | uint32_t(uint8_t(c)) << 8 | uint32_t(uint8_t(d));
}
constexpr uint32_t kLoadedMagic = tag4('\0', 'b', 'r', 'd');
constexpr uint32_t kTagStr = tag4('\0', 'R', 'T', 'S'), kTagDlg = tag4('\0', 'G', 'L', 'D'),
                   kTagDlgo = tag4('O', 'G', 'L', 'D'), kTagEnd = tag4('\0', 'D', 'N', 'E');
static_assert(kLoadedMagic == 0x627264u && kTagStr == 0x525453u && kTagDlgo == 0x4F474C44u, "the tags' words");
constexpr uint32_t kDlgStride = 0x40u, kDlgCount = 0x20u, kDlgFirst = 0x24u;   /* a dialog record */
constexpr uint32_t kObjStride = 0x20u, kObjShape = 0x4u;                       /* a piece's record */
constexpr uint32_t kShapeData = 0x4u;          /* a shape entry: its type's name, then its data (x1 y1 x2 y2 first) */
constexpr uint32_t kShapeCopy = 0x20u;         /* (a Sprite's data is 28 bytes, a MonoRect's 20) */
constexpr uint32_t kMaxPieces = 256u;          /* (T01-00 has 21; a mod's layout may have others) */
constexpr uint32_t kScanBack = 0x100000u;      /* how far before a record the file's start is looked for (menu.drb's
                                                * records end 0x89000 into it) */
/* The bar, in the layout's 1280x720: right of the rows (x 208-1073), from the first row's top to the last's bottom.
 * The game's own: a 6-pixel track and a 5-pixel thumb (C05_01, magic_frame10). */
constexpr int16_t kBarLeft = 1085, kBarRight = 1091, kThumbRight = 1090, kBarTop = 152, kBarBottom = 632;
/* A Sprite piece takes its rect from its shape when it is made, as floats x1 y1 x2 y2 at +0x4C; it draws from those. */
constexpr uint32_t kSpriteRect = 0x4Cu;

struct Bar {
    uint32_t file = 0;            /* the menus' layout file, once found */
    uint32_t rec = 0;             /* its record "T01-00" */
    uint32_t own_count = 0, own_first = 0;
    uint32_t list = 0;            /* the longer list: T01-00's own records, the track's, the thumb's; then two shape
                                   * entries and their data */
    uint32_t pieces = 0, room = 0;   /* T01-00's own count, and how many the list has room for */
    bool in = false;              /* the record points at the longer list */
    bool failed = false;          /* the layout isn't as expected: no bar */
    uint32_t tried[32] = {};      /* dialog classes whose pieces aren't in a layout file with T01-00 */
    uint32_t tried_n = 0;
    uint32_t dlg = 0, items = 0, track = 0, thumb = 0;   /* the open list's bar pieces */
    bool thumb_moves = false;     /* the thumb's rect is where kSpriteRect says */
    int16_t y0 = 0, y1 = 0;
};
Bar s_bar;

/* A layout file loaded at f with `inside` in it: its sections walked to the end. */
bool layout_holds(uint32_t f, uint32_t inside)
{
    if (vm_read32(f) != kLoadedMagic || vm_read32(f + 0x10u) != kTagStr) return false;
    uint32_t c = f + 0x10u;
    for (int i = 0; i < 64; i++) {
        if (!des_guest_data(c) || !des_guest_data(c + 0x10u)) return false;
        if (vm_read32(c) == kTagEnd) return inside >= f && inside < c;
        const uint32_t size = vm_read32(c + 4u);
        if (size > 0x1000000u) return false;
        c += 0x10u + size;
    }
    return false;
}

/* A section's data and its entry count. */
uint32_t section(uint32_t f, uint32_t tag, uint32_t* count)
{
    uint32_t c = f + 0x10u;
    for (int i = 0; i < 64 && vm_read32(c) != kTagEnd; i++) {
        if (vm_read32(c) == tag) {
            *count = vm_read32(c + 8u);
            return c + 0x10u;
        }
        c += 0x10u + vm_read32(c + 4u);
    }
    return 0;
}

uint32_t find_record(uint32_t data, uint32_t count, uint32_t stride, const char* name)
{
    for (uint32_t i = 0; data && i < count && i < 0x10000u; i++)
        if (name_is(deref(data + stride * i), name)) return data + stride * i;
    return 0;
}

void bar_failed(const char* why)
{
    s_bar.failed = true;
    fprintf(stderr, "[des] slots: no scrollbar for the Load Game list: %s\n", why);
}

void copy_words(uint32_t to, uint32_t from, uint32_t bytes)
{
    for (uint32_t i = 0; i < bytes; i += 4) vm_write32(to + i, vm_read32(from + i));
}

uint32_t float_bits(float f)
{
    uint32_t u;
    memcpy(&u, &f, sizeof u);
    return u;
}

void put_rect(uint32_t data, int16_t x1, int16_t y1, int16_t x2, int16_t y2)
{
    vm_write16(data + 0u, (uint16_t)x1); vm_write16(data + 2u, (uint16_t)y1);
    vm_write16(data + 4u, (uint16_t)x2); vm_write16(data + 6u, (uint16_t)y2);
}

uint32_t guest_alloc(ppu_context* ctx, uint32_t size)   /* for good (des_heap.cpp's ds_malloc); 0 if none */
{
    const uint64_t r3 = ctx->gpr[3];
    ctx->gpr[3] = size;
    ds_malloc(ctx);
    const uint32_t a = (uint32_t)ctx->gpr[3];
    ctx->gpr[3] = r3;
    return a;
}

/* The layout file holding the record `rec`: T01-00 and the game's own bar records in it, the longer list made. */
bool bar_build(ppu_context* ctx, uint32_t f)
{
    uint32_t n_dlg = 0, n_obj = 0;
    const uint32_t dlgs = section(f, kTagDlg, &n_dlg), objs = section(f, kTagDlgo, &n_obj);
    const uint32_t rec = find_record(dlgs, n_dlg, kDlgStride, "T01-00");
    if (!rec) return false;   /* another layout file */
    const uint32_t count = vm_read32(rec + kDlgCount), first = vm_read32(rec + kDlgFirst);
    const uint32_t track_src = find_record(objs, n_obj, kObjStride, "Scrollbar_BG");
    const uint32_t thumb_src = find_record(objs, n_obj, kObjStride, "scrollbar");
    if (!count || count > kMaxPieces || first < objs || first + count * kObjStride > objs + n_obj * kObjStride ||
        !track_src || !thumb_src) {
        if (logging())
            fprintf(stderr, "[des] slots: T01-00 at %08x: %u pieces from %08x (records %08x, %u), bar %08x %08x\n", rec,
                    count, first, objs, n_obj, track_src, thumb_src);
        bar_failed("the menus' layout is not as expected");
        return true;
    }
    if (!s_bar.list || s_bar.room < count) {
        s_bar.list = guest_alloc(ctx, (count + 2u) * kObjStride + 2u * 8u + 2u * kShapeCopy);
        s_bar.room = count;
        if (!s_bar.list) {
            bar_failed("no memory");
            return true;
        }
    }
    s_bar.pieces = count;
    const uint32_t shapes = s_bar.list + (count + 2u) * kObjStride, datas = shapes + 2u * 8u;
    copy_words(s_bar.list, first, count * kObjStride);
    const uint32_t src[2] = {track_src, thumb_src};
    for (uint32_t k = 0; k < 2; k++) {
        const uint32_t to = s_bar.list + (count + k) * kObjStride;
        const uint32_t shape = deref(src[k] + kObjShape);
        const uint32_t data = shape ? vm_read32(shape + kShapeData) : 0u;
        if (!des_guest_data(shape) || !des_guest_data(data)) {
            bar_failed("the bar's shapes are not where expected");
            return true;
        }
        copy_words(to, src[k], kObjStride);
        vm_write32(to + kObjShape, shapes + 8u * k);
        vm_write32(shapes + 8u * k, vm_read32(shape));
        vm_write32(shapes + 8u * k + kShapeData, datas + kShapeCopy * k);
        for (uint32_t i = 0; i < kShapeCopy; i++) vm_write8(datas + kShapeCopy * k + i, vm_read8(data + i));
    }
    put_rect(datas, kBarLeft, kBarTop, kBarRight, kBarBottom);
    put_rect(datas + kShapeCopy, kBarLeft, kBarTop, kThumbRight, kBarBottom);
    s_bar.file = f;
    s_bar.rec = rec;
    s_bar.own_count = count;
    s_bar.own_first = first;
    s_bar.in = false;
    if (logging())
        fprintf(stderr, "[des] slots: the menus' layout at %08x: T01-00 at %08x (%u pieces from %08x), bar from %08x %08x, "
                "longer list at %08x\n", f, rec, count, first, track_src, thumb_src, s_bar.list);
    return true;
}

/* The layout file a drawn dialog's pieces come from: its start is the loaded magic before them. */
void bar_find(ppu_context* ctx, uint32_t dlg)
{
    const uint32_t vt = vm_read32(dlg);
    for (uint32_t i = 0; i < s_bar.tried_n; i++)
        if (s_bar.tried[i] == vt) return;
    if (s_bar.tried_n < 32) s_bar.tried[s_bar.tried_n++] = vt;
    const uint32_t items = vm_read32(dlg + kPieces), n = vm_read32(dlg + kPieceCount);
    uint32_t rec = 0;
    for (uint32_t i = 0; guest_ok(items) && i < n && i < 1024 && !rec; i++) {
        const uint32_t r = deref(deref(items + 4u * i) + kPieceName);
        if (des_guest_data(r)) rec = r;
    }
    if (!rec) return;
    for (uint32_t f = rec & ~3u, back = 0; back < kScanBack && des_guest_data(f); back += 4u, f -= 4u)
        if (vm_read32(f) == kLoadedMagic && layout_holds(f, rec)) {
            if (bar_build(ctx, f)) s_bar.tried_n = 0;
            return;
        }
}

/* With each dialog drawn: the record points at the longer list while the setting is on (so the list has the bar when
 * it next opens), and at its own records when it is off. */
void bar_place(ppu_context* ctx, uint32_t dlg)
{
    const bool want = more_on();
    if (s_bar.failed || (!want && !s_bar.in)) return;
    /* (gone, or loaded again: T01-00 no longer pointing where the port set it) */
    if (s_bar.file && (vm_read32(s_bar.file) != kLoadedMagic || !name_is(deref(s_bar.rec), "T01-00") ||
                       (s_bar.in && vm_read32(s_bar.rec + kDlgFirst) != s_bar.list))) {
        if (logging()) fprintf(stderr, "[des] slots: the menus' layout at %08x is gone or loaded again\n", s_bar.file);
        s_bar.file = 0;
        s_bar.in = false;
    }
    if (!s_bar.file) {
        if (!want) return;
        bar_find(ctx, dlg);
        if (!s_bar.file) return;
    }
    if (want == s_bar.in) return;
    vm_write32(s_bar.rec + kDlgCount, want ? s_bar.pieces + 2u : s_bar.own_count);
    vm_write32(s_bar.rec + kDlgFirst, want ? s_bar.list : s_bar.own_first);
    s_bar.in = want;
    if (logging()) fprintf(stderr, "[des] slots: T01-00 has %s pieces\n", want ? "the bar's" : "its own");
}

/* Each frame of the list: the bar shown while the window scrolls, the thumb covering the window's rows. */
void show_bar(uint32_t dlg)
{
    if (!s_bar.list) return;
    const uint32_t items = vm_read32(dlg + kPieces);
    if (dlg != s_bar.dlg || items != s_bar.items) {
        s_bar.dlg = dlg;
        s_bar.items = items;
        s_bar.track = s_bar.thumb = 0;
        const uint32_t n = vm_read32(dlg + kPieceCount);
        for (uint32_t i = 0; guest_ok(items) && i < n && i < 1024; i++) {
            const uint32_t piece = deref(items + 4u * i);
            const uint32_t r = guest_ok(piece) ? vm_read32(piece + kPieceName) : 0u;
            if (r == s_bar.list + s_bar.pieces * kObjStride) s_bar.track = piece;
            if (r == s_bar.list + (s_bar.pieces + 1u) * kObjStride) s_bar.thumb = piece;
        }
        const uint32_t rect = s_bar.thumb + kSpriteRect;
        s_bar.thumb_moves = s_bar.thumb && vm_read32(rect) == float_bits(kBarLeft) &&
                            vm_read32(rect + 4u) == float_bits(kBarTop) && vm_read32(rect + 8u) == float_bits(kThumbRight) &&
                            vm_read32(rect + 12u) == float_bits(kBarBottom);
        s_bar.y0 = kBarTop;
        s_bar.y1 = kBarBottom;
        if (logging()) {
            fprintf(stderr, "[des] slots: the list has %u pieces, bar pieces %08x %08x%s\n", n, s_bar.track, s_bar.thumb,
                    s_bar.thumb && !s_bar.thumb_moves ? " (the thumb's rect isn't where expected: it stays whole)" : "");
            if (log_level() >= 2 && s_bar.thumb) {
                std::string words;
                char b[12];
                for (uint32_t i = 0; i < 0x80u; i += 4) {
                    snprintf(b, sizeof b, " %08x", vm_read32(s_bar.thumb + i));
                    words += b;
                }
                fprintf(stderr, "[des] slots: thumb piece:%s\n", words.c_str());
            }
        }
    }
    if (!s_bar.track || !s_bar.thumb) return;
    const Window* w = s_win;
    const bool on = more_on() && w && w->active && w->rows > 4;
    for (uint32_t piece : {s_bar.track, s_bar.thumb}) {
        const uint32_t f = vm_read32(piece + kPieceFlags);
        const uint32_t g = on ? f | kPieceShown : f & ~kPieceShown;
        if (g != f) vm_write32(piece + kPieceFlags, g);
    }
    if (!on || !s_bar.thumb_moves) return;
    const int32_t span = kBarBottom - kBarTop;
    const int16_t y0 = (int16_t)(kBarTop + span * (int32_t)w->first / (int32_t)w->rows);
    const int16_t y1 = (int16_t)(kBarTop + span * (int32_t)(w->first + 4u) / (int32_t)w->rows);
    if (y0 == s_bar.y0 && y1 == s_bar.y1) return;
    s_bar.y0 = y0;
    s_bar.y1 = y1;
    vm_write32(s_bar.thumb + kSpriteRect + 4u, float_bits(y0));
    vm_write32(s_bar.thumb + kSpriteRect + 12u, float_bits(y1));
}

/* SelectProfile's update (0x008161F8), wrapped. It runs the step (0x00812678) when the list takes input; the inputs
 * are asked for first, the step moves the cursor, and what it did says whether the window moves:
 *   Down pressed on the last row: the step wraps to the first row. With characters below, the cursor goes back to
 *     the last row and the window moves down one; at the end of the list, the window goes back to the top.
 *   Down held on the last row: the step stays. With characters below, the window moves down one, with the tick the
 *     step plays for a move.
 *   Up: the same, mirrored.
 * What the step did with the other inputs is seen in the menu's variables (0x00812678):
 *   Cross in Load Game or New Game (mode 1 or 0): the busy byte is set, and variable 0x1D stays 2.
 *   Delete asked for (Square in Load Game, or Cross in the title's Delete, mode 2): variable 0x1D goes to 6 or 9.
 *     The confirm's default is No; on Yes the game frees the slot, saves (0x1D at 4, then 5) and comes back to 2.
 *   Back: 0x1D goes to 3 (mode 2: to 0). */
void profile_step(ppu_context* ctx)
{
    const uint32_t dlg = (uint32_t)ctx->gpr[3];
    if (!guest_ok(dlg) || vm_read32(dlg) != DES_AT(kProfileVt)) {
        func_008161F8(ctx);
        return;
    }
    const uint32_t p = profiles();
    const uint32_t m = menus();
    static bool s_said;
    if (!s_said && log_level() >= 2) {
        s_said = true;
        fprintf(stderr, "[des] slots: update wrapper on %08x (manager %08x)\n", dlg, p);
    }
    /* The rows are built (0x008150E8) in the update that sets the opening byte, so the opening is seen after the
     * update: the byte went from 0 to 1. */
    const bool opening = vm_read8(dlg + kOpening) != 0;
    Window* w = s_win && s_win->active ? s_win : nullptr;
    if (s_win && s_win->reshow) {
        for (uint32_t k = 0; k < 4; k++)
            if (s_win->reshow & (1u << k)) vm_write8(dlg + kLooks + 0x10u * k + kLookShown, s_win->shown[k]);
        s_win->reshow = 0;
    }
    const int32_t v1d_was = var(m, 0x1D);
    const bool busy_was = vm_read8(dlg + kBusy) != 0;
    const bool steps = w && p && !opening && w->rows > 4 && v1d_was != 4 && v1d_was != 5 &&
                       (var(m, 0xFB) == 0 || vm_read32(dlg + kMode) != 2) && !busy_was && !vm_read8(dlg + kBusy + 1);
    bool down = false, down_held = false, up = false, up_held = false;
    if (steps) {
        down = input_on(ctx, dlg, kDownPressed);
        down_held = !down && input_on(ctx, dlg, kDownHeld);
        up = !down && !down_held && input_on(ctx, dlg, kUpPressed);
        up_held = !down && !down_held && !up && input_on(ctx, dlg, kUpHeld);
    }
    const uint32_t row0 = vm_read32(dlg + kRow);
    func_008161F8(ctx);
    if (!opening && vm_read8(dlg + kOpening)) {
        find_pictures(dlg);
        if (p) {
            list_opening(ctx, dlg, p);
            return;
        }
    }
    /* A delete frees the row's slot but leaves its picture up until the list opens again (the game's own list does
     * this too: "No profile data found." beside the deleted character's face). With the setting on, a free row shows
     * an empty frame, whether the rows are a window or the game's own. */
    if (more_on())
        for (uint32_t k = 0; k < 4; k++) {
            if (vm_read8(dlg + kRowUsed + k)) continue;
            const uint32_t shown_at = dlg + kLooks + 0x10u * k + kLookShown;
            if (vm_read8(shown_at)) vm_write8(shown_at, 0);
            show_picture(dlg, k, false);
        }
    if (!w || !p) return;
    const int32_t v1d = var(m, 0x1D);
    const bool chose = vm_read8(dlg + kBusy) && !busy_was && v1d != 3;
    const bool asks_delete = (v1d == 6 || v1d == 9) && v1d != v1d_was;
    const bool left = v1d != v1d_was && (v1d == 3 || (v1d == 0 && vm_read32(dlg + kMode) == 2));
    if (chose || asks_delete) {
        bring_in(ctx, dlg, p);
        return;
    }
    if (left) {
        if (w->synced != (int)w->first) show_slots(ctx, dlg, p);
        fill_empty_save(p);
        w->active = false;
        return;
    }
    /* (only once the list is back: while the delete's saves run, 0x1D at 4 and 5, the game saves the list from the
     * manager) */
    if (v1d == 2 && !vm_read8(dlg + kBusy) && deleted_one(p)) {
        close_gap(ctx, dlg, p);
        return;
    }
    if (!steps ||!(down || down_held || up || up_held)) return;
    const uint32_t row1 = vm_read32(dlg + kRow);
    const uint32_t n = w->rows, was = w->first;
    uint32_t first = was;
    if (down && row0 == 3 && row1 == 0) {
        if (first + 4 < n) { first++; vm_write32(dlg + kRow, 3); }
        else first = 0;
    } else if (down_held && row0 == 3 && row1 == 3 && first + 4 < n) {
        first++;
        call_game(ctx, func_0072D970, {0});
    } else if (up && row0 == 0 && row1 == 3) {
        if (first > 0) { first--; vm_write32(dlg + kRow, 0); }
        else first = n - 4;
    } else if (up_held && row0 == 0 && row1 == 0 && first > 0) {
        first--;
        call_game(ctx, func_0072D970, {0});
    }
    if (first == was) return;
    take_back(p);
    w->first = first;
    show_window(ctx, dlg, p);
}

void profile_update(ppu_context* ctx)
{
    const uint32_t dlg = (uint32_t)ctx->gpr[3];
    profile_step(ctx);
    if (guest_ok(dlg) && vm_read32(dlg) == DES_AT(kProfileVt)) show_bar(dlg);
}

/* ---- New Game ---- */

/* The title's New Game steps (a table at 0x018D1834, each step taking the next): 0x00182E40 puts how many of the
 * save's slots are in use at the step object's +0x34 (0x0091EC70), and 0x00185370 then shows the "no free slot"
 * message when that is 4, else goes on to character creation, which takes the first free slot (0x0091ECB0, at
 * 0x00185778). With more than four characters on, a free row goes into the save's slots first: the list's last window
 * (its last three characters and the free row after them) is moved in, so the new character takes that slot and comes
 * at the end of the list. The game's own message stays when the files can't be moved. */
constexpr uint32_t kNewGameCheck = 0x00185370u;
constexpr uint32_t kStepSlotsUsed = 0x34u;

void make_room(uint32_t step, uint32_t p)
{
    Entry slots[4];
    for (uint32_t k = 0; k < 4; k++) read_slot(p, k, slots[k]);
    const des::slots::Store st = the_store();
    std::vector<Entry> list = des::slots::read_list(st, slots);
    des::slots::arrange(list);
    size_t free_at = 0;
    while (free_at < list.size() && list[free_at].used) free_at++;
    if (free_at == list.size()) return;   /* (arrange always leaves one) */
    const size_t first = free_at >= 3 ? free_at - 3 : 0;
    std::string why;
    if (!des::slots::sync(st, list, first, &why)) {
        fprintf(stderr, "[des] slots: New Game: could not free one of the save's slots: %s\n", why.c_str());
        return;
    }
    if (!why.empty()) fprintf(stderr, "[des] slots: %s\n", why.c_str());
    uint32_t used = 0;
    for (uint32_t k = 0; k < 4; k++) {
        write_slot(p, k, list[first + k]);
        used += list[first + k].used;
    }
    vm_write32(step + kStepSlotsUsed, used);
    if (s_win) s_win->active = false;   /* (the list reads the files again when it next opens) */
    fprintf(stderr, "[des] slots: New Game: characters %zu-%zu moved into the save's slots, slot %zu free\n", first + 1,
            first + 4, free_at - first);
}

void new_game_check(ppu_context* ctx)
{
    const uint32_t step = (uint32_t)ctx->gpr[3];
    const uint32_t p = profiles();
    if (more_on() && p && guest_ok(step) && vm_read32(step + kStepSlotsUsed) > 3u) make_room(step, p);
    func_00185370(ctx);
}

/* ---- The probe (DES_SLOTS_LOG) ---- */

struct Seen {
    uint32_t dlg = 0, row = ~0u, mode = ~0u, used = ~0u, busy = ~0u;
    std::string looks;      /* each row's preview: its shown byte and whether it has a model */
    std::string pics;       /* each row's picture: p shown, . hidden, ? not found */
    int32_t v11 = -100, v1d = -100, v14 = -100, v59 = -100, vfb = -100;
    std::string mgr;
};
PPU_THREAD_LOCAL Seen* s_seen;
PPU_THREAD_LOCAL std::string* s_any_state;   /* DES_SLOTS_LOG=2: the variables and the manager, with any dialog */
PPU_THREAD_LOCAL uint32_t s_vts[64];
PPU_THREAD_LOCAL uint32_t s_vt_count;

/* DES_SLOTS_LOG=2: each dialog class the first time it is drawn, and the title's variables and the manager whenever
 * they change, whichever dialog is up. */
void log_any(uint32_t dlg)
{
    const uint32_t vt = vm_read32(dlg);
    bool known = false;
    for (uint32_t i = 0; i < s_vt_count && !known; i++) known = s_vts[i] == vt;
    if (!known && s_vt_count < 64) {
        s_vts[s_vt_count++] = vt;
        fprintf(stderr, "[des] slots: dialog vt %08x first drawn (at %08x)\n", vt, dlg);
    }
    const uint32_t m = menus();
    char b[96];
    snprintf(b, sizeof b, "var 11=%d 1d=%d 14=%d 59=%d fb=%d | ", var(m, 0x11), var(m, 0x1D), var(m, 0x14), var(m, 0x59),
             var(m, 0xFB));
    const std::string now = b + manager_line(profiles());
    if (!s_any_state) s_any_state = new std::string();
    if (now != *s_any_state) {
        fprintf(stderr, "[des] slots: (vt %08x up) %s\n", vt, now.c_str());
        *s_any_state = now;
    }
}

} // namespace

/* From des_hud.cpp's dialog draw (0x00F60BD0), with each dialog the game draws. */
extern "C" void des_slots_dialog_drawn(ppu_context* ctx, uint32_t dlg)
{
    if (!guest_ok(dlg)) return;
    bar_place(ctx, dlg);
    if (!logging()) return;
    if (log_level() >= 2) log_any(dlg);
    if (vm_read32(dlg) != DES_AT(kProfileVt)) return;
    if (!s_seen) s_seen = new Seen();
    Seen& was = *s_seen;
    Seen now;
    now.dlg = dlg;
    now.row = vm_read32(dlg + kRow);
    now.mode = vm_read32(dlg + kMode);
    now.used = (uint32_t)vm_read8(dlg + kRowUsed) << 24 | (uint32_t)vm_read8(dlg + kRowUsed + 1) << 16 |
               (uint32_t)vm_read8(dlg + kRowUsed + 2) << 8 | vm_read8(dlg + kRowUsed + 3);
    now.busy = (uint32_t)vm_read8(dlg + kBusy) << 8 | vm_read8(dlg + kBusy + 1);
    for (uint32_t k = 0; k < 4; k++) {
        const uint32_t look_at = dlg + kLooks + 0x10u * k;
        now.looks += (char)('0' + vm_read8(look_at + kLookShown));
        now.looks += vm_read32(look_at + 4u) ? 'm' : '-';
        const uint32_t piece = picture(dlg, k);
        now.pics += !piece ? '?' : vm_read32(piece + kPieceFlags) & kPieceShown ? 'p' : '.';
    }
    const uint32_t m = menus();
    now.v11 = var(m, 0x11); now.v1d = var(m, 0x1D); now.v14 = var(m, 0x14); now.v59 = var(m, 0x59); now.vfb = var(m, 0xFB);
    now.mgr = manager_line(profiles());
    if (now.dlg != was.dlg)
        fprintf(stderr, "[des] slots: Load Game list at %08x (manager %08x)\n", dlg, profiles());
    if (now.row != was.row || now.mode != was.mode || now.used != was.used || now.busy != was.busy ||
        now.looks != was.looks || now.pics != was.pics || now.v11 != was.v11 || now.v1d != was.v1d || now.v14 != was.v14 || now.v59 != was.v59 ||
        now.vfb != was.vfb)
        fprintf(stderr,
                "[des] slots: row %u mode %u rows used %08x looks %s pics %s busy %04x | var 11=%d 1d=%d 14=%d 59=%d fb=%d\n",
                now.row, now.mode, now.used, now.looks.c_str(), now.pics.c_str(), now.busy, now.v11, now.v1d, now.v14, now.v59, now.vfb);
    if (now.mgr != was.mgr) fprintf(stderr, "[des] slots: manager %s\n", now.mgr.c_str());
    was = now;
}

extern "C" void des_slots_init(void)
{
    DES_REGISTER_FUNCTION(kProfileUpdate, profile_update);
    DES_REGISTER_FUNCTION(kNewGameCheck, new_game_check);
}
