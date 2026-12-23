#pragma once
// The gore kit: modelled body parts, meat, bones, stumps and debris (art_sources/gore/, built with Blender), the simulated
// blood splashes, and their loaders. Files in assets/fx/gore/ (shipped as <exe>/fx/gore/). Everything is our own art.
// No Direct3D in this header: gore_gpu.inl uploads it.
//
// KIT FILE (*.gkit), little endian
//   char  magic[8] "GDLGKIT1"
//   u32   part_count, vertex_count, index_count, atlas_size
//   KitPart   parts[part_count]
//   KitVertex vertices[vertex_count]
//   u16   indices[index_count]            relative to the part's first_vertex; counter-clockwise seen from outside
// TEXTURES beside it, one square atlas per kit (sizes may differ between the three), values used as stored, no sRGB view:
//   <kit>_albedo.gtex    BC7: rgb = albedo as seen under white light (sRGB coded, no baked light or shadow), a = cavity (1 open)
//   <kit>_normal.gtex    BC5: tangent-space normal xy (OpenGL: +y up)
//   <kit>_surface.gtex   BC5: r = roughness, g = translucency (1 = thin, light passes)
// GTEX FILE: char magic[8] "GDLGTEX1"; u32 width, height, mip_count, dxgi_format (98 = BC7_UNORM, 83 = BC5_UNORM); then the
// mips, largest first, tightly packed (rows of 4x4 blocks, 16 bytes each).
// Writer, reader and encoders: art_sources/gore/gkit.py.
//
// SPLASH FILE (*.gsim), little endian: a liquid simulation as a sequence of meshes
//   char  magic[8] "GDLGSIM1"
//   u32   clip_count, frame_count, vertex_count, index_count
//   SimClip   clips[clip_count]
//   SimFrame  frames[frame_count]
//   SimVertex vertices[vertex_count]
//   u16   indices[index_count]            relative to the frame's first_vertex

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <string_view>
#include <vector>

namespace gdl::scene_render {

inline constexpr unsigned kKitLods = 3;

// Units: centimetres, y up, right handed, the part centred on its centre of mass.
// STUMPS are different: they sit on a cut. Their footprint is the unit disc x^2 + y^2 <= 1 at z = 0 (one unit = the radius of the
// cut, not a centimetre), +z points out of the body, the ragged skin rim may reach 1.12 and hang down to z = -0.25.
struct KitPart {
    char name[24] = {};             // "heart", "meat_03", "stump_arm_1", ...
    uint32_t first_vertex = 0, vertex_count = 0;
    uint32_t first_index[kKitLods] = {}, index_count[kKitLods] = {};   // level 0 is the finest; missing levels repeat the last
    float radius = 1.0f;            // bounding sphere round the origin
    float half[3] = {};             // half extents of the bounding box
    uint32_t flags = 0;             // KitFlag
    uint32_t reserved = 0;
};
static_assert(sizeof(KitPart) == 80);
enum KitFlag : uint32_t { kKitStump = 1u, kKitDry = 2u, kKitSoft = 4u, kKitTube = 8u };

struct KitVertex {
    float pos[3];
    int8_t normal[4];               // xyz
    int8_t tangent[4];              // xyz, w = sign of the bitangent (cross(n, t) * w)
    uint16_t uv[2];                 // 0..65535 = 0..1, v down
    uint8_t mask[4];                // r = large-scale ambient occlusion (255 open), g = hide (255: outer skin / fur, takes the
                                    // creature's own colour), b = bone (255), a = softness (0 rigid .. 255 hangs free and swings)
};
static_assert(sizeof(KitVertex) == 28);

struct SimClip {
    char name[24] = {};             // "burst", "slash", "jet", "through"
    uint32_t first_frame = 0, frame_count = 0;
    float fps = 60.0f;
    float extent[3] = {};           // half size of the position box, in units of the clip (1 = the size it is thrown at)
    float gravity = 0.0f;           // gravity of the simulation in those units / s^2
    uint32_t reserved = 0;
};
static_assert(sizeof(SimClip) == 56);
struct SimFrame { uint32_t first_vertex = 0, vertex_count = 0, first_index = 0, index_count = 0; };
struct SimVertex {
    int16_t pos[3];                 // * extent / 32767. +z is the direction of the blow, +y up, the wound at the origin
    uint16_t thickness;             // 0..65535: depth of liquid behind the point, 1 = half a unit
    int16_t vel[3];                 // * 8 units/s / 32767: where the point goes until the next frame
    int8_t normal[2];               // octahedral
};
static_assert(sizeof(SimVertex) == 16);

inline bool read_whole_file(const std::string& path, std::vector<uint8_t>& out) {
    std::FILE* f = std::fopen(path.c_str(), "rb");
    if (!f) return false;
    std::fseek(f, 0, SEEK_END);
    const long n = std::ftell(f);
    std::fseek(f, 0, SEEK_SET);
    bool ok = n > 0 && n < (256 << 20);
    if (ok) { out.resize(static_cast<size_t>(n)); ok = std::fread(out.data(), 1, out.size(), f) == out.size(); }
    std::fclose(f);
    return ok;
}

struct GoreKit {
    uint32_t atlas_size = 0;
    std::vector<KitPart> parts;
    std::vector<KitVertex> vertices;
    std::vector<uint16_t> indices;

