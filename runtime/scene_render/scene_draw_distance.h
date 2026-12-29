#pragma once
// Draw distance (docs/NEXTGEN_OPTIONS_drawdistance.md): renderer-side removal of pop-in and close fog.
//
// The arcade program hides its short view with close table fog and three culls, all evaluated in the guest:
//   MBObjectCull 0x800A4794        object record +0 = draw distance (squared distance of the model-view origin)
//   MBFrustumCullSphere 0x800A47F0 4:3 frustum, sphere radius = object record +4
//   MBDrawObjectNode 0x800A18DC    LOD = first LOD record whose squared-distance threshold (+0) is not exceeded
//   MBSetFog 0x800ABF68            64-entry W table (0x802042F0), level values from WorldSetFog 0x8004FC10
// The cull result (node byte +1 bit 0x10) is read by gameplay (EnemyIsOnScreen 0x8003D6D4 via 0x8003D73C, generators via
// MBSphereInView 0x800A48F0), so none of this is changed in the guest: the guest keeps its arcade decisions bit for bit and
// the replay gate is untouched at every setting. Instead the capture records every object node of the tree
// (SceneCapture include_culled; the tree holds the whole loaded level) and this file decides on the host which of them the
// scene renderer draws, at which LOD, and how far the fog reaches.
//
//   arcade    nothing here runs (the caller does not call these functions; byte-identical pictures)
//   extended  draw distance x3, LOD switch distances x2.5, frustum margin >= 1.25, fog pushed out x2.5 (table shifted)
//   max       no draw-distance limit (the whole level within the frustum), always the finest LOD, margin >= 1.35, the
//             fog wall replaced by an exponential atmospheric fade (half density 3.5x farther, capped at 85 percent) in the level fog colour
//
// Header only (inline) so that every user (renderer, SceneDriver, live source, tools) links without build-file changes.

#include "scene_capture.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <string>

