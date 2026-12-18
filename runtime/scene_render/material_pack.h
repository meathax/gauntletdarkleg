#pragma once
// Material-map pack: authored per-texture PBR maps (normal, roughness / metallic, height / emissive, optional albedo
// override), looked up by the content hash of the game's own decoded texture. Format "GDLMAT01", see
// docs/scene_render.md "Material maps". The loader is header-only and has no Direct3D dependency, so the unit test and
// the authoring tool's checks can use it. Nothing here modifies the game's textures; a texture without an entry
// keeps the derived PBR path of the renderer.
//
// File layout (little endian):
//   header   32 bytes: char magic[8] = "GDLMAT01", u32 version = 1, u32 entry_count, u64 index_offset, u32 flags, u32 pad
//   entries  blobs (EntryHeader + map data), referenced by the index
//   index    entry_count x IndexRecord (24 bytes): u64 hash, u64 offset, u32 size, u32 mesh_type_mask
//
// One entry = the maps of one texture, all with the texture's own size (UV shared with the base texture):
//   map 0  normal       BC5_UNORM (format 1): r = x, g = y of the tangent-space normal, x = -dh/du, y = -dh/dv
//                       (v grows down the image rows), z = sqrt(1 - x^2 - y^2)
//   map 1  rough/metal  BC5_UNORM: r = roughness, g = metallic
//   map 2  height/emis  BC5_UNORM: r = height (1 = towards the viewer), g = emissive mask
//   map 3  albedo       RGBA8_UNORM (format 2), optional: rgb = colour, a = weight of the override
// Every map carries its full mip chain (level 0 first, rows tightly packed, BC blocks 16 bytes).
#include <algorithm>
#include <cctype>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <limits>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace gdl::scene_render {

constexpr uint32_t kMaterialPackVersion = 1;
constexpr uint32_t kMaterialEntryMagic = 0x544E454Du;   // "MENT"
enum MaterialMapKind : uint32_t { kMapNormal = 0, kMapRoughMetal = 1, kMapHeightEmissive = 2, kMapAlbedo = 3, kMapCount = 4 };
enum MaterialMapFormat : uint32_t { kMapFormatNone = 0, kMapFormatBC5 = 1, kMapFormatRGBA8 = 2 };

#pragma pack(push, 1)
struct MaterialPackHeader {
    char magic[8];
    uint32_t version, entry_count;
    uint64_t index_offset;
    uint32_t flags, pad;
};
struct MaterialIndexRecord {
    uint64_t hash, offset;
    uint32_t size, mesh_type_mask;
};
struct MaterialEntryHeader {
    uint32_t magic;
    uint16_t width, height;
    uint8_t mip_count, map_mask, cls, profile;
    float normal_strength, height_scale, emissive_gain, rough_bias;
    float tint[3], rt_emission;
    float metallic_force, roughness_force;      // < 0: none (the class profile applies where the map is absent)
    uint32_t flags;
    uint32_t map_offset[kMapCount], map_size[kMapCount], map_format[kMapCount];
    // map_skip: 4 bits per map, the number of top levels that map leaves out (its first stored level is width >> skip).
    // The roughness map of a large entry is stored one level down: roughness is smooth, so the package keeps its
    // download small (tools/materials/shrink_pack.py). So is the height map of a large entry without emission: the
    // relief passes read it at least one level down anyway (scene_shaders.h parallax_uv, displacement), and
    // MaterialInfo::height_lod_bias keeps their level choice on the same stored data. The normal map keeps full detail.
    uint32_t map_skip;
    uint32_t pad[9];
};
#pragma pack(pop)
static_assert(sizeof(MaterialPackHeader) == 32);
static_assert(sizeof(MaterialIndexRecord) == 24);
static_assert(sizeof(MaterialEntryHeader) == 144);

