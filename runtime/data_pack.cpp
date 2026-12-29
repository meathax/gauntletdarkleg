// SPDX-License-Identifier: BSD-3-Clause
#include "data_pack.h"

#include "import/hashes.h"

#include <filesystem>
#include <fstream>
#include <limits>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string_view>
#include <system_error>

namespace gdl::mods {
namespace {
namespace fs = std::filesystem;

std::runtime_error invalid(const std::string& reason) {
    return std::runtime_error("data pack " + reason);
}

uint64_t parse_decimal(const std::string& text, uint64_t maximum, const char* field) {
    if (text.empty() || text.front() == '-' ||
        text.find_first_not_of("0123456789") != std::string::npos)
        throw invalid(std::string("has an invalid ") + field);
    size_t used = 0;
    const auto value = std::stoull(text, &used, 10);
    if (used != text.size() || value > maximum)
        throw invalid(std::string("has an out-of-range ") + field);
    return value;
}

bool valid_token(std::string_view value) {
    if (value.empty() || value.size() > 128) return false;
    for (const char ch : value) {
        if (!((ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') ||
              (ch >= '0' && ch <= '9') || ch == '.' || ch == '_' || ch == '-'))
            return false;
    }
    return true;
}

bool valid_sha256(std::string_view value) {
    if (value.size() != 64) return false;
    for (const char ch : value)
        if (!((ch >= '0' && ch <= '9') || (ch >= 'a' && ch <= 'f')))
            return false;
    return true;
}

bool within(const fs::path& child, const fs::path& directory) {
    auto c = child.begin();
    auto d = directory.begin();
    for (; d != directory.end(); ++d, ++c) {
        if (c == child.end() || *c != *d) return false;
    }
    return true;
}

fs::path resolve_pack_file(const fs::path& root, const std::string& path_text) {
    if (path_text.empty() || path_text.find('\\') != std::string::npos)
        throw invalid("contains an invalid path");
    const fs::path relative = fs::u8path(path_text);
    if (relative.empty() || relative.is_absolute() || relative.has_root_name() || relative.has_root_directory() ||
        relative.generic_string().find('\\') != std::string::npos)
        throw invalid("contains an invalid path");
    auto current = root;
    for (const auto& component : relative) {
        if (component.empty() || component == "." || component == "..")
            throw invalid("contains a non-canonical path");
        current /= component;
        std::error_code ec;
        const auto status = fs::symlink_status(current, ec);
        if (ec || fs::is_symlink(status))
            throw invalid("path is missing or contains a symbolic link");
    }
    std::error_code ec;
    const auto canonical = fs::weakly_canonical(current, ec);
    if (ec || !within(canonical, root))
        throw invalid("path escapes its pack directory");
    if (!fs::is_regular_file(canonical, ec) || ec)
        throw invalid("entry is not a regular file");
    return canonical;
}

std::vector<uint8_t> read_verified_file(const fs::path& path, uint64_t expected_bytes,
                                         const std::string& expected_hash) {
    std::error_code ec;
    const auto actual_bytes = fs::file_size(path, ec);
    if (ec || uint64_t(actual_bytes) != expected_bytes)
        throw invalid("entry has the wrong byte length");
    if (expected_bytes > uint64_t(512) * 1024 * 1024)
        throw invalid("entry exceeds the 512 MiB limit");
    std::ifstream input(path, std::ios::binary);
    std::vector<uint8_t> bytes(static_cast<size_t>(expected_bytes));
    if (!bytes.empty()) input.read(reinterpret_cast<char*>(bytes.data()), std::streamsize(bytes.size()));
    // A 0-byte entry is a valid empty file: nothing is read, so the stream is never at EOF.
    if (!input)
        throw invalid("entry cannot be read");
    gdl::import::Sha256 hash;
    hash.update(bytes.data(), bytes.size());
    if (hash.hex() != expected_hash)
        throw invalid("entry SHA-256 does not match");
    return bytes;
}
} // namespace

bool DataPack::load(const fs::path& manifest_or_directory, std::string& error) {
    try {
        clear();
        std::error_code ec;
        fs::path manifest = manifest_or_directory;
        const auto selected = fs::symlink_status(manifest, ec);
        if (!ec && fs::is_symlink(selected))
            throw invalid("selected path must not be a symbolic link");
        if (fs::is_directory(manifest, ec)) manifest /= "manifest.gdlmod";
        if (ec || !fs::is_regular_file(manifest, ec) || ec)
            throw invalid("manifest is not a regular file");
        if (fs::is_symlink(fs::symlink_status(manifest, ec)) || ec)
            throw invalid("manifest must not be a symbolic link");

        const auto root = fs::weakly_canonical(manifest.parent_path(), ec);
        if (ec) throw invalid("directory cannot be resolved");
        manifest = fs::weakly_canonical(manifest, ec);
        if (ec || !within(manifest, root)) throw invalid("manifest escapes its directory");

        std::ifstream input(manifest, std::ios::binary);
        if (!input) throw invalid("manifest cannot be opened");
        std::string line;
        const bool have_header = bool(std::getline(input, line));
        // The entry lines below accept CRLF; the header must too (a pack written on Windows, read on Linux/macOS).
        if (have_header && !line.empty() && line.back() == '\r') line.pop_back();
        if (!have_header || line != "GDL_DATA_PACK_1")
            throw invalid("has an unknown or missing format header");

        DataPack candidate;
        candidate.manifest_ = manifest;
        std::set<fs::path> paths;
        unsigned line_number = 1;
        while (std::getline(input, line)) {
            ++line_number;
            if (!line.empty() && line.back() == '\r') line.pop_back();
            if (line.empty() || line.front() == '#') continue;
            std::istringstream fields(line);
            std::string kind;
            fields >> kind;
            if (kind == "name") {
                if (!candidate.name_.empty() || !(fields >> candidate.name_) || !valid_token(candidate.name_))
                    throw invalid("manifest has an invalid name at line " + std::to_string(line_number));
                std::string extra;
                if (fields >> extra) throw invalid("name has trailing fields");
                continue;
            }
            if (kind != "texture" && kind != "data")
                throw invalid("manifest has an unknown entry at line " + std::to_string(line_number));

            std::string key, bytes_text, hash, path_text;
            if (kind == "texture") {
                std::string width, height, format, mips;
                if (!(fields >> key >> width >> height >> format >> mips >> bytes_text >> hash >> path_text))
                    throw invalid("texture entry is incomplete at line " + std::to_string(line_number));
                std::string extra;
                if (fields >> extra) throw invalid("texture entry has trailing fields");
                const auto id = uint32_t(parse_decimal(key, std::numeric_limits<uint32_t>::max(), "texture id"));
                if (!candidate.textures_.emplace(id, TextureReplacement{}).second)
                    throw invalid("contains duplicate texture id " + key);
                auto& texture = candidate.textures_.at(id);
                texture.id = id;
                texture.width = uint32_t(parse_decimal(width, std::numeric_limits<uint32_t>::max(), "texture width"));
                texture.height = uint32_t(parse_decimal(height, std::numeric_limits<uint32_t>::max(), "texture height"));
                texture.format = uint32_t(parse_decimal(format, std::numeric_limits<uint32_t>::max(), "texture format"));
                texture.mip_count = uint32_t(parse_decimal(mips, std::numeric_limits<uint32_t>::max(), "texture mip count"));
                if (!texture.width || !texture.height || !texture.mip_count)
                    throw invalid("texture dimensions and mip count must be nonzero");
                if (!valid_sha256(hash)) throw invalid("has an invalid SHA-256");
                texture.path = resolve_pack_file(root, path_text);
                if (!paths.insert(texture.path).second) throw invalid("uses the same file twice");
                texture.pixels = read_verified_file(texture.path, parse_decimal(bytes_text, UINT64_MAX, "entry byte length"), hash);
            } else {
                if (!(fields >> key >> bytes_text >> hash >> path_text) || !valid_token(key))
                    throw invalid("data entry is incomplete or has an invalid key");
                std::string extra;
                if (fields >> extra) throw invalid("data entry has trailing fields");
                if (!candidate.data_.emplace(key, DataReplacement{}).second)
                    throw invalid("contains duplicate data key " + key);
                if (!valid_sha256(hash)) throw invalid("has an invalid SHA-256");
                auto& data = candidate.data_.at(key);
                data.key = key;
                data.path = resolve_pack_file(root, path_text);
                if (!paths.insert(data.path).second) throw invalid("uses the same file twice");
                data.bytes = read_verified_file(data.path, parse_decimal(bytes_text, UINT64_MAX, "entry byte length"), hash);
            }
        }
        if (input.bad()) throw invalid("manifest read failed");
        if (candidate.textures_.empty() && candidate.data_.empty())
            throw invalid("contains no entries");
        if (candidate.name_.empty()) candidate.name_ = manifest.parent_path().filename().u8string();
        *this = std::move(candidate);
        error.clear();
        return true;
    } catch (const std::exception& e) {
        error = e.what();
        clear();
        return false;
    }
}

void DataPack::clear() {
    name_.clear();
    manifest_.clear();
    textures_.clear();
    data_.clear();
}

const TextureReplacement* DataPack::texture(uint32_t id) const {
    const auto found = textures_.find(id);
    return found == textures_.end() ? nullptr : &found->second;
}

const DataReplacement* DataPack::data(const std::string& key) const {
    const auto found = data_.find(key);
    return found == data_.end() ? nullptr : &found->second;
}

} // namespace gdl::mods
