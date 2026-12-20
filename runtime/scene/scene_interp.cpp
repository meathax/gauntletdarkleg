// Frame interpolation. See scene_interp.h and docs/interpolation_design.md.
#include "scene_interp.h"

#include <algorithm>
#include <cmath>

namespace gdl::scene {

namespace {
struct Quat { float w, x, y, z; };
struct Basis { float r[3][3]; };   // r[i] = i-th basis vector (column of the rotation)

float dot3(const float* a, const float* b) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }

// Orthonormal right-handed frame from the 3x3 part: X normalised, Y made orthogonal, Z = X x Y.
Basis orthonormal(const Mat34& m) {
    Basis b;
    float lx = std::sqrt(dot3(&m[0], &m[0]));
    if (lx < 1e-20f) { b = Basis{{{1, 0, 0}, {0, 1, 0}, {0, 0, 1}}}; return b; }
    for (int k = 0; k < 3; ++k) b.r[0][k] = m[k] / lx;
    const float d = dot3(&m[3], b.r[0]);
    float y[3] = {m[3] - d * b.r[0][0], m[4] - d * b.r[0][1], m[5] - d * b.r[0][2]};
    float ly = std::sqrt(dot3(y, y));
    if (ly < 1e-20f) {
        // degenerate Y: pick any vector orthogonal to X
        const float ax = std::fabs(b.r[0][0]), ay = std::fabs(b.r[0][1]), az = std::fabs(b.r[0][2]);
        float t[3] = {0, 0, 0};
        t[(ax <= ay && ax <= az) ? 0 : (ay <= az ? 1 : 2)] = 1;
        const float dd = dot3(t, b.r[0]);
        for (int k = 0; k < 3; ++k) y[k] = t[k] - dd * b.r[0][k];
        ly = std::sqrt(dot3(y, y));
    }
    for (int k = 0; k < 3; ++k) b.r[1][k] = y[k] / ly;
    b.r[2][0] = b.r[0][1] * b.r[1][2] - b.r[0][2] * b.r[1][1];
    b.r[2][1] = b.r[0][2] * b.r[1][0] - b.r[0][0] * b.r[1][2];
    b.r[2][2] = b.r[0][0] * b.r[1][1] - b.r[0][1] * b.r[1][0];
    return b;
}

Quat to_quat(const Basis& b) {
    // rotation matrix element (row i, column j) = b.r[j][i]
    const float m00 = b.r[0][0], m11 = b.r[1][1], m22 = b.r[2][2];
    const float m01 = b.r[1][0], m10 = b.r[0][1], m02 = b.r[2][0], m20 = b.r[0][2], m12 = b.r[2][1], m21 = b.r[1][2];
    Quat q;
    const float tr = m00 + m11 + m22;
    if (tr > 0) {
        const float s = std::sqrt(tr + 1.0f) * 2;
        q = {0.25f * s, (m21 - m12) / s, (m02 - m20) / s, (m10 - m01) / s};
    } else if (m00 > m11 && m00 > m22) {
        const float s = std::sqrt(1.0f + m00 - m11 - m22) * 2;
        q = {(m21 - m12) / s, 0.25f * s, (m01 + m10) / s, (m02 + m20) / s};
    } else if (m11 > m22) {
        const float s = std::sqrt(1.0f + m11 - m00 - m22) * 2;
        q = {(m02 - m20) / s, (m01 + m10) / s, 0.25f * s, (m12 + m21) / s};
    } else {
        const float s = std::sqrt(1.0f + m22 - m00 - m11) * 2;
        q = {(m10 - m01) / s, (m02 + m20) / s, (m12 + m21) / s, 0.25f * s};
    }
    return q;
}

Basis from_quat(const Quat& q) {
    const float w = q.w, x = q.x, y = q.y, z = q.z;
    Basis b;
    b.r[0][0] = 1 - 2 * (y * y + z * z); b.r[0][1] = 2 * (x * y + w * z);     b.r[0][2] = 2 * (x * z - w * y);
    b.r[1][0] = 2 * (x * y - w * z);     b.r[1][1] = 1 - 2 * (x * x + z * z); b.r[1][2] = 2 * (y * z + w * x);
    b.r[2][0] = 2 * (x * z + w * y);     b.r[2][1] = 2 * (y * z - w * x);     b.r[2][2] = 1 - 2 * (x * x + y * y);
    return b;
}

Quat slerp(const Quat& a, Quat b, float t) {
    float d = a.w * b.w + a.x * b.x + a.y * b.y + a.z * b.z;
    if (d < 0) { d = -d; b = {-b.w, -b.x, -b.y, -b.z}; }
    float ka, kb;
    if (d > 0.9995f) { ka = 1 - t; kb = t; }
    else {
        const float th = std::acos(d), sn = std::sin(th);
        ka = std::sin((1 - t) * th) / sn; kb = std::sin(t * th) / sn;
    }
    Quat q = {ka * a.w + kb * b.w, ka * a.x + kb * b.x, ka * a.y + kb * b.y, ka * a.z + kb * b.z};
    const float n = std::sqrt(q.w * q.w + q.x * q.x + q.y * q.y + q.z * q.z);
    return {q.w / n, q.x / n, q.y / n, q.z / n};
}

float quat_angle_deg(const Quat& a, const Quat& b) {
    float d = std::fabs(a.w * b.w + a.x * b.x + a.y * b.y + a.z * b.z);
    if (d > 1) d = 1;
    return 2.0f * std::acos(d) * 57.29577951f;
}

float det3(const Mat34& m) {
    return m[0] * (m[4] * m[8] - m[5] * m[7]) - m[1] * (m[3] * m[8] - m[5] * m[6]) + m[2] * (m[3] * m[7] - m[4] * m[6]);
}

float lerp(float a, float b, float t) { return a + (b - a) * t; }

uint32_t lerp_colour(uint32_t a, uint32_t b, float t) {
    uint32_t out = 0;
    for (int sh = 0; sh < 32; sh += 8) {
        const float va = static_cast<float>((a >> sh) & 0xFF), vb = static_cast<float>((b >> sh) & 0xFF);
        out |= (static_cast<uint32_t>(lerp(va, vb, t) + 0.5f) & 0xFF) << sh;
    }
    return out;
}

float dist3(const float* a, const float* b) {
    const float x = a[0] - b[0], y = a[1] - b[1], z = a[2] - b[2];
    return std::sqrt(x * x + y * y + z * z);
}

// The flip test and the blend need the same rotation decomposition. Keep it
// local to this match so a changed frame never reuses another pair's result.
struct Rotation {
    Basis basis;
    Quat quat;
    explicit Rotation(const Mat34& m) : basis(orthonormal(m)), quat(to_quat(basis)) {}
};

Mat34 blend_transform(const Mat34& a, const Mat34& b, const Rotation& ra, const Rotation& rb, float t) {
    const Basis r = from_quat(slerp(ra.quat, rb.quat, t));
    Mat34 out;
    for (int j = 0; j < 3; ++j) {
        // stretch column j expressed in the frame of each endpoint, interpolated linearly
        float u[3];
        for (int i = 0; i < 3; ++i) u[i] = lerp(dot3(ra.basis.r[i], &a[3 * j]), dot3(rb.basis.r[i], &b[3 * j]), t);
        for (int k = 0; k < 3; ++k) out[3 * j + k] = r.r[0][k] * u[0] + r.r[1][k] * u[1] + r.r[2][k] * u[2];
    }
    for (int k = 0; k < 3; ++k) out[9 + k] = lerp(a[9 + k], b[9 + k], t);
    return out;
}
} // namespace

