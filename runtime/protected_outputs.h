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
    protect(std::filesystem::path(GDL_PROJECT_ROOT));
#endif
    return guard;
}
}
