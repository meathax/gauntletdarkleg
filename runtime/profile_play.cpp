// Named heroes in the running game: see profile_play.h and docs/save_game.md.
#include "profile_play.h"
#include "recomp.h"
#include "save_profile.h"
#include <array>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>

extern "C" {
uint8_t gdl_profile_hooks=0;
uint8_t gdl_profile_no_timers=0;
}

namespace gdl::profile_play {
namespace {
using console::Ram;
using console::record;
std::mutex seat_mutex;
std::array<Seat,4> seats;
// Simulation thread.
std::array<std::vector<uint8_t>,4> last_block;   // last block captured per slot
std::array<std::vector<uint8_t>,4> injected;     // block brought in, until the game packs a different one
std::array<bool,4> brought{};                     // the current entry has brought its block in

int slot_of_record(uint32_t rec){
    rec=(rec&0x1FFFFFFFu)|0x80000000u;
    if(rec<console::kPlayers)return -1;
    const uint32_t d=rec-console::kPlayers;
    if(d%console::kPlayerSize||d/console::kPlayerSize>3)return -1;
    return int(d/console::kPlayerSize);
}
bool get(int slot,Seat &out){
    if(slot<0||slot>3)return false;
    std::lock_guard lock(seat_mutex);
    if(!seats[size_t(slot)].set)return false;
    out=seats[size_t(slot)];return true;
}
void write_text(const Ram &ram,uint32_t at,const std::string &s,size_t room){
    size_t i=0;
    for(;i<s.size()&&i+1<room;++i)ram.put8(at+uint32_t(i),uint8_t(s[i]));
    ram.put8(at+uint32_t(i),0);
}
bool same_text(const Ram &ram,uint32_t at,const std::string &s){
    for(size_t i=0;i<s.size();++i)if(ram.u8(at+uint32_t(i))!=uint8_t(s[i]))return false;
    return true;
}
std::vector<uint8_t> block_of(const Ram &ram,int slot){
    std::vector<uint8_t> b(profile::kBlockBytes);
    const uint32_t at=kBlocks+uint32_t(slot)*0x200u;
    for(uint32_t i=0;i<0x200u;++i)b[i]=ram.u8(at+i);
    return b;
}
bool same_block(const Ram &ram,int slot,const std::vector<uint8_t> &b){
    if(b.size()!=profile::kBlockBytes)return false;
    const size_t at=size_t((kBlocks+uint32_t(slot)*0x200u)&0x1FFFFFFFu);   // block_of's bytes, as Ram::u8 reads them
    return ram.data&&at+0x200u<=ram.size&&std::memcmp(ram.data+at,b.data(),0x200u)==0;
}
void name_entry(const Ram &ram,int slot){
    Seat s;
    if(!get(slot,s))return;
    const uint32_t rec=record(slot);
    if(ram.u32(rec+0xC8u)!=2u)return;
    if(ram.u8(rec+kEntryDone)==0){
        // The three letters as typed; the repeat timer keeps a held button from taking a fourth.
        write_text(ram,rec+kInitials,s.initials,4);
        ram.put16(rec+kNameLen,3);ram.put16(rec+kNameRpt,30);
        brought[size_t(slot)]=false;
    }else ram.put16(rec+kMsgTimer,0);   // the initials do not blink: the result now
}
void code_entry(const Ram &ram,int slot){
    Seat s;
    if(!get(slot,s))return;
    const uint32_t rec=record(slot);
    if(ram.u32(rec+0xC8u)!=3u)return;
    if(ram.u8(rec+kEntryDone)==0){
        write_text(ram,rec+kCode,s.code,4);
        ram.put16(rec+kCodeLen,3);ram.put16(rec+kCodeRpt,30);
        return;
    }
    ram.put16(rec+kMsgTimer,0);          // no "passport found" message: the result now
    // The game reloads the player from the slot's block right after this call (PlayerUpdate state 3,
    // PassportPlayerReload): a block written now is what the hero plays with.
    const int status=int16_t(ram.u16(rec+kStatus));
    if(!s.inject.empty()&&!brought[size_t(slot)]&&(status==2||(s.inject_found&&(status==0||status==1)))) {
        const uint32_t at=kBlocks+uint32_t(slot)*0x200u;
        for(uint32_t i=0;i<0x200u&&i<s.inject.size();++i)ram.put8(at+i,s.inject[i]);
        injected[size_t(slot)]=s.inject;brought[size_t(slot)]=true;
    }
}
}

void set_seat(int slot,const Seat &seat){
    if(slot<0||slot>3)return;
    std::lock_guard lock(seat_mutex);
    seats[size_t(slot)]=seat;seats[size_t(slot)].set=true;
    profile::set_shown_name(slot,seat.name);
}
void clear_seat(int slot){
    if(slot<0||slot>3)return;
    std::lock_guard lock(seat_mutex);
    seats[size_t(slot)]=Seat{};
    profile::set_shown_name(slot,{});
}
void clear_seats(){
    std::lock_guard lock(seat_mutex);seats.fill(Seat{});
    for(int p=0;p<4;++p)profile::set_shown_name(p,{});
}
Seat seat(int slot){Seat s;get(slot,s);return s;}
// The per-frame hooks and the input thread ask only for the flag or the name: no copy of the block to bring in.
bool seated(int slot){
    if(slot<0||slot>3)return false;
    std::lock_guard lock(seat_mutex);
    return seats[size_t(slot)].set;
}
std::string seat_name(int slot){
    if(slot<0||slot>3)return {};
    std::lock_guard lock(seat_mutex);
    return seats[size_t(slot)].set?seats[size_t(slot)].name:std::string();
}

bool apply_table(const std::vector<uint8_t> &t){
    const auto heroes=profile::decode_seat_table(t);
    if(!heroes)return false;
    std::array<Seat,4> next{};
    for(const auto &[slot,hero]:*heroes){
        Seat s;s.set=true;s.online=true;s.name=hero.name;s.initials=profile::initials_of(hero.name);
        s.code=profile::online_code(hero.name);s.inject=hero.block;s.inject_found=false;
        next[size_t(slot)]=std::move(s);
    }
    // Two members whose names start alike can hash to one 9xx code: they would share (and overwrite) one passport. The
    // later slot takes the next free 9xx code; the table is the same on every PC, so every PC picks the same one.
    for(int p=1;p<4;++p) {
        auto &s=next[size_t(p)];
        if(!s.set)continue;
        const auto clash=[&]{for(int q=0;q<p;++q)if(next[size_t(q)].set&&next[size_t(q)].initials==s.initials&&next[size_t(q)].code==s.code)return true;return false;};
        for(int n=0;n<100&&clash();++n) {
            char b[4];std::snprintf(b,sizeof b,"9%02d",(std::atoi(s.code.c_str())-900+1)%100);
            s.code=b;
            while(profile::reserved_code(s.code)){std::snprintf(b,sizeof b,"9%02d",(std::atoi(s.code.c_str())-900+1)%100);s.code=b;}
        }
    }
    std::lock_guard lock(seat_mutex);
    seats=std::move(next);
    for(int p=0;p<4;++p)profile::set_shown_name(p,seats[size_t(p)].name);
    return true;
}

std::vector<Capture> poll(const Ram &ram,unsigned owned){
    std::vector<Capture> out;
    for(int p=0;p<4;++p) {
        if(!((owned>>p)&1u))continue;
        const uint32_t rec=record(p),state=ram.u32(rec+0xC8u);
        // Only once the game has this hero's passport in the slot: past the entry, the key in the record.
        if(state==0u||state==2u||state==3u)continue;
        Seat s;
        {
            std::lock_guard lock(seat_mutex);
            const Seat &live=seats[size_t(p)];
            if(!live.set)continue;
            s.name=live.name;s.initials=live.initials;s.code=live.code;s.online=live.online;
        }
        if(!same_text(ram,rec+kInitials,s.initials)||!same_text(ram,rec+kCode,s.code))continue;
        if(same_block(ram,p,last_block[size_t(p)]))continue;   // every poll: no copy while nothing changed
        auto block=block_of(ram,p);
        if(!profile::valid_block(block))continue;
        last_block[size_t(p)]=block;
        bool pending=s.online;
        if(!s.online&&!injected[size_t(p)].empty()) {
            // Brought in from an online party: still pending until the game packs (and so saves) a block of its own.
            if(block==injected[size_t(p)])pending=true;
            else injected[size_t(p)].clear();
        }
        out.push_back({p,s.name,std::move(block),pending});
    }
    return out;
}
void reset_tracking(){
    for(auto &b:last_block)b.clear();
    for(auto &b:injected)b.clear();
    brought.fill(false);
}

void step(recomp_context *ctx,const Ram &ram,uint32_t pc,uint32_t raw){
    switch(pc&~0x20000000u){
    case kNameEntry:name_entry(ram,int(ctx->r4&3u));return;
    case kCodeEntry:code_entry(ram,int(ctx->r4&3u));return;
    case kSoundName:case kSoundCode:
        // "Enter your initials" / "Enter your password": there is nothing to enter any more.
        gdl_transfer(ctx,uint32_t(ctx->r31));return;
    case kSoundOk:
        if(seated(int(ctx->r4&3u)))gdl_transfer(ctx,uint32_t(ctx->r31));
        return;
    case kDrawName:
        if(raw==kDrawNameRaw) {
            const int slot=slot_of_record(uint32_t(ctx->r4));
            const std::string name=seat_name(slot);
            if(!name.empty())write_text(ram,uint32_t(ctx->r29)+0x18u,name,8); // sp+0x18..+0x1F: the frame's free words
        }
        return;
    case kStatsName:
        if(raw==kJalTextScaled) {
            const std::string name=seat_name(slot_of_record(uint32_t(ctx->r16)));
            if(!name.empty())write_text(ram,uint32_t(ctx->r29)+0x18u,name,16);
        }
        return;
    case kNameNumber:case kCodeNumber:
        if(raw==kJalHudNumber&&seated(int(ctx->r19&3u)))gdl_transfer(ctx,pc+8u);   // the entry's countdown: not drawn
        return;
    case kJoinNumber:
        if(raw==kJalHudNumber&&gdl_profile_no_timers) {
            // A joining player's character choice: the seconds stay up and are not drawn.
            const uint32_t rec=record(int(ctx->r19&3u));
            if(int32_t(ram.u32(rec+kJoinSeconds))<9)ram.put32(rec+kJoinSeconds,9u);
            gdl_transfer(ctx,pc+8u);
        }
        return;
    case kSelectCountdown:
        // The select screen's count-down (20 s) keeps running from the top; it reaches 0 only when the game
        // itself stops it (everybody has chosen).
        if(gdl_profile_no_timers&&ram.u32(kSelectMinutes)+ram.u32(kSelectSeconds)!=0u)ram.put32(kSelectMinutes,20u);
        return;
    case kMapUpdate:
        if(gdl_profile_no_timers) {
            const uint32_t state=ram.u32(kMapState);
            if(state==2u||state==6u) {
                float t=ram.f32(kGameTime)+30.0f;uint32_t v;std::memcpy(&v,&t,4);
                ram.put32(kMapTime,v);
            }
        }
        return;
    case kSelectPrint:case kMapPrintA:case kMapPrintB:
        if(raw==kJalTextPrintf&&gdl_profile_no_timers)ram.put32(uint32_t(ctx->r29)+0x10u,kEmptyString);   // the count-down number prints nothing
        return;
    default:return;
    }
}
}
