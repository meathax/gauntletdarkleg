// See hero_rig.h. Sources of every rule: the src/ files named there.
#include <cctype>
#include "hero_rig.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace gdl::select3d {

using scene::GuestRam;
using scene::kGuestBase;
using scene::kGuestRamSize;

namespace {
constexpr uint32_t G_MODEL_BASE = 0x80247F30u, G_MODEL_TEX = 0x80249B30u, G_MODEL_INFO = 0x80244F30u, G_MODEL_COUNT = 0x8021D1E8u;
constexpr uint32_t G_OBJECT_TABLES = 0x8024A760u;
constexpr uint32_t G_PLAYERS = 0x8021E3F0u, PLAYER_STRIDE = 0x964u;
constexpr uint32_t kObjDefs = 0x68u, kObjDefSize = 0x8Cu;
constexpr const char* kDirs[16] = {"war", "val", "wiz", "arc", "dwf", "kni", "sor", "jes", "min", "fal", "jac", "tig", "ogr", "uni", "med", "hye"};
constexpr const char* kAbbr[16] = {"WAR", "VAL", "WIZ", "ARC", "DWF", "KNI", "SOR", "JES", "MIN", "FAL", "JAC", "TIG", "OGR", "UNI", "MED", "HYE"};
constexpr const char* kColours[4] = {"yel", "blu", "red", "gre"};
constexpr const char* kColoursUc[4] = {"YEL", "BLU", "RED", "GRE"};
// G_R_WRIST_NAMES 0x80152E6C
constexpr const char* kRightWrist[16] = {"R_WRIST", "R_WRIST", "R_WRIST", "R_WRIST", "RIGHTHAN", "RIGHTHAN", "RIGHTHAN", "RHEND",
                                         "R_WRIST", "R_WRIST", "R_WRIST", "R_WRIST", "RIGHTHAN", "RIGHTHAN", "RIGHTHAN", "RHEND"};
// G_ATREE_CHANNEL_MASKS 0x8012C608
constexpr int32_t kChannel[9] = {0x1, 0x2, 0x4, 0x10, 0x20, 0x40, 0x100, 0x200, 0x400};
constexpr float kPi = 3.14159274f, kTwoPi = 6.28318548f, kHalfPi = 1.57079637f;

int clamp_cls(int c) { return c < 0 || c > 15 ? 0 : c; }
int clamp_col(int c) { return c < 0 || c > 3 ? 0 : c; }

std::string cut15(const std::string& s) { return s.size() > 15 ? s.substr(0, 15) : s; }
} // namespace

const char* class_dir(int cls) { return kDirs[clamp_cls(cls)]; }
const char* class_abbr(int cls) { return kAbbr[clamp_cls(cls)]; }
const char* colour_dir(int colour) { return kColours[clamp_col(colour)]; }
const char* colour_abbr(int colour) { return kColoursUc[clamp_col(colour)]; }
bool class_levelled(int cls) { return clamp_cls(cls) < 8; }
int anim_class(int cls) { cls = clamp_cls(cls); return cls >= 8 ? cls - 8 : cls; }

HeroFiles hero_files(int cls, int colour, int level, const std::string& skin) {
    cls = clamp_cls(cls); colour = clamp_col(colour);
    HeroFiles f;
    // PlayerModelLoad: levelled characters use "<colour><level/10>0" (sprintf "players/%s/%s%d0")
    const int tens = std::clamp(level, 0, 99) / 10;
    f.model_dir = std::string("players/") + kDirs[cls] + "/" + kColours[colour];
    if (class_levelled(cls)) f.model_dir += std::to_string(tens) + "0";
    f.anim_path = std::string("players/") + kDirs[anim_class(cls)] + "/anim/anim.rom";
    f.prefix = std::string(kAbbr[cls]) + "_" + kColoursUc[colour];
    f.tree = kAbbr[cls];
    // PlayerLoad: WEAP_HOLD for levelled models and characters 8+, else WEAP_<COL>_HD<grade + 1>
    if (class_levelled(cls) || cls >= 8) f.weapon = "WEAP_HOLD";
    else f.weapon = std::string("WEAP_") + kColoursUc[colour] + "_HD" + std::to_string((level < 10 ? 0 : level < 50 ? 1 : 2) + 1);
    f.wrist = kRightWrist[cls];
    if (!skin.empty() && cls < 8) {
        // PlayerLoad (src/game/player_load.c): rec +0xD0 = the passport model's directory name, loaded as
        // "players/<class>/<dir>" with the object prefix "<ABBR>_<DIR>"; the code models hold WEAP_HOLD.
        f.model_dir = std::string("players/") + kDirs[cls] + "/" + skin;
        std::string uc = skin;
        for (auto& ch : uc) ch = char(std::toupper(static_cast<unsigned char>(ch)));
        f.prefix = std::string(kAbbr[cls]) + "_" + uc;
        f.weapon = "WEAP_HOLD";
    }
    return f;
}

