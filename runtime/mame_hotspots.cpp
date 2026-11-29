// SPDX-License-Identifier: BSD-3-Clause
// Adapted hotspot definitions/lookup rule: Copyright Aaron Giles.
// Pinned MAME 0.289 vegas.cpp:2724-2731 and mips3drc.cpp:1337-1346.
// Provenance and license: third_party/mame_hotspots/.
#include "mame_hotspots.h"
#include <array>

namespace gdl {
namespace {
constexpr std::array<MameHotspot, 4> hotspots{{
    {0x800158B8u, 0x8CC3CC40u, 250u},
    {0x800158ECu, 0x3C0C8022u, 250u},
    {0x800D40C0u, 0x8FA2004Cu, 250u},
    {0x800D4038u, 0x8FA20024u, 250u},
}};
}

uint32_t mame_gauntdl_hotspot_cycles(uint32_t pc, uint32_t opcode) noexcept {
    // Like the pinned DRC, this is unconditional once the PC and opcode match.
    // In particular, the final polling iteration is charged as well. Testing
    // a register value or suppressing a store would change the source rule.
    switch (pc) {
        case hotspots[0].pc: return opcode == hotspots[0].opcode ? hotspots[0].extra_cycles : 0u;
        case hotspots[1].pc: return opcode == hotspots[1].opcode ? hotspots[1].extra_cycles : 0u;
        case hotspots[2].pc: return opcode == hotspots[2].opcode ? hotspots[2].extra_cycles : 0u;
        case hotspots[3].pc: return opcode == hotspots[3].opcode ? hotspots[3].extra_cycles : 0u;
        default: return 0u;
    }
}

const std::array<MameHotspot, 4>& mame_gauntdl_hotspots() noexcept { return hotspots; }
}