// Per-texture constants handed to the shader (DrawCB::matmap / mattint) and used by the draw loop.
struct MaterialInfo {
    uint32_t cls = 0;                 // MaterialClass override, 0 = none
    uint32_t mesh_type_mask = 0;      // 0 = every mesh type
    uint32_t flags = 0;
    float normal_strength = 1.0f, height_scale = 0.0f, emissive_gain = 0.0f, rough_bias = 0.0f;
    float tint[3] = {1.0f, 1.0f, 1.0f};
    float rt_emission = 0.0f;
    float metallic_force = -1.0f, roughness_force = -1.0f;
    uint32_t map_mask = 0;
    uint32_t profile = 0;             // authoring profile id (tools/materials/profiles.py), 0 = unknown
    uint32_t height_lod_bias = 0;     // top levels the pack left off the height map, beyond those max_dim drops anyway
};

// One map of an entry, level 0 = the first level that is kept.
struct MaterialMapData {
    uint32_t format = kMapFormatNone, width = 0, height = 0;
    struct Level { uint32_t width, height; const uint8_t* data; size_t size; };
    std::vector<Level> levels;
};

// An entry read from the pack. `blob` owns the bytes the levels point into.
struct MaterialEntry {
    MaterialInfo info;
    uint32_t width = 0, height = 0, source_levels = 0;
    MaterialMapData maps[kMapCount];
    std::vector<uint8_t> blob;
    size_t gpu_bytes = 0;             // size of the kept levels, for the VRAM budget
};

inline size_t material_level_size(uint32_t format, uint32_t w, uint32_t h) {
    if (format == kMapFormatBC5) return static_cast<size_t>((w + 3) / 4) * ((h + 3) / 4) * 16;
    if (format == kMapFormatRGBA8) return static_cast<size_t>(w) * h * 4;
    return 0;
}

// Stable 64-bit key of a decoded texture: polynomial hash of the RGBA bytes (b + 1) * M^i, mixed with the size.
// tools/materials/gdlmat.py computes the same value with numpy.
inline uint64_t material_content_hash(const uint8_t* rgba, uint32_t w, uint32_t h) {
    constexpr uint64_t M = 0x9E3779B97F4A7C15ull;
    uint64_t sum = 0, power = 1;
    const size_t n = static_cast<size_t>(w) * h * 4;
    for (size_t i = 0; i < n; ++i) { sum += (static_cast<uint64_t>(rgba[i]) + 1) * power; power *= M; }
    uint64_t x = sum ^ (static_cast<uint64_t>(w) << 40) ^ (static_cast<uint64_t>(h) << 20) ^ n;
    x += 0x9E3779B97F4A7C15ull;
    x = (x ^ (x >> 30)) * 0xBF58476D1CE4E5B9ull;
    x = (x ^ (x >> 27)) * 0x94D049BB133111EBull;
    return x ^ (x >> 31);
}

// GDL_SCENE_MATERIAL_MAPS: off|standard|high (or 0|1|2). Unset means standard when the PBR material model is on; the maps
// never apply without it.
inline unsigned resolve_material_maps(const char* text, unsigned material_model) {
    if (!material_model) return 0;
    if (!text || !*text) return 1;
    std::string s(text);
    for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    if (s == "off" || s == "0" || s == "false" || s == "none") return 0;
    if (s == "high" || s == "2" || s == "max" || s == "ultra") return 2;
    return 1;
}