// ---- rotation (src/math/rotation.c), precise sine / cosine instead of the engine's fast ones
void mat_from_angles3(float m[9], const float a[3]) {
    const float c0 = std::cos(a[0]), ns0 = -std::sin(a[0]), c1 = std::cos(a[1]), ns1 = -std::sin(a[1]);
    const float c2 = std::cos(a[2]), s2 = std::sin(a[2]), nc2 = -c2, ns2 = -s2;
    const float t = nc2 * ns1, u = s2 * ns1;
    m[0] = c2 * c1; m[1] = ns2 * c1; m[2] = ns1;
    m[3] = s2 * c0 + t * ns0; m[4] = c2 * c0 + u * ns0; m[5] = c1 * ns0;
    m[6] = ns2 * ns0 + t * c0; m[7] = nc2 * ns0 + u * c0; m[8] = c1 * c0;
}
void mat_from_angles2(float m[9], const float a[3]) {
    const float c0 = std::cos(a[0]), s0 = std::sin(a[0]), c1 = std::cos(a[1]), s1 = std::sin(a[1]);
    const float c2 = std::cos(a[2]), s2 = std::sin(a[2]);
    const float ns0 = -s0, ns1 = -s1, ns2 = -s2;
    const float t = ns0 * ns1, c0ns2 = c0 * ns2, u = c0 * ns1;
    m[0] = c1 * c2; m[1] = -t * c2 + c0ns2; m[2] = u * c2 + ns0 * ns2;
    m[3] = -c1 * ns2; m[4] = t * ns2 + c0 * c2; m[5] = u * s2 + ns0 * c2;
    m[6] = s1; m[7] = s0 * c1; m[8] = c0 * c1;
}

// ---- AtreePoseDecode (src/game/anim_decode.c) from a reset pose
namespace {
int unpack3(float* dst, int first, int32_t flags, const GuestRam& s, uint32_t src, float dflt) {
    int used = 0;
    for (int i = 0; i < 3; ++i) {
        if (!(flags & kChannel[first + i])) dst[i] = dflt;
        else { dst[i] = s.ok(src + 4u * used) ? s.f32(src + 4u * used) : dflt; ++used; }
    }
    return used;
}
void load_absolute(float* rot, float* pos, float* scale, int32_t flags, const GuestRam& s, uint32_t rec) {
    int used = unpack3(rot, 0, flags, s, rec, 0.0f);
    used += unpack3(pos, 3, flags, s, rec + 4u * used, 0.0f);
    unpack3(scale, 6, flags, s, rec + 4u * used, 1.0f);
}
void load_delta(float* rot, float* pos, float* scale, int32_t flags, const GuestRam& s, uint32_t rec, const uint32_t tables[3]) {
    int used = 0;
    float* dst[3] = {rot, pos, scale};
    for (int k = 0; k < 3; ++k)
        for (int i = 0; i < 3; ++i)
            if (flags & kChannel[k * 3 + i]) {
                const uint8_t b = s.ok(rec + used, 1) ? s.u8(rec + used) : 0;
                const uint32_t a = tables[k] + 4u * b;
                dst[k][i] += s.ok(a) ? s.f32(a) : 0.0f;
                ++used;
            }
}
bool bit(const GuestRam& s, uint32_t bits, int i) {
    const uint32_t a = bits + 4u * uint32_t(i >> 5);
    return s.ok(a) && (s.u32(a) >> (i & 31) & 1u);
}
} // namespace

