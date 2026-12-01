#ifndef GDL_BOSS_PACE_H
#define GDL_BOSS_PACE_H
// Boss pace (settings boss_pace, Play style; 2026-12-01). Header only.
//
// CritterHurt (0x80098EB4, src/game/critter_hurt.c) multiplies every hit on a
// behaviour-kind-4 critter (the bosses) by the float table at 0x801570B8,
// indexed by players in play (0x8021D150). The arcade table is
// {1.0, 1.0, 0.5, 0.3, 0.2}: the team deals the same total damage however many
// heroes play (four even 20% less), so a lone hero, who also draws every
// attack, fights the longest. Bosses have 2000-3500 health (type +0xCC).
//
// The host rewrites the four player entries of that .data table on the
// simulation thread; "arcade" writes the original values back, so turning the
// option off restores the game exactly. Index 0 (nobody in play) is never
// touched. Network play always uses the arcade table (peers share no settings).
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>

namespace gdl::boss_pace {
constexpr uint32_t kPainScale=0x801570B8u;   // float[5], index = players in play
constexpr float kTables[3][4]={
    {1.0f,0.5f,0.3f,0.2f},     // arcade   team 1.0 / 1.0 / 0.9  / 0.8
    {2.0f,0.9f,0.55f,0.4f},    // balanced team 2.0 / 1.8 / 1.65 / 1.6
    {3.0f,1.25f,0.75f,0.55f},  // fast     team 3.0 / 2.5 / 2.25 / 2.2
};

inline uint8_t mode_of(const std::string &name){
    return name=="balanced"?1u:name=="fast"?2u:0u;
}

// Guest RAM is host-endian words from physical 0. Writes only entries that differ.
inline void apply(uint8_t *ram,size_t size,uint8_t mode){
    const size_t at=(kPainScale&0x1FFFFFFFu)+4u;   // entry 1 (one player)
    if(mode>2u||at+16u>size)return;
    for(int i=0;i<4;++i){
        float cur;std::memcpy(&cur,ram+at+size_t(i)*4u,4);
        if(cur!=kTables[mode][i])std::memcpy(ram+at+size_t(i)*4u,&kTables[mode][i],4);
    }
}
} // namespace gdl::boss_pace
#endif