class MaterialPack {
public:
    // path: the .gdlmat file, or the folder that holds materials.gdlmat. Returns false (pack stays empty) on any problem.
    bool open(const std::string& path, std::string* why = nullptr) {
        std::string file = path;
        if (!file.empty() && file.back() != '/' && file.back() != '\\') {
            std::ifstream probe(file, std::ios::binary);
            if (!probe) file += "/materials.gdlmat";
        } else file += "materials.gdlmat";
        std::lock_guard lock(mutex_);
        mapped_.unmap();
        in_.close();
        in_.clear();
        index_.clear();
        size_ = 0;

        MaterialPackHeader h{};
        uint64_t size = 0;
        if (mapped_.map(file)) {
            size = mapped_.size;
            if (size < sizeof h) return fail(why, "not a GDLMAT01 pack");
            std::memcpy(&h, mapped_.data, sizeof h);
            if (std::memcmp(h.magic, "GDLMAT01", 8) != 0 || h.version != kMaterialPackVersion)
                return fail(why, "not a GDLMAT01 pack");
            if (h.index_offset < sizeof h || h.index_offset > size ||
                static_cast<uint64_t>(h.entry_count) * sizeof(MaterialIndexRecord) > size - h.index_offset)
                return fail(why, "index outside the file");
            const uint8_t* base = mapped_.data + h.index_offset;
            index_.reserve(h.entry_count);
            for (uint32_t i = 0; i < h.entry_count; ++i) {
                MaterialIndexRecord r{};
                std::memcpy(&r, base + static_cast<size_t>(i) * sizeof(MaterialIndexRecord), sizeof r);
                if (r.offset < sizeof h || r.size < sizeof(MaterialEntryHeader) || r.offset > h.index_offset || r.size > h.index_offset - r.offset) continue;   // skip a damaged record
                index_.emplace(r.hash, r);
            }
        } else {
            in_.open(path_from_utf8(file), std::ios::binary);
            if (!in_) return fail(why, "cannot open " + file);
            in_.seekg(0, std::ios::end);
            size = static_cast<uint64_t>(in_.tellg());
            in_.seekg(0);
            in_.read(reinterpret_cast<char*>(&h), sizeof h);
            if (!in_ || std::memcmp(h.magic, "GDLMAT01", 8) != 0 || h.version != kMaterialPackVersion) return fail(why, "not a GDLMAT01 pack");
            if (h.index_offset < sizeof h || h.index_offset > size ||
                static_cast<uint64_t>(h.entry_count) * sizeof(MaterialIndexRecord) > size - h.index_offset)   // no sum: it cannot wrap
                return fail(why, "index outside the file");
            std::vector<MaterialIndexRecord> records(h.entry_count);
            in_.seekg(static_cast<std::streamoff>(h.index_offset));
            in_.read(reinterpret_cast<char*>(records.data()), static_cast<std::streamsize>(records.size() * sizeof(MaterialIndexRecord)));
            if (!in_) return fail(why, "index unreadable");
            index_.reserve(h.entry_count);
            for (const auto& r : records) {
                if (r.offset < sizeof h || r.size < sizeof(MaterialEntryHeader) || r.offset > h.index_offset || r.size > h.index_offset - r.offset) continue;   // skip a damaged record
                index_.emplace(r.hash, r);
            }
        }
        file_ = file;
        size_ = size;
        return true;
    }
    bool loaded() const { return !index_.empty(); }
    size_t size() const { return index_.size(); }
    uint64_t file_size() const { return size_; }
    const std::string& file() const { return file_; }
    bool contains(uint64_t hash) const { return index_.find(hash) != index_.end(); }
    std::vector<uint64_t> hashes() const {
        std::vector<uint64_t> out;
        out.reserve(index_.size());
        for (const auto& kv : index_) out.push_back(kv.first);
        std::sort(out.begin(), out.end());
        return out;
    }

