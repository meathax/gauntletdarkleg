// gdl_scene_test: offline test of scene capture, geometry decoding and interpolation.
//
//   gdl_scene_test [--history SNAP0] SNAP [SNAP2] --out DIR [--disk roms/gauntdl.img] [--t 0,0.25,0.5,0.75,1]
//                  [--bench N] [--no-obj] [--include-culled]
//
// SNAP is a gdl_port final.snap (guest RAM at file offset 824, 8 MiB). Writes
//   DIR/capture.json      capture of SNAP (objects, matrices, geometry counts, particles, blits, ...)
//   DIR/scene.obj         world-space OBJ in the layout of tools/scene_export/export_scene.py
//   DIR/capture_b.json    capture of SNAP2
//   DIR/interp_NNNN.json  interpolated frame for each t (NNNN = t * 1000), same schema
//   DIR/report.json       timings, allocation counts, endpoint and identity checks
// tools/scene_export/compare_capture.py diffs capture.json / scene.obj against the Python
// reference; tools/scene_export/render_capture.py renders any of the JSON frames.

#include "scene_capture.h"
#include "scene_fsys_adapter.h"
#include "scene_geometry.h"
#include "scene_interp.h"

#include <atomic>
#include <chrono>
#include <cinttypes>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <memory>
#include <new>
#include <string>
#include <vector>

using namespace gdl::scene;

// ---- allocation counter (steady-state check) -------------------------------------------------
static std::atomic<uint64_t> g_allocs{0};
void* operator new(std::size_t n) {
    g_allocs.fetch_add(1, std::memory_order_relaxed);
    if (void* p = std::malloc(n ? n : 1)) return p;
    throw std::bad_alloc();
}
void operator delete(void* p) noexcept { std::free(p); }
void operator delete(void* p, std::size_t) noexcept { std::free(p); }

