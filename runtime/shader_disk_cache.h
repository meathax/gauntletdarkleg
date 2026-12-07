#pragma once
// Crash-safe writes for the on-disk shader bytecode caches (.cso).
// The bytecode goes to <file>.tmp<pid>_<n> first and is renamed over <file> only after every byte was written and the
// file closed cleanly, so a crash, a full disk or two processes writing at once can never leave a truncated shader
// that a later start would load. A failed write removes the temporary file and leaves any older cache file alone.
#include <atomic>
#include <cstdio>
#include <string>
#include <system_error>
#include <filesystem>
#include <process.h>

namespace gdl {

inline bool shader_cache_store(const std::string& file, const void* data, size_t size) {
    if (file.empty() || !data || !size) return false;
    // pid plus a per-process counter: two threads of one process storing the same file must not share a temporary
    static std::atomic<unsigned> seq{0};
    const std::string tmp = file + ".tmp" + std::to_string(_getpid()) + "_" + std::to_string(seq.fetch_add(1, std::memory_order_relaxed));
    FILE* f = std::fopen(tmp.c_str(), "wb");
    if (!f) return false;
    const bool wrote = std::fwrite(data, 1, size, f) == size;
    const bool closed = std::fclose(f) == 0;
    std::error_code ec;
    if (wrote && closed) std::filesystem::rename(tmp, file, ec);  // replaces an existing file
    if (!wrote || !closed || ec) {
        std::remove(tmp.c_str());
        return false;
    }
    return true;
}

// Reads a whole cache file into `out` (resized); false when it is missing, empty, oversized or a short read.
inline bool shader_cache_read(const std::string& file, std::string& out) {
    if (file.empty()) return false;
    FILE* f = std::fopen(file.c_str(), "rb");
    if (!f) return false;
    std::fseek(f, 0, SEEK_END);
    const long n = std::ftell(f);
    std::fseek(f, 0, SEEK_SET);
    bool ok = n > 0 && n <= (16l << 20);
    if (ok) { out.resize(static_cast<size_t>(n)); ok = std::fread(out.data(), 1, out.size(), f) == out.size(); }
    std::fclose(f);
    return ok;
}

}  // namespace gdl
