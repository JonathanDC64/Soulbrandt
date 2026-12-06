// What dlss_jobs_check (dlss_jobs_check.cpp) shares with its stand-ins (dlss_jobs_check_stubs.cpp).
#pragma once

#include <map>
#include <string>

namespace ui::settings {

// The values settings::get gives and settings::set / settings::store write in the check.
std::map<std::string, std::string>& stub_settings();

}  // namespace ui::settings
