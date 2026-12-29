#pragma once
#include "arcade_options.h"
#include "console_play.h"
#include <cstring>

namespace gdl::arcade {
// DL 2.52: EEPROM descriptor 0x8013DF68[0x1E] = 0x1CC80. Eight nibbles
// starting at nibble 100 in the guest mirror (src/os/eeprom.c, 0x800CAF68).
// Only read that mirror. The PC profile owns the overrides, never the board.
constexpr uint32_t kCabinet=0x8020D7C0u+50u;
constexpr uint32_t kDifficulty=0x8021CBDCu,kPace=0x8021CC60u,kRealm=0x80191DF8u,kRealms=0x801543E0u;
constexpr uint32_t kNoBlood=0x8021CC70u,kCodes=0x8021CC64u;
constexpr uint32_t kPeriods=0x80152EACu,kElapsed=0x908u,kPeriod=0x90Cu;

// Effect initialization also caches a death flash texture. Resolve it like
// TexmodFind (0x8006F384) when switching in an already loaded world.
inline void refresh_death_flash(const console::Ram &ram,bool blood){
    constexpr uint32_t weapons=0x8021CD90u,flash=0x8022FE90u;
    const uint32_t file=ram.u32(weapons);
    if(!file)return;
    const uint32_t entries=ram.u32(file+12),count=ram.u32(file+8);
    const size_t offset=entries&0x1FFFFFFFu;
    if(!entries||offset>=ram.size||count>(ram.size-offset)/0x58u)return;
    const char *name=blood?"DEATHBLOOD":"DEATHMAGIC";
    for(uint32_t i=0;i<count;++i){
        const uint32_t entry=entries+i*0x58u;
        if(std::strncmp(reinterpret_cast<const char*>(ram.data+offset+i*0x58u+4),name,32)==0){
            ram.put32(flash,ram.u32(entry+0x48u));
            return;
        }
    }
}

// Owned by the simulation thread. Remember which fields to release when an
// option returns to Cabinet, including a profile change or a party checkpoint.
struct LiveOptions {
    uint32_t active=0;
    void apply(const console::Ram &ram,Overrides next){
        const uint32_t cabinet=ram.u32(kCabinet);
        cabinet_display.store(cabinet&0x00C3467Fu,std::memory_order_relaxed);
        const uint32_t managed=active|next.mask;
        active=next.mask;
        if(!managed)return;
        const uint32_t old=ram.u32(console::kMainOptions);
        const uint32_t desired=(cabinet&~next.mask)|next.bits;
        const uint32_t changed=(old^desired)&managed;
        if(!changed)return;
        const uint32_t word=old^changed;
        ram.put32(console::kMainOptions,word);

        // GameInit caches these fields. WorldRealmBonusSet adds the current
        // realm's signed modifier to the base used by enemy AI and player pace.
        if(changed&7u){
            const uint32_t base=(word&7u)+1u,realm=ram.u32(kRealm);
            ram.put32(kDifficulty,base);
            if(realm<13u)ram.put32(kPace,base+ram.u32(kRealms+realm*0x2Cu+0x18u));
        }
        if(changed&0x40u){
            ram.put32(kNoBlood,(word>>6)&1u);
            refresh_death_flash(ram,(word&0x40u)==0);
        }
        if(changed&0xC00000u)ram.put32(kCodes,(word>>22)&3u);

        // PlayerStart copies the period. Give existing heroes a fresh interval
        // on a speed change, never reset a running timer on repeated polls.
        if(changed&0x600u){
            const uint32_t period=ram.u8(kPeriods+((word>>9)&3u));
            const uint32_t joined=ram.u32(console::kInGame);
            for(int p=0;p<4;++p)if(joined&(1u<<p)){
                ram.put32(console::record(p)+kPeriod,period);
                ram.put32(console::record(p)+kElapsed,0);
            }
        }
    }
};
} // namespace gdl::arcade
