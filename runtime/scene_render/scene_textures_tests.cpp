// Host checks of the texture preparation helpers (scene_textures_prep.h) and the derived-texture disk cache
// (scene_textures_cache.h). Exit code 0 = pass.
//   mips and statistics: byte- and bit-identical to the scalar loops prepare() used before 2026-12-17, on random texels
//   of awkward sizes (odd, one-texel axes, non-square);
//   cache: round trip, every rejection path (other key, damaged body, truncated file, other format version, other
//   magic), the disk budget, which other builds' folders are removed (only those not among the most recently used),
//   temporary files (a crash's old ones removed, a live writer's kept), close() dropping the queue (counted) and
//   close(drain) writing all of it even while the writer is still scanning a large folder.
#include "../perf_hub.h"
#include <windows.h>
#include <intrin.h>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <deque>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <random>
#include <string>
#include <thread>
#include <unordered_set>
#include <vector>
#include "shader_disk_cache.h"

namespace gdl::scene_render {
struct TexturePrep {
#include "scene_textures_prep.h"
#include "scene_textures_cache.h"
};
}  // namespace gdl::scene_render

using gdl::scene_render::TexturePrep;
using texprep = TexturePrep::texprep;
using Cache = TexturePrep::TextureDiskCache;

static int failures = 0;
#define CHECK(c) do { if (!(c)) { std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); ++failures; } } while (0)

// The loops of scene_assets.inl prepare() at 8027baa21.
static void ref_mips(const uint8_t* rgba, uint32_t w, uint32_t h, std::vector<std::vector<uint8_t>>& levels) {
    levels.assign(1, {});
    auto level_data = [&](size_t level) { return level ? levels[level].data() : rgba; };
    uint32_t lw = w, lh = h;
    while (lw > 1 || lh > 1) {
        const uint32_t nw = std::max(1u, lw / 2), nh = std::max(1u, lh / 2);
        const uint8_t* src = level_data(levels.size() - 1);
        std::vector<uint8_t> dst(static_cast<size_t>(nw) * nh * 4);
        const size_t right = lw > 1 ? 4 : 0;
        for (uint32_t y = 0; y < nh; ++y) {
            const uint8_t* r0 = src + static_cast<size_t>(y) * 8 * lw;
            const uint8_t* r1 = r0 + (lh > 1 ? static_cast<size_t>(lw) * 4 : 0);
            uint8_t* o = dst.data() + static_cast<size_t>(y) * nw * 4;
            for (uint32_t x = 0; x < nw; ++x) {
                const size_t a = static_cast<size_t>(x) * 8, b = a + right;
                for (int c = 0; c < 4; ++c)
                    o[x * 4 + c] = static_cast<uint8_t>((static_cast<unsigned>(r0[a + c]) + r0[b + c] + r1[a + c] + r1[b + c] + 2) / 4);
            }
        }
        levels.push_back(std::move(dst));
        lw = nw; lh = nh;
    }
}
static texprep::TexelStats ref_stats(const uint8_t* rgba, uint32_t w, uint32_t h) {
    texprep::TexelStats out;
    uint64_t emission[3]{}, emission_weight = 0;
    uint64_t sum[3] = {0, 0, 0}, holes = 0, translucent = 0, partial = 0;
    uint8_t max_a = 0;
    const size_t n_px = static_cast<size_t>(w) * h;
    for (size_t i = 0; i < n_px; ++i) {
        const uint8_t* q = rgba + i * 4;
        sum[0] += q[0]; sum[1] += q[1]; sum[2] += q[2];
        const unsigned weight = q[3] * std::max({q[0], q[1], q[2]});
        emission_weight += weight;
        for (int c = 0; c < 3; ++c) emission[c] += q[c] * weight;
        holes += q[3] < 128;
        translucent += q[3] != 255;
        partial += q[3] >= 8 && q[3] <= 247;
        if (q[3] > max_a) max_a = q[3];
    }
    out.partial_share = n_px ? static_cast<float>(partial) / static_cast<float>(n_px) : 0.0f;
    out.max_alpha = n_px ? max_a : 255u;
    if (emission_weight)
        for (int c = 0; c < 3; ++c) out.emitter_rgb[c] = float(emission[c]) / (255.f * emission_weight);
    if (n_px) for (int c = 0; c < 3; ++c) out.avg[c] = static_cast<float>(sum[c]) / (255.0f * n_px);
    out.cutout = holes != 0;
    out.opaque = n_px != 0 && translucent == 0;
    return out;
}
static bool same(const texprep::TexelStats& a, const texprep::TexelStats& b) {
    return std::memcmp(a.avg, b.avg, sizeof(a.avg)) == 0 && std::memcmp(a.emitter_rgb, b.emitter_rgb, sizeof(a.emitter_rgb)) == 0 &&
           std::memcmp(&a.partial_share, &b.partial_share, sizeof(float)) == 0 && a.max_alpha == b.max_alpha && a.cutout == b.cutout &&
           a.opaque == b.opaque;
}

