// CPU steps of texture preparation (SceneRenderer::Impl::prepare, scene_assets.inl), kept free of D3D12 so they can be
// checked against the reference loops and timed on their own.
//
// Class-scope snippet: scene_assets.inl includes it inside SceneRenderer::Impl (scene_renderer.cpp has the standard
// headers and <intrin.h> at file scope). A standalone user includes <algorithm>, <cstdint>, <cstring>, <vector> and
// <emmintrin.h> first and wraps it in a struct (scene_textures_tests.cpp).
//
// 2026-12-17 (build/agent_assets/bench/prep_split.cpp, 399 HD world pack images, mean 114 k texels, one core of the
// i9-13900KF): an HD world texture cost 24 ms of thread time per prepare: decode 6.5 (JPEG through WIC 15.0, WebP 3.6),
// mip chain 0.34, statistics 0.70, special-fx palette 1.26, de-lit estimate 13.4, then the de-lit copy's own mip chain
// 0.26 and a second statistics pass and palette 1.71 that nothing reads.
struct texprep {


    // One mip level from the one above: each texel is the rounded mean of a 2x2 block, (a + b + c + d + 2) / 4 per channel.
    // Floor-halving drops an unpaired edge texel; only a one-texel axis repeats its sample. Byte-identical to the scalar
    // loop prepare() used before 2026-12-17 (texprep_tests / the bench check every level).
    static void halve(const uint8_t* src, uint32_t lw, uint32_t lh, uint8_t* dst) {
        const uint32_t nw = std::max(1u, lw / 2), nh = std::max(1u, lh / 2);
        const size_t right = lw > 1 ? 4 : 0;
        for (uint32_t y = 0; y < nh; ++y) {
            const uint8_t* r0 = src + static_cast<size_t>(y) * 8 * lw;
            const uint8_t* r1 = r0 + (lh > 1 ? static_cast<size_t>(lw) * 4 : 0);
            uint8_t* o = dst + static_cast<size_t>(y) * nw * 4;
            uint32_t x = 0;
#if defined(__SSE2__) || defined(_M_X64)
            if (lw > 1) {
                // four output texels per step from 2 x 32 source bytes; 16-bit sums cannot overflow (4 x 255 + 2)
                const __m128i zero = _mm_setzero_si128(), two = _mm_set1_epi16(2);
                auto pair = [&](const uint8_t* a, const uint8_t* b) {
                    const __m128i ra = _mm_loadu_si128(reinterpret_cast<const __m128i*>(a));
                    const __m128i rb = _mm_loadu_si128(reinterpret_cast<const __m128i*>(b));
                    const __m128i lo = _mm_add_epi16(_mm_unpacklo_epi8(ra, zero), _mm_unpacklo_epi8(rb, zero));   // texels 0, 1
                    const __m128i hi = _mm_add_epi16(_mm_unpackhi_epi8(ra, zero), _mm_unpackhi_epi8(rb, zero));   // texels 2, 3
                    const __m128i s = _mm_add_epi16(_mm_add_epi16(_mm_unpacklo_epi64(lo, hi), _mm_unpackhi_epi64(lo, hi)), two);
                    return _mm_srli_epi16(s, 2);                                                                    // outputs 0, 1
                };
                for (; x + 4 <= nw; x += 4) {
                    const size_t a = static_cast<size_t>(x) * 8;
                    const __m128i first = pair(r0 + a, r1 + a), second = pair(r0 + a + 16, r1 + a + 16);
                    _mm_storeu_si128(reinterpret_cast<__m128i*>(o + x * 4), _mm_packus_epi16(first, second));
                }
            }
#endif
            for (; x < nw; ++x) {
                const size_t a = static_cast<size_t>(x) * 8, b = a + right;
                for (int c = 0; c < 4; ++c)
                    o[x * 4 + c] = static_cast<uint8_t>((static_cast<unsigned>(r0[a + c]) + r0[b + c] + r1[a + c] + r1[b + c] + 2) / 4);
            }
        }
    }

    // The smaller levels of a full mip chain: levels[0] stays empty (level zero is the caller's own texels), levels[k] is
    // level k, down to 1 x 1. Without mips only levels[0] exists.
    static void build_mips(const uint8_t* rgba, uint32_t w, uint32_t h, bool mips, std::vector<std::vector<uint8_t>>& levels) {
        levels.resize(1);
        levels[0].clear();
        uint32_t lw = w, lh = h;
        while (mips && (lw > 1 || lh > 1)) {
            const uint32_t nw = std::max(1u, lw / 2), nh = std::max(1u, lh / 2);
            std::vector<uint8_t> dst(static_cast<size_t>(nw) * nh * 4);
            halve(levels.size() == 1 ? rgba : levels.back().data(), lw, lh, dst.data());
            levels.push_back(std::move(dst));
            lw = nw; lh = nh;
        }
    }

