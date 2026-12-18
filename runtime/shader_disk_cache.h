#pragma once
// Crash-safe writes for the on-disk shader bytecode caches (.cso).
// The bytecode goes to <file>.tmp<pid>_<n> first and is renamed over <file> only after every byte was written and the
// file closed cleanly, so a crash, a full disk or two processes writing at once can never leave a truncated shader
// that a later start would load. A failed write removes the temporary file and leaves any older cache file alone.
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <system_error>
#include <filesystem>
#include <process.h>
#include <windows.h>

namespace gdl {

// Cache paths are UTF-8 (ANSI code page strings from older callers are accepted too): the narrow fopen / rename of an ANSI
// path failed for a user folder with non-ASCII letters, and the shader cache was silently off there.
inline std::wstring shader_cache_wide(const std::string& s) {
    if (s.empty()) return {};
    int n = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s.data(), static_cast<int>(s.size()), nullptr, 0);
    UINT cp = CP_UTF8;
    if (n <= 0) { cp = CP_ACP; n = MultiByteToWideChar(CP_ACP, 0, s.data(), static_cast<int>(s.size()), nullptr, 0); }
    if (n <= 0) return {};
    std::wstring w(static_cast<size_t>(n), L'\0');
    MultiByteToWideChar(cp, cp == CP_UTF8 ? MB_ERR_INVALID_CHARS : 0, s.data(), static_cast<int>(s.size()), w.data(), n);
    return w;
}
inline FILE* shader_cache_fopen(const std::string& file, const char* mode) {
    const std::wstring w = shader_cache_wide(file);
    if (w.empty()) return nullptr;
    wchar_t m[8] = {};
    for (int i = 0; i < 7 && mode[i]; ++i) m[i] = static_cast<wchar_t>(mode[i]);
    return _wfopen(w.c_str(), m);
}

inline bool shader_cache_store(const std::string& file, const void* data, size_t size) {
    if (file.empty() || !data || !size) return false;
    // pid plus a per-process counter: two threads of one process storing the same file must not share a temporary
    static std::atomic<unsigned> seq{0};
    const std::string tmp = file + ".tmp" + std::to_string(_getpid()) + "_" + std::to_string(seq.fetch_add(1, std::memory_order_relaxed));
    FILE* f = shader_cache_fopen(tmp, "wb");
    if (!f) return false;
    const bool wrote = std::fwrite(data, 1, size, f) == size;
    const bool closed = std::fclose(f) == 0;
    std::error_code ec;
    if (wrote && closed) std::filesystem::rename(std::filesystem::path(shader_cache_wide(tmp)), std::filesystem::path(shader_cache_wide(file)), ec);  // replaces an existing file
    if (!wrote || !closed || ec) {
        _wremove(shader_cache_wide(tmp).c_str());
        return false;
    }
    return true;
}

// Reads a whole cache file into `out` (resized); false when it is missing, empty, oversized or a short read.
inline bool shader_cache_read_any(const std::string& file, std::string& out, size_t max_bytes) {
    if (file.empty()) return false;
    FILE* f = shader_cache_fopen(file, "rb");
    if (!f) return false;
    std::fseek(f, 0, SEEK_END);
    const long n = std::ftell(f);
    std::fseek(f, 0, SEEK_SET);
    bool ok = n > 0 && static_cast<unsigned long long>(n) <= max_bytes;
    if (ok) { out.resize(static_cast<size_t>(n)); ok = std::fread(out.data(), 1, out.size(), f) == out.size(); }
    std::fclose(f);
    return ok;
}

inline bool shader_cache_read(const std::string& file, std::string& out) { return shader_cache_read_any(file, out, size_t(16) << 20); }

// A DXBC/DXIL container starts with "DXBC" and stores its total byte length at offset 24.
inline bool shader_cache_valid_dxbc(const void* data, size_t size) {
    if (!data || size < 32) return false;
    const auto* b = static_cast<const uint8_t*>(data);
    if (std::memcmp(b, "DXBC", 4) != 0) return false;
    uint32_t stated = 0;
    std::memcpy(&stated, b + 24, 4);
    return stated == static_cast<uint32_t>(size);
}
inline bool shader_cache_valid_dxbc(const std::string& bytes) {
    return shader_cache_valid_dxbc(bytes.data(), bytes.size());
}

}  // namespace gdl
