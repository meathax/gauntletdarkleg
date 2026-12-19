// Named heroes in the running game: see profile_play.h and docs/save_game.md.
#include "profile_play.h"
#include "passport_index.h"
#include "recomp.h"
#include "save_profile.h"
#include "scene_render/camera_rig_signal.h"
#include <algorithm>
#include <array>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <vector>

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
// The game's own panel routines, run for both slots after a move: calls made from CsCountdownUpdate's entry that
// return to it (the hook then goes on to the next, and last restores the routine's own argument and return address).
struct GuestCall { uint32_t fn,a0,a1; };
std::vector<GuestCall> move_calls;
bool move_calling=false;
uint64_t move_saved[5]{};   // a0..a3, ra of CsCountdownUpdate's own call
uint64_t sext32(uint32_t v){return uint64_t(int64_t(int32_t(v)));}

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
        last_block[size_t(slot)].clear();
        injected[size_t(slot)].clear();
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
    if(brought[size_t(slot)]||!profile::valid_block(s.inject))return;
    // PassportCodeEntryUpdate creates a blank passport for both a bad
    // checksum (1) and a missing entry (2), including during a party.
    bool restore=status==1||status==2;
    // A valid party passport can hold progress since joining. Compare only
    // local saves. A recovered profile may still mark a past import pending
    // even though the arcade has since saved higher levels or XP.
    if(!s.online&&status==0){
        const auto disk=block_of(ram,slot);
        if(disk!=s.inject){
            if(s.inject_found)restore=!profile::ahead(disk,s.inject);
            else restore=!profile::valid_block(disk)||profile::ahead(s.inject,disk);
        }
    }
    if(restore) {
        const uint32_t at=kBlocks+uint32_t(slot)*0x200u;
        for(uint32_t i=0;i<0x200u&&i<s.inject.size();++i)ram.put8(at+i,s.inject[i]);
        injected[size_t(slot)]=s.inject;brought[size_t(slot)]=true;
    }
}
}

void set_seat(int slot,const Seat &seat){
    if(slot<0||slot>3)return;
    {
        std::lock_guard lock(seat_mutex);
        seats[size_t(slot)]=seat;seats[size_t(slot)].set=true;
        profile::set_shown_name(slot,seat.name);
    }
    const auto h=profile::find(seat.name);
    gdl::scene_render::camrig::seed_zoom(slot,h?h->camera_zoom:1.0f);
}
void clear_seat(int slot){
    if(slot<0||slot>3)return;
    {
        std::lock_guard lock(seat_mutex);
        seats[size_t(slot)]=Seat{};
        profile::set_shown_name(slot,{});
    }
    gdl::scene_render::camrig::seed_zoom(slot,1.0f);
}
void clear_seats(){
    {
        std::lock_guard lock(seat_mutex);seats.fill(Seat{});
        for(int p=0;p<4;++p)profile::set_shown_name(p,{});
    }
    for(int p=0;p<4;++p)gdl::scene_render::camrig::seed_zoom(p,1.0f);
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
            char b[4];
            auto next_code=[&]{std::snprintf(b,sizeof b,"9%02d",(((std::atoi(s.code.c_str())-900+1)%100)+100)%100);s.code=b;};
            next_code();
            for(int r=0;r<100&&profile::reserved_code(s.code);++r)next_code();   // bounded: never spin on a full table
        }
    }
    std::array<std::string,4> names{};
    {
        std::lock_guard lock(seat_mutex);
        seats=std::move(next);
        for(int p=0;p<4;++p){
            names[size_t(p)]=seats[size_t(p)].set?seats[size_t(p)].name:std::string();
            profile::set_shown_name(p,seats[size_t(p)].name);
        }
    }
    for(int p=0;p<4;++p){
        const auto h=names[size_t(p)].empty()?std::nullopt:profile::find(names[size_t(p)]);
        gdl::scene_render::camrig::seed_zoom(p,h?h->camera_zoom:1.0f);
    }
    return true;
}

