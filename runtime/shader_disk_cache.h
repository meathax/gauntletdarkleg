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

// The checksum of a DXBC container (bytes 4..19): MD5 over everything from byte 20, with the length in bits at the front of the
// last block and (bits / 4) | 1 at its end instead of MD5's own padding.
inline void shader_cache_dxbc_sum(const uint8_t* data, size_t size, uint32_t out[4]) {
    static constexpr uint32_t K[64] = {
        0xd76aa478, 0xe8c7b756, 0x242070db, 0xc1bdceee, 0xf57c0faf, 0x4787c62a, 0xa8304613, 0xfd469501, 0x698098d8, 0x8b44f7af, 0xffff5bb1,
        0x895cd7be, 0x6b901122, 0xfd987193, 0xa679438e, 0x49b40821, 0xf61e2562, 0xc040b340, 0x265e5a51, 0xe9b6c7aa, 0xd62f105d, 0x02441453,
        0xd8a1e681, 0xe7d3fbc8, 0x21e1cde6, 0xc33707d6, 0xf4d50d87, 0x455a14ed, 0xa9e3e905, 0xfcefa3f8, 0x676f02d9, 0x8d2a4c8a, 0xfffa3942,
        0x8771f681, 0x6d9d6122, 0xfde5380c, 0xa4beea44, 0x4bdecfa9, 0xf6bb4b60, 0xbebfbc70, 0x289b7ec6, 0xeaa127fa, 0xd4ef3085, 0x04881d05,
        0xd9d4d039, 0xe6db99e5, 0x1fa27cf8, 0xc4ac5665, 0xf4292244, 0x432aff97, 0xab9423a7, 0xfc93a039, 0x655b59c3, 0x8f0ccc92, 0xffeff47d,
        0x85845dd1, 0x6fa87e4f, 0xfe2ce6e0, 0xa3014314, 0x4e0811a1, 0xf7537e82, 0xbd3af235, 0x2ad7d2bb, 0xeb86d391};
    static constexpr uint8_t R[4][4] = {{7, 12, 17, 22}, {5, 9, 14, 20}, {4, 11, 16, 23}, {6, 10, 15, 21}};
    uint32_t h[4] = {0x67452301, 0xefcdab89, 0x98badcfe, 0x10325476};
    const auto block = [&h](const uint8_t* p) {
        uint32_t m[16], a = h[0], b = h[1], c = h[2], d = h[3];
        std::memcpy(m, p, 64);
        for (uint32_t i = 0; i < 64; ++i) {
            uint32_t f, g;
            if (i < 16) { f = (b & c) | (~b & d); g = i; }
            else if (i < 32) { f = (d & b) | (~d & c); g = (5 * i + 1) & 15; }
            else if (i < 48) { f = b ^ c ^ d; g = (3 * i + 5) & 15; }
            else { f = c ^ (b | ~d); g = (7 * i) & 15; }
            f += a + K[i] + m[g];
            a = d; d = c; c = b;
            const uint32_t s = R[i / 16][i & 3];
            b += (f << s) | (f >> (32 - s));
        }
        h[0] += a; h[1] += b; h[2] += c; h[3] += d;
    };
    const uint32_t bits = static_cast<uint32_t>(size) * 8u, tail = (bits >> 2) | 1u;
    size_t at = 0;
    for (; size - at >= 64; at += 64) block(data + at);
    const size_t left = size - at;
    uint8_t last[64] = {};
    if (left >= 56) {
        std::memcpy(last, data + at, left);
        last[left] = 0x80;
        block(last);
        std::memset(last, 0, sizeof last);
    } else {
        std::memcpy(last + 4, data + at, left);
        last[4 + left] = 0x80;
    }
    std::memcpy(last, &bits, 4);
    std::memcpy(last + 60, &tail, 4);
    block(last);
    std::memcpy(out, h, 16);
}

// A DXBC/DXIL container starts with "DXBC", its checksum (zero: not signed) and stores its total byte length at offset 24. The
// checksum counts: after a power loss a file can have its right size and a zeroed end, and the pipeline made of it then fails at
// every start until the player clears the cache.
inline bool shader_cache_valid_dxbc(const void* data, size_t size) {
    if (!data || size < 32) return false;
    const auto* b = static_cast<const uint8_t*>(data);
    if (std::memcmp(b, "DXBC", 4) != 0) return false;
    uint32_t stated = 0;
    std::memcpy(&stated, b + 24, 4);
    if (stated != static_cast<uint32_t>(size)) return false;
    uint32_t want[4], sum[4];
    std::memcpy(want, b + 4, 16);
    if (!(want[0] | want[1] | want[2] | want[3])) return true;
    shader_cache_dxbc_sum(b + 20, size - 20, sum);
    return std::memcmp(want, sum, 16) == 0;
}
inline bool shader_cache_valid_dxbc(const std::string& bytes) {
    return shader_cache_valid_dxbc(bytes.data(), bytes.size());
}

}  // namespace gdl