Mat34 mat_interpolate(const Mat34& a, const Mat34& b, float t) {
    return blend_transform(a, b, Rotation(a), Rotation(b), t);
}

float mat_rotation_angle_deg(const Mat34& a, const Mat34& b) {
    return quat_angle_deg(to_quat(orthonormal(a)), to_quat(orthonormal(b)));
}

uint32_t SceneInterpolator::cut_reasons(const SceneFrame& a, const SceneFrame& b, float* step_out, float* turn_out) {
    const InterpOptions& o = options;
    uint32_t cut = 0;
    if (a.camera.index != b.camera.index) cut |= kCutCameraIndex;
    if (a.camera.mode != b.camera.mode) cut |= kCutCameraMode;
    if (a.state.game_state != b.state.game_state) cut |= kCutGameState;
    if (!a.view.active || !b.view.active) cut |= kCutViewInactive;
    if (std::fabs(a.view.hfov - b.view.hfov) > o.fov_tolerance * std::max(std::fabs(a.view.hfov), 1e-6f)) cut |= kCutFov;
    for (int k = 0; k < 4; ++k)
        if (a.view.vp[k] != b.view.vp[k]) cut |= kCutWindow;
    if (a.view.clip_xmin != b.view.clip_xmin || a.view.clip_xmax != b.view.clip_xmax ||
        a.view.clip_ymin != b.view.clip_ymin || a.view.clip_ymax != b.view.clip_ymax) cut |= kCutWindow;
    if (b.state.dt >= o.dt_clamp) cut |= kCutTimeStep;
    // more than 15 particle ticks (0.5 s) between the captures: the engine itself restarts its particle timing there
    if (b.state.psys_tick - a.state.psys_tick > 15u) cut |= kCutTimeStep;
    if (b.serial != a.serial + 1) {
        if (o.require_consecutive) cut |= kCutNotConsecutive;
    }
    const float step = dist3(&a.view.cam_matrix[9], &b.view.cam_matrix[9]);
    const float turn = mat_rotation_angle_deg(a.view.cam_matrix, b.view.cam_matrix);
    // previous camera step: known when this pair directly follows the pair seen before
    if (a.serial != pair_a_ || b.serial != pair_b_) {
        prev_step_ = (a.serial == pair_b_ && pair_step_ >= 0) ? pair_step_ : -1.0f;
        pair_a_ = a.serial; pair_b_ = b.serial; pair_step_ = step;
    }
    if (step > o.camera_jump_min) {
        if (prev_step_ < 0 ? step > o.camera_jump_unknown_prev : step > o.camera_jump_ratio * prev_step_) cut |= kCutCameraJump;
    }
    if (turn > o.camera_turn_deg) cut |= kCutCameraTurn;
    if (step_out) *step_out = step;
    if (turn_out) *turn_out = turn;
    return cut;
}

