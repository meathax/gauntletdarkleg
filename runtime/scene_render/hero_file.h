#pragma once
#include <array>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <string_view>

namespace gdl::hero {
// Archive compression can exploit the identical geometry in palette variants.
// Reconstruct the original bytes as the existing bounded model readers request
// them. P1 is a regular mesh and is always next to the variant.
class MeshFile {
    std::ifstream file, reference;
    bool delta = false;
public:
    explicit MeshFile(const std::filesystem::path& path) : file(path, std::ios::binary) {
        char magic[8];
        if (!file.read(magic, sizeof magic)) return;
        if (std::string_view(magic, sizeof magic) != "GDLXOR01") {
            file.seekg(0);
            return;
        }
        delta = true;
        if (path.filename() != "yel.gdh")
            reference.open(path.parent_path() / "yel.gdh", std::ios::binary);
    }
    bool read(char* out, size_t n) {
        if (!file.read(out, n)) return false;
        if (!delta) return true;
        std::array<char, 16384> block;
        while (n) {
            const auto count = n < block.size() ? n : block.size();
            if (!reference.read(block.data(), count)) return false;
            for (size_t j = 0; j < count; ++j) out[j] ^= block[j];
            out += count;
            n -= count;
        }
        return true;
    }
    int peek() {
        if (delta && reference.peek() != std::char_traits<char>::eof()) return 0;
        return file.peek();
    }
};
}