void decode_track(const GuestRam& s, uint32_t keys, uint32_t tables[3], uint16_t flags16, uint16_t stride, int frames, float frame, Pose& out) {
    const int32_t fl = int16_t(flags16);
    const bool delta = (flags16 & 0x2000u) != 0;
    out = Pose{};
    if ((flags16 & 0xFFFu) == 0) return;                 // rest pose (AtreeNodeEvaluate)
    if (flags16 & 0x4000u) { load_absolute(out.rot, out.pos, out.scale, fl, s, keys); return; }
    if (frames <= 0) frames = 1;
    uint32_t data = keys + (uint32_t(int32_t(uint32_t(frames) + 0x1Fu) >> 5) << 2);
    float k0[3][3], k1[3][3];
    load_absolute(k0[0], k0[1], k0[2], fl, s, data);
    std::memcpy(k1, k0, sizeof k0);
    int key_a = 0, key_b = 0, counter = delta ? -1 : 0;
    if (delta) data += uint32_t(stride) << 2;
    float f = std::max(0.0f, frame);
    // forward search (the backward branch never runs from a reset pose)
    while (float(key_b) < f) {
        if (key_a < key_b) { std::memcpy(k0, k1, sizeof k0); key_a = key_b; }
        int next = -1;
        for (int i = key_b + 1; i < frames; ++i) if (bit(s, keys, i)) { next = i; break; }
        if (next < 0) { f = float(key_b); break; }
        key_b = next; ++counter;
        if (delta) load_delta(k1[0], k1[1], k1[2], fl, s, data + uint32_t(counter) * stride, tables);
        else load_absolute(k1[0], k1[1], k1[2], fl, s, data + (uint32_t(counter) * stride << 2));
    }
    if (key_b <= key_a || !(0.125f < float(key_b) - f)) {
        std::memcpy(out.rot, k1[0], 12); std::memcpy(out.pos, k1[1], 12); std::memcpy(out.scale, k1[2], 12);
    } else {
        const float t = (f - float(key_a)) / float(key_b - key_a);
        for (int i = 0; i < 3; ++i) {
            const float d = k1[0][i] - k0[0][i];
            out.rot[i] = (-kHalfPi < d && d < kHalfPi) ? k0[0][i] + d * t : k0[0][i];
            out.pos[i] = k0[1][i] + (k1[1][i] - k0[1][i]) * t;
            out.scale[i] = k0[2][i] + (k1[2][i] - k0[2][i]) * t;
        }
    }
    for (float& x : out.rot) { if (kPi < x) x -= kTwoPi; else if (x <= -kPi) x += kTwoPi; }
}

int HeroRig::find_seq(const char* n) const {
    for (size_t i = 0; i < seqs.size(); ++i) if (seqs[i].name == n) return int(i);
    return -1;
}

// ---- the private RAM
HeroStore::HeroStore(int first_model) : ram_(kGuestRamSize, 0), models_(std::clamp(first_model, 0, 256)) {}
// Offsets inside model / animation files are data: an address outside the private RAM is ignored (read as 0).
void HeroStore::w32(uint32_t a, uint32_t v) { if (GuestRam(ram_.data()).ok(a)) std::memcpy(p(a), &v, 4); }
void HeroStore::wf(uint32_t a, float v) { if (GuestRam(ram_.data()).ok(a)) std::memcpy(p(a), &v, 4); }
uint32_t HeroStore::r32(uint32_t a) const { uint32_t v = 0; if (GuestRam(ram_.data()).ok(a)) std::memcpy(&v, ram_.data() + (a - kGuestBase), 4); return v; }
uint32_t HeroStore::alloc(uint32_t bytes, uint32_t align) {
    const uint32_t a = (heap_ + align - 1) & ~(align - 1);
    if (a + bytes > kHeapEnd || a + bytes < a) return 0;
    heap_ = a + bytes;
    return a;
}

int HeroStore::load_model(FileSource& files, const std::string& dir) {
    const std::string path = "/" + dir + "/objects.rom";
    const int64_t size = files.file_size(path);
    if (size < 0x68 || size > kHeapEnd - kHeapBase || files.file_size("/" + dir + "/textures.rom") < 0) { error_ = "missing or invalid " + path; return -1; }
    if (models_ >= 256) { error_ = "model table full"; return -1; }
    const uint32_t base = alloc(uint32_t(size));
    if (!base) { error_ = "out of hero memory"; return -1; }
    if (files.pread(path, 0, p(base), size_t(size)) != size_t(size)) { error_ = "short read " + path; return -1; }
    const GuestRam s(ram_.data());
    const uint32_t nobj = s.u32(base + 0x60), ntex = s.u32(base + 0x64);
    if (nobj > 4096 || ntex > 4096 || kObjDefs + uint64_t(nobj) * kObjDefSize + uint64_t(ntex) * 0x50 > uint64_t(size)) {
        error_ = "bad model image " + path; return -1;
    }
    const int m = models_++;
    // MBOX_LoadModel / MBModelFixup: base, texture records, directory, object table
    w32(G_MODEL_BASE + 4u * m, base);
    w32(G_MODEL_TEX + 4u * m, base + kObjDefs + nobj * kObjDefSize);
    const uint32_t info = G_MODEL_INFO + uint32_t(m) * 0x30u;
    w32(info + 0, base + s.u32(base + 0x5C));
    w32(info + 4, s.u32(base + 0x44));
    std::memset(p(info + 0x10), 0, 0x20);
    std::memcpy(p(info + 0x10), dir.data(), std::min<size_t>(dir.size(), 0x1F));
    const uint32_t indexed = s.u32(base + 0x50);
    w32(G_OBJECT_TABLES + 8u * m, base + s.u32(base + 0x58));
    w32(G_OBJECT_TABLES + 8u * m + 4, indexed ? indexed : nobj);
    w32(G_MODEL_COUNT, uint32_t(models_));
    return m;
}