    int find(std::string_view name) const {
        for (size_t i = 0; i < parts.size(); ++i) if (name == parts[i].name) return static_cast<int>(i);
        return -1;
    }
    bool parse(const std::vector<uint8_t>& d) {
        uint32_t h[4];
        if (d.size() < 24 || std::memcmp(d.data(), "GDLGKIT1", 8)) return false;
        std::memcpy(h, d.data() + 8, 16);
        const uint64_t need = 24 + uint64_t{h[0]} * sizeof(KitPart) + uint64_t{h[1]} * sizeof(KitVertex) + uint64_t{h[2]} * 2;
        if (h[0] == 0 || h[0] > 512 || need > d.size()) return false;
        atlas_size = h[3];
        parts.resize(h[0]); vertices.resize(h[1]); indices.resize(h[2]);
        const uint8_t* p = d.data() + 24;
        std::memcpy(parts.data(), p, parts.size() * sizeof(KitPart)); p += parts.size() * sizeof(KitPart);
        std::memcpy(vertices.data(), p, vertices.size() * sizeof(KitVertex)); p += vertices.size() * sizeof(KitVertex);
        std::memcpy(indices.data(), p, indices.size() * 2);
        for (KitPart& k : parts) {
            k.name[23] = 0;
            if (uint64_t{k.first_vertex} + k.vertex_count > vertices.size() || k.vertex_count > 65535) return false;
            for (unsigned l = 0; l < kKitLods; ++l) {
                if (uint64_t{k.first_index[l]} + k.index_count[l] > indices.size() || k.index_count[l] % 3) return false;
                for (uint32_t i = 0; i < k.index_count[l]; ++i) if (indices[k.first_index[l] + i] >= k.vertex_count) return false;
            }
        }
        return true;
    }
};

struct SplashKit {
    std::vector<SimClip> clips;
    std::vector<SimFrame> frames;
    std::vector<SimVertex> vertices;
    std::vector<uint16_t> indices;

    bool parse(const std::vector<uint8_t>& d) {
        uint32_t h[4];
        if (d.size() < 24 || std::memcmp(d.data(), "GDLGSIM1", 8)) return false;
        std::memcpy(h, d.data() + 8, 16);
        const uint64_t need = 24 + uint64_t{h[0]} * sizeof(SimClip) + uint64_t{h[1]} * sizeof(SimFrame) + uint64_t{h[2]} * sizeof(SimVertex) + uint64_t{h[3]} * 2;
        if (h[0] == 0 || h[0] > 64 || need > d.size()) return false;
        clips.resize(h[0]); frames.resize(h[1]); vertices.resize(h[2]); indices.resize(h[3]);
        const uint8_t* p = d.data() + 24;
        std::memcpy(clips.data(), p, clips.size() * sizeof(SimClip)); p += clips.size() * sizeof(SimClip);
        std::memcpy(frames.data(), p, frames.size() * sizeof(SimFrame)); p += frames.size() * sizeof(SimFrame);
        std::memcpy(vertices.data(), p, vertices.size() * sizeof(SimVertex)); p += vertices.size() * sizeof(SimVertex);
        std::memcpy(indices.data(), p, indices.size() * 2);
        for (SimClip& c : clips) { c.name[23] = 0; if (uint64_t{c.first_frame} + c.frame_count > frames.size() || !(c.fps > 0.0f)) return false; }
        for (const SimFrame& f : frames) {
            if (uint64_t{f.first_vertex} + f.vertex_count > vertices.size() || uint64_t{f.first_index} + f.index_count > indices.size() || f.index_count % 3) return false;
            for (uint32_t i = 0; i < f.index_count; ++i) if (indices[f.first_index + i] >= f.vertex_count) return false;
        }
        return true;
    }
};

struct GoreTexture {
    uint32_t width = 0, height = 0, mips = 0, format = 0;
    std::vector<uint8_t> blocks;
    static uint64_t mip_bytes(uint32_t w, uint32_t h, uint32_t mip) {
        const uint64_t bw = std::max(1u, ((w >> mip) + 3) / 4), bh = std::max(1u, ((h >> mip) + 3) / 4);
        return bw * bh * 16;
    }
    bool parse(const std::vector<uint8_t>& d) {
        uint32_t h[4];
        if (d.size() < 24 || std::memcmp(d.data(), "GDLGTEX1", 8)) return false;
        std::memcpy(h, d.data() + 8, 16);
        width = h[0]; height = h[1]; mips = h[2]; format = h[3];
        if (!width || !height || width > 8192 || height > 8192 || !mips || mips > 14 || (width & 3) || (height & 3) || (format != 98 && format != 83)) return false;
        uint64_t need = 0;
        for (uint32_t m = 0; m < mips; ++m) need += mip_bytes(width, height, m);
        if (d.size() - 24 < need) return false;
        blocks.assign(d.begin() + 24, d.begin() + 24 + static_cast<ptrdiff_t>(need));
        return true;
    }
};

// How a part lies on the ground. `hull`: its outermost points in 162 directions, enough to find the lowest point of any pose.
// `stands`: the directions (in the part's own space) that point down when it lies still, the ones where its centre of mass is
// lowest among the neighbouring poses, and how high the centre is then. In centimetres.
struct KitRest {
    struct Stand { std::array<float, 3> down{0.0f, -1.0f, 0.0f}; float height = 1.0f; };
    std::vector<std::array<float, 3>> hull;
    std::vector<Stand> stands;

