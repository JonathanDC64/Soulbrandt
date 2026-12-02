/* Native plugins (docs/184 stage 5e, docs/143 section 8; the interface: port/plugin/des_plugin.h).
 *
 * DES_PLUGINS lists the plugin files ('|' between them). mods.cpp sets it from the mod profile's [[natives]], with
 * only the plugins the player allowed (plugins_allowed.txt: each plugin's set, it and the libraries in its folder),
 * and each set is read again right before its plugin loads (des_ui_plugin_check); a test can set it itself.
 * des_plugins_init runs from ps3_title_options_init: the game's module is loaded and the disc known, and none of the game's code has run yet,
 * so the plugins hook before anything calls what they hook. Each plugin's des_plugin_init gets the table below.
 *
 * Hooks are Dobby's (inline hooks: the target's first instructions become a jump, and a trampoline keeps the
 * originals). A lifted function is native code like any other, so a hook on it catches every call, the lift's own
 * direct calls too. Two limits (docs/143 section 8): a small function the compiler inlined into a caller isn't
 * called there, so the hook misses that caller; and the game's module must be linked without identical-code
 * folding (/OPT:NOICF on Windows), or a hook on one function lands on every function with the same code.
 *
 * Without DES_PLUGINS_HOOKS (a build without Dobby: macOS and Arm for now) DES_PLUGINS is logged and nothing loads. */
#include "ps3emu/ppu_lift.h"
#include "des_region.h"
#include "plugin/des_plugin.h"

#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <mutex>
#include <string>
#include <vector>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#else
#include <dlfcn.h>
#endif

#if DES_PLUGINS_HOOKS
#include "dobby.h"
#endif

extern "C" uint8_t* vm_base;   /* the runtime's (ppu_memory): the PS3's 4 GB start here (ppu_lift.h declares it
                                * only for the lifted sources) */
#ifdef PS3_GAME_SPLIT
extern "C" const void* des_game_function_table(uint64_t* count);   /* des_game_host.cpp: the game module's table */
#else
static const void* des_game_function_table(uint64_t* count)   /* a single exe: the lift's own */
{
    *count = function_table_count;
    return function_table;
}
#endif