uint32_t HeroStore::load_anim(FileSource& files, const std::string& path) {
    for (const auto& a : anims_) if (a.path == path) return a.addr;
    const std::string full = "/" + path;
    const int64_t size = files.file_size(full);
    if (size < 0x34 || size > kHeapEnd - kHeapBase) { error_ = "missing or invalid " + full; return 0; }
    const uint32_t file = alloc(uint32_t(size));
    if (!file) { error_ = "out of hero memory"; return 0; }
    if (files.pread(full, 0, p(file), size_t(size)) != size_t(size)) { error_ = "short read " + full; return 0; }
    const uint32_t end = file + uint32_t(size);
    auto inside = [&](uint32_t a, uint32_t n) { return a >= file && a + n <= end && a + n >= a; };
    // AtreeAlloc: header and set offsets become addresses (object swaps and texture animations are resolved per rig)
    const uint32_t count = r32(file);
    if (count == 0 || count > 64) { error_ = "bad animation file " + full; return 0; }
    if (r32(file + 4)) w32(file + 4, file + r32(file + 4));
    if (r32(file + 12)) w32(file + 12, file + r32(file + 12));
    for (uint32_t i = 0; i < count; ++i) {
        const uint32_t entry = r32(file + 4) + i * 0x24u;
        if (!inside(entry, 0x24)) { error_ = "bad animation file " + full; return 0; }
        const uint32_t set = file + r32(entry + 0x20);
        if (!inside(set, 0x38)) { error_ = "bad animation set " + full; return 0; }
        w32(set + 0, set + r32(set + 0));
        w32(set + 12, set + r32(set + 12));
        if (r32(set + 4)) {
            const uint32_t h = set + r32(set + 4);                  // AnimDataRelocate(set + keys, 0)
            if (!inside(h, 28)) { error_ = "bad animation keys " + full; return 0; }
            for (int k = 0; k < 5; ++k) w32(h + 4u * k, r32(h + 4u * k) + h);
            w32(set + 4, h);
        }
        if (r32(set + 8)) w32(set + 8, set + r32(set + 8));
    }
    anims_.push_back({path, file});
    return file;
}

int HeroStore::find_object(int model, const std::string& name) const {
    const GuestRam s(ram_.data());
    if (model < 0 || model >= 256) return -1;
    const uint32_t base = s.u32(G_MODEL_BASE + 4u * model);
    if (!s.ok(base, 0x68)) return -1;
    const uint32_t recs = base + s.u32(base + 0x58);
    const uint32_t indexed = s.u32(base + 0x50);
    const uint32_t n = indexed ? indexed : s.u32(base + 0x60);
    const std::string want = cut15(name);
    for (uint32_t i = 0; i < n && i < 4096; ++i) {
        const uint32_t r = recs + i * 0x18u;
        if (!s.ok(r, 0x18)) break;
        char nm[16] = {};
        std::memcpy(nm, s.ptr(r), 15);
        if (want == nm) return indexed ? int(int16_t(s.u16(r + 0x14))) : int(i);
    }
    return -1;
}

uint32_t HeroStore::new_node(uint32_t parent, int object_id, int model) {
    if (node_next_ + 0x70u > kNodeEnd) return 0;
    const uint32_t n = node_next_;
    node_next_ += 0x70u;
    std::memset(p(n), 0, 0x70);
    // MBNodeInit: identity matrix, unit scale, texture override selector -1
    p(n)[0] = object_id >= 0 ? 2 : 1;
    p(n)[1] = 0x10;                                    // passed the cull, LOD 0
    for (int k = 0; k < 3; ++k) wf(n + 0x30 + 4u * k, 1.0f);
    wf(n + 0x3C, 1.0f); wf(n + 0x3C + 16, 1.0f); wf(n + 0x3C + 32, 1.0f);
    const int16_t sel = -1; std::memcpy(p(n + 0x2C), &sel, 2);
    if (object_id >= 0) {                              // MBSetObject
        w32(n + 0x10, (uint32_t(model) << 16) | uint32_t(object_id));
        const GuestRam s(ram_.data());
        w32(n + 0x14, s.u32(G_MODEL_BASE + 4u * model) + kObjDefs + uint32_t(object_id) * kObjDefSize);
    }
    // MBNodeLink: last child of the parent
    w32(n + 0x18, parent);
    if (parent) {
        uint32_t c = r32(parent + 0x1C);
        if (!c) w32(parent + 0x1C, n);
        else { while (r32(c + 0x20)) c = r32(c + 0x20); w32(c + 0x20, n); }
    }
    return n;
}

bool HeroStore::monster(FileSource& files, HeroRig& rig, const std::string& dir, const std::string& tree) {
    rig = HeroRig{};
    const std::string path = "monsters/" + dir;
    rig.ok = build(files, rig, {path, path + "/anim.rom", tree, tree, {}, {}}, true);
    error_ = rig.error;
    return rig.ok;
}

