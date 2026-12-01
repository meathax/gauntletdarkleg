// Console-style play: see console_play.h and docs/console_play.md.
#include "console_play.h"
#include "gold_rules.h"
#include "recomp.h"
#include <atomic>
#include <bit>
#include <cmath>
#include <cstring>
#include <algorithm>
#include <array>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <random>
#include <sstream>

extern "C" {
uint8_t gdl_console_save_armed=0;
uint8_t gdl_console_gold_health=0;
}

namespace gdl::console {
namespace {
std::atomic<unsigned> requested{0};   // any thread -> simulation thread
std::atomic<bool> busy{false};
std::atomic<uint64_t> completed{0};
std::atomic<int> refused_player{-1},refused_price{0},refused_gold{0};
float price_per_health=0.5f;          // simulation thread
std::array<bool,4> half_health{};    // a free continue: the revived player gets half the continue health
std::atomic<int> free_continues{0},paid_continues{0};
unsigned pending=0;                   // players still to commit (simulation thread)
bool returning=false;                 // a commit or gold call is running; ra is to be put back at its return
bool gold_call=false;                 // the running call is a gold call (gold_rules.h): sp is put back too
gold::Call current_call;
uint64_t saved_ra=0,saved_sp=0;
uint64_t sext(uint32_t v){return uint64_t(int64_t(int32_t(v)));}
bool same_pc(uint32_t a,uint32_t b){return (a|0x20000000u)==(b|0x20000000u);} // kseg0 / kseg1
void update_armed(){
    gdl_console_save_armed=uint8_t(pending!=0||returning||gold::has_call());
    busy.store(pending!=0||(returning&&!gold_call)||requested.load(std::memory_order_relaxed)!=0,std::memory_order_release);
}
}
void refresh_armed(){update_armed();}

uint32_t Ram::u32(uint32_t a) const {
    const size_t o=a&0x1FFFFFFFu; uint32_t v=0;
    if(data&&o+4<=size)std::memcpy(&v,data+o,4);
    return v;
}
void Ram::put32(uint32_t a,uint32_t v) const {
    const size_t o=a&0x1FFFFFFFu;
    if(data&&o+4<=size)std::memcpy(data+o,&v,4);
}
uint8_t Ram::u8(uint32_t a) const {const size_t o=a&0x1FFFFFFFu;return data&&o<size?data[o]:0;}
void Ram::put8(uint32_t a,uint8_t v) const {const size_t o=a&0x1FFFFFFFu;if(data&&o<size)data[o]=v;}
uint16_t Ram::u16(uint32_t a) const {const size_t o=a&0x1FFFFFFFu;uint16_t v=0;if(data&&o+2<=size)std::memcpy(&v,data+o,2);return v;}
void Ram::put16(uint32_t a,uint16_t v) const {const size_t o=a&0x1FFFFFFFu;if(data&&o+2<=size)std::memcpy(data+o,&v,2);}
float Ram::f32(uint32_t a) const {const uint32_t v=u32(a);float f;std::memcpy(&f,&v,4);return f;}

bool has_passport(const Ram &ram,int player) {
    const uint32_t rec=record(player);
    if(!(ram.u32(kMainOptions)&0x01000000u)||(ram.u32(kGameState)&0x8000u))return false;
    bool none=true;
    for(uint32_t i=0;i<3;++i)if(ram.u8(rec+kCode+i)!=ram.u8(kStrNone+i))none=false;
    return !none&&ram.u32(rec+kBarred)==0;
}
bool can_save(const Ram &ram,int player) {
    if(player<0||player>3||!((ram.u32(kInGame)>>player)&1u))return false;
    if((ram.u32(kGameState)&0xC000u)!=0x4000u)return false;
    const uint32_t state=ram.u32(record(player)+kState);
    return (state==1u||state==11u)&&has_passport(ram,player);
}
unsigned savable_players(const Ram &ram) {
    unsigned mask=0;
    for(int p=0;p<4;++p)if(can_save(ram,p))mask|=1u<<p;
    return mask;
}
float health_per_purchase(const Ram &ram){return ram.f32(kHealthPerCredit+((ram.u32(kMainOptions)&0x38u)>>1));}
int health_price(const Ram &ram,float gold_per_health) {
    const float hp=health_per_purchase(ram);
    if(!(hp>0.0f)||!(gold_per_health>0.0f))return 0;
    return int(std::ceil(double(hp)*gold_per_health));
}
bool free_play(const Ram &ram){return ram.u8(kCoinReady)!=0&&(ram.u32(kPricing)&1u);}

void request_save(unsigned players) {
    players&=15u;
    if(!players)return;
    requested.fetch_or(players,std::memory_order_acq_rel);
    busy.store(true,std::memory_order_release);
}
bool save_busy(){return busy.load(std::memory_order_acquire);}
uint64_t saves_completed(){return completed.load(std::memory_order_acquire);}
void set_gold_health(bool on,float gold_per_health) {
    gdl_console_gold_health=uint8_t(on&&gold_per_health>0.0f);
    price_per_health=gold_per_health;
}
ContinueCounts continue_counts(){return {paid_continues.load(),free_continues.load()};}
Refusal take_refusal() {
    Refusal r;
    r.player=refused_player.exchange(-1,std::memory_order_acq_rel);
    if(r.player>=0){r.price=refused_price.load();r.gold=refused_gold.load();}
    return r;
}

void hold(const Ram &ram,bool hold_free_play,bool hold_continue) {
    if(const unsigned more=requested.exchange(0,std::memory_order_acq_rel))pending|=more;
    // Nobody left who could be committed (out of a level, no passport): the request is done.
    if(pending&&!returning)pending&=savable_players(ram);
    update_armed();
    if(hold_free_play&&ram.u8(kCoinReady))ram.put32(kPricing,ram.u32(kPricing)|1u);
    // A free continue: once the game has revived the player (state 4 or in play again) with the continue
    // health, it is cut to half. The game sets health, +0x1C8 and +0x8B4 together; only the health is cut.
    for(int p=0;p<4;++p) {
        if(!half_health[size_t(p)])continue;
        const uint32_t rec=record(p),state=ram.u32(rec+kState);
        if(state==11u)continue;                                   // not revived yet
        half_health[size_t(p)]=false;
        if(state!=4u&&state!=1u)continue;
        const float half=health_per_purchase(ram)*0.5f,now=ram.f32(rec+kHealth);
        if(now>half){uint32_t v;std::memcpy(&v,&half,4);ram.put32(rec+kHealth,v);free_continues.fetch_add(1);}
    }
    if(hold_continue&&(ram.u32(kGameState)&0xC000u)==0x4000u)
        for(int p=0;p<4;++p) {
            const uint32_t rec=record(p);
            if(ram.u32(rec+kState)==11u&&int32_t(ram.u32(rec+kContinueSeconds))>0)ram.put32(rec+kContinueFields,0x3Bu);
        }
}

void step(recomp_context *ctx,const Ram &ram,uint32_t pc,uint32_t raw) {
    if(gdl_console_save_armed&&raw==kPlayerUpdateFirst&&same_pc(pc,kPlayerUpdate)) {
        if(returning) {
            ctx->r31=saved_ra;returning=false;
            if(gold_call){ctx->r29=saved_sp;gold_call=false;gold::call_returned(ram,current_call,uint32_t(ctx->r2));}
            else completed.fetch_add(1,std::memory_order_acq_rel);
        }
        while(pending) {
            const int p=std::countr_zero(pending);
            pending&=~(1u<<p);
            if(!can_save(ram,p))continue;
            saved_ra=ctx->r31;returning=true;update_armed();
            ctx->r4=sext(record(p));ctx->r5=0;ctx->r31=sext(pc);
            gdl_transfer(ctx,kCommit); // PassportPlayerCommit(record, 0); returns to this entry
        }
        // Gold calls (gold_rules.h): ItemSpawn of a dropped coin, the gold pop-up and sound. Same contract as
        // the commit: the caller-saved registers are free at this entry; for ItemSpawn its matrix (identity
        // rotation, the drop's position) is put below a lowered sp, which is put back at the return.
        if(gold::Call call;gold::next_call(ram,call)) {
            saved_ra=ctx->r31;saved_sp=ctx->r29;returning=true;gold_call=true;current_call=call;update_armed();
            ctx->r4=sext(call.a[0]);ctx->r5=sext(call.a[1]);ctx->r6=sext(call.a[2]);ctx->r7=sext(call.a[3]);
            if(call.matrix) {
                const uint32_t sp=uint32_t(ctx->r29)-0x80u,m=sp+0x40u;
                const float rows[12]={1,0,0, 0,1,0, 0,0,1, call.pos[0],call.pos[1],call.pos[2]};
                for(uint32_t i=0;i<12;++i){uint32_t v;std::memcpy(&v,&rows[i],4);ram.put32(m+i*4u,v);}
                ctx->r29=sext(sp);ctx->r5=sext(m);
            }
            ctx->r31=sext(pc);
            gdl_transfer(ctx,call.fn); // returns to this entry
        }
        update_armed();
        return;
    }
    if(gdl_gold_hooks)gold::step(ctx,ram,pc,raw);
    if(!gdl_console_gold_health)return;
    const bool top_up=raw==kBuyHealthRaw&&same_pc(pc,kBuyHealthReturn);
    const bool revive=raw==kContinueRaw&&same_pc(pc,kContinueReturn);
    if((!top_up&&!revive)||uint32_t(ctx->r2)!=1u||!free_play(ram))return;
    const int player=int((top_up?ctx->r17:ctx->r19)&3u);
    const uint32_t gold_at=record(player)+kGold;
    const int32_t gold=int32_t(ram.u32(gold_at));
    // Gold rules (gold_rules.h): continues cost more with each death in a level; Hoard ranks lower prices.
    const int base=health_price(ram,price_per_health);
    const int price=revive?gold::continue_price(player,base):gold::health_price(player,base);
    if(gold>=price){ram.put32(gold_at,uint32_t(gold-price));if(revive){paid_continues.fetch_add(1);gold::note_continue(player,price);}}
    else if(revive)half_health[size_t(player)]=true; // a continue is never refused: without the gold it is free at half health
    else {
        ctx->r2=0;                            // the game plays its "no credit" sound
        refused_price.store(price);refused_gold.store(gold);refused_player.store(player,std::memory_order_release);
    }
}

// ---- Hero picker.
namespace {
std::mutex hero_mutex;
std::string hero_path;
std::vector<HeroEntry> hero_rows;
struct Fill { int player=-1; std::string initials,code; int stage=0; uint64_t polls=0; };
std::mutex fill_mutex;
std::vector<Fill> fills;
std::array<uint32_t,4> last_state{};
std::vector<EntryNote> entry_notes;      // fill_mutex
bool letters(const std::string &s){return s.size()==3&&std::all_of(s.begin(),s.end(),[](char c){return (c>='A'&&c<='Z')||c=='_';})&&s!="___";}
bool digits(const std::string &s){return s.size()==3&&std::all_of(s.begin(),s.end(),[](char c){return c>='0'&&c<='9';});}
uint64_t stamp_now(){return uint64_t(std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count());}
void heroes_write_locked() {
    if(hero_path.empty())return;
    std::ostringstream out;
    out<<"# Heroes made or entered on this PC: initials, code, last use (Unix seconds), player slot (0-3, -1 none). docs/console_play.md\n";
    for(const auto &h:hero_rows)out<<h.initials<<' '<<h.code<<' '<<h.used<<' '<<h.slot<<'\n';
    const std::string text=out.str();
    std::error_code ec;
    const std::filesystem::path path(hero_path),tmp=path.string()+".tmp";
    {std::ofstream f(tmp,std::ios::binary|std::ios::trunc);f.write(text.data(),std::streamsize(text.size()));if(!f)return;}
    std::filesystem::rename(tmp,path,ec);
    if(ec)std::filesystem::remove(tmp,ec);
}
bool note_locked(const std::string &initials,const std::string &code,uint64_t used,int slot=-1) {
    if(!letters(initials)||!digits(code))return false;
    bool changed=false;
    if(slot>=0&&slot<4)for(auto &h:hero_rows)if(h.slot==slot&&!(h.initials==initials&&h.code==code)){h.slot=-1;changed=true;}
    for(auto &h:hero_rows)if(h.initials==initials&&h.code==code){
        if(used>h.used){h.used=used;changed=true;}
        if(slot>=0&&slot<4&&h.slot!=slot){h.slot=slot;changed=true;}
        return changed;
    }
    hero_rows.push_back({initials,code,used,slot>=0&&slot<4?slot:-1});
    return true;
}
std::string read_text(const Ram &ram,uint32_t at){std::string s;for(uint32_t i=0;i<3;++i)s+=char(ram.u8(at+i));return s;}
}

void heroes_open(const std::string &path) {
    std::lock_guard lock(hero_mutex);
    hero_path=path;hero_rows.clear();
    if(path.empty())return;
    std::ifstream in(path,std::ios::binary);std::string line;
    while(std::getline(in,line)) {
        if(line.empty()||line[0]=='#')continue;
        std::istringstream f(line);std::string i,c;uint64_t used=0;int slot=-1;
        if(f>>i>>c){f>>used;if(!(f>>slot))slot=-1;note_locked(i,c,used,slot);}
    }
}
std::vector<HeroEntry> heroes_list() {
    std::lock_guard lock(hero_mutex);
    auto rows=hero_rows;
    std::stable_sort(rows.begin(),rows.end(),[](const HeroEntry &a,const HeroEntry &b){return a.used>b.used;});
    return rows;
}
void heroes_note(const std::string &initials,const std::string &code,int slot) {
    std::lock_guard lock(hero_mutex);
    if(note_locked(initials,code,stamp_now(),slot))heroes_write_locked();
}
bool slot_hero(int slot,HeroEntry &out) {
    std::lock_guard lock(hero_mutex);
    for(const auto &h:hero_rows)if(h.slot==slot&&slot>=0){out=h;return true;}
    return false;
}
void heroes_forget_slots() {
    std::lock_guard lock(hero_mutex);
    bool changed=false;
    for(auto &h:hero_rows)if(h.slot>=0){h.slot=-1;changed=true;}
    if(changed)heroes_write_locked();
}
void heroes_check_forget() {
    std::string path;
    {std::lock_guard lock(hero_mutex);path=hero_path;}
    if(path.empty())return;
    std::error_code ec;
    const auto marker=std::filesystem::path(path).parent_path()/"forget_hero_slots";
    if(!std::filesystem::is_regular_file(marker,ec))return;
    heroes_forget_slots();
    std::filesystem::remove(marker,ec);
}
void heroes_seed(const uint8_t *nvram,size_t size) {
    if(!nvram)return;
    std::lock_guard lock(hero_mutex);
    bool changed=false;
    for(size_t r=0;r<271&&0x914+(r+1)*0x70<=size;++r) {
        const uint8_t *rec=nvram+0x914+r*0x70;
        std::string initials,code;
        for(int k=0;k<3;++k)initials+=char(rec[0x66+k]);
        // A code made while two or more passports were in use has its first character moved up by 0x11 (passport.h).
        for(int k=0;k<3;++k){char c=char(rec[0x69+k]);if(c>'9')c=char(c-0x11);code+=c;}
        changed=note_locked(initials,code,0)||changed;   // last use 0: below every hero used on this PC
    }
    if(changed)heroes_write_locked();
}
void request_entry(int player,const std::string &initials,const std::string &code) {
    if(player<0||player>3||!letters(initials))return;
    std::string c=code;
    if(!digits(c)) {
        // A new hero: a code no hero with these initials on this PC has.
        std::mt19937 rng(std::random_device{}());
        const auto rows=heroes_list();
        for(int tries=0;tries<2000;++tries) {
            char b[8];std::snprintf(b,sizeof b,"%03u",unsigned(rng()%1000u));c=b;
            if(std::none_of(rows.begin(),rows.end(),[&](const HeroEntry &h){return h.initials==initials&&h.code==c;}))break;
        }
    }
    std::lock_guard lock(fill_mutex);
    fills.erase(std::remove_if(fills.begin(),fills.end(),[&](const Fill &f){return f.player==player;}),fills.end());
    fills.push_back({player,initials,c,0,0});
}
std::vector<EntryNote> take_entry_notes(){std::lock_guard lock(fill_mutex);auto n=std::move(entry_notes);entry_notes.clear();return n;}
void entries_poll(const Ram &ram,bool auto_code) {
    auto has_fill=[&](int p){std::lock_guard lock(fill_mutex);return std::any_of(fills.begin(),fills.end(),[&](const Fill &f){return f.player==p;});};
    // A slot that has played a hero continues it: initials and code are entered for the player.
    if(auto_code&&!(ram.u32(kGameState)&0x8000u))
        for(int p=0;p<4;++p) {
            const uint32_t rec=record(p);
            if(ram.u32(rec+kState)!=2u||ram.u8(rec+kEntryDone)!=0||ram.u16(rec+kNameLen)!=0||has_fill(p))continue;
            HeroEntry hero;
            if(!slot_hero(p,hero))continue;
            bool taken=false;   // the same passport already in play for another player: the arcade's entry
            for(int q=0;q<4;++q)if(q!=p&&read_text(ram,record(q)+kInitials)==hero.initials&&read_text(ram,record(q)+kCode)==hero.code)taken=true;
            if(taken)continue;
            request_entry(p,hero.initials,hero.code);
            std::lock_guard lock(fill_mutex);
            entry_notes.push_back({p,hero.initials,true});
        }
    if(auto_code&&!(ram.u32(kGameState)&0x8000u))
        for(int p=0;p<4;++p) {
            const uint32_t rec=record(p);
            if(ram.u32(rec+kState)!=3u||ram.u8(rec+kEntryDone)!=0||ram.u16(rec+kCodeLen)!=0)continue;
            if(has_fill(p))continue;
            const std::string initials=read_text(ram,rec+kInitials);
            if(!letters(initials))continue;
            std::string code;
            for(const auto &h:heroes_list())if(h.initials==initials){code=h.code;break;}   // newest first
            request_entry(p,initials,code);
            std::lock_guard lock(fill_mutex);
            for(auto &f:fills)if(f.player==p)f.stage=1;                                     // the initials are the player's own
            entry_notes.push_back({p,initials,!code.empty()});
        }
    {
        std::lock_guard lock(fill_mutex);
        for(auto &f:fills) {
            const uint32_t rec=record(f.player),state=ram.u32(rec+kState);
            ++f.polls;
            if(f.stage==0&&state==2u&&ram.u8(rec+kEntryDone)==0) {
                for(uint32_t i=0;i<3;++i)ram.put8(rec+kInitials+i,uint8_t(f.initials[i]));
                ram.put8(rec+kInitials+3,0);ram.put16(rec+kNameLen,3);
                f.stage=1;f.polls=0;
            }else if(f.stage==1&&state==2u&&ram.u8(rec+kEntryDone)!=0) {
                if(int16_t(ram.u16(rec+kMsgTimer))>10)ram.put16(rec+kMsgTimer,10); // the initials blink briefly
            }else if(f.stage>=1&&state==3u&&ram.u8(rec+kEntryDone)==0&&ram.u16(rec+kCodeLen)==0) {
                for(uint32_t i=0;i<3;++i)ram.put8(rec+kCode+i,uint8_t(f.code[i]));
                ram.put8(rec+kCode+3,0);ram.put16(rec+kCodeLen,3);
                f.stage=2;f.polls=0;
            }else if(f.stage==2&&state==3u&&ram.u8(rec+kEntryDone)!=0) {
                if(int16_t(ram.u16(rec+kMsgTimer))>30)ram.put16(rec+kMsgTimer,30); // the "found" / "new" message, briefly
                f.stage=3;
            }
        }
        // Done (code entered) or abandoned (the entry went away, or a long wait).
        fills.erase(std::remove_if(fills.begin(),fills.end(),[&](const Fill &f){
            const uint32_t state=ram.u32(record(f.player)+kState);
            return f.stage==3||(f.stage>0&&state!=2u&&state!=3u)||f.polls>200000;
        }),fills.end());
    }
    // A finished code entry (found or new passport) is noted, typed or filled.
    for(int p=0;p<4;++p) {
        const uint32_t rec=record(p),state=ram.u32(rec+kState);
        if(last_state[size_t(p)]==3u&&state!=3u) {
            const uint16_t status=ram.u16(rec+kPpStatus);
            if(status==0||status==2)heroes_note(read_text(ram,rec+kInitials),read_text(ram,rec+kCode),p);
        }
        last_state[size_t(p)]=state;
    }
}
}
