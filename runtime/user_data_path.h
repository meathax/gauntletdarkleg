#pragma once

#include <cstdlib>
#include <filesystem>
#include <string>

namespace gdl {
// A path from an environment variable, or {} when it is unset or empty. On Windows the wide environment is read
// (_wgetenv), so a profile or data folder with non-ASCII characters survives; getenv() returns the ANSI code page
// form, which std::filesystem::path(char*) and u8path() would misread. `name` must be ASCII.
inline std::filesystem::path env_path(const char* name) {
#ifdef _WIN32
    std::wstring wide;
    for (const char* c = name; *c; ++c) wide.push_back(static_cast<wchar_t>(static_cast<unsigned char>(*c)));
    if (const auto* value = _wgetenv(wide.c_str()); value && *value) return std::filesystem::path(value);
#else
    if (const auto* value = std::getenv(name); value && *value) return std::filesystem::path(value);
#endif
    return {};
}

inline std::filesystem::path user_data_path() {
#ifdef _WIN32
    if (const auto* local = _wgetenv(L"LOCALAPPDATA"); local && *local)
        return std::filesystem::path(local) / "GauntletDL";
#else
    const auto* home = std::getenv("HOME");
#ifdef __APPLE__
    if (home && std::filesystem::path(home).is_absolute())
        return std::filesystem::path(home) / "Library" / "Application Support" / "GauntletDL";
#else
    if (const auto* xdg = std::getenv("XDG_DATA_HOME"); xdg && std::filesystem::path(xdg).is_absolute())
        return std::filesystem::path(xdg) / "GauntletDL";
    if (home && std::filesystem::path(home).is_absolute())
        return std::filesystem::path(home) / ".local" / "share" / "GauntletDL";
#endif
#endif
    return {};
}
}