bool HeroStore::build(FileSource& files, HeroRig& rig, const HeroFiles& hf, bool exact) {
    rig.model = load_model(files, hf.model_dir);
    if (rig.model < 0) { rig.error = error_; return false; }
    const uint32_t file = load_anim(files, hf.anim_path);
    if (!file) { rig.error = error_; return false; }
    const GuestRam s(ram_.data());
    // AtreeMatch(file, "<ABBR>"), else the class whose animations these are, else the first set
    uint32_t set = 0;
    const std::string names[2] = {hf.tree, class_abbr(anim_class(rig.cls))};
    for (const auto& want : names) {
        for (uint32_t i = 0; i < s.u32(file) && i < 64 && !set; ++i) {
            const uint32_t e = s.u32(file + 4) + i * 0x24u;
            if (!s.ok(e, 0x24)) break;
            char nm[0x21] = {}; std::memcpy(nm, s.ptr(e), 0x20);
            if (want == nm) set = file + s.u32(e + 0x20);
        }
        if (set || exact) break;
    }
    if (!set) {
        if (exact) { rig.error = "missing animation tree " + hf.tree; return false; }
        const uint32_t e0 = s.u32(file + 4);
        if (!s.ok(e0, 0x24)) { rig.error = "bad animation tree"; return false; }
        set = file + s.u32(e0 + 0x20);
    }
    if (!s.ok(set, 0x38)) { rig.error = "bad animation tree"; return false; }
    const uint32_t seqs = s.u32(set + 0), data = s.u32(set + 4), swaps = s.u32(set + 8), defs = s.u32(set + 12);
    const int count = int(s.i32(set + 16)), seq_count = int(s.u16(set + 0x14));
    if (count <= 0 || count > 0x200 || !s.ok(defs, uint32_t(count) * 0x3C) || !s.ok(data, 28)) { rig.error = "bad animation tree"; return false; }
    char set_name[0x1F] = {}; std::memcpy(set_name, s.ptr(set + 0x18), 0x1E);
    rig.data_header = data;
    for (int q = 0; q < seq_count && s.ok(seqs + uint32_t(q) * 0x30u, 0x30); ++q) {
        const uint32_t a = seqs + uint32_t(q) * 0x30u;
        HeroRig::Seq sq;
        char nm[0x21] = {}; std::memcpy(nm, s.ptr(a), 0x20); sq.name = nm;
        sq.frames = s.s16(a + 0x20); sq.fps = s.s16(a + 0x22); sq.loop = s.s16(a + 0x24);
        if (sq.fps <= 0) sq.fps = 30;
        rig.seqs.push_back(sq);
    }
    if (rig.seqs.empty()) { rig.error = "no animation sequences"; return false; }   // build_stage_frame indexes seqs[idle_seq]
    rig.idle_seq = rig.find_seq("READY");
    if (rig.idle_seq < 0) rig.idle_seq = 0;
    rig.victory_seq = rig.find_seq("VICTORY");
    // PlayerLoad: the player's node (identity) is the parent of the tree's root
    rig.player_node = new_node(0, -1, rig.model);
    if (!rig.player_node) { rig.error = "out of nodes"; return false; }
    rig.nodes.resize(size_t(count));
    for (int i = 0; i < count; ++i) {
        const uint32_t def = defs + uint32_t(i) * 0x3Cu;
        HeroRig::Node& nd = rig.nodes[size_t(i)];
        char nm[0x21] = {}; std::memcpy(nm, s.ptr(def), 0x20); nd.name = nm;
        const int parent = s.i32(def + 0x38);
        nd.parent = parent >= 0 && parent < i ? parent : -1;
        nd.kind = s.s16(def + 0x2C);
        const uint16_t dflags = s.u16(def + 0x2E);
        const uint32_t mb_flags = s.u32(def + 0x30);
        const int32_t data_offset = s.i32(def + 0x34);
        for (int k = 0; k < 3; ++k) nd.offset[k] = s.f32(def + 0x20 + 4u * k);
        int object = -1;
        if (!(dflags & 1) && nm[0]) {                   // AtreeBuild: prefix + name, then set name + name
            object = find_object(rig.model, hf.prefix + nm);
            if (object < 0) object = find_object(rig.model, std::string(set_name) + nm);
            if (object < 0) object = find_object(rig.model, "AAANULLOBJ");
        }
        const uint32_t parent_mb = nd.parent >= 0 ? rig.nodes[size_t(nd.parent)].mbnode : rig.player_node;
        nd.mbnode = new_node(parent_mb, object, rig.model);
        if (!nd.mbnode) { rig.error = "out of nodes"; return false; }
        nd.has_object = object >= 0;
        uint32_t f = mb_flags | 0x800u;                // AtreeBuild flags argument of PlayerLoad (0x800)
        if (!nd.has_object && nd.kind != 2) f |= 1u;   // AtreeNodeInit: a group node is hidden unless object-swap
        if (std::strcmp(nm, "DUMMY") == 0) f |= 1u;
        w32(nd.mbnode + 4, f);
        if (nd.kind == 1 && data_offset >= 0) nd.track = data + uint32_t(data_offset);
        if (nd.kind == 2 && data_offset >= 0 && swaps) nd.swap = swaps + uint32_t(data_offset);
        wf(nd.mbnode + 0x3C + 36, nd.offset[0]); wf(nd.mbnode + 0x3C + 40, nd.offset[1]); wf(nd.mbnode + 0x3C + 44, nd.offset[2]);
    }
    // the glow object gets 0x80890 (PlayerLoad: "<prefix>CFGLOW")
    const int cfglow_obj = find_object(rig.model, hf.prefix + "CFGLOW");
    for (auto& nd : rig.nodes)
        if (nd.has_object && cfglow_obj >= 0 && int(s.u32(nd.mbnode + 0x10) & 0xFFFFu) == cfglow_obj) {
            w32(nd.mbnode + 4, s.u32(nd.mbnode + 4) | 0x80890u);
            rig.cfglow_node = nd.mbnode;
        }
    // the weapon under the right wrist (flags 0x810)
    const int wrist = exact ? -1 : find_object(rig.model, hf.prefix + hf.wrist);
    const int weapon = exact ? -1 : find_object(rig.model, hf.weapon);
    if (wrist >= 0 && weapon >= 0)
        for (auto& nd : rig.nodes)
            if (nd.has_object && int(s.u32(nd.mbnode + 0x10) & 0xFFFFu) == wrist) {
                rig.weapon_node = new_node(nd.mbnode, weapon, rig.model);
                if (rig.weapon_node) w32(rig.weapon_node + 4, 0x810u);
                break;
            }
    // rest-pose bounds (object radius around each drawn node), for framing
    Mat34 I{1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0};
    pose(rig, rig.idle_seq, 0.0f, I);
    std::vector<scene::SceneObject> objs;
    collect(rig, I, I, objs);
    float lo[3] = {1e9f, 1e9f, 1e9f}, hi[3] = {-1e9f, -1e9f, -1e9f};
    for (const auto& o : objs) {
        if (!(o.radius > 0.0f && o.radius < 10.0f)) continue;      // some records carry garbage radii
        for (int k = 0; k < 3; ++k) { lo[k] = std::min(lo[k], o.world[9 + k] - o.radius * 0.6f); hi[k] = std::max(hi[k], o.world[9 + k] + o.radius * 0.6f); }
    }
    if (lo[1] < hi[1]) { std::memcpy(rig.bounds_min, lo, 12); std::memcpy(rig.bounds_max, hi, 12); rig.height = hi[1] - lo[1]; }
    return true;
}

