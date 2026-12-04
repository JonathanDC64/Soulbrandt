// Written for Demon's Souls. Setup's engine runs one job at a time: a second `run_setup.py` finds the first's lock and
// ends at once with "Setup is already running." (tools/setup/des_setup/pipeline.py lock). The jobs the settings start
// in the game (dlss_files, dlssg_files: NVIDIA's files for DLSS and for its frame generation) can ask for the engine on
// the same frame, at start with both rows on, so they take turns here: a job that finds the slot taken waits and
// starts from its own poll() once the other's end was read. Nothing blocks: a waiting job is a flag and its arguments,
// read once a frame on the UI thread (every caller is on it, so no lock).
#pragma once

namespace ui::setup {

// Whether a job holds the engine now: between its start and the frame that read its end.
inline bool& slot_held() {
    static bool held = false;
    return held;
}

// Takes the engine for a job about to start: false when another job holds it (the caller waits and asks again).
inline bool slot_take() {
    if (slot_held()) return false;
    slot_held() = true;
    return true;
}

// The job that took it has ended or could not start.
inline void slot_release() {
    slot_held() = false;
}

}  // namespace ui::setup