namespace {

struct Frame {
    void (*fn)(void*);
    void* user;
};
std::mutex s_mtx;
std::vector<Frame> s_frames;
/* The hooks the plugin whose init runs now has put in (only des_plugins_init's thread runs an init): taken out again
 * when its init fails, so a plugin that isn't used changes nothing. */
bool s_in_init = false;
std::vector<des_game_fn> s_init_hooks;

const char* disc_id()
{
    switch (des_region()) {
    case DesRegion::EU: return "BLES00932";
    case DesRegion::JP: return "BCJS30022";
    case DesRegion::ASIA: return "BCAS20071";
    default: return "BLUS30443";
    }
}

void api_log(const char* name, const char* fmt, ...)
{
    char text[1024];
    va_list ap;
    va_start(ap, fmt);
    std::vsnprintf(text, sizeof text, fmt, ap);
    va_end(ap);
    std::fprintf(stderr, "[plugin] %s: %s\n", name ? name : "?", text);
}

des_game_fn api_find(uint32_t ps3_addr)
{
    uint64_t n = 0;
    const func_entry* t = static_cast<const func_entry*>(des_game_function_table(&n));
    if (!t) return nullptr;
    for (uint64_t i = 0; i < n; i++)
        if (t[i].addr == ps3_addr) return reinterpret_cast<des_game_fn>(t[i].func);
    return nullptr;
}

int api_hook(des_game_fn target, des_game_fn replacement, des_game_fn* original)
{
#if DES_PLUGINS_HOOKS
    if (!target || !replacement || !original) return -1;
    const int r = DobbyHook(reinterpret_cast<void*>(target), reinterpret_cast<void*>(replacement),
                            reinterpret_cast<void**>(original));
    if (r == 0 && s_in_init) s_init_hooks.push_back(target);
    return r;
#else
    (void)target; (void)replacement; (void)original;
    return -1;
#endif
}

int api_unhook(des_game_fn target)
{
#if DES_PLUGINS_HOOKS
    if (!target) return -1;
    const int r = DobbyDestroy(reinterpret_cast<void*>(target));
    if (r == 0 && s_in_init)
        for (std::size_t i = 0; i < s_init_hooks.size(); i++)
            if (s_init_hooks[i] == target) {
                s_init_hooks.erase(s_init_hooks.begin() + std::ptrdiff_t(i));
                break;
            }
    return r;
#else
    (void)target;
    return -1;
#endif
}

void* api_guest(uint32_t ps3_addr) { return vm_base ? vm_base + ps3_addr : nullptr; }   /* (NULL only before the
                                                                                         * game's memory is made) */
uint64_t* api_gpr(des_plugin_ctx* ctx) { return reinterpret_cast<ppu_context*>(ctx)->gpr; }
double* api_fpr(des_plugin_ctx* ctx) { return reinterpret_cast<ppu_context*>(ctx)->fpr; }

int api_on_frame(void (*fn)(void*), void* user)
{
    if (!fn) return -1;
    std::lock_guard<std::mutex> lock(s_mtx);
    s_frames.push_back({fn, user});
    return 0;
}

des_plugin_api s_api;

std::vector<std::string> split(const char* list)
{
    std::vector<std::string> out;
    std::string cur;
    for (const char* p = list; *p; p++) {
        if (*p == '|') {
            if (!cur.empty()) out.push_back(cur);
            cur.clear();
        } else {
            cur += *p;
        }
    }
    if (!cur.empty()) out.push_back(cur);
    return out;
}

extern "C" void des_ui_plugin_result(const char* path, const char* why);   /* des_ui.h: for the Mods screens */
extern "C" int des_ui_plugin_check(const char* path, char* why, unsigned n);   /* des_ui.h: its files as allowed */

/* Loads one plugin (its path as DES_PLUGINS names it) and runs its init; false when either fails (unloaded only when
 * it has no init; its hooks taken out when its init fails), with why in the player's words. */
bool load(const std::string& listed, std::string* why)
{
    /* The files the player allowed, read again now (apply() read them at the start; this is later): a plugin, or a
     * library in its folder, changed since is not loaded. */
    char changed[256] = "";
    if (!des_ui_plugin_check(listed.c_str(), changed, sizeof changed)) {
        std::fprintf(stderr, "[plugin] %s: its files changed since they were allowed, so it isn't loaded\n",
                     listed.c_str());
        *why = changed;
        return false;
    }
    /* The whole path, from the folder the game started in (LoadLibraryExW's search flags refuse a relative one:
     * error 87). */
    std::error_code ec;
    const std::filesystem::path whole = std::filesystem::absolute(std::filesystem::u8path(listed), ec);
    const auto u8 = std::filesystem::path(whole).make_preferred().u8string();
    const std::string path = ec ? listed : std::string(u8.begin(), u8.end());
#ifdef _WIN32
    const int wn = MultiByteToWideChar(CP_UTF8, 0, path.c_str(), -1, nullptr, 0);
    std::wstring w(wn > 0 ? size_t(wn) : 0, L'\0');
    if (wn > 0) MultiByteToWideChar(CP_UTF8, 0, path.c_str(), -1, &w[0], wn);
    for (wchar_t& c : w)   /* (the LOAD_LIBRARY_SEARCH flags want backslashes) */
        if (c == L'/') c = L'\\';
    HMODULE m = LoadLibraryExW(w.c_str(), nullptr, LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_DEFAULT_DIRS);
    if (!m) {
        const unsigned long e = GetLastError();
        std::fprintf(stderr, "[plugin] %s: can't be loaded (Windows error %lu)\n", listed.c_str(), e);
        *why = e == ERROR_BAD_EXE_FORMAT ? "it isn't a program for this PC (Windows error 193)"
             : e == ERROR_MOD_NOT_FOUND  ? "a file it needs isn't there (Windows error 126)"
                                         : "Windows can't load it (error " + std::to_string(e) + ")";
        return false;
    }
    auto init = reinterpret_cast<des_plugin_init_fn>(reinterpret_cast<void*>(GetProcAddress(m, "des_plugin_init")));
#else
    void* m = dlopen(path.c_str(), RTLD_NOW | RTLD_LOCAL);
    if (!m) {
        const char* e = dlerror();
        std::fprintf(stderr, "[plugin] %s: can't be loaded (%s)\n", listed.c_str(), e ? e : "?");
        *why = std::string("it can't be loaded (") + (e ? e : "?") + ")";
        return false;
    }
    auto init = reinterpret_cast<des_plugin_init_fn>(dlsym(m, "des_plugin_init"));
#endif
    if (!init) {
        std::fprintf(stderr, "[plugin] %s: has no des_plugin_init, so it isn't a plugin for this game\n", listed.c_str());
        *why = "it isn't a plugin for this game";
#ifdef _WIN32
        FreeLibrary(m);
#else
        dlclose(m);
#endif
        return false;
    }
    std::size_t frames;
    {
        std::lock_guard<std::mutex> lock(s_mtx);
        frames = s_frames.size();
    }
    s_init_hooks.clear();
    s_in_init = true;
    const int r = init(&s_api);
    s_in_init = false;
    if (r != 0) {
        /* Not used: its hooks come out and its frame calls go (it stays loaded: code of its may still run) */
        int undone = 0;
        for (auto it = s_init_hooks.rbegin(); it != s_init_hooks.rend(); ++it) undone += api_unhook(*it) == 0;
        s_init_hooks.clear();
        {
            std::lock_guard<std::mutex> lock(s_mtx);
            if (s_frames.size() > frames) s_frames.resize(frames);
        }
        std::fprintf(stderr, "[plugin] %s: its init returned %d, so it is not used%s\n", listed.c_str(), r,
                     undone ? " (the hooks it put in are taken out)" : "");
        *why = "it stopped at its start (" + std::to_string(r) + ")";
        return false;
    }
    s_init_hooks.clear();
    std::fprintf(stderr, "[plugin] %s: loaded\n", listed.c_str());
    return true;
}

}  // namespace

