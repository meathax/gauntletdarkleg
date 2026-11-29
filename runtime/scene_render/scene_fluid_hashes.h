#pragma once
// Content hashes (material_content_hash) of the world textures the material pack calls water or lava (profiles 16 and 18 of
// tools/materials/profiles.py), so that fluids are found without the pack too. Generated from materials/materials.json by
// tools/fluids/gen_fluid_hashes.py; keep in step with the pack.
#include <cstdint>
#include <algorithm>
#include <iterator>

namespace gdl::scene_render {
namespace fluid_hash {

inline constexpr uint64_t kWater[] = {
    0x025e760058ff3229ull, 0x0a024852a085bdf2ull, 0x0f6f901a8452cb95ull, 0x296d0e132428522full, 0x2a58a7be733aa7e7ull,
    0x2f50e49ed7587ba3ull, 0x3fa91cc58337ae0cull, 0x469688f8b5027c42ull, 0x51dfd1975a46baadull, 0x52a76cdf4b9c493aull,
    0x59986af22e2b8c32ull, 0x6769b586f2ec60abull, 0x68a00c3c248e7e6eull, 0x6bd52f30bb14ac63ull, 0x81fb122fa524d9f7ull,
    0x92d701f42e3d9c1bull, 0x9679349f42ca40eeull, 0x9aabcae9092a6580ull, 0x9b1f86b9ef3d204dull, 0xa956ba05bbcfd420ull,
    0xb7fec5ad47f8c2a1ull, 0xc176462b2943756aull, 0xc8e62fcf692d5bc6ull, 0xd3ff5149d1db93efull, 0xf3928f2df6f236d7ull,
    0xf684154adc2a2ff7ull, 0xfd47f15b5d0f13b2ull,
};

inline constexpr uint64_t kLava[] = {
    0x037a01c05668a0eaull, 0x357ea9bf438dbd9bull, 0x4e81daefa5accfcdull, 0x56370a70bf37226cull, 0x79ecebf3a247b3acull,
    0x932f0bf025b9764dull, 0x9c1c7112c23bdc0full, 0xa053eeb51872920eull, 0xc5be519aca285883ull,
};

inline bool in(const uint64_t* a, size_t n, uint64_t h) { return std::binary_search(a, a + n, h); }
inline bool is_water(uint64_t h) { return h && in(kWater, std::size(kWater), h); }
inline bool is_lava(uint64_t h) { return h && in(kLava, std::size(kLava), h); }

} // namespace fluid_hash
} // namespace gdl::scene_render