std::vector<Capture> poll(const Ram &ram,unsigned owned){
    std::vector<Capture> out;
    for(int p=0;p<4;++p) {
        if(!((owned>>p)&1u))continue;
        const uint32_t rec=record(p),state=ram.u32(rec+0xC8u);
        // Only once the game has this hero's passport in the slot: past the entry, the key in the record.
        if(state==2u||state==3u||(state==0u&&last_block[size_t(p)].empty()))continue;
        if(same_block(ram,p,last_block[size_t(p)]))continue; // no seat lock or allocation on unchanged polls
        Seat s;
        {
            std::lock_guard lock(seat_mutex);
            const Seat &live=seats[size_t(p)];
            if(!live.set)continue;
            s.name=live.name;s.initials=live.initials;s.code=live.code;s.online=live.online;
        }
        if(!same_text(ram,rec+kInitials,s.initials)||!same_text(ram,rec+kCode,s.code))continue;
        auto block=block_of(ram,p);
        if(!profile::valid_block(block))continue;
        // A host poll can land part way through PassportPlayerSave. Its magic is
        // written first and cannot distinguish a mixed block from a finished one.
        // A block we just supplied has no matching disk checksum until the next save.
        if(block!=injected[size_t(p)]&&!passport::committed(ram,p,block))continue;
        last_block[size_t(p)]=block;
        bool pending=s.online;
        if(!s.online&&!injected[size_t(p)].empty()) {
            // Brought in from an online party: still pending until the game packs (and so saves) a block of its own.
            if(block==injected[size_t(p)])pending=true;
            else injected[size_t(p)].clear();
        }
        if(!s.online){
            // A later entry on the same seat must never reapply the original party snapshot.
            std::lock_guard lock(seat_mutex);
            auto &live=seats[size_t(p)];
            if(live.set&&!live.online&&live.name==s.name&&live.code==s.code){
                live.inject=block;live.inject_found=pending;
            }
        }
        out.push_back({p,s.name,std::move(block),pending,s.online?std::string{}:s.code});
    }
    return out;
}
void reset_tracking(){
    move_calls.clear();move_calling=false;
    for(auto &b:last_block)b.clear();
    for(auto &b:injected)b.clear();
    brought.fill(false);
}

