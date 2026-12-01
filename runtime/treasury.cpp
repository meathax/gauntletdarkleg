// The Treasury: see treasury.h and docs/gold_economy.md.
#include "treasury.h"
#include <algorithm>
#include <atomic>
#include <fstream>
#include <mutex>
#include <set>
#include <sstream>
#include <vector>

namespace gdl::treasury {
namespace {
struct Row { std::string name,code; uint64_t hoard=0; std::set<uint32_t> cleared; };
std::mutex mutex;
std::filesystem::path path;
std::vector<Row> rows;
std::atomic<uint64_t> gen{0};
constexpr const char *kNames[kRanks]={"Pauper","Scavenger","Treasure Hunter","Gold Baron","Dragon's Hoard","Legend"};
constexpr const char *kPerkText[kRanks]={
    "No perks yet",
    "Enemies and generators drop gold 25% more often",
    "Health and continues cost 10% less",
    "A death costs 5% of your purse instead of 10%",
    "Your first continue in each level is free, at full health",
    "Level bounties pay 25% more"};

Row *find_locked(const std::string &name,const std::string &code) {
    for(auto &r:rows)if(r.name==name&&r.code==code)return &r;
    return nullptr;
}
Row &get_locked(const std::string &name,const std::string &code) {
    if(Row *r=find_locked(name,code))return *r;
    rows.push_back({name,code,0,{}});
    return rows.back();
}
void write_locked() {
    gen.fetch_add(1);
    if(path.empty())return;
    std::ostringstream out;
    out<<"gdl-treasury 1\n# Each hero's lifetime gold and the levels it has cleared (docs/gold_economy.md).\n";
    for(const auto &r:rows) {
        out<<"hero\t"<<r.name<<'\t'<<r.code<<'\t'<<r.hoard<<'\t';
        bool first=true;
        for(const uint32_t l:r.cleared){out<<(first?"":",")<<std::hex<<l<<std::dec;first=false;}
        if(first)out<<'-';
        out<<'\n';
    }
    const std::string text=out.str();
    std::error_code ec;
    const auto tmp=path.string()+".tmp";
    {std::ofstream f(std::filesystem::u8path(tmp),std::ios::binary|std::ios::trunc);f.write(text.data(),std::streamsize(text.size()));if(!f)return;}
    std::filesystem::rename(std::filesystem::u8path(tmp),path,ec);
    if(ec)std::filesystem::remove(std::filesystem::u8path(tmp),ec);
}
}

const char *rank_name(int rank){return kNames[std::clamp(rank,0,kRanks-1)];}
const char *rank_perk_text(int rank){return kPerkText[std::clamp(rank,0,kRanks-1)];}
int rank_of(uint64_t hoard){int r=0;for(int i=1;i<kRanks;++i)if(hoard>=kRankGold[i])r=i;return r;}
uint64_t next_rank_gold(uint64_t hoard){const int r=rank_of(hoard);return r+1<kRanks?kRankGold[r+1]:0;}
Perks rank_perks(int rank) {
    Perks p;
    if(rank>=1)p.drop_chance=1.25f;
    if(rank>=2)p.price=0.9f;
    if(rank>=3)p.death_loss=0.05f;
    if(rank>=4)p.free_continue=true;
    if(rank>=5)p.bounty=1.25f;
    return p;
}

void open(const std::filesystem::path &folder) {
    std::lock_guard lock(mutex);
    rows.clear();
    path=folder.empty()?std::filesystem::path():folder/"treasury.txt";
    gen.fetch_add(1);
    if(path.empty())return;
    std::ifstream in(path,std::ios::binary);
    std::string line;
    while(std::getline(in,line)) {
        if(!line.empty()&&line.back()=='\r')line.pop_back();
        std::vector<std::string> f;
        std::stringstream ss(line);
        for(std::string part;std::getline(ss,part,'\t');)f.push_back(part);
        if(f.size()<5||f[0]!="hero"||f[1].empty())continue;
        Row r;r.name=f[1];r.code=f[2];
        try{r.hoard=std::stoull(f[3]);}catch(...){continue;}
        if(f[4]!="-") {
            std::stringstream ls(f[4]);
            for(std::string l;std::getline(ls,l,',');)try{r.cleared.insert(uint32_t(std::stoul(l,nullptr,16)));}catch(...){}
        }
        if(!find_locked(r.name,r.code))rows.push_back(std::move(r));
    }
}
void wipe(){std::lock_guard lock(mutex);rows.clear();write_locked();}
void forget(const std::string &name) {
    std::lock_guard lock(mutex);
    const auto before=rows.size();
    rows.erase(std::remove_if(rows.begin(),rows.end(),[&](const Row &r){return r.name==name;}),rows.end());
    if(rows.size()!=before)write_locked();
}
uint64_t hoard(const std::string &name,const std::string &code) {
    std::lock_guard lock(mutex);
    const Row *r=find_locked(name,code);
    return r?r->hoard:0;
}
int add_hoard(const std::string &name,const std::string &code,uint64_t gold) {
    if(!gold||name.empty())return -1;
    std::lock_guard lock(mutex);
    Row &r=get_locked(name,code);
    const int before=rank_of(r.hoard);
    r.hoard+=gold;
    write_locked();
    const int after=rank_of(r.hoard);
    return after>before?after:-1;
}
bool cleared(const std::string &name,const std::string &code,uint32_t level) {
    std::lock_guard lock(mutex);
    const Row *r=find_locked(name,code);
    return r&&r->cleared.count(level);
}
void mark_cleared(const std::string &name,const std::string &code,uint32_t level) {
    if(name.empty())return;
    std::lock_guard lock(mutex);
    if(get_locked(name,code).cleared.insert(level).second)write_locked();
}
bool counted_level(uint32_t level) {
    // Levels in each realm (castle, mountain, desert, forest, temple, hell, town, battlefield, ice, dream, sky).
    static constexpr uint8_t kRealmLevels[12]={0,6,6,5,5,2,2,5,4,5,6,5};
    const uint32_t realm=level>>8,index=level&0xFFu;
    return realm>=1&&realm<=11&&index<kRealmLevels[realm];
}
int cleared_count(const std::string &name,const std::string &code) {
    std::lock_guard lock(mutex);
    const Row *r=find_locked(name,code);
    if(!r)return 0;
    int n=0;
    for(const uint32_t l:r->cleared)n+=counted_level(l)?1:0;
    return n;
}
uint64_t generation(){return gen.load();}
}
