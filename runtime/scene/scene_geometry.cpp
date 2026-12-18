// Geometry and texture decoding. See scene_geometry.h.
#include "scene_geometry.h"

#include <cstdlib>
#include <cstdio>
#include <chrono>
#include <mutex>
#include <algorithm>
#include <cctype>

namespace gdl::scene {

namespace {
constexpr uint32_t G_MODEL_BASE = 0x80247F30;
constexpr uint32_t G_MODEL_TEX = 0x80249B30;
constexpr uint32_t G_MODEL_NAMES = 0x80244F40;
constexpr uint32_t G_MODEL_COUNT = 0x8021D1E8;

void reset_mesh(Mesh& g, uint8_t path, int mesh_type, uint32_t model, uint32_t lodrec, const GuestRam& s) {
    g.path = path; g.mesh_type = static_cast<int8_t>(mesh_type); g.complete = true; g.notes = 0; g.strips = 0;
    g.two_texture_items = 0; g.model = model; g.lodrec = lodrec;
    g.model_base = s.ok(G_MODEL_BASE + 4 * model) ? s.u32(G_MODEL_BASE + 4 * model) : 0;
    g.pos.clear(); g.uv.clear(); g.uv2.clear(); g.nrm.clear(); g.shade.clear(); g.vflags.clear();
    g.tris.clear(); g.lightmaps.clear();
}

uint32_t add_vertex(Mesh& g, const float* pos, const float* uv, const float* uv2, int shade, const float* nrm) {
    g.pos.insert(g.pos.end(), pos, pos + 3);
    g.uv.insert(g.uv.end(), uv, uv + 2);
    static const float zero[3] = {0, 0, 0};
    const float* a = uv2 ? uv2 : zero;
    g.uv2.insert(g.uv2.end(), a, a + 2);
    const float* n = nrm ? nrm : zero;
    g.nrm.insert(g.nrm.end(), n, n + 3);
    g.shade.push_back(static_cast<int16_t>(shade));
    g.vflags.push_back(static_cast<uint8_t>((nrm ? kVertexHasNormal : 0) | (uv2 ? kVertexHasUv2 : 0)));
    return static_cast<uint32_t>(g.shade.size() - 1);
}

// Voodoo packet-3 vertex sequencing (MAME voodoo_2.cpp packet_type_3 / setup rules).
struct Strip {
    Mesh& g;
    uint32_t v[3] = {0, 0, 0};       // fan: v[0] = hub; strip: last two in v[0], v[1]
    unsigned held = 0, count = 0;
    uint32_t hdr = 0;
    uint32_t tex = kNoTexture, tex2 = kNoTexture;
    uint8_t tex2_mode = 0xFF, tex2_param = 0;
    bool tex2_env = false;
    int32_t lightmap = -1;
    explicit Strip(Mesh& m) : g(m) {}
    void start(uint32_t h) {
        hdr = h;
        if (((h >> 3) & 7) != 2) { held = 0; count = 0; }   // 0 independent, 1 new strip, 2 continues
        ++g.strips;
    }
    void vertex(uint32_t idx) {
        const unsigned code = (hdr >> 3) & 7, fan = (hdr >> 22) & 1, cull = (hdr >> 23) & 1;
        const unsigned sign = (hdr >> 24) & 1, noping = (hdr >> 25) & 1;
        ++count;
        if (held < 2) { v[held++] = idx; return; }
        const uint32_t a = v[0], b = v[1], c = idx;
        unsigned eff = sign;
        if (code != 0 && !fan && !noping) eff ^= (count - 3) & 1;
        g.tris.push_back(MeshTri{a, b, c, tex, tex2, lightmap, static_cast<uint8_t>(cull), static_cast<uint8_t>(eff), tex2_mode, tex2_param, static_cast<uint8_t>(tex2_env ? 1 : 0)});
        if (code == 0) held = 0;
        else if (fan) v[1] = c;
        else { v[0] = b; v[1] = c; }
    }
};

int32_t find_lightmap(Mesh& g, const LightMapDesc& lm) {
    for (size_t i = g.lightmaps.size(); i-- > 0;)
        if (g.lightmaps[i] == lm) return static_cast<int32_t>(i);
    g.lightmaps.push_back(lm);
    return static_cast<int32_t>(g.lightmaps.size() - 1);
}
} // namespace

void decode_c_path(const GuestRam& s, uint32_t model, uint32_t lodrec, Mesh& g) {
    reset_mesh(g, kPathC, -1, model, lodrec, s);
    const uint32_t base = g.model_base;
    const uint32_t lf = s.u32(lodrec + 4);
    const int32_t nv = s.i32(lodrec + 8);
    const uint32_t va = base + s.u32(lodrec + 0xC);
    const int32_t nt = s.i32(lodrec + 0x10);
    const uint32_t ta = base + s.u32(lodrec + 0x14);
    const bool lit = (lf & 2) && !(lf & 4) && !(lf & 0x10);
    const uint32_t na = lit ? base + s.u32(lodrec + 0x1C) : 0;
    if (nv == 0 && nt == 0) { g.notes |= kNoteEmpty; return; }
    // LOD flag 4: MBDrawObject 0x800A1E6C selects MBXformVertsPrelit2 0x800A9F7C, a packed stream (src/engine/
    // tree_xform.c): entry byte 0 == 0 is a 12-byte vertex (+1 brightness, +2 s, +4 t as s16 with two fractional
    // bits, +6/+8/+10 x, y, z as s16 8.8 fixed point); otherwise a 6-byte entry (+1 brightness, +2 s, +4 t) whose
    // position is that of the vertex byte-0 entries back. Reading it as 24-byte float vertices (the Plague Fiend,
    // monsters/pboss, is entirely this format) gave ~1e38 positions: screen-filling slabs in source B.
    const bool packed = (lf & 4) != 0;
    if (!(nv > 0 && nv < 4000 && nt > 0 && nt < 8000 && s.ok(va, nv * (packed ? 6u : 0x18u)) && s.ok(ta, nt * 8u))) {
        g.complete = false; g.notes |= kNoteImplausible; return;
    }
    if (packed) {
        uint32_t p = va;
        const size_t first = g.shade.size();
        for (int32_t i = 0; i < nv; ++i) {
            if (!s.ok(p, 6)) { g.complete = false; g.notes |= kNoteImplausible; return; }
            const uint32_t back = s.u8(p);
            float pos[3] = {0, 0, 0};
            const float uv[2] = {static_cast<float>(s.s16(p + 2)) * 0.25f, static_cast<float>(s.s16(p + 4)) * 0.25f};
            if (back == 0) {
                if (!s.ok(p, 12)) { g.complete = false; g.notes |= kNoteImplausible; return; }
                for (int k = 0; k < 3; ++k) pos[k] = static_cast<float>(s.s16(p + 6 + 2 * k)) * 0.00390625f;
            } else if (static_cast<int32_t>(back) <= i) {
                const size_t src = first + static_cast<size_t>(i) - back;   // position copied from that vertex
                for (int k = 0; k < 3; ++k) pos[k] = g.pos[3 * src + k];
            } else {
                g.complete = false; g.notes |= kNoteIndexRange;
            }
            add_vertex(g, pos, uv, nullptr, s.u8(p + 1), nullptr);
            p += back == 0 ? 12u : 6u;
        }
    }
    for (int32_t i = 0; i < nv && !packed; ++i) {
        const uint32_t p = va + i * 0x18u;
        const int16_t link = s.s16(p + 0x14);
        float pos[3], uv[2], nrm[3];
        s.floats(p + 0xC, uv, 2);
        if (link != 0 && link != 0x7FFF && i + link >= 0 && i + link < nv)
            s.floats(va + static_cast<uint32_t>(i + link) * 0x18u, pos, 3);   // position copied from a linked vertex
        else
            s.floats(p, pos, 3);
        const bool has_n = lit && s.ok(na + i * 12u, 12);
        if (has_n) s.floats(na + i * 12u, nrm, 3);
        add_vertex(g, pos, uv, nullptr, lit ? -1 : s.u8(p + 0x16), has_n ? nrm : nullptr);
    }
    for (int32_t i = 0; i < nt; ++i) {
        const uint32_t t = ta + i * 8u;
        const uint32_t i0 = s.u16(t), i1 = s.u16(t + 2), i2 = s.u16(t + 4), tex = s.u16(t + 6);
        if (std::max({i0, i1, i2}) >= static_cast<uint32_t>(nv)) { g.complete = false; g.notes |= kNoteIndexRange; continue; }
        // MBEmitTriangle is called with (v2, v1, v0); header 0x0180A8CB: cull on, sign 1
        g.tris.push_back(MeshTri{i2, i1, i0, (model << 16) | tex, kNoTexture, -1, 1, 1});
    }
    if (lf & 0x10) g.notes |= kNoteChromeUv;
}

void decode_float_stream(const GuestRam& s, uint32_t model, uint32_t lodrec, int mtype, Mesh& g) {
    reset_mesh(g, kPathMesh, mtype, model, lodrec, s);
    uint32_t p = lodrec + s.u32(lodrec + 0x14);
    const bool lit = mtype == 2 || mtype == 3 || mtype == 0xF;
    const bool t7 = mtype == 7;
    float pos_c[256][3], a_c[256][3], uv_c[256][2];
    bool pos_v[256] = {}, a_v[256] = {}, uv_v[256] = {};
    Strip st(g);
    const uint32_t limit = p + 0x80000;
    while (p < limit && s.ok(p, 64)) {
        const uint8_t b0 = s.u8(p), b1 = s.u8(p + 1), b2 = s.u8(p + 2), b3 = s.u8(p + 3);
        const uint32_t word = s.u32(p);
        p += 4;
        const unsigned cls = b0 & 0xE0;
        if (cls == 0xE0) return;
        if (cls == 0xA0) { st.tex = (model << 16) | (word >> 8); st.tex2 = kNoTexture; st.tex2_mode = 0xFF; st.lightmap = -1; continue; }
        if (cls == 0xC0) {
            const uint32_t ta = s.u16(p), tb = s.u16(p + 2);
            p += 4;
            // MBMeshTexChange2 0x800B9EE0: second word is the primary record, first the secondary
            st.tex = (model << 16) | tb; st.tex2 = (model << 16) | ta; st.tex2_mode = b2; st.tex2_param = b1; st.lightmap = -1;   // float_command: b2 mode, b1 param
            g.notes |= kNoteTwoTexture; ++g.two_texture_items;
            continue;
        }
        if (cls) {
            const uint32_t hdr = s.u32(p + 4);
            if ((hdr & 7) != 3) { g.complete = false; g.notes |= kNoteNoPacket3; return; }
            if (t7) {
                // +0xC light-map texel offset in textures.rom (rewritten to texBaseAddr at load),
                // +0x10 textureMode, +0x14 tLOD (bit 31 = uploaded); see LoadLightMaps 0x800A7CE0
                LightMapDesc lm;
                lm.model = model; lm.offset_word_address = p + 8; lm.texture_mode = s.u32(p + 12); lm.tlod = s.u32(p + 16);
                TextureSource::describe_lightmap(lm);
                st.tex2 = kNoTexture; st.tex2_mode = 0xFF;
                st.lightmap = find_lightmap(g, lm);
                p += 0x14;
            } else {
                p += 8;
            }
            st.start(hdr);
        }
        if (!(b0 & 0x10)) { s.floats(p, pos_c[b3], 3); pos_v[b3] = true; p += 12; }
        if (!(b0 & 0x08)) {
            if (lit) { s.floats(p, a_c[b2], 3); a_v[b2] = true; p += 12; }
            else if (t7) { a_c[b2][0] = s.s16(p); a_c[b2][1] = s.s16(p + 2); a_v[b2] = true; p += 4; }
        }
        if (!(b0 & 0x04)) {
            if (t7) { uv_c[b1][0] = s.s16(p); uv_c[b1][1] = s.s16(p + 2); p += 4; }
            else { s.floats(p, uv_c[b1], 2); p += 8; }
            uv_v[b1] = true;
        }
        if (!pos_v[b3] || !uv_v[b1]) { g.complete = false; g.notes |= kNoteEmptySlot; return; }
        const float* attr = a_v[b2] ? a_c[b2] : nullptr;
        uint32_t idx;
        if (lit) idx = add_vertex(g, pos_c[b3], uv_c[b1], nullptr, -1, attr);
        else if (t7) idx = add_vertex(g, pos_c[b3], uv_c[b1], attr, -1, nullptr);
        else idx = add_vertex(g, pos_c[b3], uv_c[b1], nullptr, b2, nullptr);   // types 5/0xC/0xD: b2 is the shade
        st.vertex(idx);
    }
    g.complete = false;
    g.notes |= kNoteNoEnd;
}

void decode_indexed_stream(const GuestRam& s, uint32_t model, uint32_t lodrec, int mtype, Mesh& g) {
    reset_mesh(g, kPathMesh, mtype, model, lodrec, s);
    uint32_t p = lodrec + s.u32(lodrec + 0x14);
    uint32_t aux_a = lodrec + s.u32(lodrec + 0x0C);
    uint32_t aux_b = lodrec + s.u32(lodrec + 0x10);
    float pos_c[128][3], uv_c[128][2];
    bool pos_v[128] = {}, uv_v[128] = {};
    Strip st(g);
    const uint32_t limit = p + 0x80000;
    // MBDrawMeshObject 0x800B4E74 turns type 0xA into 0xE when LOD flag 0x400 is set (and rewrites
    // the type in the record the first time the object is drawn); 0xE uses the walker 0x800B6E68,
    // whose vertex word has a 3-bit mode field and a 6-bit UV slot. All type 0xA streams in the
    // loaded models are encoded this way.
    const bool e_grammar = mtype == 0xA || mtype == 0xE;
    // Type E shade callbacks (mb_draw_walk.c type_e_shade_for_texture / type_e_shade_plain): after a two-texture item whose
    // combine mode has bits 0..1 of word +0x14 of its 24-byte record at 0x801572D8 set, MBMeshShadeTypeE (slot byte + three
    // normal bytes; the normal gives TMU1 its environment coordinates) and, for vertex bit 0x200, MBMeshShadeReuseE (one slot
    // byte: the coordinates of that slot). Otherwise MBMeshShadeTypeEKeep (the same four bytes plus a slot byte; TMU1
    // keeps the vertex's own coordinates) and MBMeshShadeNextSlot (one slot byte).
    bool e_env = false;
    float slot_n[256][3];
    bool slot_v[256] = {};
    while (p < limit && s.ok(p, 16)) {
        uint32_t w = s.u16(p); p += 2;
        if (w == 0xFFFF) {
            const uint32_t op = s.u16(p); p += 2;
            const uint32_t k = op & 0xC000;
            if (k == 0xC000) return;
            if (k == 0x0000) {
                if (!s.ok(aux_a, 2)) break;
                st.tex = (model << 16) | s.u16(aux_a); st.tex2 = kNoTexture; st.tex2_mode = 0xFF; aux_a += 2;
                e_env = false;
                continue;
            }
            if (k == 0x4000) {
                // MBMeshTexChange2Indexed 0x800BA04C: three u16 from aux stream A: item (mode bits 8..13, parameter low
                // byte), the TMU0 texture, the TMU1 texture
                if (!s.ok(aux_a, 6)) break;
                const uint32_t item = s.u16(aux_a);
                st.tex = (model << 16) | s.u16(aux_a + 2); st.tex2 = (model << 16) | s.u16(aux_a + 4);
                st.tex2_mode = static_cast<uint8_t>((item & 0x3F00) >> 8); st.tex2_param = static_cast<uint8_t>(item & 0xFF);
                const uint32_t env_rec = 0x801572D8u + static_cast<uint32_t>(st.tex2_mode) * 24u + 0x14u;
                e_env = s.ok(env_rec, 4) && (s.u32(env_rec) & 3u) != 0;
                st.tex2_env = e_env;
                aux_a += 6;
                g.notes |= kNoteTwoTextureIndexed; ++g.two_texture_items;
                continue;
            }
            const uint32_t hdr = (op & 0x3FF) | ((op & 0x3800) << 11) | (e_grammar ? 0x2A003u : 0xA803u);
            st.start(hdr);
            w = s.u16(p); p += 2;
        }
        const uint32_t ps = w & 0x7F, us = e_grammar ? (w >> 10) : (w >> 9);
        if (!(w & 0x80)) {
            if (!s.ok(aux_a, 6)) break;
            for (int k = 0; k < 3; ++k) pos_c[ps][k] = static_cast<float>(s.s16(aux_a + 2 * k)) / 256.0f;
            pos_v[ps] = true;
            aux_a += 6;
        }
        if (!(w & 0x100)) {
            uv_c[us][0] = s.s16(p); uv_c[us][1] = s.s16(p + 2); uv_v[us] = true; p += 4;
        }
        if (!pos_v[ps] || !uv_v[us]) { g.complete = false; g.notes |= kNoteEmptySlot; return; }
        int shade = -1;
        float nrm[3];
        bool has_n = false;
        if (mtype == 0xB) {
            if (!s.ok(aux_b, 1)) break;
            shade = s.u8(aux_b); aux_b += 1;
        } else if (e_grammar && !(w & 0x200)) {
            // 0x800B84F4: slot byte + three signed bytes (normal / 128) used for environment UVs
            if (!s.ok(aux_b, e_env ? 4 : 5)) break;
            const unsigned slot = s.u8(aux_b);
            for (int k = 0; k < 3; ++k) nrm[k] = static_cast<float>(s.s8(aux_b + 1 + k)) / 128.0f;
            std::copy_n(nrm, 3, slot_n[slot]); slot_v[slot] = true;
            has_n = true;
            aux_b += e_env ? 4 : 5;
        } else if (e_grammar) {
            // bit 0x200: one slot byte (MBMeshShadeReuseE reuses that slot's environment coordinates)
            if (!s.ok(aux_b, 1)) break;
            const unsigned slot = s.u8(aux_b);
            aux_b += 1;
            if (e_env && slot_v[slot]) { std::copy_n(slot_n[slot], 3, nrm); has_n = true; }
        }
        st.vertex(add_vertex(g, pos_c[ps], uv_c[us], nullptr, shade, has_n ? nrm : nullptr));
    }
    g.complete = false;
    g.notes |= kNoteNoEnd;
}

bool decode_lod(const GuestRam& s, uint32_t model, uint32_t lodrec, Mesh& g) {
    if (!s.ok(lodrec, 0x20)) return false;
    const uint32_t lf = s.u32(lodrec + 4);
    if (lf & 8) {
        const int32_t mt = s.i32(lodrec + 0x1C);
        switch (mt) {
            case 2: case 3: case 5: case 7: case 0xC: case 0xD: case 0xF:
                decode_float_stream(s, model, lodrec, mt, g); break;
            case 9: case 0xA: case 0xB: case 0xE:
                decode_indexed_stream(s, model, lodrec, mt, g); break;
            default:
                return false;
        }
        if (mt == 0xD || mt == 0xF) g.notes |= kNoteAttrUnknown;
        if (mt == 0xE || mt == 0xF) g.notes |= kNoteEnvMapped;
    } else {
        decode_c_path(s, model, lodrec, g);
    }
    return true;
}

const Mesh* GeometryCache::get(const GuestRam& s, const SceneObject& o) {
    if (!o.lodrec) return nullptr;
    return get(s, o.obj_id >> 16, o.lodrec);
}

const Mesh* GeometryCache::get(const GuestRam& s, uint32_t model, uint32_t lodrec) {
    const uint32_t base = s.ok(G_MODEL_BASE + 4 * model) ? s.u32(G_MODEL_BASE + 4 * model) : 0;
    auto it = cache_.find(lodrec);
    if (it != cache_.end()) {
        if (!it->second) { ++hits; return nullptr; }
        if (it->second->model_base == base && it->second->model == model) { ++hits; return it->second.get(); }
    }
    ++misses;
    auto m = std::make_unique<Mesh>();
    std::unique_ptr<Mesh>& slot = cache_[lodrec];
    if (slot) retired_.push_back(std::move(slot));       // stale (model moved): keep its address unused, see retired_
    if (!decode_lod(s, model, lodrec, *m)) {
        slot = nullptr;
        return nullptr;
    }
    Mesh* out = m.get();
    slot = std::move(m);
    return out;
}

uint64_t model_set_signature(const GuestRam& s) {
    if (!s.ok(G_MODEL_COUNT)) return 0;
    const uint32_t count = std::min<uint32_t>(s.u32(G_MODEL_COUNT), 256);    // MB_MAX_MODELS
    uint64_t h = 1469598103934665603ull;                                       // FNV-1a
    auto mix = [&h](uint8_t b) { h = (h ^ b) * 1099511628211ull; };
    for (uint32_t m = 0; m < count; ++m) {
        const uint32_t name = G_MODEL_NAMES + m * 0x30;
        if (s.ok(name, 0x30))
            for (uint32_t i = 0; i < 0x30; ++i) { const uint8_t c = s.u8(name + i); mix(c); if (!c) break; }
        const uint32_t base = s.ok(G_MODEL_BASE + 4 * m) ? s.u32(G_MODEL_BASE + 4 * m) : 0;
        for (int i = 0; i < 4; ++i) mix(static_cast<uint8_t>(base >> (8 * i)));
    }
    mix(static_cast<uint8_t>(count)); mix(static_cast<uint8_t>(count >> 8));
    return h;
}

// ---- textures -------------------------------------------------------------------------------

const char* texture_format_name(unsigned f) {
    static const char* const names[16] = {"RGB332", "YIQ422", "A8", "I8", "AI44", "P8", nullptr, nullptr,
                                          "ARGB8332", "AYIQ8422", "RGB565", "ARGB1555", "ARGB4444", "AI88", "AP88", nullptr};
    return f < 16 && names[f] ? names[f] : "?";
}

bool texture_format_has_alpha(unsigned f) {
    return f == 2 || f == 4 || f == 8 || f == 9 || f == 11 || f == 12 || f == 13;
}

bool decode_texels(const uint8_t* raw, size_t count, unsigned fmt, const uint32_t* ncc, std::vector<uint8_t>& out) {
    out.clear();
    if (fmt >= 15 || fmt == 5 || fmt == 6 || fmt == 7 || fmt == 14) return false;
    out.reserve(count * 4);
    auto clamp = [](int v) { return static_cast<uint8_t>(v < 0 ? 0 : v > 255 ? 255 : v); };
    uint8_t lut[256][3] = {};
    if (fmt == 1 || fmt == 9) {
        if (!ncc) return false;
        int y[16], ti[4][3], tq[4][3];
        for (int k = 0; k < 4; ++k)
            for (int j = 0; j < 4; ++j) y[4 * k + j] = (ncc[k] >> (8 * j)) & 0xFF;
        auto s9 = [](uint32_t v) { return (v & 256) ? static_cast<int>(v) - 512 : static_cast<int>(v); };
        for (int k = 0; k < 4; ++k) {
            const uint32_t a = ncc[4 + k], b = ncc[8 + k];
            ti[k][0] = s9((a >> 18) & 0x1FF); ti[k][1] = s9((a >> 9) & 0x1FF); ti[k][2] = s9(a & 0x1FF);
            tq[k][0] = s9((b >> 18) & 0x1FF); tq[k][1] = s9((b >> 9) & 0x1FF); tq[k][2] = s9(b & 0x1FF);
        }
        for (int v = 0; v < 256; ++v)
            for (int c = 0; c < 3; ++c) lut[v][c] = clamp(y[v >> 4] + ti[(v >> 2) & 3][c] + tq[v & 3][c]);
    }
    auto put = [&out](unsigned r, unsigned g, unsigned b, unsigned a) {
        out.push_back(static_cast<uint8_t>(r)); out.push_back(static_cast<uint8_t>(g));
        out.push_back(static_cast<uint8_t>(b)); out.push_back(static_cast<uint8_t>(a));
    };
    if (fmt < 8) {
        for (size_t k = 0; k < count; ++k) {
            const unsigned v = raw[k];
            switch (fmt) {
                case 0: put(((v >> 5) * 255) / 7, (((v >> 2) & 7) * 255) / 7, ((v & 3) * 255) / 3, 255); break;
                case 1: put(lut[v][0], lut[v][1], lut[v][2], 255); break;
                case 2: put(v, v, v, v); break;                      // Voodoo A8: RGB = alpha
                case 3: put(v, v, v, 255); break;
                case 4: { const unsigned i = (v & 15) * 17; put(i, i, i, (v >> 4) * 17); break; }
                default: break;
            }
        }
    } else {
        for (size_t k = 0; k + 1 < count * 2; k += 2) {
            const unsigned v = raw[k] | (raw[k + 1] << 8);
            switch (fmt) {
                case 8: { const unsigned c = v & 0xFF; put(((c >> 5) * 255) / 7, (((c >> 2) & 7) * 255) / 7, ((c & 3) * 255) / 3, v >> 8); break; }
                case 9: put(lut[v & 0xFF][0], lut[v & 0xFF][1], lut[v & 0xFF][2], v >> 8); break;
                case 10: put(((v >> 11) * 255) / 31, (((v >> 5) & 63) * 255) / 63, ((v & 31) * 255) / 31, 255); break;
                case 11: put((((v >> 10) & 31) * 255) / 31, (((v >> 5) & 31) * 255) / 31, ((v & 31) * 255) / 31, (v & 0x8000) ? 255 : 0); break;
                case 12: put(((v >> 8) & 15) * 17, ((v >> 4) & 15) * 17, (v & 15) * 17, (v >> 12) * 17); break;
                case 13: { const unsigned i = v & 0xFF; put(i, i, i, v >> 8); break; }
                default: break;
            }
        }
    }
    return true;
}

std::string TextureSource::model_dir(const GuestRam& s, uint32_t model) const {
    const uint32_t a = G_MODEL_NAMES + model * 0x30;
    std::string out;
    if (!s.ok(a, 0x30)) return out;
    for (unsigned i = 0; i < 48; ++i) {
        const char c = static_cast<char>(s.u8(a + i));
        if (!c) break;
        out.push_back(c);
    }
    size_t b = 0, e = out.size();
    while (b < e && out[b] == '/') ++b;
    while (e > b && out[e - 1] == '/') --e;
    return "/" + out.substr(b, e - b);
}

// The optional disk name directory contains sparse 36-byte entries: name[30],
// texture index, width and height. Most shared texture packs name only a subset.
std::vector<std::string> TextureSource::texture_names(const GuestRam& s, uint32_t model) const {
    if (!files_) return {};
    const std::string path = model_dir(s, model) + "/objects.rom";
    // One disk read per file for the whole run. The names never change, and a dozen renderer caches (finish, glass,
    // beacon, fluids, effects, sound...) each ask per model after every cache flush: read from the disk image each
    // time, that was 1.6 s of the 1.9 s the first frame of a level took (measured 2026-12-09, Courtyard, 2 players).
    static std::mutex cache_lock;
    static std::unordered_map<std::string, std::vector<std::string>> cache;
    {
        std::lock_guard<std::mutex> hold(cache_lock);
        if (const auto it = cache.find(path); it != cache.end()) return it->second;
    }
    std::vector<std::string> read = read_texture_names(path);
    if (read.empty()) return read;       // missing or not readable yet: not kept, the next call asks again
    std::lock_guard<std::mutex> hold(cache_lock);
    return cache.try_emplace(path, std::move(read)).first->second;
}

std::vector<std::string> TextureSource::read_texture_names(const std::string& path) const {
    const int64_t size = files_->file_size(path);
    uint32_t header[3]{};
    if (size < 104 || files_->pread(path, 92, header, sizeof header) != sizeof header) return {};
    const int64_t bytes = size - header[0];
    if (bytes <= 0 || bytes % 36 || bytes > 36 * 65536 || header[2] > 65536) return {};
    std::vector<uint8_t> records(static_cast<size_t>(bytes));
    if (files_->pread(path, header[0], records.data(), records.size()) != records.size()) return {};
    std::vector<std::string> names(header[2]);
    for (size_t i = 0; i < records.size(); i += 36) {
        const unsigned index = records[i+30] | (unsigned(records[i+31]) << 8);
        const char* name = reinterpret_cast<const char*>(records.data()+i);
        if (index < names.size()) names[index].assign(name, std::find(name,name+30,'\0'));
    }
    return names;
}

void TextureSource::index_model(const GuestRam& s, uint32_t model) {
    if (!files_ || model >= kMaxModels || (model < tried_.size() && tried_[model])) return;
    const uint32_t base = s.u32(G_MODEL_BASE + 4 * model);
    if (!s.ok(base, 0x68)) return;
    if (tried_.empty()) { tried_.assign(kMaxModels, 0); originals_.resize(kMaxModels); }
    const uint32_t count = s.u32(base + 0x64);
    const uint64_t start = 0x68 + uint64_t(s.u32(base + 0x60)) * 0x8c;
    tried_[model] = 1;                                  // an empty list marks the model as tried: bad count / unreadable file
    if (count > 65536) return;
    std::vector<uint8_t> records(count * 0x50);
    if (!records.empty() && files_->pread(model_dir(s, model) + "/objects.rom", start,
            records.data(), records.size()) != records.size()) return;
    auto& originals = originals_[model];
    originals.reserve(count);
    for (uint32_t i = 0; i < count; ++i) {
        const uint8_t* p = records.data() + i * 0x50;
        Original entry{};
        std::memcpy(&entry.offset, p + 8, 4);
        std::memcpy(&entry.skip, p + 0x18, 2);
        originals.push_back(entry);
        // MBUploadTextures clears this word in RAM. Only zero on disk owns an upload.
        if (!entry.skip) frames_.emplace(entry.offset, (model << 16) | i);
    }
}

uint32_t TextureSource::frame_id(const GuestRam& s, uint32_t tid) {
    const uint32_t model = tid >> 16, index = tid & 0xffff;
    const int count = std::clamp(s.i32(G_MODEL_COUNT), 0, 0x700);
    if (model >= static_cast<unsigned>(count)) return tid;
    index_model(s, model);
    if (model >= tried_.size() || !tried_[model] || index >= originals_[model].size()) return tid;
    const uint32_t rec = s.u32(G_MODEL_TEX + 4 * model) + index * 0x50;
    if (!s.ok(rec, 0x50)) return tid;
    const uint32_t offset = s.u32(rec + 8);
    const Original original = originals_[model][index];
    if (!original.skip && original.offset == offset) return tid;

    for (int m = 0; m < count; ++m) if (!tried_[static_cast<size_t>(m)]) index_model(s, static_cast<uint32_t>(m));
    const auto range = frames_.equal_range(offset);
    for (auto it = range.first; it != range.second; ++it) {
        const uint32_t id = it->second;
        const uint32_t src = s.u32(G_MODEL_TEX + 4 * (id >> 16)) + (id & 0xffff) * 0x50;
        // RecordSet preserves target flags and UV slot. Compare upload identity,
        // including the TMU, image layout and the YIQ palette.
        if (s.ok(src, 0x50) && s.u32(src + 0x1c) == s.u32(rec + 0x1c) &&
            !std::memcmp(s.ptr(src), s.ptr(rec), 3) &&
            !std::memcmp(s.ptr(src + 4), s.ptr(rec + 4), 8) &&
            !std::memcmp(s.ptr(src + 0x20), s.ptr(rec + 0x20), 48)) return id;
    }
    return tid;
}

bool TextureSource::describe(const GuestRam& s, uint32_t tid, TextureDesc& d) const {
    const uint32_t m = tid >> 16, i = tid & 0xFFFF;
    const int32_t nm = s.i32(G_MODEL_COUNT);
    if (static_cast<int32_t>(m) >= std::max(nm, 1) || m >= 0x700) return false;
    const uint32_t base = s.u32(G_MODEL_BASE + 4 * m);
    if (!s.ok(base, 0x68) || static_cast<int32_t>(i) >= s.i32(base + 0x64)) return false;
    const uint32_t rec = s.u32(G_MODEL_TEX + 4 * m) + i * 0x50;
    if (!s.ok(rec, 0x50)) return false;
    d.id = tid; d.record = rec;
    d.lod_large = s.u8(rec); d.lod_small = s.u8(rec + 1); d.format = s.u8(rec + 2); d.flags = s.u8(rec + 3);
    d.width = s.u16(rec + 4); d.height = s.u16(rec + 6);
    d.file_offset = s.u32(rec + 8); d.tex_base_addr = s.u32(rec + 0xC);
    d.texture_mode = s.u32(rec + 0x10); d.tlod = s.u32(rec + 0x14);
    d.tmem_address = s.u32(rec + 0x1C) & ~1u; d.tmu = static_cast<uint8_t>(s.u32(rec + 0x1C) & 1);
    d.uv_slot = s.u16(rec + 0x1A);
    for (int k = 0; k < 12; ++k) d.ncc[k] = s.u32(rec + 0x20 + 4 * k);
    return true;
}

void TextureSource::describe_lightmap(LightMapDesc& lm) {
    const unsigned lod = (lm.tlod & 0x3F) >> 2;
    unsigned w = 256u >> lod, h = w;
    const unsigned shift = (lm.tlod >> 21) & 3;
    if (lm.tlod & 0x100000) h >>= shift; else w >>= shift;
    lm.width = static_cast<uint16_t>(w); lm.height = static_cast<uint16_t>(h);
    lm.format = static_cast<uint8_t>((lm.texture_mode >> 8) & 15);
}

bool TextureSource::lightmap_file_offset(const GuestRam& s, const LightMapDesc& lm, uint32_t& offset) {
    if (!files_) return false;
    const std::string path = model_dir(s, lm.model) + "/objects.rom";
    const int64_t size = files_->file_size(path);
    const uint32_t base = s.u32(G_MODEL_BASE + 4 * lm.model);
    if (size < 0 || lm.offset_word_address < base) return false;
    const uint64_t o = lm.offset_word_address - base;
    if (o + 12 > static_cast<uint64_t>(size)) return false;
    uint32_t words[2];
    if (files_->pread(path, o, words, 8) != 8) return false;
    // the mode word is not rewritten at load: use it to check RAM and disk line up
    if (words[1] != lm.texture_mode) return false;
    offset = words[0];
    return true;
}

uint32_t TextureSource::alias(const GuestRam& s, const TextureDesc& d) {
    if (!files_) return kNoTexture;
    if (!alias_built_) {
        alias_built_ = true;
        const int32_t nm = std::min(s.i32(G_MODEL_COUNT), 0x700);
        for (int32_t m = 0; m < nm; ++m) {
            const uint32_t base = s.u32(G_MODEL_BASE + 4 * m);
            if (!s.ok(base, 0x68)) continue;
            const int64_t size = files_->file_size(model_dir(s, m) + "/textures.rom");
            if (size < 0) continue;
            const int32_t n = std::min(s.i32(base + 0x64), 4096);
            for (int32_t i = 0; i < n; ++i) {
                TextureDesc r;
                if (!describe(s, (static_cast<uint32_t>(m) << 16) | i, r)) continue;
                const uint64_t bpp = r.format >= 8 ? 2 : 1;
                if (r.file_offset + static_cast<uint64_t>(r.width) * r.height * bpp <= static_cast<uint64_t>(size))
                    alias_index_.emplace(std::make_tuple(r.tmem_address, r.tmu, r.format, r.width, r.height), r.id);
            }
        }
    }
    const auto it = alias_index_.find(std::make_tuple(d.tmem_address, d.tmu, d.format, d.width, d.height));
    return it == alias_index_.end() ? kNoTexture : it->second;
}

bool TextureSource::load(const GuestRam& s, uint32_t tid, Image& out) {
    TextureKey key;
    return resolve(s, tid, key) && read(key, out);
}

bool TextureSource::read(const TextureKey& key, Image& out) {
    if (!files_) return false;
    const uint64_t bpp = key.format >= 8 ? 2 : 1, bytes = static_cast<uint64_t>(key.width) * key.height * bpp;
    std::vector<uint8_t> raw(bytes);
    if (files_->pread(key.path, key.file_offset, raw.data(), raw.size()) != raw.size()) return false;
    out.width = key.width; out.height = key.height;
    return decode_texels(raw.data(), static_cast<size_t>(key.width) * key.height, key.format, key.ncc, out.rgba);
}

bool TextureSource::resolve(const GuestRam& s, uint32_t tid, TextureKey& key) {
    tid = frame_id(s, tid);
    TextureDesc d;
    if (!files_ || !describe(s, tid, d)) return false;
    for (int hop = 0; hop < 2; ++hop) {
        const std::string dir = model_dir(s, d.id >> 16);
        if (hop == 0)
            key.character_model = dir.compare(0, 9, "/players/") == 0 ? dir.substr(1) : std::string{};
        const std::string path = dir + "/textures.rom";
        const int64_t size = files_->file_size(path);
        if (size < 0) return false;
        const unsigned fmt = d.format;
        if (fmt >= 15 || fmt == 5 || fmt == 6 || fmt == 7 || fmt == 14) return false;
        const uint64_t bpp = fmt >= 8 ? 2 : 1, bytes = static_cast<uint64_t>(d.width) * d.height * bpp;
        if (!(d.width > 0 && d.width <= 256 && d.height > 0 && d.height <= 256) || d.file_offset + bytes > static_cast<uint64_t>(size)) {
            // A record can be a copy of a record of another model (shared effect textures):
            // same texture-memory address, offset valid only in the file of the other model.
            const uint32_t a = hop == 0 ? alias(s, d) : kNoTexture;
            if (a == kNoTexture || !describe(s, a, d)) return false;
            continue;
        }
        key.path = path; key.file_offset = d.file_offset; key.width = d.width; key.height = d.height; key.format = static_cast<uint8_t>(fmt);
        const bool yiq = fmt == 1 || fmt == 9;      // the only formats decode_texels reads the NCC words for
        for (int k = 0; k < 12; ++k) key.ncc[k] = yiq ? d.ncc[k] : 0;
        return true;
    }
    return false;
}

bool TextureSource::load_lightmap(const GuestRam& s, const LightMapDesc& lm, Image& out) {
    uint32_t off = 0;
    if (!files_ || !lightmap_file_offset(s, lm, off)) return false;
    return read_lightmap(model_dir(s, lm.model), lm, off, out);
}

bool TextureSource::read_lightmap(const std::string& model_path, const LightMapDesc& lm, uint32_t off, Image& out) {
    if (!files_) return false;
    const unsigned fmt = lm.format;
    if (fmt >= 15 || fmt == 1 || fmt == 5 || fmt == 6 || fmt == 7 || fmt == 9 || fmt == 14) return false;
    const std::string path = model_path + "/textures.rom";
    const int64_t size = files_->file_size(path);
    const uint64_t bpp = fmt >= 8 ? 2 : 1, bytes = static_cast<uint64_t>(lm.width) * lm.height * bpp;
    if (size < 0 || !(lm.width > 0 && lm.width <= 256 && lm.height > 0 && lm.height <= 256) || off + bytes > static_cast<uint64_t>(size)) return false;
    std::vector<uint8_t> raw(bytes);
    if (files_->pread(path, off, raw.data(), raw.size()) != raw.size()) return false;
    out.width = lm.width; out.height = lm.height;
    return decode_texels(raw.data(), static_cast<size_t>(lm.width) * lm.height, fmt, nullptr, out.rgba);
}

} // namespace gdl::scene