HeroRig* HeroStore::hero(FileSource& files, int cls, int colour, int level, const std::string& skin) {
    cls = clamp_cls(cls); colour = clamp_col(colour);
    const int tens = class_levelled(cls) ? std::clamp(level, 0, 99) / 10 : 0;
    for (auto& r : rigs_) if (r->cls == cls && r->colour == colour && r->level / 10 == tens && r->skin == skin) return r->ok ? r.get() : nullptr;
    auto rig = std::make_unique<HeroRig>();
    rig->cls = cls; rig->colour = colour; rig->level = tens * 10; rig->skin = skin;
    rig->ok = build(files, *rig, hero_files(cls, colour, rig->level, skin), false);
    if (!rig->ok) error_ = rig->error;
    rigs_.push_back(std::move(rig));
    return rigs_.back()->ok ? rigs_.back().get() : nullptr;
}

void HeroStore::bind_player(int pl, const HeroRig* rig) {
    if (pl < 0 || pl > 3) return;
    const uint32_t rec = G_PLAYERS + uint32_t(pl) * PLAYER_STRIDE;
    w32(rec + 0x00, uint32_t(pl));
    w32(rec + 0x04, rig ? uint32_t(rig->cls & 7) : 0u);
    w32(rec + 0x08, rig ? uint32_t(rig->cls) : 0u);
    w32(rec + 0x0C, rig ? rig->player_node : 0u);
    w32(rec + 0xC8, rig ? 1u : 0u);
    w32(rec + 0x630, rig ? rig->cfglow_node : 0u);
    w32(rec + 0x638, rig ? rig->weapon_node : 0u);
}