    // Reads and validates the entry of `hash`. max_dim: levels above that size are dropped (bounded VRAM; a BC
    // level never goes below 4 x 4). Returns null if there is no entry or it is damaged. Safe from any thread.
    std::unique_ptr<MaterialEntry> read(uint64_t hash, uint32_t max_dim) {
        const auto it = index_.find(hash);
        if (it == index_.end()) return nullptr;
        const MaterialIndexRecord rec = it->second;
        auto entry = std::make_unique<MaterialEntry>();
        entry->blob.resize(rec.size);
        if (mapped_.data) {
            if (rec.offset > size_ || rec.size > size_ - rec.offset) return nullptr;
            std::memcpy(entry->blob.data(), mapped_.data + rec.offset, rec.size);
        } else {
            std::lock_guard lock(mutex_);
            in_.clear();
            in_.seekg(static_cast<std::streamoff>(rec.offset));
            in_.read(reinterpret_cast<char*>(entry->blob.data()), static_cast<std::streamsize>(rec.size));
            if (!in_) return nullptr;
        }
        MaterialEntryHeader h{};
        std::memcpy(&h, entry->blob.data(), sizeof h);
        if (h.magic != kMaterialEntryMagic || h.width == 0 || h.height == 0 || h.mip_count == 0 || h.mip_count > 16) return nullptr;
        MaterialInfo& info = entry->info;
        info.cls = h.cls; info.mesh_type_mask = rec.mesh_type_mask; info.flags = h.flags;
        info.normal_strength = h.normal_strength; info.height_scale = h.height_scale; info.emissive_gain = h.emissive_gain;
        info.rough_bias = h.rough_bias; info.rt_emission = h.rt_emission;
        std::copy_n(h.tint, 3, info.tint);
        info.metallic_force = h.metallic_force; info.roughness_force = h.roughness_force;
        info.map_mask = h.map_mask;
        info.profile = h.profile;
        entry->width = h.width; entry->height = h.height; entry->source_levels = h.mip_count;
        for (uint32_t k = 0; k < kMapCount; ++k) {
            if (!(h.map_mask & (1u << k))) continue;
            const uint32_t format = h.map_format[k];
            if (format != kMapFormatBC5 && format != kMapFormatRGBA8) return nullptr;
            const uint32_t skip = (h.map_skip >> (4 * k)) & 15u;
            if (skip >= h.mip_count) return nullptr;
            uint32_t w = std::max(1u, static_cast<uint32_t>(h.width) >> skip), hh = std::max(1u, static_cast<uint32_t>(h.height) >> skip);
            if (format == kMapFormatBC5 && ((w & 3) || (hh & 3))) return nullptr;
            if (static_cast<uint64_t>(h.map_offset[k]) + h.map_size[k] > rec.size) return nullptr;
            // levels in the blob; sizes must add up to the declared size
            struct Raw { uint32_t w, h; size_t off, size; };
            std::vector<Raw> raw;
            size_t off = h.map_offset[k];
            for (uint32_t l = skip; l < h.mip_count; ++l) {
                const size_t s = material_level_size(format, w, hh);
                if (off + s > static_cast<size_t>(h.map_offset[k]) + h.map_size[k]) return nullptr;
                raw.push_back({w, hh, off, s});
                off += s;
                w = std::max(1u, w / 2); hh = std::max(1u, hh / 2);
            }
            // drop the levels above max_dim, keeping every BC level at least 4 x 4
            size_t first = 0;
            while (max_dim && first + 1 < raw.size() && std::max(raw[first].w, raw[first].h) > max_dim &&
                   (format != kMapFormatBC5 || (raw[first + 1].w >= 4 && raw[first + 1].h >= 4)))
                ++first;
            if (k == kMapHeightEmissive && skip) {
                // The first level the full chain would have kept under max_dim; the shader corrects its explicit
                // height levels by the difference, so a pack with the top level left out shades like the full one.
                uint32_t full_first = 0, fw = h.width, fh = h.height;
                while (max_dim && full_first + 1 < h.mip_count && std::max(fw, fh) > max_dim &&
                       (format != kMapFormatBC5 || (fw / 2 >= 4 && fh / 2 >= 4))) {
                    ++full_first; fw = std::max(1u, fw / 2); fh = std::max(1u, fh / 2);
                }
                const uint32_t stored_first = skip + static_cast<uint32_t>(first);
                info.height_lod_bias = stored_first > full_first ? std::min(stored_first - full_first, 15u) : 0u;
            }
            MaterialMapData& m = entry->maps[k];
            m.format = format; m.width = raw[first].w; m.height = raw[first].h;
            for (size_t l = first; l < raw.size(); ++l) {
                m.levels.push_back({raw[l].w, raw[l].h, entry->blob.data() + raw[l].off, raw[l].size});
                entry->gpu_bytes += raw[l].size;
            }
        }
        if (!(entry->info.map_mask & 7u)) return nullptr;         // nothing to shade with
        return entry;
    }

private:
    static std::filesystem::path path_from_utf8(const std::string& s) {
#if defined(__cpp_char8_t)
        return std::filesystem::path(std::u8string(reinterpret_cast<const char8_t*>(s.data()), s.size()));
#else
        return std::filesystem::u8path(s);
#endif
    }
    struct MappedFile {
        const uint8_t* data = nullptr;
        void* handle = nullptr;
        uint64_t size = 0;
        MappedFile() = default;
        ~MappedFile() { unmap(); }
        MappedFile(const MappedFile&) = delete;
        MappedFile& operator=(const MappedFile&) = delete;
        bool map(const std::string& file) {
            unmap();
            const auto path = path_from_utf8(file);
#ifdef _WIN32
            HANDLE hfile = CreateFileW(path.c_str(), GENERIC_READ,
                                       FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                       nullptr, OPEN_EXISTING,
                                       FILE_ATTRIBUTE_NORMAL | FILE_FLAG_RANDOM_ACCESS, nullptr);
            if (hfile == INVALID_HANDLE_VALUE) return false;
            LARGE_INTEGER li{};
            HANDLE mapping = nullptr;
            if (GetFileSizeEx(hfile, &li) && li.QuadPart > 0)
                mapping = CreateFileMappingW(hfile, nullptr, PAGE_READONLY, 0, 0, nullptr);
            CloseHandle(hfile);
            if (!mapping) return false;
            const void* view = MapViewOfFile(mapping, FILE_MAP_READ, 0, 0, 0);
            if (!view) { CloseHandle(mapping); return false; }
            data = static_cast<const uint8_t*>(view);
            handle = mapping;
            size = static_cast<uint64_t>(li.QuadPart);
            return true;
#else
            const int fd = ::open(path.c_str(), O_RDONLY | O_CLOEXEC);
            if (fd < 0) return false;
            struct stat info{};
            void* view = MAP_FAILED;
            uint64_t len = 0;
            if (::fstat(fd, &info) == 0 && info.st_size > 0 &&
                static_cast<uint64_t>(info.st_size) <= static_cast<uint64_t>(std::numeric_limits<size_t>::max())) {
                len = static_cast<uint64_t>(info.st_size);
                view = ::mmap(nullptr, static_cast<size_t>(len), PROT_READ, MAP_PRIVATE, fd, 0);
            }
            ::close(fd);
            if (view == MAP_FAILED) return false;
            ::madvise(view, static_cast<size_t>(len), MADV_RANDOM);
            data = static_cast<const uint8_t*>(view);
            handle = reinterpret_cast<void*>(static_cast<uintptr_t>(len));
            size = len;
            return true;
#endif
        }
        void unmap() noexcept {
#ifdef _WIN32
            if (data) UnmapViewOfFile(data);
            if (handle) CloseHandle(static_cast<HANDLE>(handle));
#else
            if (data) ::munmap(const_cast<uint8_t*>(data), static_cast<size_t>(reinterpret_cast<uintptr_t>(handle)));
#endif
            data = nullptr;
            handle = nullptr;
            size = 0;
        }
    };
    bool fail(std::string* why, std::string text) {
        if (why) *why = std::move(text);
        mapped_.unmap();
        in_.close();
        index_.clear();
        size_ = 0;
        return false;
    }
    std::mutex mutex_;
    MappedFile mapped_;
    std::ifstream in_;
    std::string file_;
    uint64_t size_ = 0;
    std::unordered_map<uint64_t, MaterialIndexRecord> index_;
};

} // namespace gdl::scene_render
