#pragma once
// FileSource over the read-only game disk (runtime/fsys.h). Header-only so that the scene
// library itself does not depend on the fsys implementation. Lookup is case-insensitive.

#include "scene_geometry.h"
#include "../fsys.h"

#include <cctype>
#include <string>
#include <unordered_map>

namespace gdl::scene {

class FsysFileSource final : public FileSource {
public:
    explicit FsysFileSource(const gdl::FsysDisk& disk) : disk_(disk) {
        for (const gdl::FsysEntry& e : disk.entries())
            if (!e.is_directory) index_.emplace(lower(e.path), &e);
    }
    int64_t file_size(std::string_view path) override {
        const auto it = index_.find(lower(path));
        return it == index_.end() ? -1 : static_cast<int64_t>(it->second->size);
    }
    size_t pread(std::string_view path, uint64_t offset, void* out, size_t length) override {
        const auto it = index_.find(lower(path));
        return it == index_.end() ? 0 : disk_.pread(it->second->path, offset, out, length);
    }
private:
    static std::string lower(std::string_view s) {
        std::string o(s);
        for (char& c : o) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        return o;
    }
    const gdl::FsysDisk& disk_;
    std::unordered_map<std::string, const gdl::FsysEntry*> index_;
};

} // namespace gdl::scene
