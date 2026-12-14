// Written for Demon's Souls. Android only: the notice at the start after a run that ended badly (docs/200). A phone
// shows no crash dialog from a second program, so GameActivity.java writes why the last run ended (Android keeps it:
// the exit reasons) as <data folder>/reports/last-exit.txt, and with a native crash its trace as last-exit-trace.bin.
// At the next start this makes a report zip of them and the last run's log, and the menus ask: the game closed
// unexpectedly, the report is saved, open the issue page? Shown once: the files are renamed to last-exit-<time>.*.
// Everything here is empty off Android.
#pragma once

namespace ui::last_exit {

// Once, at the start: if last-exit.txt is there, zips the report on a thread of its own. Nothing without a data
// folder.
void start();
// The notice is ready to show (the report is zipped).
bool pending();
// Asks the question over whatever is open. Does nothing (and stays pending) while another question is up.
void show();
// Drops the notice (no way to show it: the report is saved and the files renamed anyway).
void discard();

}  // namespace ui::last_exit
