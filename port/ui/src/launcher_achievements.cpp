// RecompLauncher's achievements for the game's own trophies (docs/206): see launcher_achievements.hpp.
#include "launcher_achievements.hpp"

#include "launcher_link.hpp"
#include "trophy_set.hpp"
#include "version.hpp"

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace ui::launcher_achievements {
namespace {

// Made by install() when the launcher started the game, and never freed: its thread runs until the process ends.
struct Glue {
    launcher::Link link;
    std::mutex m;
    bool listSent = false;
    std::vector<int> live;  // unlocks the hook saw before the list went out
    std::vector<std::string> casualSent;
    std::chrono::steady_clock::time_point next{};
};

std::atomic<Glue*> sGlue{nullptr};

}  // namespace

void install() {
    const char* env = std::getenv("RL_SESSION");
    if (!env || !*env) return;  // not started by the launcher: nothing at all
    launcher::Session session;
    if (!launcher::parse_session(env, session)) {
        std::fprintf(stderr, "[launcher] RL_SESSION is not a pipe, a socket or tcp:<port>:<key>: no achievements\n");
        return;
    }
    Glue* g = new Glue;
    if (!g->link.start(session, launcher::hello_json(kVersion))) {
        std::fprintf(stderr, "[launcher] RL_SESSION does not fit this platform: no achievements\n");
        delete g;
        return;
    }
    sGlue.store(g, std::memory_order_release);
    std::fprintf(stderr, "[launcher] achievements on (%s)\n",
                 session.kind == launcher::Session::kTcp ? "tcp" : session.kind == launcher::Session::kPipe ? "pipe"
                                                                                                           : "socket");
#if DES_DEV
    casual("cheats");  // (a developer build has the dev cheats compiled in)
#endif
    const char* test = std::getenv("DES_TROPHY_TEST");
    if (test && *test) casual("debug");
}

void unlocked(int id, unsigned grade) {
    Glue* g = sGlue.load(std::memory_order_acquire);
    if (!g || grade == 1) return;
    std::lock_guard<std::mutex> lock(g->m);
    if (g->listSent) g->link.send_important(launcher::native_json(id, false));
    else g->live.push_back(id);
}

void casual(const char* reason) {
    Glue* g = sGlue.load(std::memory_order_acquire);
    if (!g || !reason) return;
    std::lock_guard<std::mutex> lock(g->m);
    for (const std::string& r : g->casualSent)
        if (r == reason) return;
    g->casualSent.push_back(reason);
    g->link.send_important(launcher::casual_json(reason));
}

bool quiet() {
    Glue* g = sGlue.load(std::memory_order_acquire);
    return g && g->link.quiet();
}

void poll() {
    Glue* g = sGlue.load(std::memory_order_acquire);
    if (!g) return;
    const auto now = std::chrono::steady_clock::now();
    {
        std::lock_guard<std::mutex> lock(g->m);
        if (g->listSent || now < g->next) return;
        g->next = now + std::chrono::seconds(1);
    }
    // (148 KB: not the stack.) Fails until the runtime has found the game's trophy set (at boot); what was unlocked
    // comes from the unlock file even before the game registers the set.
    std::unique_ptr<sceNpTrophySnapshot> snap(new sceNpTrophySnapshot);
    if (!trophy_set::read(*snap)) return;
    std::vector<launcher::NativeTrophy> set;
    for (unsigned i = 0; i < snap->count && i < 128; i++) {
        const sceNpTrophySnapshotEntry& e = snap->trophies[i];
        launcher::NativeTrophy t;
        t.id = e.trophyId;
        t.grade = e.grade;
        t.title = trophy_set::text_of(e.name, sizeof e.name);
        t.description = trophy_set::text_of(e.detail, sizeof e.detail);
        t.unlocked = e.unlocked != 0;
        set.push_back(std::move(t));
    }
    // The list, then what the player had before, then what the hook saw since it was set: in that order, and under the
    // lock, so an unlock that comes in meanwhile goes out after them.
    std::lock_guard<std::mutex> lock(g->m);
    g->link.set_native_list(launcher::native_list_json(set));
    for (const int id : launcher::earlier_ids(set, g->live)) g->link.send_important(launcher::native_json(id, true));
    for (const int id : g->live) g->link.send_important(launcher::native_json(id, false));
    g->live.clear();
    g->listSent = true;
    size_t listed = 0;
    for (const launcher::NativeTrophy& t : set) listed += t.grade != 1;  // (as on the list: not the platinum)
    std::fprintf(stderr, "[launcher] sent the list of %zu trophies\n", listed);
}

}  // namespace ui::launcher_achievements
