// Gold rules: see gold_rules.h and docs/gold_economy.md.
#include "gold_rules.h"
#include "recomp.h"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <deque>
#include <sstream>

extern "C" {
uint8_t gdl_gold_hooks=0;
}

namespace gdl::console { void refresh_armed(); }

namespace gdl::gold {
namespace {
using console::Ram;
bool on=false;                 // simulation thread throughout
bool primed=false;             // the per-player samples below are taken (no event from the first poll)
std::array<Hero,4> heroes{};
uint32_t level=0xFFFFFFFFu;    // the level the per-level state belongs to
std::array<int,4> deaths{};    // deaths in this level
std::array<bool,4> free_used{};
std::array<uint32_t,4> last_state{},last_exit{};
std::array<int32_t,4> last_got{};
std::array<std::string,4> last_hero{};
std::array<int8_t,64> tiers{};  // creature kind -> tier, -2 not looked up (this level)
std::array<uint32_t,3> coins{}; // COIN_BRONZE / SILVER / GOLD definition addresses (this level), 0 none
bool coins_found=false;
std::deque<Call> calls;
std::vector<RankUp> rank_ups;
std::vector<BountyNote> bounty_notes;
Stats counters;
Stats level_start;             // counters when the current level began (the per-level summary)
uint32_t last_kill=0,last_kill_clock=0;

uint64_t sext(uint32_t v){return uint64_t(int64_t(int32_t(v)));}
bool same_pc(uint32_t a,uint32_t b){return (a|0x20000000u)==(b|0x20000000u);}
bool guest_ptr(uint32_t a){return a>=0x80000000u&&a<0x80800000u;}
bool in_level(const Ram &ram){return (ram.u32(console::kGameState)&0xC000u)==0x4000u;}
uint64_t mix(uint64_t x){x+=0x9E3779B97F4A7C15ull;x=(x^(x>>30))*0xBF58476D1CE4E5B9ull;x=(x^(x>>27))*0x94D049BB133111EBull;return x^(x>>31);}
treasury::Perks perks(int player) {
    if(player<0||player>3||heroes[size_t(player)].name.empty())return treasury::rank_perks(0);
    const auto &h=heroes[size_t(player)];
    return treasury::rank_perks(treasury::rank_of(treasury::hoard(h.name,h.code)));
}
void new_level(uint32_t id) {
    level=id;deaths={};free_used={};
    tiers.fill(-2);coins={};coins_found=false;
    calls.erase(std::remove_if(calls.begin(),calls.end(),[](const Call &c){return c.fn==kItemSpawn;}),calls.end());
}
void check_level(const Ram &ram){const uint32_t id=ram.u32(kLevelId);if(id!=level)new_level(id);}
std::string read_name(const Ram &ram,uint32_t at,size_t max){std::string s;for(size_t i=0;i<max;++i){const char c=char(ram.u8(at+uint32_t(i)));if(!c)break;s+=c;}return s;}
int tier_for_kind(const Ram &ram,int32_t kind) {
    if(kind<0||kind>=41)return 0;
    int8_t &t=tiers[size_t(kind)];
    if(t!=-2)return t<0?0:t;
    t=-1;
    const uint32_t file=ram.u32(kKindFiles+uint32_t(kind)*4u);
    if(guest_ptr(file)) {
        std::string token;
        for(uint32_t i=0;i<1024&&t<0;++i) {
            const char c=char(ram.u8(file+i));
            if((c>='A'&&c<='Z')||(!token.empty()&&((c>='0'&&c<='9')||c=='_'))){token+=c;continue;}
            if(token.size()>=3){const int r=tier_of_name(token);if(r>=0)t=int8_t(r);}
            token.clear();
        }
    }
    return t<0?0:t;
}
void find_coins(const Ram &ram) {
    if(coins_found)return;
    coins_found=true;
    const uint32_t defs=ram.u32(kLevelHeader+kDefsAt);
    const int32_t n=int32_t(ram.u32(kLevelHeader+kDefCountAt));
    if(!guest_ptr(defs)||n<=0||n>2000)return;
    static const char *names[3]={"COIN_BRONZE","COIN_SILVER","COIN_GOLD"};
    for(int32_t i=0;i<n;++i) {
        const uint32_t d=defs+uint32_t(i)*0x50u;
        if(int32_t(ram.u32(d))!=1||int32_t(ram.u32(d+4))!=1)continue;
        const std::string name=read_name(ram,d+0x28,16);
        for(int k=0;k<3;++k)if(!coins[size_t(k)]&&name==names[k])coins[size_t(k)]=d;
    }
}
int free_item_slots(const Ram &ram) {
    const uint32_t items=ram.u32(kItems);
    const int32_t count=int32_t(ram.u32(kItemCount)),cap=int32_t(ram.u32(kItemCapacity));
    if(!guest_ptr(items)||count<0||cap<=0||count>cap||cap>8000)return 0;
    int free=cap-count;
    for(int32_t i=0;i<count;++i)if(ram.u16(items+uint32_t(i)*kItemStride+kItemFlags)==0xFFFFu)++free;
    return free;
}
void award(const Ram &ram,int player,int amount) {
    if(player<0||player>3||amount<=0)return;
    const uint32_t rec=console::record(player);
    const int32_t gold=int32_t(ram.u32(rec+console::kGold));
    ram.put32(rec+console::kGold,uint32_t(std::min<int64_t>(99999,int64_t(gold)+amount)));
    ram.put32(rec+kGoldGot,uint32_t(int32_t(ram.u32(rec+kGoldGot))+amount));
}
void queue(const Call &c){if(calls.size()<48){calls.push_back(c);console::refresh_armed();}}
void queue_popup(int player,int amount) {
    Call pop;pop.fn=kPickupPopupAdd;pop.a[0]=uint32_t(player);pop.a[1]=1;pop.a[2]=uint32_t(amount);queue(pop);
    Call snd;snd.fn=kSoundGold;snd.a[0]=uint32_t(player);snd.a[1]=uint32_t(amount);queue(snd);
}
void drop(const Ram &ram,int player,uint32_t at,int amount) {
    if(amount<=0)return;
    Call c;c.fn=kItemSpawn;c.matrix=true;c.value=amount;c.level=level;c.player=player;
    for(int i=0;i<3;++i)c.pos[i]=ram.f32(at+uint32_t(i)*4u);
    if(!std::isfinite(c.pos[0])||!std::isfinite(c.pos[1])||!std::isfinite(c.pos[2]))return;
    if(calls.size()>=40){award(ram,player,amount);++counters.paid_direct;counters.drop_gold+=amount;return;}
    queue(c);
}
}

int tier_of_name(const std::string &token) {
    if(token.size()<3)return -1;
    const std::string p=token.substr(0,3);
    static const char *t0[]={"RAT","GRU","SPI","SNA","BAT","IMP"};
    static const char *t1[]={"LIZ","MUM","KNI","SCO","SKE","ZOM","HEL","CAT","TRE","GHO","WOL","ORC"};
    static const char *t2[]={"SOR","DEM","TRO","GOL","LIC","YET","OGR"};
    for(const char *s:t0)if(p==s)return 0;
    for(const char *s:t1)if(p==s)return 1;
    for(const char *s:t2)if(p==s)return 2;
    if(p=="DEA")return 3;
    return -1;
}
bool boss_level(uint32_t id) {
    switch(id){case 0x105:case 0x205:case 0x304:case 0x404:case 0x501:case 0x601:case 0x704:case 0x803:case 0x904:case 0xA05:case 0xB04:return true;default:return false;}
}
int roll_drop(const Drop &d,float chance_scale,uint64_t seed) {
    const uint64_t r=mix(seed);
    const double chance=std::min(100.0,double(d.chance_pct)*double(chance_scale));
    if(double(r%10000u)>=chance*100.0)return 0;
    const int steps=(d.max-d.min)/5;
    return d.min+5*int((r>>20)%uint64_t(steps+1));
}
Bounty bounty(bool boss,bool secret,bool first_clear,int kills,int generators,int deaths_here,float scale) {
    Bounty b;
    b.clear=secret?0:boss?kBossBonus:kClearBonus;
    b.untouched=deaths_here==0&&!secret?kUntouchedBonus:0;
    if(!first_clear){b.clear/=kReplayDivisor;b.untouched/=kReplayDivisor;}
    b.slayer=std::min(std::max(kills,0),kKillCap)*kPerKill+std::min(std::max(generators,0),kGeneratorCap)*kPerGenerator;
    b.total=int(std::lround(double(b.clear+b.untouched+b.slayer)*double(scale)));
    return b;
}

void set_active(bool v) {
    if(v!=on){on=v;primed=false;if(!on)calls.clear();console::refresh_armed();}
    gdl_gold_hooks=uint8_t(on);
}
bool active(){return on;}
void set_heroes(const std::array<Hero,4> &h){heroes=h;}
void reset() {
    primed=false;calls.clear();rank_ups.clear();bounty_notes.clear();level=0xFFFFFFFFu;deaths={};free_used={};
    tiers.fill(-2);coins={};coins_found=false;last_kill=0;
    console::refresh_armed();
}
std::vector<BountyNote> take_bounties(){auto b=std::move(bounty_notes);bounty_notes.clear();return b;}
std::vector<RankUp> take_rank_ups(){auto r=std::move(rank_ups);rank_ups.clear();return r;}
Stats stats(){return counters;}

std::vector<std::string> poll(const Ram &ram) {
    std::vector<std::string> log;
    if(!on)return log;
    if(const uint32_t id=ram.u32(kLevelId);id!=level) {
        // The level that just ended: what gold it paid, for tuning (docs/gold_economy.md).
        const Stats &a=level_start,&b=counters;
        if(primed&&level>=0x100u&&level!=0xFFFFFFFFu&&(b.drops!=a.drops||b.paid_direct!=a.paid_direct||b.bounties!=a.bounties||b.deaths!=a.deaths)) {
            std::ostringstream s;
            s<<"Gold: level "<<std::hex<<level<<std::dec<<" summary: "<<(b.drops-a.drops)<<" coins dropped + "<<(b.paid_direct-a.paid_direct)
             <<" paid direct = "<<(b.drop_gold-a.drop_gold)<<" gold, bounties "<<(b.bounty_gold-a.bounty_gold)<<", deaths "<<(b.deaths-a.deaths)
             <<" cost "<<(b.death_gold-a.death_gold);
            log.push_back(s.str());
        }
        level_start=counters;
        new_level(id);
    }
    const bool playing=in_level(ram);
    const uint32_t joined=ram.u32(console::kInGame);
    for(int p=0;p<4;++p) {
        const uint32_t rec=console::record(p);
        const uint32_t state=ram.u32(rec+console::kState),exit=ram.u32(rec+kExitTaken);
        const bool in=((joined>>p)&1u)!=0;
        const Hero &hero=heroes[size_t(p)];
        if(primed&&playing&&in) {
            // A death: the continue offer begins.
            if(state==11u&&last_state[size_t(p)]!=11u) {
                ++deaths[size_t(p)];++counters.deaths;
                const int32_t gold=int32_t(ram.u32(rec+console::kGold));
                const int loss=gold>0?int(double(gold)*double(perks(p).death_loss)):0;
                if(loss>0){ram.put32(rec+console::kGold,uint32_t(gold-loss));counters.death_gold+=loss;}
                std::ostringstream s;s<<"Gold: player "<<p+1<<" died ("<<deaths[size_t(p)]<<" in this level) and lost "<<loss<<" of "<<gold<<" gold";
                log.push_back(s.str());
            }
            // The exit: the level's bounty.
            if(exit==1u&&last_exit[size_t(p)]==0u&&level>=0x100u) {
                const bool boss=boss_level(level),secret=int32_t(ram.u32(kLevelMode))==12;
                const bool first=hero.name.empty()||!treasury::cleared(hero.name,hero.code,level);
                const int kills=int32_t(ram.u32(rec+kKills))-int32_t(ram.u32(rec+kKillsStart));
                const int gens=int32_t(ram.u32(rec+kGenerators))-int32_t(ram.u32(rec+kGeneratorsStart));
                const Bounty b=bounty(boss,secret,first,kills,gens,deaths[size_t(p)],perks(p).bounty);
                if(b.total>0) {
                    award(ram,p,b.total);queue_popup(p,b.total);++counters.bounties;counters.bounty_gold+=b.total;
                    if(bounty_notes.size()>=kBountyNotes)bounty_notes.erase(bounty_notes.begin());
                    bounty_notes.push_back({p,hero.name,level,b,first,boss,secret,kills,gens});
                }
                if(!hero.name.empty())treasury::mark_cleared(hero.name,hero.code,level);
                std::ostringstream s;
                s<<"Gold: player "<<p+1<<" cleared level "<<std::hex<<level<<std::dec<<(first?" (first clear)":" (replay)")<<": bounty "<<b.total
                 <<" = clear "<<b.clear<<" + untouched "<<b.untouched<<" + slayer "<<b.slayer<<" ("<<kills<<" kills, "<<gens<<" generators)";
                log.push_back(s.str());
            }
        }
        // The hoard: gold picked up or paid (gold_got rises) while the same hero plays.
        const int32_t got=int32_t(ram.u32(rec+kGoldGot));   // read after the bounty above, which it includes
        if(primed&&in&&!hero.name.empty()&&hero.name==last_hero[size_t(p)]&&(state==1u||state==4u||state==11u)) {
            const int64_t d=int64_t(got)-int64_t(last_got[size_t(p)]);
            if(d>0&&d<=20000) {
                const int rank=treasury::add_hoard(hero.name,hero.code,uint64_t(d));
                if(rank>0) {
                    rank_ups.push_back({p,hero.name,rank});
                    std::ostringstream s;s<<"Gold: "<<hero.name<<" reached Hoard rank "<<treasury::rank_name(rank)<<" ("<<treasury::rank_perk_text(rank)<<")";
                    log.push_back(s.str());
                }
            }
        }
        last_state[size_t(p)]=state;last_exit[size_t(p)]=exit;last_got[size_t(p)]=got;last_hero[size_t(p)]=hero.name;
    }
    primed=true;
    return log;
}

int continue_price(int player,int base) {
    if(!on||player<0||player>3)return base;
    const auto k=perks(player);
    if(k.free_continue&&!free_used[size_t(player)])return 0;
    const int mult=std::clamp(deaths[size_t(player)],1,kContinueMultiplierMax);
    return int(std::lround(double(base)*mult*double(k.price)));
}
int health_price(int player,int base){return on&&player>=0&&player<=3?int(std::lround(double(base)*double(perks(player).price))):base;}
void note_continue(int player,int price){if(on&&player>=0&&player<=3&&price==0)free_used[size_t(player)]=true;}

bool has_call(){return on&&!calls.empty();}
bool next_call(const Ram &ram,Call &out) {
    while(on&&!calls.empty()) {
        Call c=calls.front();calls.pop_front();
        if(c.fn!=kItemSpawn){out=c;return true;}
        check_level(ram);
        if(c.level!=level||!in_level(ram))continue;                       // the level is over: the coin is gone
        find_coins(ram);
        const uint32_t def=coins[c.value<75?0:c.value<200?1:2];
        if(def&&free_item_slots(ram)>=kSpareItemSlots){c.a[0]=def;out=c;return true;}
        award(ram,c.player,c.value);++counters.paid_direct;counters.drop_gold+=c.value;   // no coin: paid to the killer
        Call pop;pop.fn=kPickupPopupAdd;pop.a[0]=uint32_t(c.player);pop.a[1]=1;pop.a[2]=uint32_t(c.value);
        out=pop;return true;
    }
    return false;
}
void call_returned(const Ram &ram,const Call &c,uint32_t v0) {
    if(c.fn!=kItemSpawn||!guest_ptr(v0))return;
    ram.put32(v0+kItemValue,uint32_t(c.value));
    ram.put8(v0+kItemOwner,0xFFu);   // nobody's: no "released by another player" sound
    ++counters.drops;counters.drop_gold+=c.value;
}

void step(recomp_context *ctx,const Ram &ram,uint32_t pc,uint32_t raw) {
    if(!on)return;
    const bool creature_hit=raw==kMissileHitCreatureRaw&&same_pc(pc,kMissileHitCreature);
    const bool object_hit=raw==kMissileHitObjectRaw&&same_pc(pc,kMissileHitObject);
    if(!creature_hit&&!object_hit)return;
    if(!in_level(ram))return;
    check_level(ram);
    const uint32_t player_rec=uint32_t(ctx->r4),target=uint32_t(ctx->r5);
    if(!guest_ptr(player_rec)||!guest_ptr(target))return;
    const int player=int(ram.u32(player_rec)&3u);
    const uint32_t clock=ram.u32(kGameClock);
    if(target==last_kill&&clock==last_kill_clock)return;                 // the same kill credited twice in a frame
    const uint64_t seed=(uint64_t(level)<<48)^(uint64_t(target)<<16)^(uint64_t(ram.u32(player_rec+kKills)+ram.u32(player_rec+kGenerators))<<32)^clock;
    if(creature_hit) {
        const uint32_t type=uint32_t(ctx->r6);
        if(uint32_t(ctx->r7)==0||(type!=1u&&type!=8u))return;
        if(target<kCreatures||target>=kCreatures+kCreatureSize*256u||(target-kCreatures)%kCreatureSize)return; // bosses are not creatures
        const int32_t kind=int32_t(ram.u32(target));
        if(kind==int32_t(ram.u32(kLevelState))&&ram.u32(kBossFollow)==0)return;   // the game credits nothing for these
        last_kill=target;last_kill_clock=clock;
        drop(ram,player,target+kPos,roll_drop(kTierDrop[tier_for_kind(ram,kind)],perks(player).drop_chance,seed));
    } else {
        const uint32_t def=ram.u32(target);
        if(uint32_t(ctx->r6)==0||!guest_ptr(def)||int32_t(ram.u32(def))!=3)return;   // a generator destroyed
        last_kill=target;last_kill_clock=clock;
        drop(ram,player,target+kPos,roll_drop(kGeneratorDrop,perks(player).drop_chance,seed^0xA5A5u));
    }
}
}
