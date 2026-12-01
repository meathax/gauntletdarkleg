// Gold progress text: see gold_progress.h.
#include "gold_progress.h"
#include <algorithm>

namespace gdl::gold_progress {
namespace {
constexpr const char *kDot="  \xC2\xB7  ";   // a middle dot between parts, as the Load Game rows already use
}

std::string grouped(uint64_t n) {
    std::string digits=std::to_string(n),out;
    for(size_t i=0;i<digits.size();++i) {
        if(i&&(digits.size()-i)%3==0)out+=',';
        out+=digits[i];
    }
    return out;
}

Progress of(uint64_t hoard,int cleared) {
    Progress p;
    p.hoard=hoard;
    p.rank=treasury::rank_of(hoard);
    p.floor=treasury::kRankGold[p.rank];
    p.next=treasury::next_rank_gold(hoard);
    p.fraction=p.next>p.floor?float(double(hoard-p.floor)/double(p.next-p.floor)):1.0f;
    p.fraction=std::clamp(p.fraction,0.0f,1.0f);
    p.cleared=std::clamp(cleared,0,treasury::kLevels);
    return p;
}
Progress of_hero(const std::string &name,const std::string &code) {
    return of(treasury::hoard(name,code),treasury::cleared_count(name,code));
}

std::string hoard_text(const Progress &p,bool short_form) {
    if(!p.next)return "Hoard "+grouped(p.hoard)+(short_form?std::string():std::string(kDot)+"every rank reached");
    std::string s="Hoard "+grouped(p.hoard)+" / "+grouped(p.next);
    if(!short_form)s+=std::string(" to ")+treasury::rank_name(p.rank+1);
    return s;
}
std::string levels_text(const Progress &p,bool short_form) {
    return short_form?std::to_string(p.cleared)+"/"+std::to_string(p.levels)+" levels"
                     :std::to_string(p.cleared)+" of "+std::to_string(p.levels)+" levels cleared";
}
std::string line(const Progress &p,Detail detail) {
    const std::string rank=treasury::rank_name(p.rank);
    switch(detail) {
    case Detail::Full: return rank+kDot+hoard_text(p,false)+kDot+levels_text(p,false);
    case Detail::Short: return rank+kDot+hoard_text(p,true)+kDot+levels_text(p,true);
    case Detail::Tight: break;
    }
    return rank+kDot+levels_text(p,true);
}

std::vector<Row> bounty_rows(const gold::BountyNote &n) {
    std::vector<Row> rows;
    const auto &b=n.parts;
    if(b.clear>0)rows.push_back({n.boss?"Boss slain":"Clear","",b.clear});
    if(b.untouched>0)rows.push_back({"No deaths","",b.untouched});
    if(b.slayer>0) {
        std::string d=std::to_string(std::max(n.kills,0))+(n.kills==1?" kill":" kills");
        if(n.generators>0)d+=std::string(kDot)+std::to_string(n.generators)+(n.generators==1?" generator":" generators");
        rows.push_back({"Slayer",d,b.slayer});
    }
    if(const int extra=b.total-(b.clear+b.untouched+b.slayer);extra>0)rows.push_back({"Legend bonus","",extra});
    return rows;
}
std::string bounty_tag(const gold::BountyNote &n) {
    if(!n.first_clear)return "Replay";
    return n.secret?"FIRST VISIT!":"FIRST CLEAR!";
}
}