static void test_mips_and_stats() {
    std::mt19937 rng(1234);
    const uint32_t sizes[][2] = {{1, 1}, {1, 7}, {7, 1}, {2, 2}, {3, 5}, {5, 3}, {8, 8}, {9, 9}, {16, 3}, {17, 33}, {31, 64},
                                 {64, 64}, {100, 37}, {128, 512}, {255, 257}, {256, 256}, {1024, 16}, {13, 1024}};
    for (const auto& s : sizes) {
        for (int pattern = 0; pattern < 4; ++pattern) {
            std::vector<uint8_t> t(static_cast<size_t>(s[0]) * s[1] * 4);
            for (size_t i = 0; i < t.size(); ++i) {
                const uint8_t r = static_cast<uint8_t>(rng());
                // 0 random, 1 opaque, 2 extremes (sums near the 16-bit and 32-bit limits), 3 hard cut-out
                t[i] = pattern == 0 ? r : pattern == 1 ? ((i & 3) == 3 ? 255 : r) : pattern == 2 ? ((r & 1) ? 255 : 0)
                                                                                          : ((i & 3) == 3 ? ((r & 1) ? 255 : 0) : r);
            }
            std::vector<std::vector<uint8_t>> a, b;
            ref_mips(t.data(), s[0], s[1], a);
            texprep::build_mips(t.data(), s[0], s[1], true, b);
            CHECK(a.size() == b.size());
            for (size_t l = 1; l < std::min(a.size(), b.size()); ++l) CHECK(a[l] == b[l]);
            texprep::build_mips(t.data(), s[0], s[1], false, b);
            CHECK(b.size() == 1 && b[0].empty());
            CHECK(same(ref_stats(t.data(), s[0], s[1]), texprep::texel_stats(t.data(), t.size() / 4)));
        }
    }
    // all-white opaque: the largest emission terms in every 256-texel block (32-bit block sums at their limit)
    std::vector<uint8_t> white(512 * 512 * 4, 255);
    CHECK(same(ref_stats(white.data(), 512, 512), texprep::texel_stats(white.data(), 512 * 512)));
    CHECK(same(ref_stats(white.data(), 0, 0), texprep::texel_stats(white.data(), 0)));
}

static void test_hash() {
    std::vector<uint8_t> a(4096 + 7);
    for (size_t i = 0; i < a.size(); ++i) a[i] = static_cast<uint8_t>(i * 131u + 7u);
    const texprep::Hash128 h = texprep::hash_bytes(a.data(), a.size(), 5);
    CHECK(h == texprep::hash_bytes(a.data(), a.size(), 5));
    CHECK(!(h == texprep::hash_bytes(a.data(), a.size(), 6)));
    CHECK(!(h == texprep::hash_bytes(a.data(), a.size() - 1, 5)));
    std::unordered_set<uint64_t> seen;
    for (size_t i = 0; i < a.size(); ++i) {            // every single-bit change of the first byte and one per byte after
        std::vector<uint8_t> b = a;
        b[i] ^= static_cast<uint8_t>(1u << (i & 7));
        const texprep::Hash128 g = texprep::hash_bytes(b.data(), b.size(), 5);
        CHECK(!(g == h));
        seen.insert(g.lo);
    }
    CHECK(seen.size() == a.size());
    const uint32_t extra = 1;
    CHECK(!(texprep::hash_combine(h, &extra, 4) == h));
}

static void wait_idle(Cache& c) {
    for (int i = 0; i < 2000 && !c.idle(); ++i) std::this_thread::sleep_for(std::chrono::milliseconds(1));
}

