// Written for Demon's Souls (docs/32, docs/54).
// What this program is: the port's version, the ps3recomp it was built with and the game dump it was built from.
// des_version.h is written on every build by port/cmake/DesVersion.cmake.
#pragma once

#include <cstddef>
#include <string>
#include <string_view>

#include "des_version.h"

namespace ui {
// The name people see: PRODUCT_NAME at the root, docs/130. Not the technical name DemonsSoulsRecomp,
// which the folders keep, nor the downloads' name (package.py's NAME). DES_PRODUCT_NAME is the same text as a
// string literal.
inline constexpr const char* kProductName = DES_PRODUCT_NAME;
// "0.1.0" for a release; "0.1.0-dev.<commits>+g<commit>" on the way to it, ".dirty" with uncommitted changes.
inline constexpr const char* kVersion = DES_VERSION;
// True for a public pre-release ("0.2.3-pre.1", "0.2.3-pre.1+5.gabc1234"): a '-' after major.minor.patch, in the part
// before the first '+' (without ".dirty"), that does not start with "dev" and has no ".dev". The dev builds
// ("0.2.3-dev.5+gabc", "0.2.3-pre.1.dev.5+gabc") and releases ("0.2.2", "0.2.2+22.g0721badc2") are not.
constexpr bool is_pre_release(std::string_view v) {
    v = v.substr(0, v.find('+'));
    if (v.size() >= 6 && v.substr(v.size() - 6) == ".dirty") v.remove_suffix(6);
    const std::size_t dash = v.find('-');
    if (dash == std::string_view::npos) return false;
    const std::string_view pre = v.substr(dash + 1);
    return pre.substr(0, 3) != "dev" && pre.find(".dev") == std::string_view::npos;
}
static_assert(is_pre_release("0.2.3-pre.1"));
static_assert(is_pre_release("0.2.3-pre.1+5.gabc1234"));
static_assert(is_pre_release("0.2.3-pre.1+5.gabc1234.dirty"));
static_assert(!is_pre_release("0.2.3-pre.1.dev.5+gabc1234"));
static_assert(!is_pre_release("0.2.3-dev.5+gabc1234"));
static_assert(!is_pre_release("0.2.3-dev.5+gabc1234.dirty"));
static_assert(!is_pre_release("0.2.2"));
static_assert(!is_pre_release("0.2.2+22.g0721badc2"));
// The text after the version for a person: " (pre-release)" or nothing. A plain constant, so the crash handlers can
// print it without allocating.
inline constexpr const char* kPreReleaseSuffix = is_pre_release(DES_VERSION) ? " (pre-release)" : "";
// The version for a person to read (logs, reports, screens): kVersion, with " (pre-release)" after a pre-release's.
// Comparisons and what is sent to a server keep kVersion.
inline std::string version_label() { return std::string(kVersion) + kPreReleaseSuffix; }
// The fork's release tag ("des-0.14.0-1"), or its commit, as git describe gives it; "unknown" if not known.
inline constexpr const char* kPs3recompVersion = DES_PS3RECOMP_VERSION;
// The SHA-256 of the decrypted EBOOT.ELF the lift was made from; empty if not known.
inline constexpr const char* kDumpSha256 = DES_DUMP_SHA256;
}  // namespace ui
