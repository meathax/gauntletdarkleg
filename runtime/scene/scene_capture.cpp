// Scene capture from guest RAM. See scene_capture.h and docs/scene_capture.md.
#include "scene_capture.h"

#include <algorithm>
#include <atomic>
#include <cmath>

namespace gdl::scene {

namespace {
// Guest addresses (docs/render_pipeline*.md)
constexpr uint32_t G_ROOT_NODE = 0x80157298;
constexpr uint32_t G_VIEWS = 0x8024AF60;
constexpr uint32_t G_CUR_CAMERA = 0x8021CF04;
constexpr uint32_t G_CAMERAS = 0x8022C290;
constexpr uint32_t G_MODEL_BASE = 0x80247F30;
constexpr uint32_t G_MODEL_COUNT = 0x8021D1E8;
constexpr uint32_t G_ALPHA_SORT = 0x80237E60, G_ALPHA_SORT_COUNT = 0x8021D19C;
constexpr uint32_t G_ALPHA_DIST = 0x8023BE60, G_ALPHA_DIST_COUNT = 0x8021D190;
constexpr uint32_t G_SCREEN_W = 0x8021D1F0, G_SCREEN_H = 0x8021D1F8;
constexpr uint32_t G_GAME_TIME = 0x8021CF58, G_DT = 0x8021CF5C, G_GAME_STATE = 0x8021CC00;
constexpr uint32_t G_FIELDS = 0x8021CC98, G_VBL = 0x8021CC94;
constexpr uint32_t G_BILLBOARD_ROT = 0x801572A4;
constexpr uint32_t G_SHADE = 0x80244EA0;
constexpr uint32_t G_LIGHTS = 0x802446A0, G_LIGHT_COUNT = 0x8021D1C8, G_DEFAULT_LIGHT = 0x80244ED0;
constexpr uint32_t G_GLIDE_CTX = 0x8025821C;
constexpr uint32_t G_FOG_TABLE = 0x802042F0, G_FOG_MODE_VAR = 0x8015729C;
constexpr uint32_t G_GAMMA_INFO = 0x8021D404;
constexpr uint32_t G_ASM_CTX = 0x80208770;
constexpr uint32_t G_TEXT_QUEUE = 0x802053C8, G_TEXT_COUNT = 0x80208758, G_TEXT_LAST_COUNT = 0x8020875C;
constexpr uint32_t G_FONTS = 0x80204330, G_FONT_SPACE = 0x80204380;
constexpr uint32_t G_PSYS_TICK = 0x80157EE8;
constexpr uint32_t G_MOVIE_MODEL = 0x80192500, G_MOVIE_BLIT = 0x80192504, G_MOVIE_FRAME = 0x8019250C;
constexpr uint32_t G_ATR_LOGO = 0x80155638; // AttractLogoShow's LOGO_B blit (src/ui/attract.h)
constexpr uint32_t G_CLEAR_COLOUR = 0x80244EC4;
constexpr uint32_t G_UV_ANIM = 0x8023FFA0;
constexpr unsigned kMaxDepth = 400;
} // namespace

Mat34 mat_concat(const Mat34& p, const Mat34& l) {
    Mat34 out;
    for (int c = 0; c < 3; ++c) {
        const float a = l[3 * c], b = l[3 * c + 1], d = l[3 * c + 2];
        for (int k = 0; k < 3; ++k) out[3 * c + k] = a * p[k] + b * p[3 + k] + d * p[6 + k];
    }
    const float a = l[9], b = l[10], d = l[11];
    for (int k = 0; k < 3; ++k) out[9 + k] = a * p[k] + b * p[3 + k] + d * p[6 + k] + p[9 + k];
    return out;
}

Mat34 mat_concat_scaled(const Mat34& p, const Mat34& l, const float scale[3]) {
    Mat34 out;
    for (int c = 0; c < 3; ++c) {
        const float a = l[3 * c] * scale[c], b = l[3 * c + 1] * scale[c], d = l[3 * c + 2] * scale[c];
        for (int k = 0; k < 3; ++k) out[3 * c + k] = a * p[k] + b * p[3 + k] + d * p[6 + k];
    }
    const float a = l[9], b = l[10], d = l[11];
    for (int k = 0; k < 3; ++k) out[9 + k] = a * p[k] + b * p[3 + k] + d * p[6 + k] + p[9 + k];
    return out;
}

Mat34 mat_rigid_inverse(const Mat34& m) {
    Mat34 o;
    for (int c = 0; c < 3; ++c)
        for (int k = 0; k < 3; ++k) o[3 * c + k] = m[3 * k + c];
    for (int k = 0; k < 3; ++k)
        o[9 + k] = -(m[9] * m[3 * k] + m[10] * m[3 * k + 1] + m[11] * m[3 * k + 2]);
    return o;
}

void mat_xform(const Mat34& m, const float v[3], float out[3]) {
    const float x = v[0], y = v[1], z = v[2];
    out[0] = m[0] * x + m[3] * y + m[6] * z + m[9];
    out[1] = m[1] * x + m[4] * y + m[7] * z + m[10];
    out[2] = m[2] * x + m[5] * y + m[8] * z + m[11];
}

void mat_rotate(const Mat34& m, const float v[3], float out[3]) {
    const float x = v[0], y = v[1], z = v[2];
    out[0] = m[0] * x + m[3] * y + m[6] * z;
    out[1] = m[1] * x + m[4] * y + m[7] * z;
    out[2] = m[2] * x + m[5] * y + m[8] * z;
}

float alpha_sort_key(const Mat34& mv, uint32_t flags) {
    float k = mv[9] * mv[9] + mv[10] * mv[10] + mv[11] * mv[11];
    if (k > 5.368709e8f) k = 5.368709e8f;
    if (flags & 0x400000) k *= 1e-5f;
    else if (flags & 0x80000) k *= 0.001f;
    return k;
}

bool alpha_deferred(uint32_t flags, uint32_t lod_flags, int16_t transparency, bool in_alpha_subtree) {
    return ((flags & 0x800) && ((lod_flags & 1) || transparency != 0 || (flags & 0x40800000))) || in_alpha_subtree;
}

void rebuild_draw_order(SceneFrame& f) {
    f.draw_order.clear();
    const size_t n = f.objects.size();
    for (size_t i = 0; i < n; ++i)
        if (!f.objects[i].deferred) f.draw_order.push_back(static_cast<uint16_t>(i));
    const size_t first_deferred = f.draw_order.size();
    for (size_t i = 0; i < n; ++i)
        if (f.objects[i].deferred) f.draw_order.push_back(static_cast<uint16_t>(i));
    // Including culled geometry can put over a thousand deferred objects in tree order.
    // Break depth ties by original index to keep the same stable order without a scratch buffer.
    // NaNs act as barriers in the original insertion sort, so keep that path for invalid keys.
    if (n - first_deferred > 96 && n <= 0xFFFF) {
        const auto first = f.draw_order.begin() + first_deferred;
        if (std::none_of(first, f.draw_order.end(), [&](uint16_t i) { return std::isnan(f.objects[i].sort_key); })) {
            std::sort(first, f.draw_order.end(), [&](uint16_t a, uint16_t b) {
                const float x = f.objects[a].sort_key, y = f.objects[b].sort_key;
                return x == y ? a < b : x > y;
            });
            return;
        }
    }
    // Stable, far to near for short lists.
    for (size_t i = first_deferred + 1; i < f.draw_order.size(); ++i) {
        const uint16_t v = f.draw_order[i];
        const float key = f.objects[v].sort_key;
        size_t j = i;
        while (j > first_deferred && f.objects[f.draw_order[j - 1]].sort_key < key) {
            f.draw_order[j] = f.draw_order[j - 1];
            --j;
        }
        f.draw_order[j] = v;
    }
}

unsigned apply_billboard(Mat34& m, unsigned mode, bool has_scale, const float rot[9]) {
    if (mode == 1) {
        // 0x800A1670 with angle parameter 0: turn about the Y axis of the node so that its Z axis
        // points at the camera (yaw only); 0x800C67D0 applies the rotation.
        const float ang = std::atan2(-m[9], -m[11]) - std::atan2(m[6], m[8]);
        if (std::fabs(ang) >= 0.0001f) {
            const float sn = std::sin(ang), cs = std::cos(ang);
            for (int k = 0; k < 3; ++k) {
                const float t = m[6 + k];
                m[6 + k] = t * cs + m[k] * sn;
                m[k] = m[k] * cs - t * sn;
            }
        }
        return 1;
    }
    if (mode == 4) {
        if (has_scale) {
            for (int c = 0; c < 3; ++c) {
                const float len = std::sqrt(m[3 * c] * m[3 * c] + m[3 * c + 1] * m[3 * c + 1] + m[3 * c + 2] * m[3 * c + 2]);
                m[3 * c] = rot[3 * c] * len;
                m[3 * c + 1] = rot[3 * c + 1] * len;
                m[3 * c + 2] = rot[3 * c + 2] * len;
            }
        } else {
            for (int k = 0; k < 9; ++k) m[k] = rot[k];
        }
        return 4;
    }
    return 0;
}

void particle_evaluate(const ParticleSystem& ps, Particle& p) {
    const float age = p.age;
    const float k = (ps.evaluator == 2 || ps.evaluator == 3) ? ps.speed : 1.0f;
    for (int i = 0; i < 3; ++i) p.pos[i] = p.vel[i] * k * age + p.org[i];
    if (ps.evaluator == 1 || ps.evaluator == 3) p.pos[1] += ps.gravity * age * age;
    const int ph = age < static_cast<float>(ps.phase_split) ? 0 : 2;
    float vals[5];
    for (int i = 0; i < 5; ++i) {
        const float* pr = ps.params[i];
        vals[i] = pr[ph + 1] != 0.0f ? pr[ph + 1] * age + pr[ph] : pr[ph];
    }
    for (int i = 0; i < 4; ++i) p.bgra[i] = (vals[i] >= -2147483648.0f && vals[i] < 2147483648.0f) ? static_cast<uint8_t>(static_cast<int32_t>(vals[i]) & 255) : 0;   // guest garbage (NaN / huge): no UB, 0 as the x64 conversion gave
    p.alpha_raw = vals[3];
    p.size = vals[4];
}

BlitRecord read_blit_record(const GuestRam& s, uint32_t b) {
    BlitRecord r;
    r.address = b;
    r.tex = s.u32(b);
    r.state = s.u8(b + 4);
    r.alpha = s.u8(b + 5);
    r.flags = s.u16(b + 6);
    r.x = s.s16(b + 8);
    r.y = s.s16(b + 0xA);
    r.w = s.s16(b + 0xC);
    r.h = s.s16(b + 0xE);
    r.z = s.f32(b + 0x10);
    r.t0 = s.f32(b + 0x14);
    r.t1 = s.f32(b + 0x18);
    r.s0 = s.f32(b + 0x1C);
    r.s1 = s.f32(b + 0x20);
    r.colour = s.u32(b + 0x24);
    return r;
}

void SceneFrame::retain_water_world(bool strip_culled) {
    if (water_world) return;
    // Reuse one allocation per capture thread. The last reader may be the
    // presenter, even after the producer exits, so the deleter owns the slot.
    using Models = std::vector<SceneObject>;
    struct Spare {
        std::atomic<Models*> models{nullptr};
        ~Spare() { delete models.load(); }
    };
    static thread_local const auto spare = std::make_shared<Spare>();
    Models* recycled = spare->models.exchange(nullptr);
    auto hidden = std::shared_ptr<Models>(recycled ? recycled : new Models, [slot = spare](Models* p) {
        if (p->capacity() > 4096) { delete p; return; }  // don't retain unusually large levels
        p->clear();
        delete slot->models.exchange(p);
    });
    hidden->reserve(objects.size());
    size_t kept = 0;
    for (size_t i = 0; i < objects.size(); ++i) {
        const auto& o = objects[i];
        if (!(o.vis & 0x10)) {
            // Capture resolves LOD 0 for hidden nodes. Keep their world poses,
            // so a later free camera, interpolation or split pane can reproject them.
            if (o.lodrec) hidden->push_back(o);
            if (strip_culled) continue;
        }
        if (kept != i) objects[kept] = o;
        ++kept;
    }
    water_world = std::move(hidden);
    if (kept != objects.size()) {
        objects.resize(kept);
        rebuild_draw_order(*this);
    }
}

void SceneFrame::clear() {
    objects.clear(); draw_order.clear(); alpha_entries.clear(); other_nodes.clear(); sprites.clear();
    polys.clear(); poly_vertices.clear(); psys.clear(); particles.clear(); lights.clear(); blits.clear();
    text_runs.clear();
    rt_world.reset();
    water_world.reset();
    gore.clear();
    movie_frame = -1;
    stats = CaptureStats{};
    heroes_valid = false;
    first_person_slot = -1;
    hero_rig.clear();
    items_frozen = 0;
    split_mask = split_owner = 0;
    split_depth.fill(0.f);
    split_mode = false;
    help_active = help_blit = help_player = help_colour = 0;
    help_global = false;
    blit_place.clear();
}

void SceneFrame::reserve_default() {
    objects.reserve(1024); draw_order.reserve(1024); alpha_entries.reserve(512); other_nodes.reserve(256);
    sprites.reserve(64); polys.reserve(256); poly_vertices.reserve(2048); psys.reserve(32);
    particles.reserve(2048); lights.reserve(16); blits.reserve(2048); text_runs.reserve(64);
    gore.reserve_default();
}

SceneCapture::SceneCapture() {
    track_.resize(kTrackSize);
    seen_.resize(kGuestRamSize / 4 / 32);
    seen_list_.reserve(4096);
    sort_tmp_.reserve(1024);
    reset();
}

void SceneCapture::reset() {
    gore_.reset();
    limbs_.clear();
    if (track_.size() != kTrackSize) track_.assign(kTrackSize, Track{});
    else std::memset(track_.data(), 0, track_.size() * sizeof(Track));
    tracked_ = 0;
}

void SceneCapture::prune_stale_tracks() {
    size_t active = 0;
    for (const Track& t : track_)
        if (t.node != 0 && t.last_drawn != 0 && t.last_drawn + 2 >= serial_) ++active;
    size_t new_size = track_.size();
    while (active >= new_size / 2 && new_size < kTrackMaxSize) new_size <<= 1;
    std::vector<Track> next(new_size);
    uint32_t kept = 0;
    const size_t mask = new_size - 1;
    if (active < new_size / 2) {
        for (const Track& t : track_) {
            if (t.node == 0 || t.last_drawn == 0 || t.last_drawn + 2 < serial_) continue;
            size_t h = ((t.node >> 4) * 2654435761u) & mask;
            while (next[h].node != 0) h = (h + 1) & mask;
            next[h] = t;
            ++kept;
        }
    } else {
        // Only reachable if active nodes exceed kTrackMaxSize / 2: keep only entries drawn in this capture.
        size_t current = 0;
        for (const Track& t : track_)
            if (t.node != 0 && t.last_drawn == serial_) ++current;
        if (current < new_size / 2) {
            for (const Track& t : track_) {
                if (t.node == 0 || t.last_drawn != serial_) continue;
                size_t h = ((t.node >> 4) * 2654435761u) & mask;
                while (next[h].node != 0) h = (h + 1) & mask;
                next[h] = t;
                ++kept;
            }
        }
    }
    track_.swap(next);
    tracked_ = kept;
}

SceneCapture::Track* SceneCapture::track(uint32_t node) {
    if (tracked_ >= track_.size() / 2) prune_stale_tracks();
    const size_t mask = track_.size() - 1;
    size_t h = ((node >> 4) * 2654435761u) & mask;
    for (;;) {
        Track& t = track_[h];
        if (t.node == node) return &t;
        if (t.node == 0) {
            t.node = node;
            t.generation = 0;
            t.last_drawn = 0;
            t.key_lodrec = t.key_prev_lodrec = 0;
            t.key_changed = 0;
            t.key_period = 0;
            ++tracked_;
            return &t;
        }
        h = (h + 1) & mask;
    }
}

void SceneCapture::read_state(const GuestRam& s, SceneFrame& f) {
    FrameState& st = f.state;
    st.game_state = s.u32(G_GAME_STATE);
    st.game_time = s.f32(G_GAME_TIME);
    st.dt = s.f32(G_DT);
    st.fields = s.u32(G_FIELDS);
    st.vbl_count = s.u32(G_VBL);
    st.psys_tick = s.u32(G_PSYS_TICK);
    st.screen_w = s.u32(G_SCREEN_W);
    st.screen_h = s.u32(G_SCREEN_H);
    st.clear_colour = s.u32(G_CLEAR_COLOUR);
    st.fog_mode_var = s.u32(G_FOG_MODE_VAR);
    std::memcpy(st.fog_table, s.ptr(G_FOG_TABLE), 64);
    bool any = false;
    for (uint8_t v : st.fog_table) any = any || v != 0;
    st.fog_on = st.fog_mode_var != 0 && any;
    const uint32_t ctx = s.u32(G_GLIDE_CTX);
    if (s.ok(ctx, 0x298)) {
        st.glide_fbz_colour_path = s.u32(ctx + 0x260);
        st.glide_fog_mode = s.u32(ctx + 0x264);
        st.glide_alpha_mode = s.u32(ctx + 0x268);
        st.glide_fbz_mode = s.u32(ctx + 0x26C);
        st.fog_colour = s.u32(ctx + 0x27C);
        st.glide_color0 = s.u32(ctx + 0x290);
        st.glide_color1 = s.u32(ctx + 0x294);
    } else {
        // A reusable capture slot can outlive its Glide context.
        st.glide_fbz_colour_path = st.glide_fog_mode = st.glide_alpha_mode = st.glide_fbz_mode = 0;
        st.fog_colour = st.glide_color0 = st.glide_color1 = 0;
    }
    s.floats(G_SHADE, st.shade, 8);
    const uint32_t raw_count = s.u32(G_LIGHT_COUNT);
    const uint32_t count = raw_count <= 16 ? raw_count : 16;
    auto read_light = [&](uint32_t address) {
        SceneLight light;
        light.address = address;
        light.flags = s.u32(address);
        s.floats(address + 0x04, light.pos, 3);
        s.floats(address + 0x10, light.pos_local, 3);
        s.floats(address + 0x1C, light.dir, 3);
        s.floats(address + 0x28, light.dir_local, 3);
        light.intensity = s.f32(address + 0x34);
        light.intensity_scaled = s.f32(address + 0x38);
        light.range = s.f32(address + 0x3C);
        f.lights.push_back(light);
    };
    for (uint32_t i = 0; i < count; ++i) {
        const uint32_t address = G_LIGHTS + i * 0x40;
        if ((s.u32(address) & 1) && s.ok(address, 0x40)) read_light(address);
    }
    if (f.lights.empty()) read_light(G_DEFAULT_LIGHT);
    bool selected = false;
    for (const SceneLight& light : f.lights) {
        if (!(light.flags & 2)) continue;
        for (int k = 0; k < 3; ++k) st.light_vec[k] = light.dir_local[k];
        st.light_intensity = light.intensity_scaled;
        selected = true;
        break;
    }
    if (!selected) {
        for (int k = 0; k < 3; ++k) st.light_vec[k] = f.lights.front().dir_local[k];
        st.light_intensity = f.lights.front().intensity_scaled;
    }
    const uint32_t g = s.u32(G_GAMMA_INFO);
    if (s.ok(g + 0x70, 12)) s.floats(g + 0x70, st.gamma, 3);
    else st.gamma[0] = st.gamma[1] = st.gamma[2] = 1.0f;
    s.floats(G_BILLBOARD_ROT, st.billboard_rot, 9);
    s.floats(0x8023FE60, &st.tex_uv_anim[0][0], 80);
    for (int k = 0; k < 10; ++k) st.tex_mode_presets[k] = s.u32(G_ASM_CTX + 0x160 + 4 * k);
    st.model_count = s.u32(G_MODEL_COUNT);

    ViewState& v = f.view;
    const uint32_t b = G_VIEWS;                     // view 0 (the only active view in every sample)
    v.address = b;
    v.xscale = s.f32(b + 0x00); v.yscale = s.f32(b + 0x04); v.xcenter = s.f32(b + 0x08); v.ycenter = s.f32(b + 0x0C);
    v.wscale = s.f32(b + 0x10); v.width = s.f32(b + 0x14); v.height = s.f32(b + 0x18);
    v.hfov = s.f32(b + 0x1C); v.vfov = s.f32(b + 0x20); v.tan_h = s.f32(b + 0x24); v.tan_v = s.f32(b + 0x28);
    v.cos_h = s.f32(b + 0x34); v.cos_v = s.f32(b + 0x38);
    v.clip_xmin = s.f32(b + 0x3C); v.clip_xmax = s.f32(b + 0x40); v.clip_ymax = s.f32(b + 0x44); v.clip_ymin = s.f32(b + 0x48);
    s.floats(b + 0x4C, v.vp, 4);
    v.near_z = s.f32(b + 0x5C); v.far_z = s.f32(b + 0x60);
    s.floats(b + 0x64, v.cam_matrix.data(), 12);
    s.floats(b + 0x94, v.view_matrix.data(), 12);
    v.active = s.u32(b + 0xE0);

    CameraState& c = f.camera;
    c.index = s.u32(G_CUR_CAMERA);
    c.address = G_CAMERAS + c.index * 0x140;
    if (c.index < 64 && s.ok(c.address, 0x140)) {
        c.active = s.u32(c.address);
        s.floats(c.address + 4, c.rotation, 9);
        s.floats(c.address + 0x28, c.position, 3);
        s.floats(c.address + 0x4C, c.eye, 3);
        s.floats(c.address + 0x7C, c.angles, 3);
        c.mode = s.u32(c.address + 0xBC);
        s.floats(c.address + 0xF8, c.target, 3);
    } else {
        c = CameraState{};
        c.index = s.u32(G_CUR_CAMERA);
    }
}

void SceneCapture::visit(const GuestRam& s, SceneFrame& f, uint32_t node, const Mat34& parent, unsigned depth,
                         bool in_alpha, bool include_culled, bool in_scale) {
    // Mirrors MBTraverseNodes 0x800ABB78 / MBTraverseAlphaTree: skip the subtree when flag 0x2 is
    // set, concatenate parent o local (with the scale vector when flag 0x8 is set), dispatch when
    // flag 0x1 is clear, then recurse into the children; siblings follow +0x20.
    while (node && s.ok(node, 0x6C)) {
        const uint32_t bit = (node - kGuestBase) >> 2;
        uint32_t& word = seen_[bit >> 5];
        if (word & (1u << (bit & 31))) break;
        if (word == 0) seen_list_.push_back(bit >> 5);
        word |= 1u << (bit & 31);

        const uint8_t ntype = s.u8(node);
        const uint32_t flags = s.u32(node + 4);
        ++f.stats.nodes;
        if (!(flags & 2) || (kept_count_ && is_kept_weapon(node))) {
            const uint32_t child = s.u32(node + 0x1C);
            // A culled or inactive leaf contributes no transform to this frame. Parents
            // still need their matrix even when they have no draw of their own.
            if (!child) {
                const bool draw_object = ntype == 2 && (include_culled || (s.u8(node + 1) & 0x10));
                const bool special = ntype == 6 || ntype == 8 || ntype == 9 || ntype == 12;
                if ((flags & 1) || (!draw_object && !special)) {
                    if (ntype == 2 && !(flags & 1)) ++f.stats.object_nodes;
                    node = s.u32(node + 0x20);
                    continue;
                }
            }
            Mat34 local;
            local_of(s, node, local);
            float scale[3] = {1, 1, 1};
            Mat34 m;
            if (flags & 8) {
                s.floats(node + 0x30, scale, 3);
                m = mat_concat_scaled(parent, local, scale);
            } else {
                m = mat_concat(parent, local);
            }
            const bool scaled = in_scale || ((flags & 8) != 0);
            const Mat34 raw = m;
            unsigned bb = (flags >> 24) & 0xF;
            const unsigned applied = apply_billboard(m, bb, scaled, f.state.billboard_rot);
            if (applied) bb = 0;
            if (!(flags & 1)) {
                if (ntype == 2) {
                    const uint8_t vis = s.u8(node + 1);
                    ++f.stats.object_nodes;
                    if ((vis & 0x10) || include_culled) {
                        if (f.objects.size() >= 0xFFFF) {
                            ++f.stats.truncated;
                        } else {
                            f.objects.emplace_back();
                            SceneObject& o = f.objects.back();
                            o.node = node;
                            o.parent = s.u32(node + 0x18);
                            o.flags = flags;
                            o.vis = vis;
                            o.obj_id = s.u32(node + 0x10);
                            o.objdef = s.u32(node + 0x14);
                            o.lod = (vis & 0x10) ? (vis & 7) : 0;
                            o.billboard = static_cast<uint8_t>(bb);
                            o.billboard_applied = static_cast<uint8_t>(applied);
                            o.transparency = s.s16(node + 2);
                            o.colour = s.u32(node + 8);
                            o.bias = s.s16(node + 0xC);
                            o.bright = s.s16(node + 0xE);
                            o.tex_override = s.u32(node + 0x28);
                            o.tex_sel = s.s16(node + 0x2C);
                            o.uv_anim_slot = s.u8(node + 0x2E);
                            if (flags & 0x10000000) s.floats(G_UV_ANIM + o.uv_anim_slot * 16u, o.uv_anim, 4);
                            o.has_scale = scaled ? 1 : 0;
                            o.scale[0] = scale[0]; o.scale[1] = scale[1]; o.scale[2] = scale[2];
                            o.depth = static_cast<uint16_t>(depth);
                            o.in_alpha_subtree = in_alpha;
                            o.local = local;
                            o.mv_raw = raw;
                            o.model_view = m;
                            o.world = mat_concat(f.view.cam_matrix, m);
                            // LOD record (decode_object in the Python reference)
                            const uint32_t od = o.objdef;
                            if (s.ok(od, 0x8C)) {
                                o.radius = s.f32(od + 4);
                                const int32_t nl = s.i32(od + 8);
                                if (nl > 0 && nl <= 4 && o.lod < nl) {
                                    o.lodrec = od + 0xC + o.lod * 0x20u;
                                    o.lod_flags = s.u32(o.lodrec + 4);
                                    if (o.lod_flags & 8) {
                                        o.path = kPathMesh;
                                        o.mesh_type = static_cast<int8_t>(s.i32(o.lodrec + 0x1C));
                                    }
                                }
                            }
                            o.deferred = alpha_deferred(flags, o.lod_flags, o.transparency, in_alpha);
                            o.sort_key = alpha_sort_key(m, flags);
                            // identity (see docs/scene_capture.md, "Identity from RAM alone")
                            Track* t = track(node);
                            const bool continuous = t->generation != 0 && t->last_drawn + 1 == serial_;
                            // keyframe flipbook: the next object of the same model under the same parent, drawn without a break
                            if (!continuous || (t->obj_id >> 16) != (o.obj_id >> 16) || t->parent != o.parent) {
                                t->key_prev_lodrec = 0; t->key_period = 0; t->key_changed = 0;
                            } else if (t->obj_id != o.obj_id && t->key_lodrec && o.lodrec && t->key_lodrec != o.lodrec) {
                                const uint64_t held = t->key_changed ? serial_ - t->key_changed : 1;
                                t->key_period = static_cast<uint8_t>(held >= 2 ? 2 : 1);
                                t->key_prev_lodrec = t->key_lodrec;
                                t->key_changed = serial_;
                            }
                            t->key_lodrec = o.lodrec;
                            if (t->key_prev_lodrec) {
                                o.key_prev_lodrec = t->key_prev_lodrec;
                                o.key_period = t->key_period;
                                o.key_age = static_cast<uint8_t>(std::min<uint64_t>(serial_ - t->key_changed, 255));
                            }
                            if (t->generation == 0) {
                                t->generation = 1;
                            } else if (!continuous || t->obj_id != o.obj_id || t->parent != o.parent) {
                                ++t->generation;
                                ++f.stats.generation_bumps;
                            } else {
                                const float dx = o.world[9] - t->pos[0], dy = o.world[10] - t->pos[1], dz = o.world[11] - t->pos[2];
                                o.step = std::sqrt(dx * dx + dy * dy + dz * dz);
                            }
                            t->obj_id = o.obj_id;
                            t->parent = o.parent;
                            t->last_drawn = serial_;
                            t->pos[0] = o.world[9]; t->pos[1] = o.world[10]; t->pos[2] = o.world[11];
                            o.generation = t->generation;
                        }
                    }
                } else if (ntype == 6 || ntype == 8 || ntype == 9 || ntype == 12) {
                    OtherNode n;
                    n.node = node; n.type = ntype; n.flags = flags; n.payload = s.u32(node + 0x14);
                    n.translation[0] = m[9]; n.translation[1] = m[10]; n.translation[2] = m[11];
                    f.other_nodes.push_back(n);
                }
            }
            if (child) {
                if (depth < kMaxDepth) visit(s, f, child, m, depth + 1, in_alpha || ntype == 10, include_culled, scaled);
                else ++f.stats.truncated;
            }
        } else {
            ++f.stats.hidden_subtrees;
        }
        node = s.u32(node + 0x20);
    }
}

void SceneCapture::read_alpha_lists(const GuestRam& s, SceneFrame& f) {
    const uint32_t bases[2] = {G_ALPHA_SORT, G_ALPHA_DIST}, counts[2] = {G_ALPHA_SORT_COUNT, G_ALPHA_DIST_COUNT};
    for (int l = 0; l < 2; ++l) {
        const uint32_t n = std::min<uint32_t>(s.u32(counts[l]), 255);
        for (uint32_t k = 0; k < n; ++k) {
            const uint32_t e = bases[l] + k * 0x40;
            AlphaEntry a;
            s.floats(e, a.matrix.data(), 12);
            a.key = s.f32(e + 0x30);
            a.lod = s.u32(e + 0x34);
            a.node = s.u32(e + 0x38);
            a.clip = s.u32(e + 0x3C);
            a.list = static_cast<uint8_t>(l);
            f.alpha_entries.push_back(a);
        }
    }
    // link objects to the entry the game stored for them (first match)
    for (SceneObject& o : f.objects) {
        if (!o.deferred) continue;
        for (size_t k = 0; k < f.alpha_entries.size(); ++k)
            if (f.alpha_entries[k].node == o.node) { o.alpha_list = static_cast<int16_t>(k); break; }
    }
}

void SceneCapture::read_psys(const GuestRam& s, SceneFrame& f, const OtherNode& n) {
    const uint32_t p = n.payload;
    if (!s.ok(p, 0x130)) return;
    ParticleSystem ps;
    ps.node = n.node; ps.psys = p; ps.node_flags = n.flags;
    ps.flags = s.u16(p + 0x2C);
    ps.capacity = s.u16(p + 0x2E);
    ps.age_bits = s.u8(p + 0x34);
    ps.vel_bits = s.u8(p + 0x35);
    ps.state = s.u8(p + 0x37);
    ps.phase_split = s.u8(p + 0x60);
    ps.life_tail = s.u8(p + 0x61);
    ps.eval_fn = s.u32(p + 0x6C);
    switch (ps.eval_fn) {
        case 0x800C01AC: ps.evaluator = 0; break;
        case 0x800C01E4: ps.evaluator = 1; break;
        case 0x800C0224: ps.evaluator = 2; break;
        case 0x800C0274: ps.evaluator = 3; break;
        default: ps.evaluator = 255; break;
    }
    ps.newest_age = s.u16(p + 0x7A);
    ps.speed = s.f32(p + 0x80);
    ps.texture_record = s.u32(p + 0x84);
    ps.tick_last = s.u32(p + 0x88);
    ps.gravity = s.f32(p + 0x90);
    for (int k = 0; k < 5; ++k) s.floats(p + 0xD8 + 16 * k, ps.params[k], 4);
    ps.first_particle = static_cast<uint32_t>(f.particles.size());

    const uint32_t buf = s.u32(p + 8), cap = ps.capacity;
    const uint32_t vel_tab = s.u32(p + 0xC), org_tab = s.u32(p + 0x10);
    const uint32_t head = s.u32(p + 0x70), tail = s.u32(p + 0x74);
    const unsigned age_bits = ps.age_bits & 15, vel_bits = ps.vel_bits & 15;
    const uint32_t age_mask = (1u << age_bits) - 1, vel_mask = (1u << vel_bits) - 1;
    // head / tail must also sit on a ring entry: an odd offset (garbage while a system is being set up) would walk
    // u16 reads one byte outside the ring and, with the wrap step below, below buf
    if (head && cap && s.ok(buf, cap * 2) && buf <= head && head < buf + cap * 2 && buf <= tail && tail < buf + cap * 2 &&
        ((head - buf) & 1u) == 0 && ((tail - buf) & 1u) == 0) {
        float age = static_cast<float>(ps.newest_age);
        uint32_t cur = tail;
        for (uint32_t i = 0; i < cap; ++i) {
            const uint16_t w = s.u16(cur);
            const uint32_t va = vel_tab + ((w >> age_bits) & vel_mask) * 12u;
            const uint32_t oa = org_tab + (static_cast<uint32_t>(w) >> (age_bits + vel_bits)) * 12u;
            if (!s.ok(va, 12) || !s.ok(oa, 12)) break;
            Particle q;
            q.slot = static_cast<uint16_t>((cur - buf) / 2);
            q.entry = w;
            q.age = age;
            s.floats(va, q.vel, 3);
            s.floats(oa, q.org, 3);
            particle_evaluate(ps, q);
            f.particles.push_back(q);
            if (cur == head) break;
            age += static_cast<float>(w & age_mask);
            cur = cur > buf ? cur - 2 : buf + (cap - 1) * 2;
        }
    }
    ps.particle_count = static_cast<uint32_t>(f.particles.size()) - ps.first_particle;
    f.psys.push_back(ps);
}

void SceneCapture::read_poly_list(const GuestRam& s, SceneFrame& f, const OtherNode& n) {
    const uint32_t pay = n.payload;
    if (!s.ok(pay, 16)) return;
    uint32_t head = s.u32(pay);
    const uint32_t verts = s.u32(pay + 4);
    for (unsigned k = 0; head && s.ok(head, 0x24) && k < 256; ++k) {
        Poly p;
        p.header = head; p.node = n.node;
        p.count = s.s8(head);
        p.hidden = s.u8(head + 1);
        p.alpha = s.u8(head + 2);
        p.tex = s.u32(head + 4);
        p.colour = s.u32(head + 8);
        p.first_index = s.u32(head + 0x10) & 0xFFFF;
        p.first_vertex = static_cast<uint32_t>(f.poly_vertices.size());
        if (p.hidden == 0 && p.count > 0) {
            for (int i = 0; i < p.count; ++i) {
                const uint32_t a = verts + (p.first_index + i) * 0x18;
                if (!s.ok(a, 0x18)) { p.count = static_cast<int8_t>(i); break; }
                PolyVertex v;
                s.floats(a, v.pos, 3);
                s.floats(a + 0xC, v.uv, 2);
                f.poly_vertices.push_back(v);
            }
            f.polys.push_back(p);
        }
        head = s.u32(head + 0x1C);
    }
}

void SceneCapture::read_blit_list(const GuestRam& s, SceneFrame& f, uint32_t node, uint16_t owner) {
    // MBNodeBlitList 0x800AD598: linked list at node +0x14, next at +0x48, drawn when byte +4 is 0.
    uint32_t b = s.u32(node + 0x14);
    const uint32_t movie_blit = s.u32(G_MOVIE_BLIT), movie_model = s.u32(G_MOVIE_MODEL);
    const uint32_t attract_logo = s.u32(G_ATR_LOGO);
    const int32_t movie_frame = s.i32(G_MOVIE_FRAME);
    for (unsigned n = 0; b && s.ok(b, 0x50) && n < 400; ++n) {
        if (s.u8(b + 4) == 0) {
            BlitRecord r = read_blit_record(s, b);
            r.owner = owner;
            // G_ATR_LOGO is not cleared when the logo goes with its blit list, and the pool slot is reused (the
            // select screen's player-1 column landed there and was drawn point-sampled and pixel-snapped, leaving a
            // seam with the piece below): also require AttractLogoShow's position (x 0x170, y -0xEC or -0x130).
            if (b == attract_logo && r.x == 0x170 && (r.y == -0xEC || r.y == -0x130)) r.cls = kBlitAttractLogo;
            if (b == movie_blit && (r.tex >> 16) == movie_model && movie_frame >= 0 && movie_model < f.state.model_count) {
                // MoviePlayFrame 0x80053C58 uploads record[frame] of the movie model into the
                // texture the blit shows; the blit keeps texture index 0.
                const uint32_t base = s.u32(G_MODEL_BASE + 4 * movie_model);
                if (s.ok(base, 0x68) && movie_frame < s.i32(base + 0x64)) {
                    r.tex = (movie_model << 16) | static_cast<uint32_t>(movie_frame);
                    r.cls = kBlitMovie;
                    f.movie_frame = movie_frame;
                }
            }
            f.blits.push_back(r);
        }
        b = s.u32(b + 0x48);
    }
}

// double -> int32 of guest text metrics: guest garbage (NaN / out of range) is undefined in C++ and differs between x86 and
// arm64; it gives INT32_MIN everywhere, as the x64 conversion did. In-range values convert as before.
static inline int32_t text_i32(double v) {
    return (v >= -2147483648.0 && v < 2147483648.0) ? static_cast<int32_t>(v) : INT32_MIN;
}

void SceneCapture::read_text(const GuestRam& s, SceneFrame& f) {
    // MBFlushText 0x800AE304: queue entries of 0x2C bytes; two passes (flag 0x40 last).
    int32_t n = std::max(s.i32(G_TEXT_COUNT), s.i32(G_TEXT_LAST_COUNT));
    n = std::max(0, std::min(n, 300));
    for (int late = 0; late < 2; ++late) {
        for (int k = 0; k < n; ++k) {
            const uint32_t e = G_TEXT_QUEUE + k * 0x2C;
            const uint16_t fl = s.u16(e + 0x2A);
            if (((fl & 0x40) != 0) != (late != 0)) continue;
            int32_t x = s.i32(e);
            const int32_t y = s.i32(e + 4);
            const float z = s.f32(e + 8);
            const uint32_t sp = s.u32(e + 0xC);
            const float xscale = s.f32(e + 0x10), adv = s.f32(e + 0x14), yscale = s.f32(e + 0x18);
            const int32_t font = s.i32(e + 0x20);
            if (font < 0 || font >= 20 || !s.ok(sp, 1)) continue;
            const uint32_t fp = s.u32(G_FONTS + 4 * font);
            if (!s.ok(fp, 12)) continue;
            const uint32_t glyphs = s.u32(fp + 4);
            const int32_t count = s.i32(fp + 8);
            const int32_t space = s.i32(G_FONT_SPACE + 4 * font);
            const uint32_t colour = s.u32(e + 0x24);
            const uint8_t alpha = s.u8(e + 0x28);
            TextRun run;
            run.owner = static_cast<uint16_t>(k);
            run.font = font;
            bool exact_ascii = true;
            bool nul_terminated = false;
            for (int i = 0; i < 200 && s.ok(sp + i, 1); ++i) {
                const uint8_t ch = s.u8(sp + i);
                if (ch == 0) { nul_terminated = true; break; }
                run.text.push_back(static_cast<char>(ch));
                if (ch < ' ' || ch > '~') exact_ascii = false;
                if (ch >= count) { exact_ascii = false; continue; }
                const uint32_t g = glyphs + ch * 0x28u;
                if (!s.ok(g, 0x28)) { exact_ascii = false; break; }
                const int16_t gw = s.s16(g + 0xC);
                if (gw == 0) {
                    if (ch == 0x20) x = text_i32(static_cast<double>(space) * adv + x);
                    else exact_ascii = false;
                    continue;
                }
                if (ch == ' ') exact_ascii = false;
                BlitRecord r = read_blit_record(s, g);
                r.x = x; r.y = y; r.z = z;
                r.w = text_i32(static_cast<double>(gw) * xscale);
                r.h = text_i32(static_cast<double>(s.s16(g + 0xE)) * yscale);
                r.colour = colour; r.alpha = alpha; r.flags = fl;
                r.cls = kBlitText; r.late = static_cast<uint8_t>(late); r.owner = static_cast<uint16_t>(k);
                f.blits.push_back(r);
                x = text_i32(static_cast<double>(gw) * adv + x);
            }
            if (!run.text.empty()) {
                run.exact_ascii = exact_ascii && nul_terminated;
                f.text_runs.push_back(std::move(run));
            }
        }
    }
}

void SceneCapture::read_special(const GuestRam& s, SceneFrame& f) {
    for (size_t i = 0; i < f.other_nodes.size(); ++i) {
        const OtherNode& n = f.other_nodes[i];
        if (n.type == 6) read_poly_list(s, f, n);
        else if (n.type == 12) read_psys(s, f, n);
        else if (n.type == 8) {
            SpriteNode sp;
            sp.node = n.node; sp.flags = n.flags;
            sp.transparency = s.s16(n.node + 2);
            for (int k = 0; k < 3; ++k) sp.view_pos[k] = n.translation[k];
            mat_xform(f.view.cam_matrix, sp.view_pos, sp.world_pos);
            if (s.ok(n.payload, 0x50)) {
                sp.blit = read_blit_record(s, n.payload);
                sp.size[0] = s.f32(n.payload + 0x34); sp.size[1] = s.f32(n.payload + 0x38);
                sp.anchor[0] = s.f32(n.payload + 0x3C); sp.anchor[1] = s.f32(n.payload + 0x40);
            }
            Track* t = track(n.node);
            if (t->generation == 0 || t->last_drawn + 1 != serial_) ++t->generation;
            t->last_drawn = serial_;
            sp.generation = t->generation;
            f.sprites.push_back(sp);
        }
    }
    for (size_t i = 0; i < f.other_nodes.size(); ++i)
        if (f.other_nodes[i].type == 9) read_blit_list(s, f, f.other_nodes[i].node, static_cast<uint16_t>(i));
    read_text(s, f);
}

// Player records (docs/game_state_map.md section 2): state +0xC8 == 1 playing, +0x638 the hero's own weapon node, +0x688 the
// attached power-up weapon (SUPERXBOW, HAMMER_HD, BOSSGAUNTR; src/game/player_powers.c). The weapon node is hidden (flag 2)
// exactly while +0x688 is set.
void SceneCapture::find_replaced_weapons(const GuestRam& s) {
    constexpr uint32_t kPlayers = 0x8021E3F0u, kStride = 0x964u;
    kept_count_ = 0;
    if (!keep_weapons_) return;
    for (uint32_t p = 0; p < 4; ++p) {
        const uint32_t rec = kPlayers + p * kStride;
        if (!s.ok(rec, 0x6A0) || s.u32(rec + 0xC8) != 1) continue;
        const uint32_t weapon = s.u32(rec + 0x638);
        if (!weapon || !s.ok(weapon, 0x6C) || s.u8(weapon) != 2 || !(s.u32(weapon + 4) & 2) || !s.u32(rec + 0x688)) continue;
        kept_weapons_[kept_count_++] = weapon;
    }
}

void SceneCapture::capture(const uint8_t* ram, SceneFrame& f, bool include_culled) {
    const GuestRam s(ram);
    ++serial_;
    if (tracked_ > track_.size() / 2) prune_stale_tracks();
    f.clear();
    f.serial = serial_;
    read_state(s, f);
    find_replaced_weapons(s);
    for (uint32_t w : seen_list_) seen_[w] = 0;
    seen_list_.clear();
    if (motion_) motion_->step(s);
    visit(s, f, s.u32(G_ROOT_NODE), f.view.view_matrix, 0, false, include_culled);
    read_alpha_lists(s, f);
    read_special(s, f);
    read_heroes(s, f);
    read_hero_rigs(s, f);
    // split screen: the players' cameras runtime/splitscreen.cpp publishes (header "SPL1", owner, player mask)
    if (s.ok(0x8000E000u, 0x10) && s.u32(0x8000E000u) == 0x314C5053u) {
        const uint32_t owner = s.u32(0x8000E004u), mask = s.u32(0x8000E008u) & 0xFu;
        f.split_mode = s.ok(0x8000E010u, 4) && s.u32(0x8000E010u) == 1u;
        const bool fresh = s.ok(0x8000E014u, 4) && s.ok(0x8021CC18u, 4) && s.u32(0x8021CC18u) - s.u32(0x8000E014u) <= 2u;
        // Movies and boss cameras can skip CameraUpdateAll entirely. The
        // previous gameplay header still passes the frame-age test then.
        const bool scripted = s.u32(0x8021CC4Cu) != 0 || s.u32(0x80157168u) != 0;
        if (fresh && !scripted && owner < 4 && (mask >> owner & 1u)) {
            for (uint32_t k = 0; k < 4; ++k) {
                if (!(mask >> k & 1u)) continue;
                const uint32_t rec = 0x8000E040u + 0x140u * k;
                for (uint32_t i = 0; i < 9; ++i) f.split_cam[k][i] = s.f32(rec + 4 + 4 * i);
                for (uint32_t i = 0; i < 3; ++i) f.split_cam[k][9 + i] = s.f32(rec + 0x28 + 4 * i);
                const auto& c = f.split_cam[k];
                float depth = 0;
                for (uint32_t i = 0; i < 3; ++i) depth += (s.f32(rec + 0xF8 + 4 * i) - c[9+i]) * c[6+i];
                if (std::isfinite(depth) && depth > 4.f * (f.view.near_z > 0.f ? f.view.near_z : 1.f))
                    f.split_depth[k] = depth;
            }
            f.split_mask = mask; f.split_owner = owner;
        }
    }
    // the help scroll (missiles.c): G_HELP_ACTIVE 0x8021D09C, G_HELP_BLIT_SLOT 0x8021D0B4 into G_HELP_BLITS 0x80234D10,
    // G_HELP_PLAYER 0x8021D0B0, G_HELP_COLOUR 0x8021D0BC; for everyone with HELP_COLOURS[4] (0x80155DCC) or G_HELP_FORCED
    if (s.ok(0x8021D09Cu, 0x24) && s.u32(0x8021D09Cu) != 0) {
        const uint32_t slot = s.u32(0x8021D0B4u);
        f.help_active = s.u32(0x8021D09Cu);
        f.help_blit = slot < 4 && s.ok(0x80234D10u + slot * 4u, 4) ? s.u32(0x80234D10u + slot * 4u) : 0;
        f.help_player = s.u32(0x8021D0B0u);
        f.help_colour = s.u32(0x8021D0BCu);
        f.help_global = (s.ok(0x80155DCCu, 4) && f.help_colour == s.u32(0x80155DCCu)) || s.u32(0x8021D0A0u) != 0;
    }
    gore_.observe(s, f.state, f.gore, f.objects);
    limbs_.apply(gore_, f, s);
    gore_.add_limb_bleed(limbs_.bleed(), f.gore, s);
    for (const LimbImpact& im : limbs_.impacts())   // layered landing / breakage audio of dismembered pieces
        gore_.add_limb_impact(im.time, im.pos, im.speed, im.mass, im.material, im.breaks, im.contact);
    // Once, after the limb tracker's last change to f.objects (hidden bodies out, flying pieces in); nothing before
    // this point reads draw_order. It was sorted here and again in LimbTracker::apply on every capture with
    // dismembered pieces (c_gore-4, 2026-12-17).
    rebuild_draw_order(f);
}

// The clip of a player's AnimState (+0x60; the fields as in hero_perform.cpp) and when it ends.
static void read_clip(const GuestRam& s, uint32_t rec, float clock, SceneHero& h) {
    const uint32_t anim = rec + 0x60u, seqs = s.u32(anim);
    const int seq = s.s16(anim + 0x0E), clips = s.s16(anim + 0x0C);
    if (seq < 0 || seq >= clips || !s.ok(seqs, uint32_t(clips) * 0x30u)) return;
    std::memcpy(h.clip, s.ptr(seqs + uint32_t(seq) * 0x30u), 16);
    float tick = s.f32(anim + 0x2C) / 30;
    if (!(tick > 1e-3f) || !(tick < 1)) tick = 1 / 30.f;
    const float frames = float(s.s16(anim + 0x10)), start = s.f32(anim + 0x20), blend_end = s.f32(anim + 0x24), now = s.f32(anim + 0x30);
    const float left = now < blend_end ? blend_end - now + (frames - .5f) * tick : std::max(0.f, (frames - .5f) * tick - (now - start));
    uint32_t bits;
    std::memcpy(&bits, &start, 4);
    h.clip_play = bits * 2654435761u + uint32_t(seq);
    h.clip_end = clock + (std::isfinite(left) ? std::min(left, 30.f) : 0.f);
}

// special_fx: the four player records (read-only; docs/EFFECTS_OVERHAUL_PLAN.md 6.1).
void SceneCapture::read_heroes(const GuestRam& s, SceneFrame& f) {
    constexpr uint32_t kPlayers = 0x8021E3F0u, kStride = 0x964u;
    for (uint32_t p = 0; p < 4; ++p) {
        SceneHero& h = f.heroes[p];
        h = SceneHero{};
        const uint32_t a = kPlayers + p * kStride;
        if (!s.ok(a, kStride)) continue;
        h.slot = static_cast<uint8_t>(s.u32(a) & 3u);
        const int32_t kind = s.i32(a + 0x004u), character = s.i32(a + 0x008u);
        h.kind = static_cast<int8_t>(kind >= 0 && kind < 16 ? kind : -1);
        h.character = static_cast<int8_t>(character >= 0 && character < 64 ? character : -1);
        h.state = s.i32(a + 0x0C8u);
        h.node = s.u32(a + 0x00Cu);
        h.present = (h.state != 0 && h.node != 0 && h.kind >= 0) ? 1 : 0;
        s.floats(a + 0x044u, h.centre, 3);
        h.anim_frame = s.f32(a + 0x078u);
        h.heading = s.f32(a + 0x0A8u);
        h.power_flags = s.u32(a + 0x0F4u);
        h.weapon_flags = s.u32(a + 0x0FCu);
        for (uint32_t k = 0; k < 10; ++k) {
            const uint32_t q = a + 0x108u + k * 16u;
            const float amount = s.f32(q);
            h.power_kind[k] = amount > 0.0f ? s.i32(q + 4u) : 0;
            h.power_time[k] = amount > 0.0f ? s.f32(q + 8u) : 0.0f;
        }
        h.action = s.i32(a + 0x228u);
        h.request = s.i32(a + 0x22Cu);
        h.rage = s.f32(a + 0x75Cu);
        h.potions = s.i32(a + 0x778u);
        for (uint32_t k = 0; k < 4; ++k) h.potion_kinds[k] = s.u32(a + 0x77Cu + 4u * k);
        h.height = s.f32(a + 0x7E4u);
        h.action_class = s.i32(a + 0x87Cu);
        h.magic_flags = s.u16(a + 0x8F2u);
        h.partner = s.u32(a + 0x610u);
        h.partner_new = s.u32(a + 0x614u);
        h.flags_f8 = s.u32(a + 0x0F8u);
        h.health = s.f32(a + 0x758u);
        h.gold = s.i32(a + 0x7B0u);
        h.hit_damage = s.f32(a + 0x85Cu);
        s.floats(a + 0x034u, h.feet, 3);
        h.transport_fade = s.i32(a + 0x8D8u);
        s.floats(a + 0x8DCu, h.transport_dest, 3);
        h.exit_timer = static_cast<int16_t>(s.u16(a + 0x1AEu));
        if (!(h.health == h.health)) h.health = 0.0f;
        if (!std::isfinite(h.hit_damage)) h.hit_damage = 0.0f;
        if (!(h.rage == h.rage)) h.rage = 0.0f;
        for (int k = 0; k < 3; ++k) if (!std::isfinite(h.transport_dest[k])) h.transport_dest[k] = 0.0f;
        h.performed = motion_ && (motion_->active() >> p & 1u) ? 1 : 0;
        read_clip(s, a, f.state.game_time, h);
    }
    f.heroes_valid = true;
    f.items_frozen = s.ok(0x8021CC6Cu) ? s.i32(0x8021CC6Cu) : 0;
}

// The joints of the players' bodies from the node tree itself, hidden and culled ones too. Parent chain and local matrices
// as in visit(), but in world space.
void SceneCapture::read_hero_rigs(const GuestRam& s, SceneFrame& f) {
    constexpr unsigned kDepth = 24, kNodes = 512;
    const auto place = [&](uint32_t node, const Mat34& parent) {
        Mat34 local;
        local_of(s, node, local);
        if (!(s.u32(node + 4) & 8)) return mat_concat(parent, local);
        float scale[3];
        s.floats(node + 0x30, scale, 3);
        return mat_concat_scaled(parent, local, scale);
    };
    for (const SceneHero& h : f.heroes) {
        if (!h.present || !s.ok(h.node, 0x6C)) continue;
        const uint8_t slot = static_cast<uint8_t>(&h - f.heroes.data());
        uint32_t above[kDepth];
        unsigned n = 0;
        for (uint32_t node = h.node; node && n < kDepth && s.ok(node, 0x6C); node = s.u32(node + 0x18)) above[n++] = node;
        Mat34 world{1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0};
        bool off = false;
        while (n-- > 1) {
            world = place(above[n], world);
            off = off || (s.u32(above[n] + 4) & 2);
        }
        struct Level { uint32_t node; Mat34 parent; bool off; };
        Level stack[kDepth + 1];
        unsigned top = 0, budget = kNodes;
        stack[top++] = {h.node, world, off};
        while (top && budget--) {
            Level& at = stack[top - 1];
            const uint32_t node = at.node;
            if (!node || !s.ok(node, 0x6C)) { --top; continue; }
            const uint32_t flags = s.u32(node + 4), child = s.u32(node + 0x1C);
            const Mat34 m = place(node, at.parent);
            const bool gone = at.off || (flags & 2);
            at.node = node == h.node ? 0 : s.u32(node + 0x20);      // the siblings of the body itself are other things
            if (s.u8(node) == 2)
                f.hero_rig.push_back({node, s.u32(node + 0x10), slot, static_cast<uint8_t>(gone || (flags & 1)), m});
            if (child && top <= kDepth) stack[top++] = {child, m, gone};
        }
    }
}

} // namespace gdl::scene
