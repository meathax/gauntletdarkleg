#pragma once
#include "settings.h"
#include <atomic>

namespace gdl::arcade {
// Simulation thread -> menu. Only the option bits shown by the menu are published.
inline constexpr uint32_t unknown=UINT32_MAX;
inline std::atomic<uint32_t> cabinet_display{unknown};
// DL 2.52 Game Options at 0x80125E20. Each list is in cabinet order:
// its zero-based index is the value stored at the given shift in adjustment 0x1E.
struct Option {
    const char *key;
    std::string PcSettings::*member;
    unsigned shift,mask;
    const char *label,*help;
    std::vector<const char*> values;
    std::vector<std::string> names;
};
inline const std::vector<Option> &options(){
    static const std::vector<Option> rows={
        {"arcade_health_drain",&PcSettings::arcade_health_drain,9,3,"Health drain",
         "Lose health over time. Off stops the timer for all heroes. Enemies and traps still hurt.",
         {"off","slow","normal","fast"},{"Off","Slow","Normal","Fast"}},
        {"arcade_difficulty",&PcSettings::arcade_difficulty,0,7,"Difficulty",
         "Set the base difficulty. Each realm still adds its own adjustment.",
         {"1","2","3","4","5","6","7","8"},{"1 Easiest","2","3 Easy","4","5 Medium","6","7 Hard","8 Hardest"}},
        {"arcade_health_per_credit",&PcSettings::arcade_health_per_credit,3,7,"Health per credit",
         "Health gained per credit or top-up. In free play this also sets how much gold a top-up costs.",
         {"300","400","500","600","700","800","900","1000"},{"300","400","500","600","700","800","900","1000"}},
        {"arcade_blood",&PcSettings::arcade_blood,6,1,"Arcade blood",
         "Show the original blood effects. Enhanced Blood & Guts has its own setting under Effects.",
         {"on","off"},{"On","Off"}},
        {"arcade_reduce_hints",&PcSettings::arcade_reduce_hints,14,1,"Reduce hints",
         "Skip optional arcade hints. Turn on On-screen notifications in Gameplay to see hint banners.",
         {"off","on"},{"Off","On"}},
        {"arcade_codes",&PcSettings::arcade_codes,22,3,"Codes enabled",
         "Allow arcade secret codes. The extra heroes on the Cheats tab have a separate setting.",
         {"none","some","all"},{"None","Some","All"}},
        {"arcade_attract_audio",&PcSettings::arcade_attract_audio,16,3,"Attract audio",
         "How often the arcade title sequence plays sound. Set Title audio to Arcade attract in Audio to hear it.",
         {"never","rarely","often","always"},{"Never","Rarely","Often","Always"}},
    };
    return rows;
}

struct Overrides {uint32_t mask=0,bits=0;};
inline Overrides encode(const PcSettings &settings){
    Overrides result;
    for(const auto &o:options()){
        const auto &value=settings.*o.member;
        if(value=="cabinet")continue;
        for(unsigned i=0;i<o.values.size();++i)if(value==o.values[i]){
            result.mask|=o.mask<<o.shift;
            result.bits|=i<<o.shift;
            break;
        }
    }
    return result;
}
} // namespace gdl::arcade