namespace gdl::scene_render {

enum DrawDistanceMode : int { kDrawArcade = 0, kDrawExtended = 1, kDrawMax = 2 };

// "arcade|extended|max|0|1|2" -> 0..2; unset / unknown -> -1
inline int draw_distance_parse(const char* text) {
    if (!text || !*text) return -1;
    std::string s(text);
    for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    if (s == "arcade" || s == "0" || s == "off" || s == "original") return kDrawArcade;
    if (s == "extended" || s == "1" || s == "far") return kDrawExtended;
    if (s == "max" || s == "2" || s == "maximum" || s == "full") return kDrawMax;
    return -1;
}
// GDL_SCENE_DRAW_DISTANCE, unset = arcade
inline int draw_distance_from_env() {
    const int m = draw_distance_parse(std::getenv("GDL_SCENE_DRAW_DISTANCE"));
    return m < 0 ? kDrawArcade : m;
}

struct DrawDistanceParams {
    float distance_scale = 1.0f;   // multiplies MBObjectCull's draw distance; <= 0: no limit
    float lod_scale = 1.0f;        // multiplies the LOD switch distances; <= 0: always LOD 0
    float min_margin = 1.0f;       // frustum tangent margin at least this
    float fog_scale = 1.0f;        // W scale of the fog table
    bool fog_atmosphere = false;   // replace the fog ramp by an exponential fade
};
inline DrawDistanceParams draw_distance_params(int mode) {
    DrawDistanceParams p;
    if (mode == kDrawExtended) { p.distance_scale = 3.0f; p.lod_scale = 2.5f; p.min_margin = 1.25f; p.fog_scale = 2.5f; }
    else if (mode == kDrawMax) { p.distance_scale = 0.0f; p.lod_scale = 0.0f; p.min_margin = 1.35f; p.fog_scale = 3.5f; p.fog_atmosphere = true; }
    return p;
}

// Statistics of the last select_draw_distance() call (diagnostics and the documentation figures).
struct DrawDistanceStats {
    uint32_t candidates = 0;       // objects the game culled
    uint32_t kept = 0;             // of those, drawn by the port
    uint32_t kept_beyond_distance = 0;   // kept although MBObjectCull's arcade draw distance rejects them
    uint32_t rejected_distance = 0;      // still beyond the (scaled) draw distance
    uint32_t lod_upgraded = 0;     // objects (drawn by the game or not) given a finer LOD than the arcade rule
    uint32_t with_distance = 0;    // objects (all) whose record has a draw distance (+0 > 0)
    uint32_t multi_lod = 0;        // objects (all) whose record has more than one LOD
};
inline DrawDistanceStats& draw_distance_stats() { static thread_local DrawDistanceStats s; return s; }

// Port-side cull of a frame captured with include_culled = true, for draw distance `mode` (> 0). Same plane construction as
// select_wide() (independent side bounds from the projected scissor, widened to `aspect`), with the draw distance and the
// LOD distances scaled, and the LOD of the objects the game drew upgraded by the same rule. Objects the game culled and the
// port does not keep are removed. Returns the number of culled objects kept.
inline uint32_t select_draw_distance(const gdl::scene::GuestRam& s, gdl::scene::SceneFrame& f, float aspect, float margin, bool full_height,
                                     int mode, const gdl::scene::Mat34* eye = nullptr, float eye_fov_deg = 0.0f) {
    using namespace gdl::scene;
    DrawDistanceStats& st = draw_distance_stats();
    st = DrawDistanceStats{};
    const DrawDistanceParams p = draw_distance_params(mode);
    margin = std::max(margin, p.min_margin);
    const ViewState& v = f.view;
    struct Plane {
        float cosine, sine;
        bool contains(float axis, float z, float radius) const { return axis * cosine + z * sine > -radius; }
    };
    const auto plane = [margin](float tangent) {
        tangent *= margin;
        const float c = 1.0f / std::sqrt(1.0f + tangent * tangent);
        return Plane{c, tangent * c};
    };
    const auto angle_plane = [](float half_angle_rad) {
        if (half_angle_rad >= 1.5707963f) return Plane{0.0f, 1.0f};
        return Plane{std::cos(half_angle_rad), std::sin(half_angle_rad)};
    };
    Plane left{}, right{}, bottom{}, top{};
    float near_z = v.near_z;
    if (eye && eye_fov_deg > 0.0f) {
        // First-person eye: build the frustum directly from the 16:9 horizontal FOV setting and display aspect,
        // with an angular turn margin so quick right-stick turns never pop objects at screen edges.
        constexpr float kTurnMarginRad = 36.0f * 0.0174532925f;
        const float safe_aspect = std::max(aspect, 4.0f / 3.0f);
        const float tan_16_9 = std::tan(std::clamp(eye_fov_deg, 40.0f, 150.0f) * 0.00872664626f);
        const float tan_v = (9.0f / 16.0f) * tan_16_9;
        const float tan_h = tan_v * safe_aspect;
        left = right = angle_plane(std::max(std::atan(tan_h * p.min_margin), std::atan(tan_h) + kTurnMarginRad));
        bottom = top = angle_plane(std::max(std::atan(tan_v * p.min_margin), std::atan(tan_v) + kTurnMarginRad));
        near_z = 0.035f;
    } else {
        const float game_w = 512.0f * std::max(aspect, 4.0f / 3.0f) / (4.0f / 3.0f);
        const float extra = (game_w - 512.0f) * 0.5f;
        const float horizontal = v.xscale > 0 ? game_w * 0.5f / v.xscale : v.tan_h;
        const auto bound = [](float original, float pixels, float scale) { return scale > 0.0f ? std::max(original, pixels / scale) : original; };
        left = plane(bound(horizontal, v.xcenter + extra - std::max(0.0f, v.clip_xmin), v.xscale));
        right = plane(bound(horizontal, std::min(512.0f, v.clip_xmax) + extra - v.xcenter, v.xscale));
        const float bottom_y = full_height && extra > 0.0f ? 0.0f : std::max(0.0f, v.clip_ymin);
        bottom = plane(bound(v.tan_v, v.ycenter - bottom_y, v.yscale));
        top = plane(bound(v.tan_v, std::min(384.0f, v.clip_ymax) - v.ycenter, v.yscale));
    }
    const float dist_mul2 = p.distance_scale * p.distance_scale, lod_mul2 = p.lod_scale * p.lod_scale;
    // LOD choice (MBDrawObjectNode 0x800A18DC) with the switch distances scaled; returns -1 for an implausible record
    const auto pick_lod = [&](uint32_t od, float d2) -> int {
        const int32_t nl = s.i32(od + 8);
        if (nl <= 0 || nl > 4) return -1;
        if (p.lod_scale <= 0.0f) return 0;
        int lod = 0;
        while (lod < nl - 1 && d2 > s.f32(od + 0xC + lod * 0x20) * lod_mul2) ++lod;
        return lod;
    };
    const auto apply_lod = [&](SceneObject& o, uint32_t od, int lod) {
        o.lod = static_cast<uint8_t>(lod);
        o.vis = static_cast<uint8_t>((o.vis & ~7u) | 0x10 | lod);
        o.lodrec = od + 0xC + static_cast<uint32_t>(lod) * 0x20u;
        o.lod_flags = s.u32(o.lodrec + 4);
        o.path = (o.lod_flags & 8) ? kPathMesh : kPathC;
        o.mesh_type = (o.lod_flags & 8) ? static_cast<int8_t>(s.i32(o.lodrec + 0x1C)) : -1;
        o.deferred = alpha_deferred(o.flags, o.lod_flags, o.transparency, o.in_alpha_subtree != 0);
    };
    uint32_t kept = 0;
    size_t w = 0;
    for (size_t i = 0; i < f.objects.size(); ++i) {
        SceneObject o = f.objects[i];
        const uint32_t od = o.objdef;
        const bool plausible = s.ok(od, 0x8C);
        float pos[3];
        if (eye) mat_xform(*eye, o.world.data()+9, pos);
        const float* centre = eye ? pos : o.model_view.data()+9;
        const float x = centre[0], y = centre[1], z = centre[2];
        const float d2 = x * x + y * y + z * z;
        if (plausible) {
            if (s.f32(od) > 0.0f) ++st.with_distance;
            if (s.i32(od + 8) > 1) ++st.multi_lod;
        }
        if (o.vis & 0x10) {
            // drawn by the game: only a finer LOD (billboards and records the game did not resolve stay as they are)
            if (plausible && o.lodrec && !o.billboard && !o.billboard_applied) {
                const int lod = pick_lod(od, d2);
                if (lod >= 0 && lod < o.lod) { apply_lod(o, od, lod); ++st.lod_upgraded; }
            }
            f.objects[w++] = o;
            continue;
        }
        ++st.candidates;
        bool keep = false;
        if (plausible) {
            const float maxd = s.f32(od), r = s.f32(od + 4);
            const bool arcade_in = maxd <= 0.0f || d2 < maxd * maxd;
            const bool in_range = arcade_in || p.distance_scale <= 0.0f || d2 < maxd * maxd * dist_mul2;
            if (!in_range) ++st.rejected_distance;
            // Retain nearby geometry in every direction during fast turns,
            // including the player's own hands behind the original near plane.
            if ((eye && d2 < (32.f+r)*(32.f+r)) ||
                (in_range && z + r > near_z && left.contains(x, z, r) && right.contains(-x, z, r) && bottom.contains(y, z, r) &&
                top.contains(-y, z, r))) {
                const int lod = pick_lod(od, d2);
                if (lod >= 0) {
                    // the LOD the arcade rule gives, to count upgrades
                    int arcade_lod = 0;
                    const int32_t nl = s.i32(od + 8);
                    while (arcade_lod < nl - 1 && d2 > s.f32(od + 0xC + arcade_lod * 0x20)) ++arcade_lod;
                    if (lod < arcade_lod) ++st.lod_upgraded;
                    apply_lod(o, od, lod);
                    keep = true;
                    if (!arcade_in) ++st.kept_beyond_distance;
                }
            }
        }
        if (!keep) continue;
        ++kept;
        f.objects[w++] = o;
    }
    f.objects.resize(w);
    rebuild_draw_order(f);
    st.kept = kept;
    return kept;
}

// ---- fog
// Glide table fog: entry i belongs to W = 2^(i>>2) * 8 / (8 - (i & 3)) (guFogTableIndexToW 0x80106F68); the shader's
// fog_factor() finds the fractional position of a W with the inverse below.
inline float fog_index_w(float pos) {
    const float k = std::floor(pos / 4.0f), j = pos - 4.0f * k;
    return std::exp2(k) * 8.0f / (8.0f - j);
}
inline float fog_w_index(float w) {
    const float z = std::clamp(w, 1.0f, 65535.0f);
    const float e = std::floor(std::log2(z)), m = z / std::exp2(e);
    return (e + (2.0f - 2.0f / m)) * 4.0f;
}
// Remaps the 64-entry fog table for draw distance `mode` (> 0). Tables without a ramp (a uniform fade such as
// WorldFogFade 0x8004FCB8, or no fog) are returned unchanged, so level fades and fog-free levels look as in the arcade.
// sky_haze (sky_quality on, mode max): the exponential distance fade is the sky pass's aerial perspective (scene_sky.h,
// sky_aerial() in the sky's own colours), so the table keeps its ramp, only pushed out by the mode's fog_scale.
template <typename In>
inline void remap_fog_table(const In* in, float* out, int mode, bool sky_haze = false) {
    DrawDistanceParams p = draw_distance_params(mode);
    if (sky_haze) p.fog_atmosphere = false;
    float lo = 255.0f, hi = 0.0f;
    for (int k = 0; k < 64; ++k) { lo = std::min(lo, float(in[k])); hi = std::max(hi, float(in[k])); out[k] = float(in[k]); }
    if (mode <= 0 || hi - lo < 6.0f) return;
    const auto sample = [&](float pos) {
        if (pos <= 0.0f) return float(in[0]);
        if (pos >= 63.0f) return float(in[63]);
        const int i = static_cast<int>(pos);
        const float t = pos - float(i);
        return float(in[i]) * (1.0f - t) + float(in[i + 1]) * t;
    };
    if (!p.fog_atmosphere) {
        // the same ramp, fog_scale times farther
        for (int k = 0; k < 64; ++k) out[k] = sample(fog_w_index(fog_index_w(float(k)) / p.fog_scale));
        return;
    }
    // Exponential atmosphere: near haze kept (the value at the near end), approaching the level's fog density only far
    // away. D is chosen so that the fade reaches half of the arcade ramp's height at fog_scale times the W where the arcade
    // table did; the far value is capped below the level maximum so distant architecture stays a silhouette in the haze.
    const float near_v = float(in[0]);
    const float far_v = near_v + (hi - near_v) * 0.85f;
    const float half = near_v + (hi - near_v) * 0.5f;
    float w_half = fog_index_w(63.0f);
    for (int k = 1; k < 64; ++k)
        if (float(in[k]) >= half) {
            const float a = float(in[k - 1]), b = float(in[k]);
            const float t = b > a ? (half - a) / (b - a) : 0.0f;
            w_half = fog_index_w(float(k - 1) + std::clamp(t, 0.0f, 1.0f));
            break;
        }
    const float share = std::min(0.95f, 0.5f * (hi - near_v) / std::max(far_v - near_v, 1.0f));   // of far_v - near_v at w_half
    const float d = std::max(1.0f, w_half * p.fog_scale) / -std::log(1.0f - share);
    for (int k = 0; k < 64; ++k) {
        const float wk = fog_index_w(float(k));
        out[k] = near_v + (far_v - near_v) * (1.0f - std::exp(-wk / d));
    }
}

} // namespace gdl::scene_render
