#pragma once
#include "settings.h"

namespace gdl {
// A bit per player slot (offline play; a party has no AI companions). Never edit a human's
// saved choice just because they are currently playing in that slot.
struct CompanionParty {
    unsigned reserved;
    inline static constexpr std::string PcSettings::*slots[]={
        &PcSettings::companion_p1,&PcSettings::companion_p2,
        &PcSettings::companion_p3,&PcSettings::companion_p4};

    bool available(unsigned i) const {return i<4&&!(reserved&(1u<<i));}
    unsigned capacity() const {
        unsigned n=0;
        for(unsigned i=0;i<4;++i)if(available(i))++n;
        return n;
    }
    bool assigned(const PcSettings &s,unsigned i) const {
        return available(i)&&s.*slots[i]!="off";
    }
    unsigned count(const PcSettings &s) const {
        unsigned n=0;
        for(unsigned i=0;i<4;++i)if(assigned(s,i))++n;
        return n;
    }
    void toggle(PcSettings &s,unsigned i) const {
        if(available(i))s.*slots[i]=assigned(s,i)?"off":"auto";
    }
    int next(const PcSettings &s) const {
        for(unsigned i=0;i<4;++i)if(available(i)&&s.*slots[i]=="off")return int(i);
        return -1;
    }
    void recruit(PcSettings &s,bool fill) const {
        for(int i=next(s);i>=0;i=next(s)){
            s.*slots[i]="auto";
            if(!fill)break;
        }
    }
    void dismiss(PcSettings &s) const {
        for(unsigned i=0;i<4;++i)if(available(i))s.*slots[i]="off";
    }
};
}
