// SPDX-License-Identifier: BSD-3-Clause
// The new performances (runtime/scene/hero_perform.h) on the heroes this store builds: the select screen and the studio tools.
#include "hero_rig.h"
#include "hero_perform.h"

#include <cstring>

namespace gdl::select3d {

bool HeroStore::perform(scene::HeroPerformer& performer, unsigned slot, HeroRig& rig, const scene::HeroClock& clock) {
    if (clock.seq < 0 || clock.seq >= int(rig.seqs.size())) return false;
    std::vector<uint32_t> list;
    list.reserve(rig.nodes.size());
    for (const auto& nd : rig.nodes) list.push_back(nd.mbnode);
    performer.begin();
    const scene::HeroTree tree{rig.player_node, list.data(), unsigned(list.size()), rig.cls, rig.colour, rig.weapon_node};
    if (rig.weapon_node) {                             // no clip moves it, so the last picture's correction would still be there
        const Mat34 rest{1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0};
        std::memcpy(p(rig.weapon_node + 0x3C), rest.data(), 48);
    }
    const bool own = performer.play(guest(), slot, tree, clock, rig.seqs[size_t(clock.seq)].name.c_str());
    if (rig.weapon_node) list.push_back(rig.weapon_node);
    for (const uint32_t node : list)
        if (const Mat34* m = performer.local_of(node)) std::memcpy(p(node + 0x3C), m->data(), 48);
    if (!own) return false;
    // The fitted outfits correct single arcade clips by their number; a performance needs none of that.
    for (uint32_t k = 0; k < 4; ++k) {
        const uint32_t record = 0x8021E3F0u + k * 0x964u;
        if (r32(record + 0x0C) != rig.player_node) continue;
        const int16_t none = -1;
        std::memcpy(p(record + 0x6E), &none, sizeof none);
    }
    return true;
}

} // namespace gdl::select3d