    float height(float x, float y, float z) const {          // of the centre over the lowest point with (x, y, z) pointing down
        float h = -1.0e9f;
        for (const auto& p : hull) h = std::max(h, p[0] * x + p[1] * y + p[2] * z);
        return h;
    }
    const Stand* nearest(float x, float y, float z) const {
        const Stand* best = nullptr;
        float d = -2.0f;
        for (const Stand& s : stands) if (const float a = s.down[0] * x + s.down[1] * y + s.down[2] * z; a > d) { d = a; best = &s; }
        return best;
    }
};
inline std::array<float, 3> sphere_point(unsigned i, unsigned n) {        // evenly spread directions
    const float y = 1.0f - 2.0f * (static_cast<float>(i) + 0.5f) / static_cast<float>(n), r = std::sqrt(std::max(0.0f, 1.0f - y * y));
    const float a = 2.39996323f * static_cast<float>(i);
    return {r * std::cos(a), y, r * std::sin(a)};
}
inline KitRest kit_rest(const GoreKit& kit, const KitPart& part) {
    KitRest out;
    std::vector<uint32_t> used;
    for (unsigned i = 0; i < 162; ++i) {
        const auto d = sphere_point(i, 162);
        float h = -1.0e9f; uint32_t at = 0;
        for (uint32_t v = 0; v < part.vertex_count; ++v) {
            const float* p = kit.vertices[part.first_vertex + v].pos;
            const float x = p[0] * d[0] + p[1] * d[1] + p[2] * d[2];
            if (x > h) { h = x; at = v; }
        }
        if (part.vertex_count && std::find(used.begin(), used.end(), at) == used.end()) {
            used.push_back(at);
            const float* p = kit.vertices[part.first_vertex + at].pos;
            out.hull.push_back({p[0], p[1], p[2]});
        }
    }
    if (out.hull.empty()) return out;
    struct Found { KitRest::Stand s; unsigned hits; };
    std::vector<Found> found;
    for (unsigned i = 0; i < 48; ++i) {
        // roll downhill from this pose until every small tilt lifts the centre
        auto d = sphere_point(i, 48);
        float h = out.height(d[0], d[1], d[2]);
        for (float step = 0.17f; step > 0.004f;) {
            const std::array<float, 3> any = std::fabs(d[1]) < 0.9f ? std::array<float, 3>{0, 1, 0} : std::array<float, 3>{1, 0, 0};
            std::array<float, 3> u{any[1] * d[2] - any[2] * d[1], any[2] * d[0] - any[0] * d[2], any[0] * d[1] - any[1] * d[0]};
            const float ul = 1.0f / std::sqrt(u[0] * u[0] + u[1] * u[1] + u[2] * u[2]);
            for (float& c : u) c *= ul;
            const std::array<float, 3> w{d[1] * u[2] - d[2] * u[1], d[2] * u[0] - d[0] * u[2], d[0] * u[1] - d[1] * u[0]};
            std::array<float, 3> best = d;
            float low = h;
            for (unsigned k = 0; k < 8; ++k) {
                const float a = static_cast<float>(k) * 0.78539816f, c = std::cos(a) * step, e = std::sin(a) * step;
                std::array<float, 3> q{d[0] + u[0] * c + w[0] * e, d[1] + u[1] * c + w[1] * e, d[2] + u[2] * c + w[2] * e};
                const float l = 1.0f / std::sqrt(q[0] * q[0] + q[1] * q[1] + q[2] * q[2]);
                for (float& x : q) x *= l;
                if (const float t = out.height(q[0], q[1], q[2]); t < low - 1.0e-5f) { low = t; best = q; }
            }
            if (low < h - 1.0e-5f) { d = best; h = low; } else step *= 0.5f;
        }
        Found* same = nullptr;
        for (Found& f : found) if (f.s.down[0] * d[0] + f.s.down[1] * d[1] + f.s.down[2] * d[2] > 0.97f) { same = &f; break; }
        if (!same) found.push_back({{d, h}, 1u});
        else { ++same->hits; if (h < same->s.height) same->s = {d, h}; }
    }
    // the poses it comes to rest in most often
    std::sort(found.begin(), found.end(), [](const Found& a, const Found& b) { return a.hits > b.hits; });
    for (const Found& f : found) if (out.stands.size() < 8 && (f.hits > 1 || out.stands.empty())) out.stands.push_back(f.s);
    return out;
}

// STAIN ATLAS (splats.json beside splats_shape.gtex and splats_edge.gtex): one cell per line, written by
// art_sources/gore/liquid/splats.py. +u is the direction of travel, the centre is where the liquid struck or welled up.
enum class SplatKind : uint8_t { kPool, kSpatter, kGush, kDrip, kSmear, kRun, kCast, kPrint, kCount };
struct SplatCell {
    float uv[4] = {0.0f, 0.0f, 1.0f, 1.0f};       // u0 v0 u1 v1 in the atlas
    float centre[2] = {};                         // -1..1 in the cell
    float half_cm[2] = {10.0f, 10.0f};
    float texels = 256.0f, thickness_mm = 1.0f, grow = 0.1f, coverage = 0.2f;
};
struct SplatAtlas {
    std::vector<SplatCell> cells[static_cast<size_t>(SplatKind::kCount)];