namespace {

constexpr size_t kRamOffset = 824;

std::vector<uint8_t> load_snapshot(const std::string& path) {
    std::ifstream f(path, std::ios::binary);
    if (!f) { std::fprintf(stderr, "cannot open %s\n", path.c_str()); std::exit(1); }
    f.seekg(0, std::ios::end);
    const auto size = static_cast<size_t>(f.tellg());
    if (size < kRamOffset + kGuestRamSize) { std::fprintf(stderr, "%s: too small for a gdl_port snapshot\n", path.c_str()); std::exit(1); }
    std::vector<uint8_t> ram(kGuestRamSize);
    f.seekg(kRamOffset);
    f.read(reinterpret_cast<char*>(ram.data()), kGuestRamSize);
    return ram;
}

uint32_t crc32(const uint8_t* p, size_t n) {
    static uint32_t table[256];
    static bool init = false;
    if (!init) {
        for (uint32_t i = 0; i < 256; ++i) {
            uint32_t c = i;
            for (int k = 0; k < 8; ++k) c = (c & 1) ? 0xEDB88320u ^ (c >> 1) : c >> 1;
            table[i] = c;
        }
        init = true;
    }
    uint32_t c = 0xFFFFFFFFu;
    for (size_t i = 0; i < n; ++i) c = table[(c ^ p[i]) & 0xFF] ^ (c >> 8);
    return c ^ 0xFFFFFFFFu;
}

void jf(FILE* o, const float* v, int n) {
    std::fputc('[', o);
    for (int i = 0; i < n; ++i) {
        if (std::isfinite(v[i])) std::fprintf(o, "%s%.9g", i ? "," : "", v[i]);
        else std::fprintf(o, "%snull", i ? "," : "");
    }
    std::fputc(']', o);
}
void jm(FILE* o, const char* name, const Mat34& m) { std::fprintf(o, "\"%s\":", name); jf(o, m.data(), 12); }

struct JsonOptions {
    const SceneInterpolator* interp = nullptr;   // adds per-object interpolation info
    TextureSource* textures = nullptr;           // adds texture CRCs
    const char* source = "";
    float t = -1;
    const InterpResult* result = nullptr;
};

void write_frame_json(const std::string& path, const SceneFrame& f, const GuestRam& s, GeometryCache& geo, const JsonOptions& jo) {
    FILE* o = std::fopen(path.c_str(), "wb");
    if (!o) { std::fprintf(stderr, "cannot write %s\n", path.c_str()); std::exit(1); }
    const FrameState& st = f.state;
    std::fprintf(o, "{\n\"source\":\"%s\",\"serial\":%" PRIu64 ",\n", jo.source, f.serial);
    if (jo.t >= 0) std::fprintf(o, "\"t\":%.6f,\n", jo.t);
    if (jo.result) {
        const InterpResult& r = *jo.result;
        std::fprintf(o, "\"interp\":{\"cut\":%u,\"matched\":%u,\"swap_matched\":%u,\"only_a\":%u,\"only_b\":%u,\"excluded\":%u,"
                        "\"particles_b\":%u,\"particles_a_only\":%u,\"particles_unborn\":%u,\"camera_step\":%.9g,\"camera_turn_deg\":%.9g,\"max_object_step\":%.9g},\n",
                     r.cut, r.matched, r.swap_matched, r.only_a, r.only_b, r.excluded, r.particles_b, r.particles_a_only, r.particles_unborn,
                     r.camera_step, r.camera_turn_deg, r.max_object_step);
    }
    std::fprintf(o, "\"state\":{\"game_state\":%u,\"game_time\":%.9g,\"dt\":%.9g,\"fields\":%u,\"vbl_count\":%u,\"psys_tick\":%u,"
                    "\"screen\":[%u,%u],\"clear_colour\":%u,\"fog_mode_var\":%u,\"fog_colour\":%u,\"fog_on\":%s,"
                    "\"glide_shadow\":{\"fbzColorPath\":%u,\"fogMode\":%u,\"alphaMode\":%u,\"fbzMode\":%u,\"color0\":%u,\"color1\":%u},\"model_count\":%u,",
                 st.game_state, st.game_time, st.dt, st.fields, st.vbl_count, st.psys_tick, st.screen_w, st.screen_h, st.clear_colour,
                 st.fog_mode_var, st.fog_colour, st.fog_on ? "true" : "false", st.glide_fbz_colour_path, st.glide_fog_mode,
                 st.glide_alpha_mode, st.glide_fbz_mode, st.glide_color0, st.glide_color1, st.model_count);
    std::fprintf(o, "\"fog_table\":[");
    for (int k = 0; k < 64; ++k) std::fprintf(o, "%s%u", k ? "," : "", st.fog_table[k]);
    std::fprintf(o, "],\"shade\":"); jf(o, st.shade, 8);
    std::fprintf(o, ",\"light_vec\":"); jf(o, st.light_vec, 3);
    std::fprintf(o, ",\"light_intensity\":%.9g,\"gamma\":", st.light_intensity); jf(o, st.gamma, 3);
    std::fprintf(o, ",\"billboard_rot\":"); jf(o, st.billboard_rot, 9);
    std::fprintf(o, ",\"texture_mode_presets\":[");
    for (int k = 0; k < 10; ++k) std::fprintf(o, "%s%u", k ? "," : "", st.tex_mode_presets[k]);
    std::fprintf(o, "]},\n");
    const ViewState& v = f.view;
    std::fprintf(o, "\"view\":{\"address\":%u,\"active\":%u,\"xscale\":%.9g,\"yscale\":%.9g,\"xcenter\":%.9g,\"ycenter\":%.9g,\"wscale\":%.9g,"
                    "\"width\":%.9g,\"height\":%.9g,\"hfov\":%.9g,\"vfov\":%.9g,\"tan_h\":%.9g,\"tan_v\":%.9g,\"cos_h\":%.9g,\"cos_v\":%.9g,"
                    "\"clip_xmin\":%.9g,\"clip_xmax\":%.9g,\"clip_ymax\":%.9g,\"clip_ymin\":%.9g,\"near\":%.9g,\"far\":%.9g,",
                 v.address, v.active, v.xscale, v.yscale, v.xcenter, v.ycenter, v.wscale, v.width, v.height, v.hfov, v.vfov, v.tan_h, v.tan_v,
                 v.cos_h, v.cos_v, v.clip_xmin, v.clip_xmax, v.clip_ymax, v.clip_ymin, v.near_z, v.far_z);
    std::fprintf(o, "\"viewport\":"); jf(o, v.vp, 4); std::fputc(',', o);
    jm(o, "cam_matrix", v.cam_matrix); std::fputc(',', o); jm(o, "view_matrix", v.view_matrix);
    std::fprintf(o, "},\n");
    const CameraState& c = f.camera;
    std::fprintf(o, "\"camera\":{\"index\":%u,\"address\":%u,\"active\":%u,\"mode\":%u,\"rotation\":", c.index, c.address, c.active, c.mode);
    jf(o, c.rotation, 9); std::fprintf(o, ",\"position\":"); jf(o, c.position, 3);
    std::fprintf(o, ",\"eye\":"); jf(o, c.eye, 3); std::fprintf(o, ",\"angles\":"); jf(o, c.angles, 3);
    std::fprintf(o, ",\"target\":"); jf(o, c.target, 3); std::fprintf(o, "},\n");
    std::fprintf(o, "\"tree\":{\"nodes\":%u,\"object_nodes\":%u,\"hidden_subtrees\":%u,\"truncated\":%u,\"generation_bumps\":%u},\n",
                 f.stats.nodes, f.stats.object_nodes, f.stats.hidden_subtrees, f.stats.truncated, f.stats.generation_bumps);

    std::vector<uint32_t> tex_ids;
    std::vector<LightMapDesc> lms;
    uint64_t total_tris = 0;
    std::fprintf(o, "\"objects\":[\n");
    for (size_t i = 0; i < f.objects.size(); ++i) {
        const SceneObject& ob = f.objects[i];
        const Mesh* g = geo.get(s, ob);
        std::fprintf(o, "{\"node\":\"0x%08X\",\"generation\":%u,\"parent\":\"0x%08X\",\"object_id\":\"0x%08X\",\"model\":%u,\"object_index\":%u,"
                        "\"objdef\":%u,\"lod\":%u,\"lod_record\":\"0x%08X\",\"lod_flags\":%u,\"flags\":\"0x%08X\",\"vis\":%u,",
                     ob.node, ob.generation, ob.parent, ob.obj_id, ob.obj_id >> 16, ob.obj_id & 0xFFFF, ob.objdef, ob.lod, ob.lodrec,
                     ob.lod_flags, ob.flags, ob.vis);
        if (g) {
            std::fprintf(o, "\"path\":\"%s\",", g->path == kPathC ? "c" : "mesh");
            if (g->path == kPathMesh) std::fprintf(o, "\"mesh_type\":%d,", g->mesh_type); else std::fprintf(o, "\"mesh_type\":null,");
            std::fprintf(o, "\"vertices\":%zu,\"triangles\":%zu,\"strips\":%u,\"complete\":%s,\"notes\":%u,\"lightmaps\":%zu,",
                         g->vertex_count(), g->tris.size(), g->strips, g->complete ? "true" : "false", g->notes, g->lightmaps.size());
            total_tris += g->tris.size();
            if (jo.textures) {
                for (const MeshTri& t : g->tris) {
                    for (uint32_t id : {t.tex, t.tex2})
                        if (id != kNoTexture && std::find(tex_ids.begin(), tex_ids.end(), id) == tex_ids.end()) tex_ids.push_back(id);
                }
                for (const LightMapDesc& lm : g->lightmaps)
                    if (std::find(lms.begin(), lms.end(), lm) == lms.end()) lms.push_back(lm);
            }
        } else {
            std::fprintf(o, "\"path\":null,\"mesh_type\":null,\"vertices\":0,\"triangles\":0,\"strips\":0,\"complete\":false,\"notes\":0,\"lightmaps\":0,");
        }
        std::fprintf(o, "\"transparency\":%d,\"colour\":%u,\"bias\":%d,\"bright\":%d,\"tex_override\":%u,\"tex_sel\":%d,"
                        "\"billboard_mode\":%u,\"billboard_applied\":%u,\"in_alpha_subtree\":%s,\"deferred\":%s,\"depth\":%u,"
                        "\"alpha_list\":%d,\"radius\":%.9g,\"sort_key\":%.9g,\"step\":%.9g,\"uv_anim_slot\":%u,",
                     ob.transparency, ob.colour, ob.bias, ob.bright, ob.tex_override, ob.tex_sel, ob.billboard, ob.billboard_applied,
                     ob.in_alpha_subtree ? "true" : "false", ob.deferred ? "true" : "false", ob.depth, ob.alpha_list, ob.radius,
                     ob.sort_key, ob.step, ob.uv_anim_slot);
        if (jo.interp && i < jo.interp->object_info().size()) {
            const ObjectInterpInfo& inf = jo.interp->object_info()[i];
            std::fprintf(o, "\"interp\":{\"kind\":%u,\"reason\":%u,\"a\":%d,\"b\":%d},", inf.kind, inf.reason, inf.index_a, inf.index_b);
        }
        std::fprintf(o, "\"scale\":"); jf(o, ob.scale, 3); std::fputc(',', o);
        jm(o, "local", ob.local); std::fputc(',', o);
        jm(o, "mv_raw", ob.mv_raw); std::fputc(',', o);
        jm(o, "modelview", ob.model_view); std::fputc(',', o);
        jm(o, "world", ob.world);
        std::fprintf(o, "}%s\n", i + 1 < f.objects.size() ? "," : "");
    }
    std::fprintf(o, "],\n\"triangles_total\":%" PRIu64 ",\n\"draw_order\":[", total_tris);
    for (size_t i = 0; i < f.draw_order.size(); ++i) std::fprintf(o, "%s%u", i ? "," : "", f.draw_order[i]);
    std::fprintf(o, "],\n\"alpha_entries\":[");
    for (size_t i = 0; i < f.alpha_entries.size(); ++i) {
        const AlphaEntry& a = f.alpha_entries[i];
        std::fprintf(o, "%s{\"list\":%u,\"node\":\"0x%08X\",\"key\":%.9g,\"lod\":%u,\"clip\":%u,", i ? "," : "", a.list, a.node, a.key, a.lod, a.clip);
        jm(o, "matrix", a.matrix); std::fputc('}', o);
    }
    std::fprintf(o, "],\n\"other_nodes\":[");
    for (size_t i = 0; i < f.other_nodes.size(); ++i) {
        const OtherNode& n = f.other_nodes[i];
        std::fprintf(o, "%s{\"node\":%u,\"type\":%u,\"flags\":%u,\"payload\":%u,\"translation\":", i ? "," : "", n.node, n.type, n.flags, n.payload);
        jf(o, n.translation, 3); std::fputc('}', o);
    }
    std::fprintf(o, "],\n\"sprites\":[");
    for (size_t i = 0; i < f.sprites.size(); ++i) {
        const SpriteNode& sp = f.sprites[i];
        std::fprintf(o, "%s{\"node\":%u,\"generation\":%u,\"flags\":%u,\"tex\":%u,\"view_pos\":", i ? "," : "", sp.node, sp.generation, sp.flags, sp.blit.tex);
        jf(o, sp.view_pos, 3); std::fprintf(o, ",\"world_pos\":"); jf(o, sp.world_pos, 3); std::fputc('}', o);
    }
    std::fprintf(o, "],\n\"polys\":[");
    for (size_t i = 0; i < f.polys.size(); ++i) {
        const Poly& p = f.polys[i];
        std::fprintf(o, "%s{\"header\":%u,\"node\":%u,\"tex\":%u,\"colour\":%u,\"alpha\":%u,\"count\":%d,\"first_index\":%u,\"vertices\":[",
                     i ? "," : "", p.header, p.node, p.tex, p.colour, p.alpha, p.count, p.first_index);
        for (int k = 0; k < p.count; ++k) {
            const PolyVertex& pv = f.poly_vertices[p.first_vertex + k];
            const float a[5] = {pv.pos[0], pv.pos[1], pv.pos[2], pv.uv[0], pv.uv[1]};
            if (k) std::fputc(',', o);
            jf(o, a, 5);
        }
        std::fprintf(o, "]}");
    }
    std::fprintf(o, "],\n\"particle_systems\":[");
    for (size_t i = 0; i < f.psys.size(); ++i) {
        const ParticleSystem& ps = f.psys[i];
        std::fprintf(o, "%s\n{\"node\":%u,\"psys\":%u,\"node_flags\":%u,\"flags\":%u,\"capacity\":%u,\"state\":%u,\"age_bits\":%u,\"vel_bits\":%u,"
                        "\"phase_split\":%u,\"life_tail\":%u,\"evaluator\":%u,\"eval\":%u,\"texture_record\":%u,\"tick_last\":%u,\"newest_age\":%u,"
                        "\"gravity\":%.9g,\"speed\":%.9g,\"params\":[",
                     i ? "," : "", ps.node, ps.psys, ps.node_flags, ps.flags, ps.capacity, ps.state, ps.age_bits, ps.vel_bits, ps.phase_split,
                     ps.life_tail, ps.evaluator, ps.eval_fn, ps.texture_record, ps.tick_last, ps.newest_age, ps.gravity, ps.speed);
        for (int k = 0; k < 5; ++k) { if (k) std::fputc(',', o); jf(o, ps.params[k], 4); }
        std::fprintf(o, "],\"particles\":[");
        for (uint32_t k = 0; k < ps.particle_count; ++k) {
            const Particle& q = f.particles[ps.first_particle + k];
            std::fprintf(o, "%s{\"slot\":%u,\"entry\":%u,\"age\":%.9g,\"size\":%.9g,\"alpha_raw\":%.9g,\"bgra\":[%u,%u,%u,%u],\"pos\":",
                         k ? "," : "", q.slot, q.entry, q.age, q.size, q.alpha_raw, q.bgra[0], q.bgra[1], q.bgra[2], q.bgra[3]);
            jf(o, q.pos, 3); std::fprintf(o, ",\"vel\":"); jf(o, q.vel, 3); std::fprintf(o, ",\"org\":"); jf(o, q.org, 3);
            std::fputc('}', o);
        }
        std::fprintf(o, "]}");
    }
    std::fprintf(o, "],\n\"movie_frame\":%d,\n\"blits\":[", f.movie_frame);
    for (size_t i = 0; i < f.blits.size(); ++i) {
        const BlitRecord& r = f.blits[i];
        std::fprintf(o, "%s\n{\"address\":%u,\"tex\":%u,\"state\":%u,\"alpha\":%u,\"flags\":%u,\"x\":%d,\"y\":%d,\"w\":%d,\"h\":%d,"
                        "\"z\":%.9g,\"t0\":%.9g,\"t1\":%.9g,\"s0\":%.9g,\"s1\":%.9g,\"colour\":%u,\"cls\":%u,\"late\":%u,\"owner\":%u}",
                     i ? "," : "", r.address, r.tex, r.state, r.alpha, r.flags, r.x, r.y, r.w, r.h, r.z, r.t0, r.t1, r.s0, r.s1, r.colour,
                     r.cls, r.late, r.owner);
    }
    std::fprintf(o, "]");
    if (jo.textures) {
        std::fprintf(o, ",\n\"textures\":[");
        Image img;
        for (size_t i = 0; i < tex_ids.size(); ++i) {
            TextureDesc d;
            const bool have = jo.textures->describe(s, tex_ids[i], d);
            const bool ok = have && jo.textures->load(s, tex_ids[i], img);
            std::fprintf(o, "%s\n{\"id\":%u,\"valid\":%s,\"format\":%u,\"width\":%u,\"height\":%u,\"decoded\":%s,\"crc\":%u}", i ? "," : "",
                         tex_ids[i], have ? "true" : "false", have ? d.format : 0, have ? d.width : 0, have ? d.height : 0,
                         ok ? "true" : "false", ok ? crc32(img.rgba.data(), img.rgba.size()) : 0);
        }
        std::fprintf(o, "],\n\"lightmaps\":[");
        for (size_t i = 0; i < lms.size(); ++i) {
            const bool ok = jo.textures->load_lightmap(s, lms[i], img);
            std::fprintf(o, "%s\n{\"model\":%u,\"offset_word_address\":%u,\"texture_mode\":%u,\"tlod\":%u,\"width\":%u,\"height\":%u,\"format\":%u,\"decoded\":%s,\"crc\":%u}",
                         i ? "," : "", lms[i].model, lms[i].offset_word_address, lms[i].texture_mode, lms[i].tlod, lms[i].width,
                         lms[i].height, lms[i].format, ok ? "true" : "false", ok ? crc32(img.rgba.data(), img.rgba.size()) : 0);
        }
        std::fprintf(o, "]");
    }
    std::fprintf(o, "\n}\n");
    std::fclose(o);
}

// World-space OBJ in the layout of export_obj() in tools/scene_export/export_scene.py.
void write_obj(const std::string& path, const SceneFrame& f, const GuestRam& s, GeometryCache& geo) {
    FILE* o = std::fopen(path.c_str(), "wb");
    if (!o) { std::fprintf(stderr, "cannot write %s\n", path.c_str()); std::exit(1); }
    std::fprintf(o, "# Gauntlet Dark Legacy scene export (world space)\nmtllib scene.mtl\n");
    TextureSource tex(nullptr);
    size_t vbase = 1, tbase = 1, nbase = 1;
    for (const SceneObject& ob : f.objects) {
        const Mesh* g = geo.get(s, ob);
        if (!g || g->tris.empty()) continue;
        const Mat34 world = mat_concat(f.view.cam_matrix, ob.model_view);
        std::fprintf(o, "o node_%08X\n", ob.node);
        const size_t nv = g->vertex_count();
        bool has_n = true;
        for (size_t i = 0; i < nv; ++i) {
            float w[3];
            mat_xform(world, &g->pos[3 * i], w);
            const double c = g->shade[i] >= 0 ? g->shade[i] / 255.0 : 1.0;
            std::fprintf(o, "v %.5f %.5f %.5f %.4f %.4f %.4f\n", w[0], w[1], w[2], c, c, c);
            has_n = has_n && (g->vflags[i] & kVertexHasNormal);
        }
        if (has_n) {
            for (size_t i = 0; i < nv; ++i) {
                float n[3];
                mat_rotate(world, &g->nrm[3 * i], n);
                double l = std::sqrt(static_cast<double>(n[0]) * n[0] + static_cast<double>(n[1]) * n[1] + static_cast<double>(n[2]) * n[2]);
                if (l == 0) l = 1.0;
                std::fprintf(o, "vn %.5f %.5f %.5f\n", n[0] / l, n[1] / l, n[2] / l);
            }
        }
        uint32_t cur = 0xFFFFFFFE;
        size_t ntc = 0;
        double tw = 256, th = 256;
        for (const MeshTri& t : g->tris) {
            if (t.tex != cur) {
                cur = t.tex;
                if (cur == kNoTexture) std::fprintf(o, "usemtl tex_none\n");
                else std::fprintf(o, "usemtl tex_%u_%u\n", cur >> 16, cur & 0xFFFF);
                TextureDesc d;
                if (cur != kNoTexture && tex.describe(s, cur, d)) { tw = d.width; th = d.height; }
                else { tw = 256; th = 256; }
            }
            const double big = std::max(tw, th);
            char face[160];
            int fl = std::snprintf(face, sizeof face, "f");
            for (uint32_t k : {t.i0, t.i1, t.i2}) {
                const double u = g->uv[2 * k] * big / (256.0 * tw), vv = g->uv[2 * k + 1] * big / (256.0 * th);
                std::fprintf(o, "vt %.6f %.6f\n", u, 1.0 - vv);
                ++ntc;
                const size_t ti = tbase + ntc - 1;
                if (has_n) fl += std::snprintf(face + fl, sizeof face - fl, " %zu/%zu/%zu", vbase + k, ti, nbase + k);
                else fl += std::snprintf(face + fl, sizeof face - fl, " %zu/%zu", vbase + k, ti);
            }
            std::fprintf(o, "%s\n", face);
        }
        vbase += nv;
        tbase += ntc;
        if (has_n) nbase += nv;
    }
    std::fclose(o);
}

double now_us() {
    return std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

float max_abs_diff(const Mat34& a, const Mat34& b) {
    float d = 0;
    for (int k = 0; k < 12; ++k) d = std::max(d, std::fabs(a[k] - b[k]));
    return d;
}

} // namespace

int main(int argc, char** argv) {
    std::vector<std::string> snaps;
    std::string out_dir, disk_path, history;   // history: frame captured before SNAP (gives SNAP its per-object steps)
    std::vector<float> ts;
    int bench = 0;
    bool no_obj = false, include_culled = false;
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        auto next = [&]() -> std::string { if (i + 1 >= argc) { std::fprintf(stderr, "%s needs a value\n", a.c_str()); std::exit(1); } return argv[++i]; };
        if (a == "--out") out_dir = next();
        else if (a == "--disk") disk_path = next();
        else if (a == "--history") history = next();
        else if (a == "--bench") bench = std::atoi(next().c_str());
        else if (a == "--no-obj") no_obj = true;
        else if (a == "--include-culled") include_culled = true;
        else if (a == "--t") {
            const std::string v = next();
            size_t p = 0;
            while (p < v.size()) {
                size_t e = v.find(',', p);
                if (e == std::string::npos) e = v.size();
                ts.push_back(std::strtof(v.substr(p, e - p).c_str(), nullptr));
                p = e + 1;
            }
        } else if (!a.empty() && a[0] == '-') { std::fprintf(stderr, "unknown option %s\n", a.c_str()); return 1; }
        else snaps.push_back(a);
    }
    if (snaps.empty() || snaps.size() > 2 || out_dir.empty()) {
        std::fprintf(stderr, "usage: gdl_scene_test [--history SNAP0] SNAP [SNAP2] --out DIR [--disk IMG] [--t LIST] [--bench N] [--no-obj] [--include-culled]\n");
        return 1;
    }
    std::filesystem::create_directories(out_dir);
    const std::vector<uint8_t> ram_a = load_snapshot(snaps[0]);
    std::vector<uint8_t> ram_b;
    if (snaps.size() == 2) ram_b = load_snapshot(snaps[1]);
    const GuestRam sa(ram_a.data());