void HeroStore::pose(HeroRig& rig, int seq, float frame, const Mat34& placement) {
    const GuestRam s(ram_.data());
    if (!std::isfinite(frame)) frame = 0.0f;
    frame = std::clamp(frame, -1.0e6f, 1.0e6f);
    std::memcpy(p(rig.player_node + 0x3C), placement.data(), 48);
    if (seq < 0 || seq >= int(rig.seqs.size())) seq = rig.idle_seq;
    // Mirror the live player's AnimState::seq in this private preview RAM.
    // Walk, run, rest and guard corrections also drive the fitted outfits.
    for (unsigned slot = 0; slot < 4; ++slot) {
        const uint32_t record = G_PLAYERS + slot * PLAYER_STRIDE;
        if (s.u32(record + 0x0C) != rig.player_node) continue;
        const int16_t clip = int16_t(seq);
        std::memcpy(p(record + 0x6E), &clip, sizeof(clip));
    }
    const int frames = seq >= 0 && seq < int(rig.seqs.size()) ? rig.seqs[size_t(seq)].frames : 1;
    uint32_t tables[3] = {s.u32(rig.data_header), s.u32(rig.data_header + 4), s.u32(rig.data_header + 8)};
    const uint32_t key_base = s.u32(rig.data_header + 12);
    const int iframe = int(std::floor(frame + 0.5f));
    for (const auto& nd : rig.nodes) {
        float* m = reinterpret_cast<float*>(p(nd.mbnode + 0x3C));
        if (nd.kind == 2 && nd.swap) {                 // AtreeNodeObjectSwap: an object per frame (names resolved here)
            const uint32_t e = nd.swap + uint32_t(seq) * 0x28u;
            if (!s.ok(e, 0x28)) continue;
            char nm[0x21] = {}; std::memcpy(nm, s.ptr(e), 0x20);
            const int base_obj = nm[0] ? find_object(rig.model, nm) : -1;
            uint32_t flags = s.u32(nd.mbnode + 4);
            if (base_obj < 0) { w32(nd.mbnode + 4, flags | 1u); continue; }
            const int first = s.s16(e + 0x26), last = first + s.s16(e + 0x24) - 1;
            int obj = (iframe < first || last < iframe) ? (first == last ? base_obj : 0) : base_obj + iframe - first;
            const uint32_t base = s.u32(G_MODEL_BASE + 4u * rig.model);
            if (obj < 0 || uint32_t(obj) >= s.u32(base + 0x60)) obj = base_obj;
            p(nd.mbnode)[0] = 2;
            w32(nd.mbnode + 0x10, (uint32_t(rig.model) << 16) | uint32_t(obj));
            w32(nd.mbnode + 0x14, base + kObjDefs + uint32_t(obj) * kObjDefSize);
            w32(nd.mbnode + 4, flags & ~1u);
            continue;
        }
        if (nd.kind != 1) continue;
        uint16_t tflags = 0, stride = 0;
        uint32_t keys = 0;
        if (nd.track) {
            const uint32_t t = nd.track + uint32_t(seq) * 8u;
            if (s.ok(t, 8)) { tflags = s.u16(t); stride = s.u16(t + 2); keys = key_base + s.u32(t + 4); }
        }
        Pose ps;
        if (keys) decode_track(s, keys, tables, tflags, stride, frames, frame, ps);
        float r[9];
        if ((tflags & 0xFFFu) == 0) { const float id[9] = {1, 0, 0, 0, 1, 0, 0, 0, 1}; std::memcpy(r, id, sizeof r); }
        else if (tflags & 0x8000u) mat_from_angles2(r, ps.rot);
        else mat_from_angles3(r, ps.rot);
        std::memcpy(m, r, 36);
        m[9] = ps.pos[0] + nd.offset[0]; m[10] = ps.pos[1] + nd.offset[1]; m[11] = ps.pos[2] + nd.offset[2];
        uint32_t flags = s.u32(nd.mbnode + 4);
        if (tflags & 0x700u) { flags |= 8u; for (int k = 0; k < 3; ++k) wf(nd.mbnode + 0x30 + 4u * k, ps.scale[k]); }
        else flags &= ~8u;
        w32(nd.mbnode + 4, flags);
    }
}