/* From ps3_title_options_init, once the game's module is loaded and before any of its code runs. */
extern "C" void des_plugins_init(void)
{
    const char* list = std::getenv("DES_PLUGINS");
    if (!list || !*list) return;
#if !DES_PLUGINS_HOOKS
    std::fprintf(stderr, "[plugin] DES_PLUGINS is set, but this build has no plugin support: none loaded\n");
    for (const std::string& p : split(list)) des_ui_plugin_result(p.c_str(), "this version of the game has no plugin support");
    return;
#else
    s_api.version = DES_PLUGIN_API_VERSION;
    s_api.size = sizeof s_api;
    s_api.disc = disc_id();
    s_api.log = api_log;
    s_api.find = api_find;
    s_api.hook = api_hook;
    s_api.unhook = api_unhook;
    s_api.guest = api_guest;
    s_api.gpr = api_gpr;
    s_api.fpr = api_fpr;
    s_api.on_frame = api_on_frame;
    int n = 0;
    for (const std::string& p : split(list)) {
        std::string why;
        const bool ok = load(p, &why);
        n += ok;
        des_ui_plugin_result(p.c_str(), ok ? "" : why.c_str());
    }
    std::fprintf(stderr, "[plugin] %d plugin%s loaded, for %s\n", n, n == 1 ? "" : "s", s_api.disc);
#endif
}

/* From des_menu_tick (des_menu_sfx.cpp), once a frame on the game's main thread. */
extern "C" void des_plugins_frame(void)
{
    if (s_frames.empty()) return;   /* (only des_plugins_init adds, before the game runs) */
    for (const Frame& f : s_frames) f.fn(f.user);
}