    std::unique_ptr<gdl::FsysDisk> disk;
    std::unique_ptr<FsysFileSource> files;
    std::unique_ptr<TextureSource> textures;
    if (!disk_path.empty()) {
        try {
            disk = std::make_unique<gdl::FsysDisk>(disk_path);
            files = std::make_unique<FsysFileSource>(*disk);
            textures = std::make_unique<TextureSource>(files.get());
        } catch (const std::exception& e) {
            std::fprintf(stderr, "disk image: %s\n", e.what());
            return 1;
        }
    }

    SceneCapture cap;
    SceneFrame fa, fb, fi;
    fa.reserve_default(); fb.reserve_default(); fi.reserve_default();
    GeometryCache geo;

    if (!history.empty()) { const std::vector<uint8_t> h = load_snapshot(history); cap.capture(h.data(), fa, include_culled); }
    cap.capture(ram_a.data(), fa, include_culled);
    JsonOptions jo;
    jo.source = "capture";
    jo.textures = textures.get();
    const double t0 = now_us();
    size_t tris = 0, verts = 0, meshes = 0, failed = 0;
    for (const SceneObject& ob : fa.objects) {
        const Mesh* g = geo.get(sa, ob);
        if (g) { tris += g->tris.size(); verts += g->vertex_count(); ++meshes; if (!g->complete) ++failed; }
        else ++failed;
    }
    const double geo_cold_us = now_us() - t0;
    const double t1 = now_us();
    for (const SceneObject& ob : fa.objects) (void)geo.get(sa, ob);
    const double geo_warm_us = now_us() - t1;
    write_frame_json(out_dir + "/capture.json", fa, sa, geo, jo);
    if (!no_obj) write_obj(out_dir + "/scene.obj", fa, sa, geo);
    std::printf("capture A: nodes %u, objects %zu (deferred %zu), other nodes %zu, particle systems %zu (%zu particles), polys %zu, blits %zu\n",
                fa.stats.nodes, fa.objects.size(),
                static_cast<size_t>(std::count_if(fa.objects.begin(), fa.objects.end(), [](const SceneObject& x) { return x.deferred != 0; })),
                fa.other_nodes.size(), fa.psys.size(), fa.particles.size(), fa.polys.size(), fa.blits.size());
    std::printf("geometry: %zu meshes, %zu vertices, %zu triangles, %zu not decoded/incomplete; cold %.1f us, cached %.1f us\n",
                meshes, verts, tris, failed, geo_cold_us, geo_warm_us);