// Rotate at the spine and neck pivots in stage space. Both rig families
// inherit the same motion through the arms, weapon and head attachments.
void HeroStore::salute(const HeroRig& rig, float chest, float head, float turn) {
    for (const auto& joint : rig.nodes) {
        const bool torso = joint.name == "CHEST_SE" || joint.name == "UPPERTOR";
        if (!torso && joint.name != "NECK") continue;
        const float angle = (torso ? chest : head) * 0.0174532925f;
        scene::Mat34 parent{1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0};
        for (int i = joint.parent; i >= 0; i = rig.nodes[i].parent) {
            scene::Mat34 m;
            std::memcpy(m.data(), p(rig.nodes[i].mbnode + 0x3C), sizeof(m));
            parent = scene::mat_concat(m, parent);
        }
        // Express the viewer's horizontal axis (-1, 0, 0) in the joint parent's basis.
        const float c = std::cos(turn), s = std::sin(turn);
        const float x = c * parent[0] + s * parent[2], y = c * parent[3] + s * parent[5], z = c * parent[6] + s * parent[8];
        const float a = std::cos(angle), b = std::sin(angle), k = 1 - a;
        const scene::Mat34 delta{a + k * x * x, k * x * y + b * z, k * x * z - b * y,
                                 k * x * y - b * z, a + k * y * y, k * y * z + b * x,
                                 k * x * z + b * y, k * y * z - b * x, a + k * z * z, 0, 0, 0};
        auto* local = p(joint.mbnode + 0x3C);
        scene::Mat34 m;
        std::memcpy(m.data(), local, sizeof(m));
        const auto result = scene::mat_concat(delta, m);
        std::memcpy(local, result.data(), 9 * sizeof(float)); // preserve the pivot
    }
}

void HeroStore::collect(const HeroRig& rig, const Mat34& view, const Mat34& cam, std::vector<scene::SceneObject>& out) const {
    const GuestRam s(ram_.data());
    // the walk of SceneCapture::visit for one subtree (no billboards on heroes)
    struct Item { uint32_t node; Mat34 parent; uint16_t depth; };
    std::vector<Item> stack;
    stack.push_back({rig.player_node, view, 1});
    while (!stack.empty()) {
        Item it = stack.back(); stack.pop_back();
        // siblings are visited after this node and its children: push them first
        const uint32_t node = it.node;
        const uint32_t flags = s.u32(node + 4);
        if (flags & 2u) continue;
        Mat34 local; s.floats(node + 0x3C, local.data(), 12);
        float scale[3] = {1, 1, 1};
        Mat34 m;
        if (flags & 8u) { s.floats(node + 0x30, scale, 3); m = scene::mat_concat_scaled(it.parent, local, scale); }
        else m = scene::mat_concat(it.parent, local);
        if (!(flags & 1u) && s.u8(node) == 2) {
            scene::SceneObject o;
            o.node = node; o.generation = 1; o.parent = s.u32(node + 0x18); o.flags = flags; o.vis = 0x10;
            o.obj_id = s.u32(node + 0x10); o.objdef = s.u32(node + 0x14); o.lod = 0;
            o.transparency = s.s16(node + 2); o.colour = s.u32(node + 8); o.bias = s.s16(node + 0xC); o.bright = s.s16(node + 0xE);
            o.tex_override = s.u32(node + 0x28); o.tex_sel = s.s16(node + 0x2C);
            o.has_scale = (flags & 8u) != 0;
            std::memcpy(o.scale, scale, 12);
            o.depth = it.depth; o.local = local; o.mv_raw = m; o.model_view = m; o.world = scene::mat_concat(cam, m);
            if (s.ok(o.objdef, 0x8C)) {
                o.radius = s.f32(o.objdef + 4);
                const int32_t nl = s.i32(o.objdef + 8);
                if (nl > 0 && nl <= 4) {
                    o.lodrec = o.objdef + 0xC;
                    o.lod_flags = s.u32(o.lodrec + 4);
                    if (o.lod_flags & 8u) { o.path = scene::kPathMesh; o.mesh_type = int8_t(s.i32(o.lodrec + 0x1C)); }
                }
            }
            o.deferred = scene::alpha_deferred(flags, o.lod_flags, o.transparency, false);
            o.sort_key = scene::alpha_sort_key(m, flags);
            if (o.lodrec) out.push_back(o);
        }
        const uint32_t sib = s.u32(node + 0x20);
        if (sib && node != rig.player_node) stack.push_back({sib, it.parent, it.depth});
        const uint32_t child = s.u32(node + 0x1C);
        if (child) stack.push_back({child, m, uint16_t(it.depth + 1)});
    }
}

void stage_state(scene::FrameState& st) {
    // A lit gameplay frame of the castle (stream trailer-edit/take-castle_4p, first RAM key frame): shade globals
    // 0x80244EA0, gamma (*0x8021D404)+0x70. The light direction is the select stage's own (key light from the upper left).
    const float shade[8] = {382.5f, 102.0f, 255.0f, 102.0f, 255.0f, 255.0f, 0.0f, 255.0f};
    std::memcpy(st.shade, shade, sizeof shade);
    st.game_state = 0x400Au;
    st.screen_w = 512; st.screen_h = 384;
    st.fog_on = false; st.fog_mode_var = 0; st.clear_colour = 0;
    st.gamma[0] = st.gamma[1] = st.gamma[2] = 1.7f;
    st.light_intensity = 1.0f;
    st.model_count = 0;
}

} // namespace gdl::select3d
