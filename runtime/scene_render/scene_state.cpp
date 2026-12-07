#include "scene_state.h"

#include <algorithm>

namespace gdl::scene_render {

using gdl::scene::kPathC;

uint32_t gr_color_combine(uint32_t fbz, unsigned func, unsigned factor, unsigned local, unsigned other, bool invert) {
    // grColorCombine 0x800FF360 (bit arithmetic of the game code)
    uint32_t v = (fbz & 0xF7FE00ECu) | 0x4000000u;
    if (!(factor & 8)) v |= 0x2000;
    v |= (factor & 7) << 10 | local << 4 | other;
    if (invert) v |= 0x10000;
    switch (func) {
        case 0: v |= 0x100; break;
        case 1: v |= 0x4100; break;
        case 2: v |= 0x8100; break;
        case 4: v |= 0x4000; break;
        case 5: v |= 0x8000; break;
        case 6: v |= 0x200; break;
        case 7: v |= 0x4200; break;
        case 8: v |= 0x8200; break;
        case 9: v |= 0x4300; break;
        case 0x10: v |= 0x8300; break;
        default: break;
    }
    return v;
}

uint32_t gr_alpha_combine(uint32_t fbz, unsigned func, unsigned factor, unsigned local, unsigned other, bool invert) {
    // grAlphaCombine 0x800FE798
    uint32_t v = fbz & 0xF401FF93u;
    if (!(factor & 8)) v |= 0x400000;
    v |= (factor & 7) << 19 | local << 5 | other << 2;
    if (invert) v |= 0x2000000;
    switch (func) {
        case 0: v |= 0x20000; break;
        case 1: case 2: v |= 0x1020000; break;
        case 4: case 5: v |= 0x1000000; break;
        case 6: v |= 0x40000; break;
        case 7: case 8: v |= 0x1040000; break;
        case 9: case 0x10: v |= 0x1060000; break;
        default: break;
    }
    return v;
}

void argb_to_rgba(uint32_t v, float out[4]) {
    out[0] = ((v >> 16) & 255) / 255.0f;
    out[1] = ((v >> 8) & 255) / 255.0f;
    out[2] = (v & 255) / 255.0f;
    out[3] = ((v >> 24) & 255) / 255.0f;
}

namespace {
uint32_t grey(float f) {
    int v = static_cast<int>(f);
    v = v < 1 ? 0 : v > 255 ? 255 : v;
    return static_cast<uint32_t>(v) * 0x010101u;
}
struct Comb { unsigned func, factor, local, other; };
} // namespace

DrawState object_state(const gdl::scene::SceneObject& o, const gdl::scene::Mesh& g, float z, const float sg[8]) {
    DrawState st;
    const uint32_t f = o.flags;
    const float pre_scale = sg[2], flat = sg[4], chrome_scale = sg[5], chrome_off = sg[6], env = sg[7];
    uint32_t alpha = (0xFFu - (static_cast<uint32_t>(o.transparency) & 0xFFFFu)) & 0xFFu;
    const uint32_t lodflags = o.lod_flags;
    uint32_t constant = 0xFFFFFFFFu;
    if (g.path == kPathC) {
        if (!(f & 0x8000)) {
            uint32_t col;
            if (!(f & 0x100)) {
                col = 0xFFFFFF;
                st.fbz = gr_alpha_combine(0, 3, 4, 0, 2);
                st.fbz = gr_color_combine(st.fbz, 3, 3, 1, 1);
            } else {
                col = o.colour & 0xFFFFFF;
                st.fbz = gr_alpha_combine(0, 3, 4, 0, 2);
                st.fbz = gr_color_combine(st.fbz, 3, 5, 1, 2);
            }
            if (f & 0x100000) alpha = static_cast<uint32_t>(std::min(255.0f, std::max(0.0f, (z - 8.0f) * 16.0f)));
            else if (f & 0x400) alpha = static_cast<uint32_t>(std::min(255.0f, std::max(32.0f, z * 16.0f)));
            constant = col | alpha << 24;
        } else {
            st.fbz = gr_alpha_combine(0, 1, 0, 1, 2);
            st.fbz = gr_color_combine(st.fbz, 1, 0, 1, 2);
            constant = 0xFFFFFFFFu;
        }
        argb_to_rgba(constant, st.c0);
        argb_to_rgba(constant, st.c1);
        if (f & 0x800000) { st.blend_src = 4; st.blend_dst = 1; st.fog = false; }
        if (f & 0x40000000) { st.blend_src = 2; st.blend_dst = 0; st.fog = false; }
        if (f & 0x20000000) st.atest_ref = 0x80;
    } else {
        int mt = g.mesh_type;
        if (o.tex_sel == -3) {
            if (mt == 10) mt = 14;
            else if (mt == 2 || mt == 3) mt = 15;
        }
        const uint32_t u5 = lodflags >> 7;
        const uint32_t u10 = (f & 0x70B195C0u) | (lodflags & 1) | (u5 & 0x2E);
        bool has_c0 = false;
        uint32_t c0v = 0;
        Comb ac, cc;
        if (u10 & 0x9120) {
            if (f & 0x8000) { constant = 0xFFFFFFFFu; ac = {1, 0, 1, 2}; cc = {1, 0, 1, 2}; }
            else if (u5 & 0x20) { constant = 0xFF00FFFFu; ac = {1, 0, 1, 2}; cc = {1, 0, 1, 2}; }
            else if (!(f & 0x100)) { constant = grey(flat + o.bright) | alpha << 24; ac = {3, 4, 1, 2}; cc = {3, 1, 1, 1}; }
            else { constant = (o.colour & 0xFFFFFF) | alpha << 24; ac = {3, 4, 0, 2}; cc = {3, 5, 1, 2}; }
        } else {
            if (f & 0x100400) {
                float fa;
                if (f & 0x400) { fa = z * 16.0f; if (fa < 0) fa = 32.0f; }
                else fa = std::max(0.0f, (z - 5.0f) * 16.0f);
                alpha = static_cast<uint32_t>(std::min(255.0f, fa));
            }
            if (mt == 3) { ac = {3, 8, 0, 2}; cc = {2, 0, 1, 2}; constant = alpha << 24; }
            else if (mt == 7) {
                ac = {3, 4, 1, 2}; cc = {4, 5, 1, 2};
                constant = grey(chrome_scale) | alpha << 24;      // colour 1 (0x80244EB4)
                c0v = grey(chrome_off + o.bright);                // colour 0 (0x80244EB8 + brightness)
                has_c0 = true;
            } else if (mt == 9 || mt == 0xC) { ac = {3, 4, 1, 2}; cc = {3, 1, 1, 1}; constant = grey(pre_scale + o.bright) | alpha << 24; }
            else if (mt == 0xE || mt == 0xF) { ac = {3, 4, 1, 2}; cc = {3, 1, 1, 1}; constant = grey(env) | alpha << 24; }
            else { ac = {3, 4, 0, 2}; cc = {3, 3, 1, 1}; constant = alpha << 24; }   // 2, 5, 0xB and the default case
        }
        st.fbz = gr_alpha_combine(0, ac.func, ac.factor, ac.local, ac.other);
        st.fbz = gr_color_combine(st.fbz, cc.func, cc.factor, cc.local, cc.other);
        argb_to_rgba(constant, st.c0);
        argb_to_rgba(constant, st.c1);
        if (has_c0) argb_to_rgba(c0v, st.c0);                     // MBWriteColor01 0x800B4004: colour 0 only
        if (f & 0x800000) { st.blend_src = 1; st.blend_dst = 4; st.fog = false; }
        if (f & 0x40000000) { st.blend_src = 2; st.blend_dst = 0; st.fog = false; }
        if (f & 0x20000000) { st.atest_ref = 0x80; st.blend_src = 4; st.blend_dst = 0; }
    }
    if (f & 0x40) st.depth_test = false;
    if ((f & 0x80) || ((f & 0x10000) && (lodflags & 1))) st.zwrite = false;
    return st;
}

DrawState blit_state(uint16_t flags, uint32_t colour, uint8_t alpha) {
    DrawState st;
    st.fbz = (flags & 0x20) ? gr_alpha_combine(0, 0, 8, 1, 2) : gr_alpha_combine(0, 3, 1, 1, 1);
    st.fbz = gr_color_combine(st.fbz, 3, 1, 1, 1);    // guColorCombineFunction(5): texture x constant colour
    const uint32_t c = (colour & 0xFFFFFF) | ((0xFFu - alpha) & 0xFFu) << 24;
    argb_to_rgba(c, st.c0);
    argb_to_rgba(c, st.c1);
    st.fog = false;
    return st;
}

DrawState poly_state(uint32_t colour, uint8_t alpha) {
    DrawState st;
    st.fbz = gr_alpha_combine(0, 3, 1, 1, 1);
    st.fbz = gr_color_combine(st.fbz, 3, 1, 1, 1);
    const uint32_t c = (colour & 0xFFFFFF) | ((0xFFu - alpha) & 0xFFu) << 24;
    argb_to_rgba(c, st.c0);
    argb_to_rgba(c, st.c1);
    return st;
}

DrawState particle_state(uint16_t f2, uint32_t nflags) {
    DrawState st;
    st.fbz = gr_alpha_combine(0, 3, (f2 & 0x20) ? 8 : 4, 1, 0);
    st.fbz = gr_color_combine(st.fbz, 3, (f2 & 0x10) ? 8 : 5, 1, 0);
    if (nflags & 0x40000000) { st.blend_src = 2; st.blend_dst = 0; st.fog = false; st.zwrite = false; }
    else if (nflags & 0x800000) { st.blend_src = 4; st.blend_dst = 1; st.fog = false; st.zwrite = false; }
    if (nflags & 0x80) st.zwrite = false;
    if (nflags & 0x40) st.depth_test = false;
    return st;
}

unsigned shade_mode(const gdl::scene::Mesh& g) {
    const bool has_n = !g.vflags.empty() && (g.vflags[0] & gdl::scene::kVertexHasNormal);
    if (g.path == kPathC) return has_n ? 1 : 2;
    const int mt = g.mesh_type;
    if ((mt == 2 || mt == 3) && has_n) return 3;
    if (mt == 5 || mt == 0xB || mt == 0xC) return 4;
    return 0;
}

} // namespace gdl::scene_render