    FILE* rep = std::fopen((out_dir + "/report.json").c_str(), "wb");
    if (!rep) { std::fprintf(stderr, "cannot write %s/report.json\n", out_dir.c_str()); return 1; }
    std::fprintf(rep, "{\n\"objects\":%zu,\"triangles\":%zu,\"vertices\":%zu,\"geometry_cold_us\":%.2f,\"geometry_cached_us\":%.2f", fa.objects.size(), tris, verts, geo_cold_us, geo_warm_us);

    // identity test: the same RAM captured twice and interpolated at 0.5 must reproduce the frame
    {
        SceneCapture c2;
        SceneFrame x, y, z;
        c2.capture(ram_a.data(), x, include_culled);
        c2.capture(ram_a.data(), y, include_culled);
        SceneInterpolator it;
        const InterpResult r = it.interpolate(x, y, 0.5f, z);
        float dmv = 0, dw = 0, scale = 0;
        for (size_t i = 0; i < z.objects.size() && i < y.objects.size(); ++i) {
            dmv = std::max(dmv, max_abs_diff(z.objects[i].model_view, y.objects[i].model_view));
            dw = std::max(dw, max_abs_diff(z.objects[i].world, y.objects[i].world));
            for (int k = 9; k < 12; ++k) scale = std::max(scale, std::fabs(y.objects[i].model_view[k]));
        }
        const float dview = max_abs_diff(z.view.view_matrix, y.view.view_matrix);
        const float dinv = max_abs_diff(mat_rigid_inverse(x.view.cam_matrix), x.view.view_matrix);
        float dpart = 0;
        for (size_t i = 0; i < z.particles.size() && i < y.particles.size(); ++i)
            for (int k = 0; k < 3; ++k) dpart = std::max(dpart, std::fabs(z.particles[i].pos[k] - y.particles[i].pos[k]));
        std::printf("identity (same frame twice, t=0.5): cut %u, matched %u of %zu, max |modelview diff| %.3g (largest translation %.4g), "
                    "max |world diff| %.3g, view matrix diff %.3g, rigid-inverse(cam) vs stored view %.3g, particles %zu of %zu diff %.3g\n",
                    r.cut, r.matched, y.objects.size(), dmv, scale, dw, dview, dinv, z.particles.size(), y.particles.size(), dpart);
        std::fprintf(rep, ",\n\"identity\":{\"cut\":%u,\"matched\":%u,\"objects\":%zu,\"max_modelview_diff\":%.9g,\"largest_translation\":%.9g,"
                          "\"max_world_diff\":%.9g,\"view_matrix_diff\":%.9g,\"rigid_inverse_vs_stored_view\":%.9g,\"particles\":%zu,\"particle_pos_diff\":%.9g}",
                     r.cut, r.matched, y.objects.size(), dmv, scale, dw, dview, dinv, z.particles.size(), dpart);
    }

