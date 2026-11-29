// SPDX-License-Identifier: BSD-3-Clause
// Gauntlet Dark Legacy polling charges from MAME 0.289, Aaron Giles.
#pragma once
#include <array>
#include <cstdint>

namespace gdl {
struct MameHotspot {
    uint32_t pc;
    uint32_t opcode;
    uint32_t extra_cycles;
};

// The caller must select the explicit optional profile. This pure lookup does
// not execute instructions, advance time, alter CPU state, or enable itself.
// Match the original virtual PC exactly: KSEG1 aliases do not match MAME's
// desc->pc comparison. A changed instruction word also receives no charge.
uint32_t mame_gauntdl_hotspot_cycles(uint32_t pc, uint32_t opcode) noexcept;
const std::array<MameHotspot, 4>& mame_gauntdl_hotspots() noexcept;
}