    // Mean colour, emission-weighted colour and alpha classes of the largest level (the ray-traced lighting and the draw
    // classification read them from Tex).
    struct TexelStats {
        float avg[3] = {0.5f, 0.5f, 0.5f};
        float emitter_rgb[3] = {};
        float partial_share = 0.0f;
        uint8_t max_alpha = 255;
        bool cutout = false;
        bool opaque = false;
    };
    // Integer sums as before (order-free, so exact); blocks of 256 texels accumulate in 32 bits (the largest per-texel
    // emission term is 255 x 65025, x 256 still fits) so the loop vectorises.
    static TexelStats texel_stats(const uint8_t* rgba, size_t n_px) {
        TexelStats out;
        uint64_t emission[3]{}, emission_weight = 0, sum[3]{}, holes = 0, translucent = 0, partial = 0;
        uint8_t max_a = 0;
        for (size_t i0 = 0; i0 < n_px; i0 += 256) {
            const size_t end = std::min(n_px, i0 + 256);
            uint32_t e0 = 0, e1 = 0, e2 = 0, ew = 0, s0 = 0, s1 = 0, s2 = 0, ho = 0, tr = 0, pa = 0;
            uint8_t ma = 0;
            for (size_t i = i0; i < end; ++i) {
                const uint8_t* q = rgba + i * 4;
                const uint32_t r = q[0], g = q[1], b = q[2], a = q[3];
                s0 += r; s1 += g; s2 += b;
                const uint32_t weight = a * std::max(r, std::max(g, b));
                ew += weight;
                e0 += r * weight; e1 += g * weight; e2 += b * weight;
                ho += a < 128; tr += a != 255; pa += a >= 8 && a <= 247;
                ma = std::max<uint8_t>(ma, static_cast<uint8_t>(a));
            }
            emission[0] += e0; emission[1] += e1; emission[2] += e2; emission_weight += ew;
            sum[0] += s0; sum[1] += s1; sum[2] += s2; holes += ho; translucent += tr; partial += pa;
            max_a = std::max(max_a, ma);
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

    // 128-bit content hash of a byte block (texels), for the derived-texture disk cache key. Two independent 64-bit lanes
    // of a folded 64 x 64 -> 128 multiply over 16-byte words; not cryptographic, but the inputs are the decoded pack art, not
    // chosen by an adversary.
    struct Hash128 {
        uint64_t lo = 0, hi = 0;
        bool operator==(const Hash128& o) const { return lo == o.lo && hi == o.hi; }
    };
    static uint64_t fold_mul(uint64_t a, uint64_t b) {
        const unsigned __int128 r = static_cast<unsigned __int128>(a) * b;
        return static_cast<uint64_t>(r) ^ static_cast<uint64_t>(r >> 64);
    }
    static Hash128 hash_bytes(const void* data, size_t n, uint64_t seed) {
        constexpr uint64_t k0 = 0xa0761d6478bd642full, k1 = 0xe7037ed1a0b428dbull, k2 = 0x8ebc6af09c88c6e3ull, k3 = 0x589965cc75374cc3ull;
        const uint8_t* p = static_cast<const uint8_t*>(data);
        // four lanes over 32-byte blocks (the multiplies of a block are independent); about 0.3 ms per MB, measured 2026-12-17
        uint64_t a = seed ^ k0, b = ~seed ^ k3, c = seed ^ k1 ^ k2, d = ~seed ^ k0 ^ k1;
        size_t i = 0;
        for (; i + 32 <= n; i += 32) {
            uint64_t x[4];
            std::memcpy(x, p + i, 32);
            a = fold_mul(x[0] ^ k1, x[1] ^ a);
            b = fold_mul(x[1] ^ k2, x[0] ^ b ^ k0);
            c = fold_mul(x[2] ^ k1, x[3] ^ c ^ k3);
            d = fold_mul(x[3] ^ k2, x[2] ^ d);
        }
        uint64_t tail[4] = {0, 0, 0, 0};
        std::memcpy(tail, p + i, n - i);
        a = fold_mul(tail[0] ^ k1 ^ n, tail[1] ^ a);
        b = fold_mul(tail[1] ^ k2, tail[0] ^ b ^ n);
        c = fold_mul(tail[2] ^ k1 ^ c, tail[3] ^ k3 ^ n);
        d = fold_mul(tail[3] ^ k2, tail[2] ^ d ^ k0);
        a = fold_mul(a ^ c, b ^ k2);
        b = fold_mul(b ^ d, a ^ k3);
        return {fold_mul(a ^ k3, b ^ k1), fold_mul(b ^ k0, a ^ k2 ^ n)};
    }
    static Hash128 hash_combine(Hash128 h, const void* data, size_t n) {
        const Hash128 d = hash_bytes(data, n, h.lo ^ fold_mul(h.hi, 0x9e3779b97f4a7c15ull));
        return {d.lo ^ h.hi, d.hi ^ h.lo};
    }
};   // struct texprep