namespace {
void set_morph(SceneObject& o, uint32_t other, float w_other) {
    if (other && other != o.lodrec && w_other > 1e-3f) { o.morph_lodrec = other; o.morph_w = std::min(w_other, 1.0f); }
    else { o.morph_lodrec = 0; o.morph_w = 0.0f; }
}
} // namespace

float key_shape_weight(const SceneObject& o) {
    if (!o.key_prev_lodrec || !o.key_period) return 1.0f;
    return std::min(1.0f, static_cast<float>(o.key_age + 1) / static_cast<float>(o.key_period));
}

void apply_key_shapes(SceneFrame& f) {
    for (SceneObject& o : f.objects) set_morph(o, o.key_prev_lodrec, 1.0f - key_shape_weight(o));
}

InterpResult SceneInterpolator::interpolate(const SceneFrame& a, const SceneFrame& b, float t, SceneFrame& out) {
    InterpResult res;
    const InterpOptions& opt = options;
    res.cut = cut_reasons(a, b, &res.camera_step, &res.camera_turn_deg);
    auto copy_frame = [&](const SceneFrame& src, bool is_a) {
        out = src;                       // vector assignment reuses the capacity of out
        info_.resize(out.objects.size());
        for (size_t i = 0; i < info_.size(); ++i) {
            ObjectInterpInfo inf;
            inf.kind = is_a ? kObjHeldA : kObjHeldB;
            (is_a ? inf.index_a : inf.index_b) = static_cast<int16_t>(i);
            info_[i] = inf;
        }
    };
    if (t <= 0.0f) { copy_frame(a, true); apply_key_shapes(out); return res; }
    if (t >= 1.0f) { copy_frame(b, false); apply_key_shapes(out); return res; }
    if (res.cut) { copy_frame(t < 0.5f ? a : b, t < 0.5f); apply_key_shapes(out); return res; }

    const bool first_half = t < 0.5f;
    out.clear();
    info_.clear();
    info_.reserve(a.objects.size() + b.objects.size());
    out.serial = b.serial;
    out.water_world = first_half ? a.water_world : b.water_world;
    // The draw set switches disappearing objects at the midpoint. Publish new death
    // effects at the same boundary so the burst cannot lead the departing mesh.
    out.gore = first_half ? a.gore : b.gore;
    // special_fx hero state: owners, weights and flashes need it on interpolated frames too; the centre moves smoothly
    // (action, rage, flags +0xF4 / +0xF8 / +0xFC, health, gold and the partner links +0x610 / +0x614 switch at the midpoint with the rest of the record)
    out.heroes = first_half ? a.heroes : b.heroes;
    out.heroes_valid = a.heroes_valid && b.heroes_valid;
    out.items_frozen = first_half ? a.items_frozen : b.items_frozen;
    // A join or departure changes the layout at the midpoint. Keep the surviving
    // panes moving throughout, with the same rigid rotation blend as the main view.
    out.split_mask = first_half ? a.split_mask : b.split_mask;
    out.split_owner = first_half ? a.split_owner : b.split_owner;
    out.split_mode = b.split_mode;
    out.split_cam = first_half ? a.split_cam : b.split_cam;
    out.split_depth = first_half ? a.split_depth : b.split_depth;
    // the help scroll belongs to the blits, which are the newer frame's (below)
    out.help_active = b.help_active; out.help_blit = b.help_blit; out.help_player = b.help_player;
    out.help_colour = b.help_colour; out.help_global = b.help_global;
    for (size_t p = 0; p < 4; ++p) {
        if (!(a.split_mask & b.split_mask & (1u << p))) continue;
        const auto& ca = a.split_cam[p]; const auto& cb = b.split_cam[p];
        // Respawns and hard cuts switch with the layout. Never fly between distant cameras.
        if (dist3(&ca[9], &cb[9]) > opt.camera_jump_min || mat_rotation_angle_deg(ca, cb) > opt.camera_turn_deg) continue;
        out.split_cam[p] = mat_interpolate(ca, cb, t);
        if (a.split_depth[p] > 0 && b.split_depth[p] > 0)
            out.split_depth[p] = lerp(a.split_depth[p], b.split_depth[p], t);
    }
    // A teleport switches the model at the midpoint. Keep the hero's FX,
    // lighting and fog disturbance with it instead of sweeping across the map.
    for (size_t p = 0; p < out.heroes.size(); ++p)
        if (a.heroes[p].present && b.heroes[p].present && a.heroes[p].node == b.heroes[p].node &&
            dist3(a.heroes[p].feet, b.heroes[p].feet) <= opt.teleport_min) {
            // Keep the first-person lens in step with the interpolated rig
            // even when the hero turns across the -pi / pi boundary.
            const float heading = a.heroes[p].heading;
            out.heroes[p].heading = heading + t * std::remainder(b.heroes[p].heading - heading, 6.2831853f);
            for (int k = 0; k < 3; ++k) {
                out.heroes[p].centre[k] = lerp(a.heroes[p].centre[k], b.heroes[p].centre[k], t);
                out.heroes[p].feet[k] = lerp(a.heroes[p].feet[k], b.heroes[p].feet[k], t);
            }
        }

    // The joints of the bodies move with the same blend as their draws below; a teleport switches at the midpoint.
    out.hero_rig = first_half ? a.hero_rig : b.hero_rig;
    for (size_t i = 0, at = 0; i < out.hero_rig.size(); ++i) {
        auto& part = out.hero_rig[i];
        const auto& other = first_half ? b.hero_rig : a.hero_rig;
        if (other.empty()) break;
        // both lists are in tree order, so the match is nearly always the next one
        size_t k = 0;
        while (k < other.size() && other[at].node != part.node) { at = (at + 1) % other.size(); ++k; }
        if (k == other.size()) continue;
        const auto& o = other[at];
        at = (at + 1) % other.size();
        if (o.obj_id != part.obj_id || dist3(&o.world[9], &part.world[9]) > opt.teleport_min) continue;
        const Rotation ra(first_half ? part.world : o.world), rb(first_half ? o.world : part.world);
        if (quat_angle_deg(ra.quat, rb.quat) > opt.flip_deg) continue;
        part.world = blend_transform(first_half ? part.world : o.world, first_half ? o.world : part.world, ra, rb, t);
    }

    // ---- frame state: slow-changing values linear, everything else from B
    out.state = b.state;
    FrameState& st = out.state;
    st.game_time = lerp(a.state.game_time, b.state.game_time, t);
    st.clear_colour = lerp_colour(a.state.clear_colour, b.state.clear_colour, t);
    st.fog_colour = lerp_colour(a.state.fog_colour, b.state.fog_colour, t);
    bool any = false;
    for (int k = 0; k < 64; ++k) {
        st.fog_table[k] = static_cast<uint8_t>(lerp(a.state.fog_table[k], b.state.fog_table[k], t) + 0.5f);
        any = any || st.fog_table[k] != 0;
    }
    st.fog_on = (a.state.fog_mode_var != 0 || b.state.fog_mode_var != 0) && any;
    // texture scroll offsets advance a little per logic frame and wrap at 1: shortest way round
    for (int k = 0; k < 20; ++k)
        for (int c = 1; c < 4; c += 2) {
            float d = b.state.tex_uv_anim[k][c] - a.state.tex_uv_anim[k][c];
            d -= std::round(d);
            st.tex_uv_anim[k][c] = b.state.tex_uv_anim[k][c] - d * (1.0f - t);
        }
    for (int k = 0; k < 8; ++k) st.shade[k] = lerp(a.state.shade[k], b.state.shade[k], t);
    for (int k = 0; k < 3; ++k) st.light_vec[k] = lerp(a.state.light_vec[k], b.state.light_vec[k], t);
    st.light_intensity = lerp(a.state.light_intensity, b.state.light_intensity, t);
    out.lights = b.lights;
    const size_t light_count = std::min(a.lights.size(), b.lights.size());
    for (size_t i = 0; i < light_count && i < out.lights.size(); ++i) {
        if (a.lights[i].address != b.lights[i].address) continue;
        SceneLight& light = out.lights[i];
        for (int k = 0; k < 3; ++k) {
            light.pos[k] = lerp(a.lights[i].pos[k], b.lights[i].pos[k], t);
            light.pos_local[k] = lerp(a.lights[i].pos_local[k], b.lights[i].pos_local[k], t);
            light.dir[k] = lerp(a.lights[i].dir[k], b.lights[i].dir[k], t);
            light.dir_local[k] = lerp(a.lights[i].dir_local[k], b.lights[i].dir_local[k], t);
        }
        light.intensity = lerp(a.lights[i].intensity, b.lights[i].intensity, t);
        light.intensity_scaled = lerp(a.lights[i].intensity_scaled, b.lights[i].intensity_scaled, t);
        light.range = lerp(a.lights[i].range, b.lights[i].range, t);
    }

    // ---- view and camera
    out.view = b.view;
    ViewState& v = out.view;
    const ViewState &va = a.view, &vb = b.view;
    v.xscale = lerp(va.xscale, vb.xscale, t); v.yscale = lerp(va.yscale, vb.yscale, t);
    v.xcenter = lerp(va.xcenter, vb.xcenter, t); v.ycenter = lerp(va.ycenter, vb.ycenter, t);
    v.wscale = lerp(va.wscale, vb.wscale, t);
    v.hfov = lerp(va.hfov, vb.hfov, t); v.vfov = lerp(va.vfov, vb.vfov, t);
    v.tan_h = lerp(va.tan_h, vb.tan_h, t); v.tan_v = lerp(va.tan_v, vb.tan_v, t);
    v.cos_h = lerp(va.cos_h, vb.cos_h, t); v.cos_v = lerp(va.cos_v, vb.cos_v, t);
    v.near_z = lerp(va.near_z, vb.near_z, t); v.far_z = lerp(va.far_z, vb.far_z, t);
    v.cam_matrix = mat_interpolate(va.cam_matrix, vb.cam_matrix, t);
    v.view_matrix = mat_rigid_inverse(v.cam_matrix);
    out.camera = b.camera;
    for (int k = 0; k < 3; ++k) {
        out.camera.position[k] = lerp(a.camera.position[k], b.camera.position[k], t);
        out.camera.eye[k] = lerp(a.camera.eye[k], b.camera.eye[k], t);
        out.camera.target[k] = lerp(a.camera.target[k], b.camera.target[k], t);
    }

    // ---- objects
    const size_t na = a.objects.size();
    size_t cap = 16;
    while (cap < na * 2 + 1) cap <<= 1;
    table_.assign(cap, -1);
    for (size_t i = 0; i < na; ++i) {
        size_t h = ((a.objects[i].node >> 4) * 2654435761u) & (cap - 1);
        while (table_[h] >= 0 && a.objects[table_[h]].node != a.objects[i].node) h = (h + 1) & (cap - 1);
        if (table_[h] < 0) table_[h] = static_cast<int32_t>(i);
    }
    used_a_.assign(na, 0);

    auto emit = [&](const SceneObject& src, const Mat34& world_raw, uint8_t kind, uint8_t reason, int ia, int ib,
                    bool force_scale = false) -> SceneObject& {
        out.objects.push_back(src);
        SceneObject& o = out.objects.back();
        if (force_scale) o.has_scale = 1;
        o.mv_raw = mat_concat(v.view_matrix, world_raw);
        o.model_view = o.mv_raw;
        if (o.billboard_applied) apply_billboard(o.model_view, o.billboard_applied, o.has_scale != 0, st.billboard_rot);
        o.world = mat_concat(v.cam_matrix, o.model_view);
        o.sort_key = alpha_sort_key(o.model_view, o.flags);
        o.alpha_list = -1;
        set_morph(o, o.key_prev_lodrec, 1.0f - key_shape_weight(o));   // held and one-sided draws keep their capture's shape
        ObjectInterpInfo inf;
        inf.kind = kind; inf.reason = reason; inf.index_a = static_cast<int16_t>(ia); inf.index_b = static_cast<int16_t>(ib);
        info_.push_back(inf);
        return o;
    };

    for (size_t ib = 0; ib < b.objects.size(); ++ib) {
        const SceneObject& ob = b.objects[ib];
        int ia = -1;
        for (size_t h = ((ob.node >> 4) * 2654435761u) & (cap - 1); table_[h] >= 0; h = (h + 1) & (cap - 1))
            if (a.objects[table_[h]].node == ob.node) { ia = table_[h]; break; }
        const Mat34 wb = mat_concat(vb.cam_matrix, ob.mv_raw);
        uint8_t kind = kObjOnlyB;
        if (ia >= 0) {
            const SceneObject& oa = a.objects[ia];
            if (oa.generation == ob.generation) kind = kObjMatched;
            else if (oa.obj_id != ob.obj_id && (oa.obj_id >> 16) == (ob.obj_id >> 16) && oa.parent == ob.parent &&
                     ob.generation == oa.generation + 1) kind = kObjSwapMatched;
            else {
                // The allocator reused this address. Holding both one-sided
                // draws would show a ghost and give two meshes the same node.
                used_a_[ia] = 1;
                ++res.only_a;
                ++res.only_b;
                if (first_half) emit(oa, mat_concat(va.cam_matrix, oa.mv_raw), kObjOnlyA, kExNone, ia, -1);
                else emit(ob, wb, kObjOnlyB, kExNone, -1, static_cast<int>(ib));
                continue;
            }
        }
        if (ia < 0) {
            ++res.only_b;
            // Brand-new dismembered pieces appear at the midpoint, the exact instant the departing body vanishes.
            const bool new_limb = ob.limb_piece != 0 || ob.node >= 0xC0000000u;
            if ((!new_limb && opt.one_sided_hold) || !first_half) emit(ob, wb, kObjOnlyB, kExNone, -1, static_cast<int>(ib));
            continue;
        }
        const SceneObject& oa = a.objects[ia];
        used_a_[ia] = 1;
        const Mat34 wa = mat_concat(va.cam_matrix, oa.mv_raw);
        // exclusion tests (design 3.4)
        const auto hold = [&](uint8_t reason) {
            ++res.excluded;
            if (first_half) emit(oa, wa, kObjHeldA, reason, ia, static_cast<int>(ib));
            else emit(ob, wb, kObjHeldB, reason, ia, static_cast<int>(ib));
        };
        const float d = dist3(&wa[9], &wb[9]);
        const float limit = std::max(opt.teleport_radius_factor * std::max(oa.radius, ob.radius), opt.teleport_min);
        if (d > limit && (oa.step < 0 || d > opt.teleport_ratio * oa.step)) { hold(kExTeleport); continue; }
        if ((det3(wa) < 0) != (det3(wb) < 0)) { hold(kExMirror); continue; }
        const Rotation ra(wa), rb(wb);
        if (quat_angle_deg(ra.quat, rb.quat) > opt.flip_deg) { hold(kExRotation); continue; }
        bool scale_jump = false;
        for (int c = 0; c < 3; ++c) {
            const float la = std::sqrt(dot3(&wa[3 * c], &wa[3 * c])), lb = std::sqrt(dot3(&wb[3 * c], &wb[3 * c]));
            if (la > 1e-12f && lb > 1e-12f && (lb > la * opt.scale_ratio || la > lb * opt.scale_ratio)) scale_jump = true;
        }
        if (scale_jump) { hold(kExScale); continue; }
        if (kind == kObjMatched) ++res.matched; else ++res.swap_matched;
        res.max_object_step = std::max(res.max_object_step, d);
        // shape and state from B, except across a model swap in the first half
        const SceneObject& src = (kind == kObjSwapMatched && first_half) ? oa : ob;
        SceneObject& o = emit(src, blend_transform(wa, wb, ra, rb, t), kind, kExNone, ia, static_cast<int>(ib),
                              oa.has_scale != 0 || ob.has_scale != 0);
        o.transparency = static_cast<int16_t>(std::lround(lerp(oa.transparency, ob.transparency, t)));
        if (o.transparency != src.transparency)
            o.deferred = alpha_deferred(o.flags, o.lod_flags, o.transparency, o.in_alpha_subtree != 0);
        o.bright = static_cast<int16_t>(std::lround(lerp(oa.bright, ob.bright, t)));
        o.colour = lerp_colour(oa.colour, ob.colour, t);
        for (int k = 0; k < 3; ++k) o.scale[k] = lerp(oa.scale[k], ob.scale[k], t);
        for (int k = 0; k < 4; ++k) o.uv_anim[k] = lerp(oa.uv_anim[k], ob.uv_anim[k], t);
        // keyframe morph: B's shape is the weight of its mesh against the key before it; A's shape in the same terms is
        // its own weight while the key is unchanged and 0 (A draws B's previous key) across the switch
        if (ob.key_prev_lodrec) {
            const float weight_a = kind == kObjMatched ? (oa.key_prev_lodrec == ob.key_prev_lodrec ? key_shape_weight(oa) : 1.0f)
                                                       : (oa.lodrec == ob.key_prev_lodrec ? 0.0f : 1.0f);
            const float w = lerp(weight_a, key_shape_weight(ob), t);
            if (o.lodrec == ob.lodrec) set_morph(o, ob.key_prev_lodrec, 1.0f - w);
            else set_morph(o, ob.lodrec, w);
        }
    }
    for (size_t ia = 0; ia < na; ++ia) {
        if (used_a_[ia]) continue;
        ++res.only_a;
        const SceneObject& oa = a.objects[ia];
        const uint64_t identity = (uint64_t(oa.generation) << 32) | oa.node;
        const bool departing = std::binary_search(b.gore.departing_parts.begin(), b.gore.departing_parts.end(), identity);
        if (first_half || (opt.one_sided_hold && !departing))
            emit(oa, mat_concat(va.cam_matrix, oa.mv_raw), kObjOnlyA, kExNone, static_cast<int>(ia), -1);
    }
    rebuild_draw_order(out);

    // ---- world sprites (node type 8)
    for (const SpriteNode& sb : b.sprites) {
        const SpriteNode* sa = nullptr;
        for (const SpriteNode& s : a.sprites)
            if (s.node == sb.node && s.generation == sb.generation) { sa = &s; break; }
        if (!sa && first_half) continue;
        out.sprites.push_back(sb);
        SpriteNode& s = out.sprites.back();
        if (sa) for (int k = 0; k < 3; ++k) s.world_pos[k] = lerp(sa->world_pos[k], sb.world_pos[k], t);
        mat_xform(v.view_matrix, s.world_pos, s.view_pos);
    }
    if (first_half) {
        for (const SpriteNode& sa : a.sprites) {
            bool in_b = false;
            for (const SpriteNode& s : b.sprites) in_b = in_b || (s.node == sa.node && s.generation == sa.generation);
            if (in_b) continue;
            out.sprites.push_back(sa);
            mat_xform(v.view_matrix, sa.world_pos, out.sprites.back().view_pos);
        }
    }

    // ---- polygon list: world-space vertices, matched by header address and vertex count
    auto add_poly = [&](const SceneFrame& src, const Poly& p, const SceneFrame* other, const Poly* q) {
        Poly np = p;
        np.first_vertex = static_cast<uint32_t>(out.poly_vertices.size());
        for (int i = 0; i < p.count; ++i) {
            PolyVertex pv = src.poly_vertices[p.first_vertex + i];
            if (q) {
                const PolyVertex& qa = other->poly_vertices[q->first_vertex + i];
                for (int k = 0; k < 3; ++k) pv.pos[k] = lerp(qa.pos[k], pv.pos[k], t);
                for (int k = 0; k < 2; ++k) pv.uv[k] = lerp(qa.uv[k], pv.uv[k], t);
            }
            out.poly_vertices.push_back(pv);
        }
        if (q) { np.colour = lerp_colour(q->colour, p.colour, t); np.alpha = static_cast<uint8_t>(lerp(q->alpha, p.alpha, t) + 0.5f); }
        out.polys.push_back(np);
    };
    for (const Poly& pb : b.polys) {
        const Poly* pa = nullptr;
        for (const Poly& p : a.polys)
            if (p.header == pb.header && p.count == pb.count && p.tex == pb.tex) { pa = &p; break; }
        if (pa) add_poly(b, pb, &a, pa);
        else if (!first_half) add_poly(b, pb, nullptr, nullptr);
    }
    if (first_half) {
        for (const Poly& pa : a.polys) {
            bool in_b = false;
            for (const Poly& p : b.polys) in_b = in_b || (p.header == pa.header && p.count == pa.count && p.tex == pa.tex);
            if (!in_b) add_poly(a, pa, nullptr, nullptr);
        }
    }

    // ---- particles: closed form in the age (design 2.4)
    const float global_dt = static_cast<float>(static_cast<int32_t>(b.state.psys_tick - a.state.psys_tick));
    for (const ParticleSystem& pb : b.psys) {
        const ParticleSystem* pa = nullptr;
        for (const ParticleSystem& p : a.psys)
            if (p.psys == pb.psys) { pa = &p; break; }
        const float dT = pa ? static_cast<float>(static_cast<int32_t>(pb.tick_last - pa->tick_last)) : global_dt;
        ParticleSystem np = pb;
        np.first_particle = static_cast<uint32_t>(out.particles.size());
        for (uint32_t i = 0; i < pb.particle_count; ++i) {
            Particle q = b.particles[pb.first_particle + i];
            q.age -= (1.0f - t) * dT;
            if (q.age < 0) { ++res.particles_unborn; continue; }       // not born yet at time t
            particle_evaluate(pb, q);
            out.particles.push_back(q);
            ++res.particles_b;
        }
        if (pa) {
            const float life = static_cast<float>(pa->phase_split) + static_cast<float>(pa->life_tail);
            // B's particles chained by ring slot: the same "any B particle with this slot and a birth within half a tick"
            // test as a full scan, without the quadratic cost
            thread_local std::vector<int32_t> slot_head, slot_next;
            uint32_t max_slot = 0;
            for (uint32_t j = 0; j < pb.particle_count; ++j) max_slot = std::max<uint32_t>(max_slot, b.particles[pb.first_particle + j].slot);
            slot_head.assign(static_cast<size_t>(max_slot) + 1, -1);
            slot_next.assign(pb.particle_count, -1);
            for (uint32_t j = 0; j < pb.particle_count; ++j) {
                int32_t& h = slot_head[b.particles[pb.first_particle + j].slot];
                slot_next[j] = h;
                h = static_cast<int32_t>(j);
            }
            for (uint32_t i = 0; i < pa->particle_count; ++i) {
                Particle q = a.particles[pa->first_particle + i];
                const float birth_a = static_cast<float>(pa->tick_last) - q.age;
                bool in_b = false;
                if (q.slot <= max_slot && pb.particle_count)
                    for (int32_t j = slot_head[q.slot]; j >= 0 && !in_b; j = slot_next[j]) {
                        const Particle& r = b.particles[pb.first_particle + j];
                        in_b = std::fabs((static_cast<float>(pb.tick_last) - r.age) - birth_a) < 0.5f;
                    }
                if (in_b) continue;
                q.age += t * dT;                                      // expired between A and B
                if (q.age >= life) continue;
                particle_evaluate(*pa, q);
                out.particles.push_back(q);
                ++res.particles_a_only;
            }
        }
        np.particle_count = static_cast<uint32_t>(out.particles.size()) - np.first_particle;
        out.psys.push_back(np);
    }
    if (first_half) {
        for (const ParticleSystem& pa : a.psys) {
            bool in_b = false;
            for (const ParticleSystem& p : b.psys) in_b = in_b || p.psys == pa.psys;
            if (in_b) continue;
            ParticleSystem np = pa;
            np.first_particle = static_cast<uint32_t>(out.particles.size());
            const float life = static_cast<float>(pa.phase_split) + static_cast<float>(pa.life_tail);
            for (uint32_t i = 0; i < pa.particle_count; ++i) {
                Particle q = a.particles[pa.first_particle + i];
                q.age += t * global_dt;
                if (q.age >= life) continue;
                particle_evaluate(pa, q);
                out.particles.push_back(q);
                ++res.particles_a_only;
            }
            np.particle_count = static_cast<uint32_t>(out.particles.size()) - np.first_particle;
            out.psys.push_back(np);
        }
    }

    // ---- held layers: HUD blit lists, text and movies from B (design 2.6)
    out.blits = b.blits;
    out.text_runs = b.text_runs;
    out.other_nodes = b.other_nodes;
    out.movie_frame = b.movie_frame;
    out.stats = b.stats;
    return res;
}

} // namespace gdl::scene
