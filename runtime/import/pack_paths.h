#pragma once
#include <filesystem>
#if defined(__APPLE__)
#include <mach-o/dyld.h>
#include <vector>
#elif defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace gdl::packs {
namespace fs=std::filesystem;
// Launchers can start the player with an unrelated working directory.
inline fs::path program_folder() {
#if defined(_WIN32)
    wchar_t buffer[32768];
    const DWORD n=GetModuleFileNameW(nullptr,buffer,DWORD(sizeof(buffer)/sizeof(buffer[0])));
    if(n&&n<sizeof(buffer)/sizeof(buffer[0]))return fs::path(buffer).parent_path();
#elif defined(__APPLE__)
    uint32_t n=0;
    _NSGetExecutablePath(nullptr,&n);
    std::vector<char> buffer(n);
    if(n&&_NSGetExecutablePath(buffer.data(),&n)==0){
        std::error_code ec;
        const auto path=fs::weakly_canonical(buffer.data(),ec);
        if(!ec)return path.parent_path();
    }
#elif defined(__linux__)
    std::error_code ec;
    const auto path=fs::read_symlink("/proc/self/exe",ec);
    if(!ec)return path.parent_path();
#endif
    return fs::current_path();
}

inline fs::path asset_folder(const fs::path& program,const char* name) {
    std::error_code ec;
    const auto contents=program.parent_path();
    if(program.filename()=="MacOS"&&contents.filename()=="Contents"&&
       contents.parent_path().extension()==".app"){
        const auto resources=contents/"Resources"/name;
        if(fs::is_directory(resources,ec))return resources;
        // Earlier native archives put optional packs beside the app.
        const auto flat=contents.parent_path().parent_path()/name;
        if(!fs::is_directory(program/name,ec)&&fs::is_directory(flat,ec))return flat;
    }
    return program/name;
}
}