    const std::vector<SplatCell>& of(SplatKind k) const { return cells[static_cast<size_t>(k)]; }
    bool parse(const std::string& text) {
        static constexpr std::string_view names[] = {"pool", "spatter", "gush", "drip", "smear", "run", "cast", "print"};
        const auto number = [&](size_t from, size_t to, std::string_view key, float* v, unsigned n) {
            size_t at = text.find("\"" + std::string(key) + "\"", from);
            if (at == std::string::npos || at >= to) return false;
            at = text.find(':', at) + 1;
            while (at < to && (text[at] == ' ' || text[at] == '[')) ++at;
            const char* p = text.c_str() + at;
            for (unsigned i = 0; i < n; ++i) {
                char* end = nullptr;
                v[i] = std::strtof(p, &end);
                if (end == p || !std::isfinite(v[i])) return false;
                for (p = end; *p == ',' || *p == ' ';) ++p;
            }
            return true;
        };
        float size = 0.0f;
        if (!number(0, text.size(), "atlas", &size, 1) || !(size > 0.0f)) return false;
        for (size_t at = text.find("\"kind\""); at != std::string::npos; at = text.find("\"kind\"", at + 1)) {
            const size_t from = text.rfind('{', at), to = std::min(text.find('}', at), text.size());
            const size_t q = text.find('"', text.find(':', at)) + 1;
            const std::string_view kind(text.data() + q, text.find('"', q) - q);
            const auto it = std::find(std::begin(names), std::end(names), kind);
            float r[4], c[2], cm[2];
            SplatCell cell;
            if (it == std::end(names) || !number(from, to, "rect", r, 4) || !number(from, to, "centre", c, 2) || !number(from, to, "size_cm", cm, 2) ||
                !(r[2] > 0.0f) || !(r[3] > 0.0f) || !(cm[0] > 0.0f) || !(cm[1] > 0.0f)) return false;
            cell.uv[0] = r[0] / size; cell.uv[1] = r[1] / size; cell.uv[2] = (r[0] + r[2]) / size; cell.uv[3] = (r[1] + r[3]) / size;
            cell.centre[0] = (c[0] - r[0]) / r[2] * 2.0f - 1.0f; cell.centre[1] = (c[1] - r[1]) / r[3] * 2.0f - 1.0f;
            cell.half_cm[0] = cm[0] * 0.5f; cell.half_cm[1] = cm[1] * 0.5f;
            cell.texels = std::max(r[2], r[3]);
            number(from, to, "thickness_mm", &cell.thickness_mm, 1); number(from, to, "grow_s", &cell.grow, 1); number(from, to, "coverage", &cell.coverage, 1);
            cells[static_cast<size_t>(it - std::begin(names))].push_back(cell);
        }
        for (const auto& c : cells) if (c.empty()) return false;
        return true;
    }
};

} // namespace gdl::scene_render