    if (!ram_b.empty()) {
        const GuestRam sb(ram_b.data());
        cap.capture(ram_b.data(), fb, include_culled);
        write_frame_json(out_dir + "/capture_b.json", fb, sb, geo, jo);
        SceneInterpolator interp;
        if (ts.empty()) ts = {0.0f, 0.25f, 0.5f, 0.75f, 1.0f};
        std::fprintf(rep, ",\n\"interp\":[");
        bool first = true;
        for (float t : ts) {
            const InterpResult r = interp.interpolate(fa, fb, t, fi);
            JsonOptions ji;
            ji.source = "interp"; ji.interp = &interp; ji.t = t; ji.result = &r;
            char name[64];
            std::snprintf(name, sizeof name, "/interp_%04d.json", static_cast<int>(std::lround(t * 1000)));
            write_frame_json(out_dir + name, fi, sb, geo, ji);
            // deviation from the endpoints
            float da = 0, db = 0;

            for (size_t i = 0; i < fi.objects.size(); ++i) {
                const ObjectInterpInfo& inf = interp.object_info()[i];
                if (inf.index_a >= 0) { da = std::max(da, max_abs_diff(fi.objects[i].model_view, fa.objects[inf.index_a].model_view)); }
                if (inf.index_b >= 0) { db = std::max(db, max_abs_diff(fi.objects[i].model_view, fb.objects[inf.index_b].model_view)); }
            }
            std::printf("t=%.3f: cut 0x%X, objects %zu (matched %u, swap %u, only A %u, only B %u, excluded %u), particles %zu (unborn %u, expired-from-A %u), "
                        "max |mv - A| %.4g, max |mv - B| %.4g, camera step %.4g turn %.3g deg\n",
                        t, r.cut, fi.objects.size(), r.matched, r.swap_matched, r.only_a, r.only_b, r.excluded, fi.particles.size(),
                        r.particles_unborn, r.particles_a_only, da, db, r.camera_step, r.camera_turn_deg);
            std::fprintf(rep, "%s\n{\"t\":%.6f,\"cut\":%u,\"objects\":%zu,\"matched\":%u,\"swap_matched\":%u,\"only_a\":%u,\"only_b\":%u,\"excluded\":%u,"
                              "\"particles\":%zu,\"max_mv_diff_vs_a\":%.9g,\"max_mv_diff_vs_b\":%.9g,\"camera_step\":%.9g,\"camera_turn_deg\":%.9g,\"max_object_step\":%.9g}",
                         first ? "" : ",", t, r.cut, fi.objects.size(), r.matched, r.swap_matched, r.only_a, r.only_b, r.excluded,
                         fi.particles.size(), da, db, r.camera_step, r.camera_turn_deg, r.max_object_step);
            first = false;
        }
        std::fprintf(rep, "]");
    }

