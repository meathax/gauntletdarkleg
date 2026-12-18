#pragma once
// Per-slot state of the arcade's passport files (src/ui/hiscore.h and src/game/passport.c).
#include "console_play.h"

namespace gdl::passport {
constexpr uint32_t kStamp=0x801930E8u, kUsed=0x801930F8u, kCount=0x80193100u;
constexpr uint32_t kLetter=0x80193610u, kRecords=0x80193618u, kRecordBytes=0x2B00u;
constexpr uint32_t kEntry=0x8019EA18u, kEntries=1000u, kEntryBytes=11u;
constexpr uint32_t kCodeFlag=0x214u;

// The first initial selects the file. The entry stores the other two initials,
// the three code bytes, a stamp and the low 16 bits of the block's byte sum.
inline uint32_t entry_for(const console::Ram &ram,int slot){
    if(slot<0||slot>=4)return 0;
    const uint32_t p=uint32_t(slot),rec=console::record(slot);
    const uint32_t entry=ram.u32(kEntry+p*4);
    const auto letter=ram.u8(rec+console::kInitials);
    if(entry>=kEntries||letter<'A'||letter>'Z'||ram.u8(kLetter+p)!=letter)return 0;
    const uint32_t at=kRecords+p*kRecordBytes+8+entry*kEntryBytes;
    for(unsigned i=0;i<2;++i)
        if(ram.u8(at+i)!=ram.u8(rec+console::kInitials+1+i))return 0;
    for(unsigned i=0;i<3;++i){
        const auto digit=ram.u8(rec+console::kCode+i);
        const int mark=i==0&&ram.u16(rec+kCodeFlag)?0x11:0;
        if(digit<'0'||digit>'9'||ram.u8(at+2+i)!=digit+mark)return 0;
    }
    return at;
}

inline bool committed(const console::Ram &ram,int slot,const std::vector<uint8_t> &block){
    const uint32_t entry=entry_for(ram,slot);
    if(!entry)return false;
    unsigned sum=0;
    for(uint8_t byte:block)sum+=byte;
    return (sum&0xFFFFu)==(uint32_t(ram.u8(entry+9))<<8|ram.u8(entry+10));
}
}
