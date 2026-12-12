#pragma once
#include "output_paths.h"
namespace gdl {
inline OutputPathGuard make_output_path_guard() {
    OutputPathGuard guard;
    auto protect=[&](const std::filesystem::path &root){
        guard.protect_directory(root/"roms","project ROM assets");
        guard.protect_directory(root/"extract","original extracted assets");
    };
    protect(std::filesystem::current_path());
#ifdef GDL_PROJECT_ROOT
    // The checkout the binary was built in. On a player's PC that path names a drive that may be absent or not ready
    // (an empty card reader): resolving it failed with "cannot resolve file aliases (device not ready)" and the game
    // stopped at start (reported 2026-12-12). Only a folder that exists here is worth protecting.
    {std::error_code ec;const std::filesystem::path root(GDL_PROJECT_ROOT);
     if(std::filesystem::is_directory(root,ec)&&!ec)protect(root);}
#endif
    return guard;
}
}