// ---- Player slot move (profile_play.h).
namespace {
bool swap_bytes(const Ram &ram,uint32_t a,uint32_t b,uint32_t n){
    const size_t pa=a&0x1FFFFFFFu,pb=b&0x1FFFFFFFu;
    if(!ram.data||pa+n>ram.size||pb+n>ram.size)return false;
    std::swap_ranges(ram.data+pa,ram.data+pa+n,ram.data+pb);
    return true;
}
// A record that changed places: pointers into its old place follow it.
void rebase(const Ram &ram,uint32_t rec,uint32_t old){
    for(uint32_t off=0;off+4u<=console::kPlayerSize;off+=4u){
        const uint32_t v=ram.u32(rec+off);
        if(v>=old&&v<old+console::kPlayerSize)ram.put32(rec+off,v-old+rec);
    }
}
}
void (*on_move)(int from,int to)=nullptr;
bool can_move(const Ram &ram,int from,int to){
    if(from<0||from>3||to<0||to>3||from==to)return false;
    if(ram.u32(kGameStateWord)!=kSelectScreen)return false;
    const uint32_t in=ram.u32(kInGameWord);
    if(!((in>>from)&1u)||((in>>to)&1u)||((ram.u32(kWaitingWord)>>to)&1u))return false;
    return ram.u32(record(from)+kRecState)==4u&&ram.u32(record(to)+kRecState)==0u;
}
bool move_player(const Ram &ram,int from,int to){
    if(!can_move(ram,from,to))return false;
    const uint32_t a=record(from),b=record(to),f=uint32_t(from),t=uint32_t(to);
    if(!swap_bytes(ram,a,b,console::kPlayerSize))return false;
    rebase(ram,b,a);rebase(ram,a,b);
    ram.put32(a+kRecIndex,f);ram.put32(b+kRecIndex,t);
    ram.put32(b+kRecDataLoaded,0);   // CsJoinersUpdate loads the character data, the statistics and the panel of the new slot
    // PassportBlockSave uses the slot's entry number and writes its entire letter
    // index back. Move them together or the next commit can overwrite another hero.
    const auto swap_slot=[&](uint32_t base,uint32_t stride){
        swap_bytes(ram,base+f*stride,base+t*stride,stride);
    };
    swap_slot(kBlocks,0x200u);
    swap_slot(kClasses,kClassesBytes);
    swap_slot(passport::kRecords,passport::kRecordBytes);
    swap_slot(passport::kLetter,1);
    swap_slot(passport::kStamp,4);
    swap_slot(passport::kUsed,2);
    swap_slot(passport::kCount,2);
    swap_slot(passport::kEntry,4);
    swap_slot(kLatch100,4);
    // This frame's presses were the old slot's: neither slot acts on them.
    for(uint32_t p:{f,t}){ram.put32(kLatched+p*4u,0);ram.put32(kRepeat+p*4u,0);}
    const uint32_t in=ram.u32(kInGameWord);
    ram.put32(kInGameWord,(in&~(1u<<f))|(1u<<t));
    std::string moved_names[2];
    {
        std::lock_guard lock(seat_mutex);
        std::swap(seats[size_t(from)],seats[size_t(to)]);
        for(int i=0;i<2;++i){
            const int p=i==0?from:to;
            moved_names[i]=seats[size_t(p)].set?seats[size_t(p)].name:std::string();
            profile::set_shown_name(p,moved_names[i]);
        }
    }
    for(int i=0;i<2;++i){
        const int p=i==0?from:to;
        const auto h=moved_names[i].empty()?std::nullopt:profile::find(moved_names[i]);
        gdl::scene_render::camrig::seed_zoom(p,h?h->camera_zoom:1.0f);
    }
    std::swap(last_block[size_t(from)],last_block[size_t(to)]);
    std::swap(injected[size_t(from)],injected[size_t(to)]);
    std::swap(brought[size_t(from)],brought[size_t(to)]);
    if(on_move)on_move(from,to);
    // The slot left behind goes back to an empty panel (its HUD blits hidden, the column's plain border); the new
    // slot gets a joining player's frame, and CsJoinersUpdate fills it in on the next frame (+0x960 is 0).
    move_calls.push_back({kHudPanelSet,f,0});
    move_calls.push_back({kPlayerPanelSetup,f,0});
    move_calls.push_back({kHudPanelSet,t,0});
    return true;
}
void step(recomp_context *ctx,const Ram &ram,uint32_t pc,uint32_t raw){
    switch(pc&~0x20000000u){
    // Only the five PassportMissing returns that guard PassportPlayerCommit.
    // Leave code-character rendering, high scores and other arcade rules alone.
    case 0x8001E9F0u:case 0x8001EBE4u:case 0x8001FEACu:case 0x800873BCu:case 0x800878F8u:{
        if(ctx->r2!=0||(raw!=0x10400006u&&raw!=0x10400038u&&raw!=0x50400005u))return;
        const int p=slot_of_record(uint32_t(ctx->r16));
        if(p>=0&&ram.u32(record(p)+console::kBarred)&&seated(p)&&console::has_passport(ram,p))
            ctx->r2=sext32(0xFFFFFFFFu);
        return;
    }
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
        // A player asked for another slot (LB / RB): between the game's own routines of this frame.
        if(move_request.load(std::memory_order_relaxed)!=0) {
            if(const uint32_t r=move_request.exchange(0,std::memory_order_acq_rel)) {
                const int from=int((r>>2)&3u),to=int(r&3u);
                const bool ok=move_player(ram,from,to);
                const uint32_t serial=(move_done.load(std::memory_order_relaxed)>>8)+1u;
                move_done.store(serial<<8|uint32_t(ok)<<4|uint32_t(from)<<2|uint32_t(to),std::memory_order_release);
                std::printf("Player slot: player %d %s player %d\n",from+1,ok?"now plays as":"could not move to",to+1);
                std::fflush(stdout);
            }
        }
        if(!move_calls.empty()) {
            if(!move_calling){move_calling=true;move_saved[0]=ctx->r4;move_saved[1]=ctx->r5;move_saved[2]=ctx->r6;move_saved[3]=ctx->r7;move_saved[4]=ctx->r31;}
            const GuestCall c=move_calls.front();move_calls.erase(move_calls.begin());
            ctx->r4=sext32(c.a0);ctx->r5=sext32(c.a1);ctx->r31=sext32(pc);
            gdl_transfer(ctx,c.fn);return;
        }
        if(move_calling){move_calling=false;ctx->r4=move_saved[0];ctx->r5=move_saved[1];ctx->r6=move_saved[2];ctx->r7=move_saved[3];ctx->r31=move_saved[4];}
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
