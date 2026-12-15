// RecompLauncher's achievements for the game's own trophies (docs/206): when the launcher starts the game (RL_SESSION
// is set), the trophy set goes to it as a native list and each unlock as a "native" message, and the launcher shows
// the toasts. Without RL_SESSION nothing here does anything: no thread, no memory.
#pragma once

namespace ui::launcher_achievements {

// Reads RL_SESSION and starts the connection (des_ui_early_init, before the unlock hook is set).
void install();

// A trophy was unlocked (the unlock hook; any thread). Never waits. The platinum is not on the launcher's list and is
// left out.
void unlocked(int id, unsigned grade);

// Each frame, on the render thread: until the game has registered its trophies (about once a second), then sends the
// list, the unlocks from before and the ones the hook saw meanwhile.
void poll();

// The launcher shows the toasts: the game's own stay hidden. Any thread.
bool quiet();

// "Unlocks from now can't be Ranked", once for each reason ("debug": the unlock test knob). Any thread.
void casual(const char* reason);

}  // namespace ui::launcher_achievements
