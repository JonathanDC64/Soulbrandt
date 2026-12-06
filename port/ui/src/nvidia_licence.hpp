// Written for Demon's Souls. NVIDIA's licences for DLSS (dlss_files.hpp) and for DLSS frame generation
// (dlssg_files.hpp), as the licence screen (nvidia_licence_window.hpp) and the receipts need them: each licence's name
// and the page it is read at, and the two SHA-256 sums setup's jobs check an acceptance against. All of it comes from
// the pin tables setup keeps (tools/setup/des_setup/dlss.json and dlssg.json, beside the engine's script): the sums
// are the pinned licence texts', so a pin that moves to a new text moves the sum, and the receipt kept for the old one
// no longer matches: the screen asks again.
//
// One acceptance covers both: accept() writes the receipt of each (settings dlss_licence and dlssg_licence), so
// whichever of the two engines is picked next is not asked again. Nothing here downloads anything.
#pragma once

#include <filesystem>
#include <string>
#include <vector>

namespace ui::nvidia {

struct Licence {
    std::string name;  // "NVIDIA DLSS SDK licence"
    std::string url;   // the page it is read at (GitHub, at the pinned commit)
};

struct Pins {
    std::string dlssSum;   // SHA-256 of the DLSS licence text (dlss.json)
    std::string dlssgSum;  // of the combined texts for frame generation (dlssg.json's licence_sha256)
    std::vector<Licence> licences;  // each licence of both, by name
};

// Reads the two tables in `folder` (tools/setup/des_setup). False, with `why` for the log, when one is missing or not
// what is expected.
bool read_pins(const std::filesystem::path& folder, Pins& out, std::string& why);

// The tables beside setup's script (setup::engine_script), read once. Null, with `why`, when they cannot be read.
const Pins* pins(std::string& why);

// The receipt kept for this licence matches the pinned text's sum.
bool accepted(const Pins& pins, bool frameGeneration);
// Both receipts, for the sums pinned now. Stored in settings.ini (settings::store: no value reaches the environment).
void accept(const Pins& pins);

}  // namespace ui::nvidia
