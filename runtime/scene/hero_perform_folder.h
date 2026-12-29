// SPDX-License-Identifier: BSD-3-Clause
// Where the new performances of the heroes are (hero_perform.h), and whether they are wanted.
#pragma once

#include "../import/pack_paths.h"
#include "../user_data_path.h"

#include <cctype>
#include <cstdlib>
#include <filesystem>
#include <string>

namespace gdl::scene {

// GDL_HERO_MOTION_DIR, else "motion" beside the hero packs: GDL_HERO_DIR, heroes/ next to the program, art-local/characters of
// the checkout. Without any the arcade's animation stays, and only its wrists are looked after.
inline std::filesystem::path performance_folder() {
    if (auto own = gdl::env_path("GDL_HERO_MOTION_DIR"); !own.empty()) return own;
    std::error_code ec;
    if (auto art = gdl::env_path("GDL_HERO_DIR"); !art.empty()) return art / "motion";
    const auto program = gdl::packs::program_folder();
    if (auto folder = gdl::packs::asset_folder(program, "heroes") / "motion"; std::filesystem::is_directory(folder, ec)) return folder;
    auto project = program.parent_path();
    if (project.filename() == "build") project = project.parent_path();
    if (auto folder = project / "art-local" / "characters" / "motion"; std::filesystem::is_directory(folder, ec)) return folder;
    return "motion";
}

// They belong to the enhanced heroes: off with GDL_HD_HEROES=0 or arcade, and with GDL_HERO_MOTION=0.
inline bool performances_wanted(const char* heroes, const char* motion) {
    const auto off = [](const char* v) {
        std::string s = v ? v : "";
        for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        return s == "0" || s == "off" || s == "false" || s == "none" || s == "arcade";
    };
    return !off(heroes) && !off(motion);
}

} // namespace gdl::scene