    if (bench > 0) {
        // steady state: alternate the two snapshots (or repeat the one) through one capturer
        SceneCapture bc;
        SceneFrame f0, f1, f2;
        f0.reserve_default(); f1.reserve_default(); f2.reserve_default();
        SceneInterpolator bi;
        const uint8_t* r0 = ram_a.data();
        const uint8_t* r1 = ram_b.empty() ? ram_a.data() : ram_b.data();
        for (int i = 0; i < 4; ++i) { bc.capture(r0, f0); bc.capture(r1, f1); bi.interpolate(f0, f1, 0.37f, f2); }   // warm up
        const uint64_t a0 = g_allocs.load();
        double best = 1e30, total = 0;
        for (int i = 0; i < bench; ++i) {
            const double s0 = now_us();
            bc.capture((i & 1) ? r1 : r0, (i & 1) ? f1 : f0);
            const double d = now_us() - s0;
            best = std::min(best, d); total += d;
        }
        const uint64_t a1 = g_allocs.load();
        double ibest = 1e30, itotal = 0;
        for (int i = 0; i < bench; ++i) {
            const double s0 = now_us();
            bi.interpolate(f0, f1, 0.1f + 0.8f * static_cast<float>(i % 16) / 16.0f, f2);
            const double d = now_us() - s0;
            ibest = std::min(ibest, d); itotal += d;
        }
        const uint64_t a2 = g_allocs.load();
        std::printf("bench (%d iterations): capture mean %.1f us, best %.1f us, allocations %" PRIu64 "; interpolate mean %.1f us, best %.1f us, allocations %" PRIu64 "\n",
                    bench, total / bench, best, a1 - a0, itotal / bench, ibest, a2 - a1);
        std::fprintf(rep, ",\n\"bench\":{\"iterations\":%d,\"capture_mean_us\":%.2f,\"capture_best_us\":%.2f,\"capture_allocations\":%" PRIu64
                          ",\"interp_mean_us\":%.2f,\"interp_best_us\":%.2f,\"interp_allocations\":%" PRIu64 "}",
                     bench, total / bench, best, a1 - a0, itotal / bench, ibest, a2 - a1);
    }
    std::fprintf(rep, "\n}\n");
    std::fclose(rep);
    return 0;
}