// a file written `ago` before now
static void write_aged(const std::filesystem::path& p, const char* text, std::chrono::minutes ago) {
    std::ofstream(p) << text;
    std::error_code ec;
    std::filesystem::last_write_time(p, std::filesystem::file_time_type::clock::now() - ago, ec);
}
static uint64_t gtx_bytes(const std::filesystem::path& dir, size_t* count = nullptr) {
    uint64_t total = 0;
    size_t n = 0;
    for (const auto& e : std::filesystem::directory_iterator(dir))
        if (e.path().extension() == ".gtx") { total += e.file_size(); ++n; }
    if (count) *count = n;
    return total;
}

static void test_cache(const std::filesystem::path& base) {
    using namespace std::chrono_literals;
    std::error_code ec;
    std::filesystem::remove_all(base, ec);
    const std::filesystem::path tex = base / "textures";
    const std::string root = tex.string();
    // other builds: used 1 h, 2 h, 3 h and 30 days ago, and one without a last_used file; a folder that is no stamp
    const char* other[] = {"1111111111111111", "2222222222222222", "3333333333333333", "4444444444444444", "00112233aabbccdd"};
    const std::chrono::minutes used_ago[] = {60min, 120min, 180min, 30 * 24 * 60min};
    for (int i = 0; i < 5; ++i) {
        std::filesystem::create_directories(tex / other[i], ec);
        std::ofstream(tex / other[i] / "x.gtx") << "old";
        if (i < 4) write_aged(tex / other[i] / "last_used", "x", used_ago[i]);
    }
    std::filesystem::create_directories(tex / "keepme_not_a_stamp", ec);
    // this build's folder: a temporary file a crash left an hour ago, and one a live writer is writing now
    const std::filesystem::path mine = tex / "0123456789abcdef";
    std::filesystem::create_directories(mine, ec);
    write_aged(mine / "a.gtx.tmp12_3", "partial", 60min);
    write_aged(mine / "b.gtx.tmp13_4", "partial", 0min);
    {
        Cache c(root, "0123456789abcdef", 1 << 20);
        CHECK(c.ok());
        wait_idle(c);
        CHECK(c.idle());
        // the two most recently used other builds stay (they may be run in turn with this one); the rest go
        CHECK(std::filesystem::exists(tex / other[0]) && std::filesystem::exists(tex / other[1]));
        CHECK(!std::filesystem::exists(tex / other[2]) && !std::filesystem::exists(tex / other[3]) && !std::filesystem::exists(tex / other[4]));
        CHECK(std::filesystem::exists(tex / "keepme_not_a_stamp"));
        CHECK(std::filesystem::exists(mine / "last_used"));
        CHECK(!std::filesystem::exists(mine / "a.gtx.tmp12_3"));
        CHECK(std::filesystem::exists(mine / "b.gtx.tmp13_4"));
        const texprep::Hash128 k1{1, 2}, k2{3, 4};
        std::vector<uint8_t> payload(1000);
        for (size_t i = 0; i < payload.size(); ++i) payload[i] = static_cast<uint8_t>(i);
        c.store(k1, {9, 8, 7}, payload.data(), payload.size());
        c.store(k2, {1}, nullptr, 0);
        wait_idle(c);
        CHECK(c.written() == 2);
        std::vector<uint8_t> meta, body;
        CHECK(c.load(k1, meta, body) && meta == std::vector<uint8_t>({9, 8, 7}) && body == payload);
        CHECK(c.load(k2, meta, body) && meta == std::vector<uint8_t>({1}) && body.empty());
        CHECK(!c.load(texprep::Hash128{5, 6}, meta, body));
        // damage: a changed body byte, a truncated file, a file of another key under this key's name, another format
        // version, another magic (the body hash still matches in the last two)
        const auto f1 = mine / "00000000000000020000000000000001.gtx";
        const auto f2 = mine / "00000000000000040000000000000003.gtx";
        CHECK(std::filesystem::exists(f1) && std::filesystem::exists(f2));
        std::string bytes;
        { std::ifstream in(f1, std::ios::binary); bytes.assign(std::istreambuf_iterator<char>(in), {}); }
        std::string bad = bytes; bad[bad.size() - 10] ^= 1;
        { std::ofstream out(f1, std::ios::binary); out << bad; }
        CHECK(!c.load(k1, meta, body));
        { std::ofstream out(f1, std::ios::binary); out << bytes.substr(0, bytes.size() - 1); }
        CHECK(!c.load(k1, meta, body));
        std::filesystem::copy_file(f2, f1, std::filesystem::copy_options::overwrite_existing, ec);
        CHECK(!c.load(k1, meta, body));
        bad = bytes; bad[4] = static_cast<char>(Cache::kFormat + 1);       // header: uint32 magic, uint32 format, ...
        { std::ofstream out(f1, std::ios::binary); out << bad; }
        CHECK(!c.load(k1, meta, body));
        bad = bytes; bad[0] ^= 0x20;
        { std::ofstream out(f1, std::ios::binary); out << bad; }
        CHECK(!c.load(k1, meta, body));
        CHECK(c.rejected() == 5);
        { std::ofstream out(f1, std::ios::binary); out << bytes; }          // the original loads again
        CHECK(c.load(k1, meta, body) && body == payload);
        // budget: 1 MiB, entries of 300 KB: the oldest go first
        std::vector<uint8_t> big(300 * 1024, 1);
        for (uint64_t i = 0; i < 6; ++i) { c.store(texprep::Hash128{100 + i, 0}, {}, big.data(), big.size()); wait_idle(c); }
        CHECK(gtx_bytes(mine) <= (1u << 20));
        CHECK(!c.load(texprep::Hash128{100, 0}, meta, body));
        CHECK(c.load(texprep::Hash128{105, 0}, meta, body) && body == big);
    }
    {
        // a second build: the first build is now the most recently used other build, so its folder stays (two builds run
        // in turn keep each other's entries); of the older ones only one more stays
        Cache c(root, "fedcba9876543210", 64 << 20);
        wait_idle(c);
        CHECK(std::filesystem::exists(mine / "00000000000000000000000000000069.gtx"));   // key {105, 0}
        CHECK(std::filesystem::exists(tex / other[0]) && !std::filesystem::exists(tex / other[1]));
        // close() returns promptly and drops what is still queued: every entry is written or counted as dropped, the
        // folder holds exactly the written ones, and a store after close() is ignored
        std::vector<uint8_t> big(1 << 20, 2);
        for (uint64_t i = 0; i < 50; ++i) c.store(texprep::Hash128{i, 9}, {}, big.data(), big.size());
        const auto t0 = std::chrono::steady_clock::now();
        c.close();
        CHECK(std::chrono::steady_clock::now() - t0 < 5s);
        CHECK(c.written() + c.dropped() == 50);
        size_t files = 0;
        gtx_bytes(tex / "fedcba9876543210", &files);
        CHECK(files == c.written());
        c.store(texprep::Hash128{77, 9}, {}, big.data(), big.size());
        CHECK(c.written() + c.dropped() == 50);
        CHECK(!std::filesystem::exists(tex / "fedcba9876543210" / "0000000000000009000000000000004d.gtx"));   // key {77, 9}
    }
    {
        // close(drain_ms) writes everything queued, also when it comes while the writer is still scanning its folder
        // (3000 entries here); before 2026-12-17 the drain waited for the scan and could run out of time
        const std::filesystem::path third = tex / "abcdefabcdefabcd";
        std::filesystem::create_directories(third, ec);
        char name[48];
        for (int i = 0; i < 3000; ++i) {
            std::snprintf(name, sizeof(name), "%032x.gtx", 0x100000 + i);
            std::ofstream(third / name) << "x";
        }
        Cache c(root, "abcdefabcdefabcd", uint64_t(1) << 30);
        std::vector<uint8_t> small(4096, 5);
        for (uint64_t i = 0; i < 20; ++i) c.store(texprep::Hash128{i, 11}, {}, small.data(), small.size());
        c.close(10000);
        CHECK(c.written() == 20 && c.dropped() == 0);
        Cache d(root, "abcdefabcdefabcd", uint64_t(1) << 30);
        std::vector<uint8_t> meta, body;
        CHECK(d.load(texprep::Hash128{19, 11}, meta, body) && body == small);
    }
    std::filesystem::remove_all(base, ec);
}

int main(int argc, char** argv) {
    test_mips_and_stats();
    test_hash();
    const std::filesystem::path dir = argc > 1 ? std::filesystem::path(argv[1]) : std::filesystem::temp_directory_path() / "gdl_scene_textures_tests";
    test_cache(dir);
    if (failures) { std::fprintf(stderr, "%d failures\n", failures); return 1; }
    std::printf("scene_textures_tests: all passed\n");
    return 0;
}
