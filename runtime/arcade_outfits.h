// SPDX-License-Identifier: BSD-3-Clause
#pragma once
#include <cstddef>
#include <cstdint>
#include <memory>
#include <vector>

namespace gdl::outfits {

// Immutable AARRGGBB mip chain, held through the last queued scanline using it.
struct Level {
    unsigned w, h;
    std::vector<uint32_t> pixels;
};
struct Image {
    unsigned lod;  // largest arcade mip, in Glide's 256-unit texture space
    std::vector<Level> levels;
};

// The simulation thread identifies the loaded outfits in guest RAM. The raster library
// also runs without the game (e.g. pixel fixtures), in which case lookup stays null.
void poll(const uint8_t* ram, size_t size);
void set_async(bool enabled);
void wait_idle();
void shutdown();
using Lookup = std::shared_ptr<const Image>(unsigned unit, uint32_t base, uint32_t mode, uint32_t tlod,
                                            uint32_t tmu_gen, const uint8_t* texels, size_t available, const uint32_t* ncc);
inline thread_local Lookup* lookup = nullptr;

} // namespace gdl::outfits
