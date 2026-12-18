// Recorded scene stream: writer and reader. See scene_stream.h.
#include "scene_stream.h"

#include <cstddef>
#include <cstring>
#include <exception>
#include <type_traits>

#ifdef _WIN32
#define gdl_fseek64 _fseeki64
#else
#define gdl_fseek64 fseeko
#endif

namespace gdl::scene {

static_assert(std::is_trivially_copyable_v<FrameState> && std::is_trivially_copyable_v<ViewState> &&
              std::is_trivially_copyable_v<CameraState> && std::is_trivially_copyable_v<CaptureStats> &&
              std::is_trivially_copyable_v<SceneObject> && std::is_trivially_copyable_v<AlphaEntry> &&
              std::is_trivially_copyable_v<OtherNode> && std::is_trivially_copyable_v<SpriteNode> &&
              std::is_trivially_copyable_v<Poly> && std::is_trivially_copyable_v<PolyVertex> &&
              std::is_trivially_copyable_v<ParticleSystem> && std::is_trivially_copyable_v<Particle> &&
              std::is_trivially_copyable_v<SceneLight> && std::is_trivially_copyable_v<BlitRecord>, "stream records are written as raw bytes");

std::vector<uint32_t> stream_struct_sizes() {
    return {sizeof(StreamFrameMeta), sizeof(FrameState), sizeof(ViewState), sizeof(CameraState), sizeof(CaptureStats),
            sizeof(SceneObject), sizeof(uint16_t), sizeof(AlphaEntry), sizeof(OtherNode), sizeof(SpriteNode), sizeof(Poly),
            sizeof(PolyVertex), sizeof(ParticleSystem), sizeof(Particle), sizeof(SceneLight), sizeof(BlitRecord), sizeof(StreamEnd)};
}

namespace {

bool put(std::FILE* f, const void* p, size_t n) { return n == 0 || std::fwrite(p, 1, n, f) == n; }
bool get(std::FILE* f, void* p, size_t n) { return n == 0 || std::fread(p, 1, n, f) == n; }

template <class T> uint64_t vec_bytes(const std::vector<T>& v) { return 4 + static_cast<uint64_t>(v.size()) * sizeof(T); }
template <class T> bool put_vec(std::FILE* f, const std::vector<T>& v) {
    const uint32_t n = static_cast<uint32_t>(v.size());
    return put(f, &n, 4) && put(f, v.data(), static_cast<size_t>(n) * sizeof(T));
}
template <class T> bool get_vec(std::FILE* f, std::vector<T>& v, uint64_t& left) {
    uint32_t n = 0;
    if (left < 4 || !get(f, &n, 4)) return false;
    left -= 4;
    if (static_cast<uint64_t>(n) * sizeof(T) > left) return false;
    // `left` comes from the record header of the file: a damaged one lets any count through, so a failed allocation is a bad file
    try { v.resize(n); } catch (const std::exception&) { return false; }
    left -= static_cast<uint64_t>(n) * sizeof(T);
    return get(f, v.data(), static_cast<size_t>(n) * sizeof(T));
}

// Streams recorded before SceneObject gained limb_piece and the keyframe-morph fields (key_age .. morph_w; 16 bytes more):
// the records are read at their old size and the tail moved; the new fields stay at their defaults.
constexpr uint32_t kLegacyObjectSize = sizeof(SceneObject) - 16;
bool get_objects_legacy(std::FILE* f, std::vector<SceneObject>& v, uint64_t& left) {
    uint32_t n = 0;
    if (left < 4 || !get(f, &n, 4)) return false;
    left -= 4;
    if (static_cast<uint64_t>(n) * kLegacyObjectSize > left) return false;
    left -= static_cast<uint64_t>(n) * kLegacyObjectSize;
    std::vector<uint8_t> raw;
    try { raw.resize(static_cast<size_t>(n) * kLegacyObjectSize); } catch (const std::exception&) { return false; }   // damaged header (get_vec)
    if (!get(f, raw.data(), raw.size())) return false;
    try { v.assign(n, SceneObject{}); } catch (const std::exception&) { return false; }
    // old layout: ... has_scale | depth, alpha_list | radius ...; new: ... has_scale, limb_piece, key_age .. morph_w | depth, alpha_list | radius ...
    const size_t head = offsetof(SceneObject, limb_piece), pair = offsetof(SceneObject, depth), tail = offsetof(SceneObject, radius);
    for (uint32_t i = 0; i < n; ++i) {
        const uint8_t* src = raw.data() + static_cast<size_t>(i) * kLegacyObjectSize;
        uint8_t* dst = reinterpret_cast<uint8_t*>(&v[i]);
        std::memcpy(dst, src, head);
        std::memcpy(dst + pair, src + head, 4);
        std::memcpy(dst + tail, src + (tail - 16), sizeof(SceneObject) - tail);
    }
    return true;
}

} // namespace

bool stream_write_header(std::FILE* f) {
    const std::vector<uint32_t> sizes = stream_struct_sizes();
    const uint32_t count = static_cast<uint32_t>(sizes.size());
    const uint32_t version = kStreamVersion, bytes = 8 + 4 * 4 + 4 * count, ram = kGuestRamSize;
    return put(f, kStreamMagic, 8) && put(f, &version, 4) && put(f, &bytes, 4) && put(f, &ram, 4) && put(f, &count, 4) &&
           put(f, sizes.data(), 4 * count);
}

bool stream_write_frame(std::FILE* f, const StreamFrameMeta& meta, const SceneFrame& fr) {
    StreamRecordHeader h;
    h.tag = kTagFrame;
    h.bytes = sizeof(StreamFrameMeta) + sizeof(FrameState) + sizeof(ViewState) + sizeof(CameraState) + sizeof(CaptureStats) +
              vec_bytes(fr.objects) + vec_bytes(fr.draw_order) + vec_bytes(fr.alpha_entries) + vec_bytes(fr.other_nodes) +
              vec_bytes(fr.sprites) + vec_bytes(fr.polys) + vec_bytes(fr.poly_vertices) + vec_bytes(fr.psys) +
              vec_bytes(fr.particles) + vec_bytes(fr.lights) + vec_bytes(fr.blits);
    return put(f, &h, sizeof h) && put(f, &meta, sizeof meta) && put(f, &fr.state, sizeof fr.state) && put(f, &fr.view, sizeof fr.view) &&
           put(f, &fr.camera, sizeof fr.camera) && put(f, &fr.stats, sizeof fr.stats) && put_vec(f, fr.objects) &&
           put_vec(f, fr.draw_order) && put_vec(f, fr.alpha_entries) && put_vec(f, fr.other_nodes) && put_vec(f, fr.sprites) &&
           put_vec(f, fr.polys) && put_vec(f, fr.poly_vertices) && put_vec(f, fr.psys) && put_vec(f, fr.particles) &&
           put_vec(f, fr.lights) && put_vec(f, fr.blits);
}

bool stream_write_ram(std::FILE* f, uint64_t sequence, const uint8_t* ram) {
    StreamRecordHeader h;
    h.tag = kTagRam;
    h.bytes = 8 + kGuestRamSize;
    return put(f, &h, sizeof h) && put(f, &sequence, 8) && put(f, ram, kGuestRamSize);
}

bool stream_write_end(std::FILE* f, const StreamEnd& end) {
    StreamRecordHeader h;
    h.tag = kTagEnd;
    h.bytes = sizeof end;
    return put(f, &h, sizeof h) && put(f, &end, sizeof end);
}

bool SceneStreamReader::open(const std::string& path) {
    if (f_) { std::fclose(f_); f_ = nullptr; }     // a second open() (or one after a failed open) must not leak the first handle
    f_ = std::fopen(path.c_str(), "rb");
    if (!f_) { error_ = "cannot open " + path; return false; }
    std::setvbuf(f_, nullptr, _IOFBF, 1 << 20);
    char magic[8];
    uint32_t version = 0, bytes = 0, ram = 0, count = 0;
    if (!get(f_, magic, 8) || std::memcmp(magic, kStreamMagic, 8) != 0) { error_ = path + ": not a scene stream"; return false; }
    if (!get(f_, &version, 4) || !get(f_, &bytes, 4) || !get(f_, &ram, 4) || !get(f_, &count, 4) ||
        (version != 1 && version != kStreamVersion) || ram != kGuestRamSize) {
        error_ = path + ": unsupported stream version"; return false;
    }
    std::vector<uint32_t> want = stream_struct_sizes();
    std::vector<uint32_t> compatible = want;
    if (version == 1) compatible.erase(compatible.begin() + 14);
    if (count != compatible.size()) {
        error_ = path + ": written with different structure sizes (rebuild the reader from the sources of the recorder)";
        return false;
    }
    std::vector<uint32_t> have(count);
    legacy_objects_ = false;
    if (get(f_, have.data(), 4 * static_cast<size_t>(count)) && have != compatible) {      // the one older layout that can still be read
        std::vector<uint32_t> old = compatible;
        old[5] = kLegacyObjectSize;
        if (have == old) { legacy_objects_ = true; version_ = version; return gdl_fseek64(f_, bytes, SEEK_SET) == 0; }
    }
    if (have != compatible) {
        error_ = path + ": written with different structure sizes (rebuild the reader from the sources of the recorder)"; return false;
    }
    version_ = version;
    return gdl_fseek64(f_, bytes, SEEK_SET) == 0;
}

bool SceneStreamReader::next(StreamRecordHeader& h) {
    if (!f_ || !get(f_, &cur_, sizeof cur_)) return false;
    h = cur_;
    return true;
}

bool SceneStreamReader::skip() { return gdl_fseek64(f_, static_cast<long long>(cur_.bytes), SEEK_CUR) == 0; }

bool SceneStreamReader::read_frame(StreamFrameMeta& meta, SceneFrame& fr) {
    uint64_t left = cur_.bytes;
    const uint64_t fixed = sizeof meta + sizeof fr.state + sizeof fr.view + sizeof fr.camera + sizeof fr.stats;
    if (cur_.tag != kTagFrame || left < fixed) return false;
    if (!get(f_, &meta, sizeof meta) || !get(f_, &fr.state, sizeof fr.state) || !get(f_, &fr.view, sizeof fr.view) ||
        !get(f_, &fr.camera, sizeof fr.camera) || !get(f_, &fr.stats, sizeof fr.stats)) return false;
    left -= fixed;
    // What the stream does not hold is as in a new frame: a reused frame must not keep the previous one's derived state
    // (the ray-traced world of another screen, text runs, gore, split and help state).
    fr.text_runs.clear();
    fr.rt_world.reset();
    fr.water_world.reset();
    fr.gore.clear();
    fr.heroes_valid = false;
    fr.items_frozen = 0;
    fr.split_mask = fr.split_owner = 0;
    fr.split_depth.fill(0.f);
    fr.split_mode = false;
    fr.help_active = fr.help_blit = fr.help_player = fr.help_colour = 0;
    fr.help_global = false;
    fr.blit_place.clear();
    fr.serial = meta.serial;
    fr.movie_frame = meta.movie_frame;
    const bool read_ok = (legacy_objects_ ? get_objects_legacy(f_, fr.objects, left) : get_vec(f_, fr.objects, left)) && get_vec(f_, fr.draw_order, left) && get_vec(f_, fr.alpha_entries, left) &&
           get_vec(f_, fr.other_nodes, left) && get_vec(f_, fr.sprites, left) && get_vec(f_, fr.polys, left) &&
           get_vec(f_, fr.poly_vertices, left) && get_vec(f_, fr.psys, left) && get_vec(f_, fr.particles, left);
    if (!read_ok) return false;
    if (version_ >= 2 && !get_vec(f_, fr.lights, left)) return false;
    if (version_ < 2) fr.lights.clear();
    if (!get_vec(f_, fr.blits, left) || left != 0) return false;
    // The indices between the vectors are used unchecked by the interpolator and the renderer: a damaged or foreign
    // file must fail here instead of reading outside them.
    for (uint16_t i : fr.draw_order) if (i >= fr.objects.size()) return false;
    for (const SceneObject& o : fr.objects) if (o.alpha_list >= 0 && static_cast<size_t>(o.alpha_list) >= fr.alpha_entries.size()) return false;
    for (const Poly& p : fr.polys)
        if (p.count < 0 || p.first_vertex > fr.poly_vertices.size() || static_cast<size_t>(p.count) > fr.poly_vertices.size() - p.first_vertex) return false;
    for (const ParticleSystem& ps : fr.psys)
        if (ps.first_particle > fr.particles.size() || ps.particle_count > fr.particles.size() - ps.first_particle) return false;
    return true;
}

bool SceneStreamReader::read_ram(uint64_t& sequence, std::vector<uint8_t>& ram) {
    if (cur_.tag != kTagRam || cur_.bytes != 8 + kGuestRamSize) return false;
    ram.resize(kGuestRamSize);
    return get(f_, &sequence, 8) && get(f_, ram.data(), kGuestRamSize);
}

bool SceneStreamReader::read_end(StreamEnd& end) {
    return cur_.tag == kTagEnd && cur_.bytes == sizeof end && get(f_, &end, sizeof end);
}

} // namespace gdl::scene
