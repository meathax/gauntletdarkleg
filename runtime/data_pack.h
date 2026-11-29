// SPDX-License-Identifier: BSD-3-Clause
#pragma once

#include <cstdint>
#include <filesystem>
#include <map>
#include <string>
#include <vector>

namespace gdl::mods {

struct TextureReplacement {
    uint32_t id = 0;
    uint32_t width = 0;
    uint32_t height = 0;
    uint32_t format = 0;
    uint32_t mip_count = 0;
    std::filesystem::path path;
    std::vector<uint8_t> pixels;
};

struct DataReplacement {
    std::string key;
    std::filesystem::path path;
    std::vector<uint8_t> bytes;
};

class DataPack {
public:
    bool load(const std::filesystem::path& manifest_or_directory, std::string& error);
    void clear();
    const std::string& name() const { return name_; }
    const std::filesystem::path& manifest() const { return manifest_; }
    const TextureReplacement* texture(uint32_t id) const;
    const DataReplacement* data(const std::string& key) const;

private:
    std::string name_;
    std::filesystem::path manifest_;
    std::map<uint32_t, TextureReplacement> textures_;
    std::map<std::string, DataReplacement> data_;
};

} // namespace gdl::mods
