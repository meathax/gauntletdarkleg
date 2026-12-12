// Game-aware diagnostic auto-player. See autoplay.h and docs/game_state_map.md.
//
// Script (GDL_AUTOPLAY): one flat JSON object, all keys optional:
//   "players"        1..4   players the bot drives (default 1)
//   "mode"           "play" (default) | "probe" (walk the eight directions and log the motion) | "observe"
//   "realm"          realm id to choose in the journey hub (1 castle, 2 mountain, 3 desert, 4 forest,
//                    7 province, 9 ice, 10 dream, 11 sky, 5/6/8 the late realms); default: whatever is offered
//   "char_steps"     character-select cursor steps for player 1 (player n uses char_steps+n-1)
//   "char_down"      character-select steps down the class list first, the same for every player (the list has two columns:
//                    left/right changes column, up/down changes class row)
//   "coin_health"    buy health (coin, coin, start) when a player's health is below this (default 400; 0 = never)
//   "continues"      how many continue countdowns each player answers with credits (default 1000000)
//   "join_after"     players 2..4 join one after another, player n+1 no earlier than n*join_after board seconds
//   "cell"           navigation cell size in world units (default 1.0)
//   "idle_exit"      1 = stand still on the exit until everybody is there (default 1)
//   "goal"           "exit" (default) | "explore" (visit every item before the exit)
//   "seed"           seed of the deterministic tie-break generator (default 1)
//   "hold"           bit mask of players (1 = player 1) who join and then stand still in the level, while the others
//                    play on alone (split-screen: how far apart the players can get)
//
// GDL_AUTOPLAY_RECORD=PATH writes every pad change the bot makes, at the exact input-read cycle, as a
// GDL_INPUT_REPLAY_V1 file. Without the assists the bot only presses buttons, so replaying that file
// with --input-replay (no GDL_AUTOPLAY) reproduces the run (tools/perf/benchmark1.py uses this).
//
// DIAGNOSTIC ASSIST (off unless the script says so; it exists only inside this bot, so it
// cannot be active without GDL_AUTOPLAY). With it the bot WRITES GUEST RAM to get through
// the game: it proves "the port does not stop here", never gameplay equivalence.
//   "diagnostic_assist_writes_guest_ram"  1 = enable everything below
//   "levels"         comma separated level ids to enter in order (realm<<8 | index, docs/game_state_map.md)
//   "play_seconds"   honest bot play in each level before the assist takes over (default 15)
//   "tour_seconds"   then teleport from item to item (pickups, chests, triggers) for this long (default 15)
//   "end"            after the last listed level: "die" (health to 1, continue countdown, game over),
//                    "next" (keep leaving through exits in the game's own order), "stay" (default)
//   "hp_floor","hp_top"  health is rewritten to hp_top when below hp_floor (defaults 600, 900)
//   "xp"             experience added to every player (+0x7A4) when the assist takes over in a level
//                    (default 0); 12000 crosses a ten-level boundary and brings up the level-advance screen
//   "approach_boss"  1 = in the "stay" phase, while the boss critter (0x80236990) is still in state 0 and its
//                    type has a start range (+0xD4 > 0) that a playing player is outside, teleport the players to
//                    half that range from the boss (every 2 s, at most 5 times). Bosses like the Yeti (I5) start
//                    only when every player is within range, and the bot never walks there itself.
// What it writes: player health (+0x758), player position (+0x34..+0x3C, teleport to items and
// to the exit), the hub's portal index (0x8021D064), the pending level id (0x801524F4 during the
// map screen, player +0x768 while leaving), and, when a level has no reachable exit, the exit
// mode 0x8021CC08 (0x10000+id is the game's own debug level-select route, 3+n its secret-level
// route, 1 a plain exit) together with player state 6. Every write is logged with "ASSIST".
//
// TEST ASSIST (decompilation verification only; off unless GDL_BOT_ASSIST or the script key "test_assist" is set,
// and then it writes guest RAM like the diagnostic assist). A comma separated list of key=value items, applied once
// per game frame after a player has joined (coin start). Environment and script items are merged (env wins):
//   passports=N       0x8021CC64 (G_PASSPORTS_ON) = N
//   passport=K        every joined player takes the K-th (1 = first) passport model entry (0x80152F4C, 0x24 bytes each)
//                     whose player index equals the player: character (+8), initials (+0x208), code (+0x220)
//   level=N           player level (+0x7A0) = N, experience +0x7A4/+0x7A8 = LevelXp(N)/LevelXp(N+1)
//   keys=N            carried keys (+0x774) = N while the player plays (everywhere=1: in any joined state, also keys/potions/power)
//   potions=N         magic potions (+0x778) = N while the player plays
//   power=K:F[:T[:S]] timed power-up slots (+0x108, 16 bytes: time, kind, strength, flags) kind K flags F (0x hex ok), time T
//                     (default 60), strength S (default 1); several separated by '+'; written while the player plays
//   magic=N           the bot presses Magic every N frames while it plays
//   d454=1            0x8021D454 |= 1 (no player HUD in game state 0x400A); written from the start, before the join
//   bosscam=1         0x80157168 (G_BOSS_CAM_ACTIVE) = 1 once a player has joined (2: from the start)
//   poke=ADDR:VAL     write a guest word every frame from the start; several separated by '+' (0x8021CC4C:1 = G_MOVIE_CAMERA)
//   start_at=S        the bot joins (coin, coin, start) no earlier than S board seconds
//   stage=N:U:R       screenshot staging: when player 1 first plays a level, the first unstaged item whose type name is N
//                     (e.g. KEY, APPLE, HAMMER_ICON) is moved U world units up the screen and R to the right of player 1
//                     (camera yaw of that moment); several separated by '+'.
//                     The item node's translation (+0x60) is rewritten whenever the game changes it (its own bob is kept)
//   stage_show=1      with stage: staged items stay visible (node flag 0x2 cleared) wherever their own zone is
//   stand=1           player 1 keeps the stick centred and presses nothing while playing (with stage: the items stay put)
// Every item is logged with "TASSIST" in the bot log.
#include "autoplay.h"
#include "input_replay.h"
#include "gdl_runtime.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <filesystem>
#include <fstream>
#include <map>
#include <queue>
#include <set>
#include <sstream>
#include <unordered_map>
#include <unordered_set>

namespace {
using gdl::PadState;
constexpr uint32_t UP=1,DOWN=2,LEFT=4,RIGHT=8,FIGHT=16,MAGIC=32,TURBO=64,START=128,COIN=256;
constexpr uint64_t HZ=250000000;

// Guest addresses (docs/game_state_map.md).
constexpr uint32_t G_FRAME=0x8021CC18,G_STATE=0x8021CC00,G_LEVEL=0x8021CBE8,G_PAUSED=0x8021CBB4;
constexpr uint32_t G_PLAYERS=0x8021E3F0,PLAYER_STRIDE=0x964;
constexpr uint32_t P_POS=0x34,P_STATE=0xC8,P_HEALTH=0x758,P_ON_ITEM=0x838;
constexpr uint32_t G_ITEMS=0x8021CDA8,G_ITEM_COUNT=0x8021CDA0,ITEM_STRIDE=0xD8;
constexpr uint32_t G_PLACES=0x8022C058,G_PLACE_COUNT=0x8022C064,PLACE_STRIDE=0x3C;
constexpr uint32_t G_CUR_CAMERA=0x8021CF04,G_CAMERAS=0x8022C290,CAMERA_STRIDE=0x140;
constexpr uint32_t G_ENEMIES=0x80220BB0,ENEMY_STRIDE=0x368,ENEMY_COUNT=28;
constexpr uint32_t G_EXIT_MODE=0x8021CC08,G_NEXT_LEVEL=0x801524F4,G_LEVEL_RECORD=0x80154624,G_REALMS=0x801543E0,P_NEXT_LEVEL=0x768;
constexpr uint32_t G_HUB_PHASE=0x8021D05C,G_HUB_INDEX=0x8021D064,G_HUB_TABLE=0x80155850;
enum : uint32_t {GS_SELECT=0x400A,GS_START=0x400B,GS_JOURNEY=0x400C,GS_LOAD=0x400D,GS_MAP=0x400E,GS_PLAY=0x400F};
enum : int {PS_NONE=0,PS_PLAY=1,PS_ON_EXIT=6,PS_LEFT=7,PS_CONTINUE=11};

// Joystick directions, index 0 = up, clockwise in 45 degree steps.
constexpr uint32_t DIR_BUTTONS[8]={UP,UP|RIGHT,RIGHT,DOWN|RIGHT,DOWN,DOWN|LEFT,LEFT,UP|LEFT};
constexpr int DIR_DX[8]={0,1,1,1,0,-1,-1,-1},DIR_DZ[8]={-1,-1,0,1,1,1,0,-1}; // grid: "north" = -z

struct Item {int index,cls,sub;float x,y,z;char name[17];};
using Cell=int64_t;
// A cell is a square of ground on one height layer (levels stack floors above each other).
inline Cell cell_key(int cx,int cz,int layer){return (int64_t(cx&0xFFFFFF)<<32)|(int64_t(cz&0xFFFFFF)<<8)|int64_t(layer&0xFF);}
inline int cell_x(Cell c){return int(int32_t(uint32_t(c>>32)<<8)>>8);}
inline int cell_z(Cell c){return int(int32_t(uint32_t(c>>8)<<8)>>8);}
inline int cell_l(Cell c){return int(c&0xFF);}

class Bot final : public gdl::ReplayBot {
    const uint8_t *ram=nullptr;size_t ram_bytes=0;
    std::map<std::string,std::string> script;
    std::ofstream log;
    std::ofstream record;   // GDL_AUTOPLAY_RECORD: the bot's pad changes as an input replay (docs/input_replay.md)
    std::string dump_dir;std::vector<double> dump_at;size_t dump_next=0;std::set<uint32_t> dumped_states;
    uint32_t last_frame=~0u,last_state=~0u,frames=0,state_frames=0;
    uint64_t cycle=0;
    std::string mode="play",goal="exit";
    unsigned players=1,hold=0;int realm=-1,char_steps=0,char_down=0;float coin_health=400,cell=1.0f;long continues=1000000;double join_after=0;
    uint32_t rng=1;

    struct Step {uint32_t buttons;int frames;};
    struct Player {
        std::deque<Step> queue;          // scripted presses (menus, coins)
        uint32_t held=0;int hold_left=0;
        int state=0,prev_state=-1,state_frames=0;
        long continues_used=0;int menu_taps=0,cursor_done=0;
        // navigation
        float x=0,y=0,z=0,hp=0;
        int target=-2;float tx=0,tz=0;   // item index, -1 = free target, -2 = none
        std::vector<Cell> path;size_t path_at=0;
        Cell edge_from=0,edge_to=0;int edge_frames=0;float edge_best=0;
        int replan_in=0,target_frames=0;float target_best=1e9f;int no_progress=0;
        int dir=-1;float px=0,pz=0,cmd_x=0,cmd_z=0;int magic_after=0,fight_frames=0,edge_total=0;size_t visited_mark=0;
        std::unordered_map<int,int> avoid;   // item index -> frame until which it is not chosen
        int probe_step=0;float probe_x=0,probe_z=0;
    };
    std::array<Player,4> pl;
    std::array<bool,4> drive{};
    // Level map shared by the players: what was walked on and what stopped us.
    // Walls stay known for the level; what was found blocked with an enemy next to the
    // player may have been the enemy and is forgotten after 30 s (value = expiry frame).
    std::unordered_set<Cell> visited;
    std::unordered_map<Cell,uint32_t> blocked_cells;
    std::unordered_map<Cell,int> strikes;
    std::unordered_map<uint64_t,uint32_t> blocked_edges;   // edge -> expiry frame
    struct Enemy {float x,y,z;int generator;};   // generator: item index, -1 for a monster
    std::unordered_map<int,int> generator_frames,generator_avoid;
    std::vector<Enemy> enemies;
    float agree_sum=0;int agree_n=0,enclosed=0;
    bool verbose=std::getenv("GDL_AUTOPLAY_VERBOSE")!=nullptr;
    std::set<int> items_visited;
    std::vector<Item> items;

    // ---- test assist state (see the header comment) ----
    bool tassist=false;bool ta_bosscam_early=false;std::vector<std::pair<uint32_t,uint32_t>> ta_pokes;std::map<std::string,std::string> ta;double ta_start_at=0;int ta_magic=0;
    struct TPower {float t;int kind;float strength;uint32_t flags;};std::vector<TPower> ta_powers;
    std::set<std::string> ta_logged;
    static uint32_t level_xp(uint32_t l){return l<=60?(30u*l+1000u)*(l-1):165200u+4600u*(l-60);}
    double tnum(const char *k,double d) const {auto it=ta.find(k);return it==ta.end()?d:std::strtod(it->second.c_str(),nullptr);}
    void tlog(const std::string &what){if(log&&ta_logged.insert(what).second)log<<seconds()<<" TASSIST "<<what<<'\n'<<std::flush;}
    struct Staged{uint32_t node;float x,z,dy,wy;};
    std::vector<Staged> staged;uint32_t staged_level=0xFFFFFFFFu;
    void stage_items(uint32_t state) {
        if(state!=GS_PLAY||r32(G_PLAYERS+P_STATE)!=PS_PLAY)return;
        const uint32_t lvl=r32(G_LEVEL);
        if(lvl!=staged_level) {
            staged.clear();staged_level=lvl;read_items();
            const float px=rf(G_PLAYERS+P_POS),py=rf(G_PLAYERS+P_POS+4),pz=rf(G_PLAYERS+P_POS+8);
            // offsets are camera-relative: U up the screen, R to the right (docs/game_state_map.md section 5)
            const float yaw=rf(0x8022C290u+0x140u*r32(0x8021CF04u)+0x80u),su=std::sin(yaw),cu=std::cos(yaw);
            std::stringstream list(ta["stage"]);std::string one;
            while(std::getline(list,one,'+')) {
                std::stringstream f(one);std::string name,dx,dz;
                if(!std::getline(f,name,':')||!std::getline(f,dx,':')||!std::getline(f,dz,':'))continue;
                for(const Item &i:items) {
                    if(std::strncmp(i.name,name.c_str(),16)!=0||(name.size()<16&&i.name[name.size()]!=0))continue;
                    const uint32_t node=r32(r32(G_ITEMS)+ITEM_STRIDE*uint32_t(i.index)+4);
                    if(!ptr(node)||std::any_of(staged.begin(),staged.end(),[&](const Staged &s){return s.node==node;}))continue;
                    const float oy=rf(node+0x64);
                    const float u=std::strtof(dx.c_str(),nullptr),r=std::strtof(dz.c_str(),nullptr);
                    staged.push_back({node,px-su*u-cu*r,pz-cu*u+su*r,py+0.07f-oy,oy});
                    staged.back().wy=oy+staged.back().dy;wf(node+0x64,staged.back().wy);
                    tlog("stage "+name+" item "+std::to_string(i.index));
                    break;
                }
            }
        }
        for(Staged &s:staged) {                          // re-apply whatever the game rewrote (bob kept as an offset)
            if(rf(s.node+0x60)!=s.x)wf(s.node+0x60,s.x);
            if(rf(s.node+0x68)!=s.z)wf(s.node+0x68,s.z);
            const float y=rf(s.node+0x64);
            if(y!=s.wy){s.wy=y+s.dy;wf(s.node+0x64,s.wy);}
            if(ta.count("stage_show")){const uint32_t fl=r32(s.node+4);if(fl&2u)w32(s.node+4,fl&~2u);}   // shown although its zone is not
        }
    }
    void test_assist(uint32_t state) {
        bool joined=false;
        for(unsigned j=0;j<4;++j)if(drive[j]&&r32(G_PLAYERS+PLAYER_STRIDE*j+P_STATE)!=0)joined=true;
        for(const auto &pk:ta_pokes)w32(pk.first,pk.second);
        if(ta.count("stage"))stage_items(state);
        if(ta.count("d454")){w32(0x8021D454u,r32(0x8021D454u)|1u);tlog("D454 bit 0");}
        if(ta.count("bosscam")&&(joined||state==GS_PLAY||ta_bosscam_early)){w32(0x80157168u,1u);tlog("boss camera flag");}
        if(!joined)return;
        if(ta.count("passports")){w32(0x8021CC64u,uint32_t(tnum("passports",0)));tlog("passports on");}
        for(unsigned j=0;j<4;++j) {
            if(!drive[j])continue;
            const uint32_t P=G_PLAYERS+PLAYER_STRIDE*j;const uint32_t st=r32(P+P_STATE);
            if(st==0)continue;
            {
                if(ta.count("passport")) {
                    int want=int(tnum("passport",1));
                    for(uint32_t k=0;k<26;++k) {
                        const uint32_t e=0x80152F4Cu+k*0x24u;
                        if(r32(e)!=j)continue;
                        if(--want>0)continue;
                        w32(P+8,r32(e+4));w32(P+0x208,r32(e+8));w32(P+0x220,r32(e+0xC));
                        tlog("player "+std::to_string(j+1)+" takes passport entry "+std::to_string(k));
                        break;
                    }
                }
                if(ta.count("level")) {
                    const uint32_t l=uint32_t(tnum("level",1));
                    w32(P+0x7A0,l);w32(P+0x7A4,level_xp(l));w32(P+0x7A8,level_xp(l+1));tlog("level "+std::to_string(l));
                }
            }
            if((st==PS_PLAY&&state==GS_PLAY)||(ta.count("everywhere")&&st!=0)) {
                if(ta.count("keys")){w32(P+0x774,uint32_t(tnum("keys",0)));tlog("keys");}
                if(ta.count("potions")){w32(P+0x778,uint32_t(tnum("potions",0)));tlog("potions");}
                for(size_t k=0;k<ta_powers.size()&&k<10;++k) {
                    const uint32_t s=P+0x108u+0x10u*uint32_t(k);
                    wf(s,ta_powers[k].t);w32(s+4,uint32_t(ta_powers[k].kind));wf(s+8,ta_powers[k].strength);w32(s+0xC,ta_powers[k].flags);
                    tlog("power slot "+std::to_string(k));
                }
            }
        }
    }
    // ---- diagnostic assist state (see the header comment) ----
    uint8_t *wram=nullptr;
    bool assist=false,in_level=false,dying=false,finished=false,map_logged=false;
    std::vector<uint32_t> targets;size_t target_i=0;int target_tries=0,force_tries=0;
    float play_seconds=15,tour_seconds=15,hp_floor=600,hp_top=900;uint32_t xp_step=0;std::string end_mode="stay";
    bool approach_boss=false;int approach_tries=0;
    enum {A_PLAY,A_TOUR,A_EXIT,A_FORCE,A_GONE};int phase=A_PLAY;double level_start=0,phase_start=0;
    unsigned long hp_writes=0,teleports=0;uint32_t cur_level=~0u;
    std::vector<int> tour;size_t tour_i=0;bool load_from_map=false;
    void w32(uint32_t a,uint32_t v){a&=0x1FFFFFFF;if(wram&&a+4<=ram_bytes)std::memcpy(wram+a,&v,4);}
    void wf(uint32_t a,float f){uint32_t v;std::memcpy(&v,&f,4);w32(a,v);}
    bool have_target() const {return target_i<targets.size();}
    uint32_t target() const {return targets[target_i];}
    std::string level_name() const {
        const uint32_t rec=r32(G_LEVEL_RECORD);std::string s;
        if(ptr(rec))for(uint32_t k=0;k<8;++k){const char c=char(ram[((rec+8+k)&0x1FFFFFFF)%ram_bytes]);if(c<=32||c>126)break;s+=c;}
        return s;
    }
    void teleport(float x,float y,float z) {
        for(unsigned j=0;j<4;++j)if(drive[j]&&int(r32(G_PLAYERS+PLAYER_STRIDE*j+P_STATE))==PS_PLAY) {
            const uint32_t P=G_PLAYERS+PLAYER_STRIDE*j;
            const float base_x=x,base_z=z;
            x+=0.35f*float(j);z+=0.25f*float(j);   // never two players on exactly the same point
            // The game keeps the last frame's position twice (+0xB0, +0x80C) and moves from there with
            // collision, so a write to +0x34 alone is undone; the scene node (+0x0C -> +0x60) follows.
            for(const uint32_t at:{P+P_POS,P+0xB0u,P+0x80Cu}){wf(at,x);wf(at+4,y);wf(at+8,z);}
            wf(P+0x50,x);wf(P+0x54,y+2.5f);wf(P+0x58,z);
            if(const uint32_t node=r32(P+0xC);ptr(node)){wf(node+0x60,x);wf(node+0x64,y);wf(node+0x68,z);}
            x=base_x;z=base_z;
        }
        ++teleports;
    }
    void assist_state_change(uint32_t from,uint32_t to) {
        if(in_level&&to!=GS_PLAY) {
            static const char *const names[]={"play","tour","exit","forced","stay"};
            log<<seconds()<<" ASSIST left level "<<std::hex<<cur_level<<std::dec<<" after "<<seconds()-level_start<<" s in phase "<<names[phase]<<(dying?" (dying)":"")<<" to game state "<<std::hex<<to<<std::dec<<'\n'<<std::flush;
            in_level=false;
        }
        if(to==GS_MAP)map_logged=false;
        load_from_map=to==GS_LOAD&&from==GS_MAP;
        if(to==0x4013||to==0x4014){if(dying)finished=true;}
        if(to==GS_PLAY&&(from==GS_LOAD||from==GS_START)&&!in_level) {   // load -> 0x400B -> play
            cur_level=r32(G_LEVEL);in_level=true;phase=A_PLAY;level_start=phase_start=seconds();force_tries=0;approach_tries=0;tour.clear();tour_i=0;
            const char *verdict="unlisted";
            if(have_target()) {
                if(cur_level==target()){verdict="as requested";++target_i;target_tries=0;}
                else if(++target_tries>=2){verdict="NOT the requested level; giving up on that one";++target_i;target_tries=0;}
                else verdict="NOT the requested level; will ask again";
            }
            log<<seconds()<<" ASSIST entered level "<<std::hex<<cur_level<<std::dec<<" name "<<level_name()<<" type "<<int(r32(r32(G_LEVEL_RECORD)+0x34))<<" ("<<verdict<<")\n"<<std::flush;
        }
    }
    void assist_frame(uint32_t state) {
        if(state==GS_MAP&&have_target()) {
            // The map screen ends with "set level = pending id": name the level wanted.
            const uint32_t want=target();
            if(r32(G_NEXT_LEVEL)!=want||!map_logged) {
                for(uint32_t i=0;i<13;++i)if(r32(G_REALMS+0x2C*i)==(want>>8)&&r32(G_REALMS+0x2C*i+0x10)==0) {
                    w32(G_REALMS+0x2C*i+0x10,1);log<<seconds()<<" ASSIST realm "<<(want>>8)<<" was not enabled in the realm table; enabled\n";
                }
                if(!map_logged)log<<seconds()<<" ASSIST map screen: pending level "<<std::hex<<r32(G_NEXT_LEVEL)<<" -> "<<want<<std::dec<<(((r32(G_NEXT_LEVEL)^want)>>8)?" (CROSS-REALM override)":"")<<'\n'<<std::flush;
                map_logged=true;w32(G_NEXT_LEVEL,want);
            }
        }
        if(have_target()&&!in_level&&(state==GS_JOURNEY||state==GS_MAP||(state==GS_LOAD&&load_from_map))) {
            // The game derives the level to load from the players' "next level" fields (0x800137A0, called
            // when the hub closes and again after loading), and it skips levels whose record flag bit 0 is
            // clear unless the exit mode says "debug level select" (0x10000 + id).
            const uint32_t want=target();
            for(unsigned j=0;j<4;++j)if(drive[j]&&r32(G_PLAYERS+PLAYER_STRIDE*j+P_STATE)!=0)w32(G_PLAYERS+PLAYER_STRIDE*j+P_NEXT_LEVEL,want);
            if(state!=GS_JOURNEY) {
                bool need_mode=true;
                if((r32(G_LEVEL)>>8)==(want>>8)) {
                    const uint32_t world=r32(0x8015461C),table=ptr(world)?r32(world+0x1C):0;
                    if(ptr(table)&&(r32(table+(want&0xFF)*0x80+4)&1))need_mode=false;
                }
                if(need_mode&&r32(G_EXIT_MODE)!=0x10000u+want) {
                    if(state==GS_MAP)log<<seconds()<<" ASSIST exit mode "<<std::hex<<r32(G_EXIT_MODE)<<" -> "<<0x10000u+want<<std::dec<<" (debug level select: other realm, or a level the normal order skips)\n"<<std::flush;
                    w32(G_EXIT_MODE,0x10000u+want);
                }
            }
        }
        if(state!=GS_PLAY||!in_level)return;
        const double now=seconds(),t=now-level_start;
        bool any_play=false,any_waiting=false;
        for(unsigned j=0;j<4;++j)if(drive[j]) {
            const uint32_t P=G_PLAYERS+PLAYER_STRIDE*j;const int st=int(r32(P+P_STATE));
            if(st==PS_ON_EXIT)any_waiting=true;
            if(st==PS_PLAY) {
                any_play=true;const float hp=rf(P+P_HEALTH);
                if(dying){if(hp>3.0f)wf(P+P_HEALTH,1.0f);}
                else if(hp<hp_floor){wf(P+P_HEALTH,hp_top);++hp_writes;}
            }
            if((st==PS_ON_EXIT||st==PS_LEFT)&&have_target())w32(P+P_NEXT_LEVEL,target());
        }
        if(dying)return;
        switch(phase) {
        case A_PLAY:
            if(t<play_seconds)break;
            for(const auto &i:items)if(i.cls==1||i.cls==2||i.cls==5)tour.push_back(i.index);
            if(tour_seconds>0&&tour.size()>size_t(tour_seconds)) {   // one stop a second: thin the list evenly
                std::vector<int> pick;const size_t n=size_t(tour_seconds);
                for(size_t k=0;k<n;++k)pick.push_back(tour[k*tour.size()/n]);
                tour.swap(pick);
            }
            phase=(tour.empty()||tour_seconds<=0)?A_EXIT:A_TOUR;phase_start=now;
            if(xp_step)for(unsigned j=0;j<4;++j)if(drive[j]&&r32(G_PLAYERS+PLAYER_STRIDE*j+P_STATE)!=0) {
                const uint32_t at=G_PLAYERS+PLAYER_STRIDE*j+0x7A4,old=r32(at);
                w32(at,old+xp_step);log<<now<<" ASSIST P"<<j+1<<" experience "<<old<<" -> "<<old+xp_step<<'\n';
            }
            log<<now<<" ASSIST takes over in level "<<std::hex<<cur_level<<std::dec<<": tour of "<<tour.size()<<" items, then the exit\n"<<std::flush;
            break;
        case A_TOUR:
            if(now-phase_start>=tour_seconds||tour_i>=tour.size()){phase=A_EXIT;phase_start=now;break;}
            if(state_frames%30==0)if(const Item *i=find_item(tour[tour_i++]))teleport(i->x,i->y+0.3f,i->z);
            break;
        case A_EXIT: {
            if(!have_target()&&end_mode=="die"){dying=true;log<<now<<" ASSIST last listed level done: health to 1, no more top-ups\n"<<std::flush;break;}
            if(!have_target()&&end_mode!="next"){phase=A_GONE;log<<now<<" ASSIST stays in this level (honest play from here)\n"<<std::flush;break;}
            // Another realm, a secret level or the test realm: the game's own exit modes (3+n, 0x10000+id)
            // instead of the exit item, because a normal exit there leads through the hub.
            if(have_target()&&((target()>>8)!=(cur_level>>8)||(target()>>8)==0xC||(target()>>8)==0)&&any_play){phase=A_FORCE;phase_start=now-1000;break;}
            const Item *exit=nullptr;for(const auto &i:items)if(is_exit(i)){exit=&i;break;}
            if(exit&&now-phase_start<8.0) {
                if(any_play&&state_frames%45==0) {
                    teleport(exit->x,exit->y+0.3f,exit->z);
                    log<<now<<" ASSIST teleport to exit item "<<exit->index<<" ("<<exit->x<<' '<<exit->y<<' '<<exit->z<<")\n"<<std::flush;
                }
            } else if(any_play||any_waiting) {   // no exit item, or standing on it does not end the level (a boss is alive)
                phase=A_FORCE;phase_start=now-1000;
                log<<now<<(exit?" ASSIST the exit item did not end the level\n":" ASSIST no exit item in this level\n");
            }
            break;
        }
        case A_FORCE:
            if(!(any_play||any_waiting)||now-phase_start<25.0)break;
            if(force_tries>=3){dying=true;log<<now<<" ASSIST CANNOT LEAVE level "<<std::hex<<cur_level<<std::dec<<" after 3 forced exits; ending the game instead\n"<<std::flush;break;}
            ++force_tries;phase_start=now;
            {
                const uint32_t mode=!have_target()?1u:(target()>>8)==0xC?3u+(target()&0xFF):0x10000u+target();
                w32(G_EXIT_MODE,mode);
                for(unsigned j=0;j<4;++j)if(drive[j]&&int(r32(G_PLAYERS+PLAYER_STRIDE*j+P_STATE))==PS_PLAY)w32(G_PLAYERS+PLAYER_STRIDE*j+P_STATE,uint32_t(PS_ON_EXIT));
                log<<now<<" ASSIST forced exit "<<force_tries<<": exit mode "<<std::hex<<mode<<std::dec<<", players to state 6\n"<<std::flush;
            }
            break;
        case A_GONE:
            if(approach_boss&&any_play&&approach_tries<5&&state_frames%120==0) {
                const uint32_t crit=0x80236990u,type=r32(crit);   // boss critter record, type record (+0x88 flags, +0xD4 start range)
                if(!ptr(type)||r32(crit+4)!=0)break;
                const float range=rf(type+0xD4);
                if(!(range>0.0f))break;
                const float bx=rf(crit+0x30),by=rf(crit+0x34),bz=rf(crit+0x38);
                float far=0,px=0,pz=0;
                for(unsigned j=0;j<4;++j)if(drive[j]&&int(r32(G_PLAYERS+PLAYER_STRIDE*j+P_STATE))==PS_PLAY) {
                    const uint32_t P=G_PLAYERS+PLAYER_STRIDE*j;
                    const float dx=rf(P+P_POS)-bx,dz=rf(P+P_POS+8)-bz,d=std::sqrt(dx*dx+dz*dz);
                    if(d>far){far=d;px=dx;pz=dz;}
                }
                if(far<range*0.9f||far<=0.0f)break;
                const float k=0.5f*range/far,tx=bx+px*k,tz=bz+pz*k;
                teleport(tx,by+0.3f,tz);++approach_tries;
                log<<now<<" ASSIST boss in state 0, start range "<<range<<", farthest player "<<far<<": teleport to ("<<tx<<' '<<by<<' '<<tz<<"), try "<<approach_tries<<'\n'<<std::flush;
            }
            break;
        default:break;
        }
    }

    uint32_t r32(uint32_t a) const {a&=0x1FFFFFFF;if(a+4>ram_bytes)return 0;uint32_t v;std::memcpy(&v,ram+a,4);return v;}
    int16_t r16(uint32_t a) const {a&=0x1FFFFFFF;if(a+2>ram_bytes)return 0;int16_t v;std::memcpy(&v,ram+a,2);return v;}
    float rf(uint32_t a) const {uint32_t v=r32(a);float f;std::memcpy(&f,&v,4);return std::isfinite(f)?f:0.0f;}
    static bool ptr(uint32_t p){return p>=0x80000000u&&p<0x80800000u;}
    double seconds() const {return double(cycle)/HZ;}
    double num(const char *key,double fallback) const {auto it=script.find(key);return it==script.end()?fallback:std::strtod(it->second.c_str(),nullptr);}
    uint32_t random(){rng=rng*1664525u+1013904223u;return rng>>8;}

    void dump(const std::string &name) {
        if(dump_dir.empty())return;
        std::ofstream f(dump_dir+"/"+name,std::ios::binary);
        f.write(reinterpret_cast<const char*>(ram),std::streamsize(ram_bytes));
    }
    void tap(Player &p,uint32_t buttons,int press=5,int release=7){p.queue.push_back({buttons,press});p.queue.push_back({0,release});}
    void coin_and_start(Player &p){if(tassist&&log)log<<seconds()<<" TASSIST coin, coin, start queued (start press 30 frames later)\n"<<std::flush;tap(p,COIN,5,10);tap(p,COIN,5,10);tap(p,START,5,20);}

    // ---- level data -------------------------------------------------------
    void read_items() {
        items.clear();
        const uint32_t base=r32(G_ITEMS),places=r32(G_PLACES);const int n=int(r32(G_ITEM_COUNT)),nplace=int(r32(G_PLACE_COUNT));
        if(!ptr(base)||n<=0||n>4096)return;
        for(int i=0;i<n;++i) {
            const uint32_t it=base+ITEM_STRIDE*uint32_t(i);
            if(r16(it+0xAC)==-1)continue;
            const uint32_t info=r32(it),node=r32(it+4);
            if(!ptr(info))continue;
            Item item{};item.index=i;item.cls=int(r32(info));item.sub=int(r32(info+4));
            if(ptr(node)) {
                // World position: the node's translation carried up through its parents
                // (items riding on a boat or a lift are children of that object).
                float x=rf(node+0x60),y=rf(node+0x64),z=rf(node+0x68);
                uint32_t up=r32(node+0x18);
                for(int depth=0;depth<8&&ptr(up);++depth) {
                    const uint32_t m=up+0x3C;
                    const float nx=rf(m)*x+rf(m+12)*y+rf(m+24)*z+rf(m+36),ny=rf(m+4)*x+rf(m+16)*y+rf(m+28)*z+rf(m+40),nz=rf(m+8)*x+rf(m+20)*y+rf(m+32)*z+rf(m+44);
                    x=nx;y=ny;z=nz;up=r32(up+0x18);
                }
                item.x=x;item.y=y;item.z=z;
            }
            else if(i<nplace&&ptr(places)){const uint32_t pr=places+PLACE_STRIDE*uint32_t(i)+0x18;item.x=rf(pr);item.y=rf(pr+4);item.z=rf(pr+8);}
            else continue;
            for(int k=0;k<16;++k)item.name[k]=char(ram[((info+0x28+uint32_t(k))&0x1FFFFFFF)%ram_bytes]);
            items.push_back(item);
        }
    }
    const Item *find_item(int index) const {for(const auto &i:items)if(i.index==index)return &i;return nullptr;}
    Cell cell_of(float x,float z,float y) const {return cell_key(int(std::floor(x/cell)),int(std::floor(z/cell)),int(std::floor(y/8.0f))+64);}
    static uint64_t edge_key(Cell a,Cell b){if(a>b)std::swap(a,b);return uint64_t(a)*0x9E3779B97F4A7C15ull^uint64_t(b);}

    // A* over the cell grid; unknown cells are assumed free.
    bool plan(Player &p,Cell goal) {
        p.path.clear();p.path_at=0;
        const Cell start=cell_of(p.x,p.z,p.y);const int layer=cell_l(start);
        if(start==goal){p.path.push_back(goal);return true;}
        struct Node {float f;Cell c;bool operator<(const Node &o)const{return f>o.f;}};
        std::priority_queue<Node> open;std::unordered_map<Cell,float> g;std::unordered_map<Cell,Cell> from;
        auto h=[&](Cell c){const float dx=float(std::abs(cell_x(c)-cell_x(goal))),dz=float(std::abs(cell_z(c)-cell_z(goal)));return std::max(dx,dz)+0.41f*std::min(dx,dz);};
        g[start]=0;open.push({h(start),start});
        int expanded=0;
        while(!open.empty()&&expanded<60000) {
            const Node n=open.top();open.pop();
            if(n.c==goal)break;
            const float gc=g[n.c];
            if(n.f>gc+h(n.c)+0.001f)continue;
            ++expanded;
            for(int d=0;d<8;++d) {
                const Cell c=cell_key(cell_x(n.c)+DIR_DX[d],cell_z(n.c)+DIR_DZ[d],layer);
                if(c!=goal&&blocked_cells.count(c))continue;
                if(blocked_edges.count(edge_key(n.c,c)))continue;
                if(d&1) { // diagonal: both orthogonal neighbours must be passable
                    const Cell a=cell_key(cell_x(n.c)+DIR_DX[d],cell_z(n.c),layer),b=cell_key(cell_x(n.c),cell_z(n.c)+DIR_DZ[d],layer);
                    if(blocked_cells.count(a)||blocked_cells.count(b)||blocked_edges.count(edge_key(n.c,a))||blocked_edges.count(edge_key(n.c,b)))continue;
                }
                // Known ground is cheaper than unknown ground.
                const float step=((d&1)?1.41f:1.0f)*(visited.count(c)?1.0f:1.6f);
                const float ng=gc+step;
                auto it=g.find(c);
                if(it==g.end()||ng<it->second-0.0001f){g[c]=ng;from[c]=n.c;open.push({ng+h(c),c});}
            }
        }
        if(!from.count(goal))return false;
        std::vector<Cell> reverse;for(Cell c=goal;c!=start;c=from[c])reverse.push_back(c);
        p.path.assign(reverse.rbegin(),reverse.rend());
        return true;
    }
    // Joystick direction that moves the player along world direction (dx,dz).
    int steer_player=-1;   // player being steered (split-screen camera choice)
    int stick_for(float dx,float dz) const {
        uint32_t cam=G_CAMERAS+CAMERA_STRIDE*(r32(G_CUR_CAMERA)%6);
        // Split-screen runs (runtime/splitscreen.h): each player steers by their own published camera.
        if(steer_player>=0&&r32(0x8000E000u)==0x314C5053u&&r32(0x8021CC18u)-r32(0x8000E014u)<=2u&&(r32(0x8000E008u)>>steer_player&1u))   // fresh (not a boss fight)
            cam=0x8000E040u+0x140u*uint32_t(steer_player);
        const float yaw=rf(cam+0x80);
        const float fx=-std::sin(yaw),fz=-std::cos(yaw);     // screen "up" on the ground
        const float rx=fz,rz=-fx;                              // screen "right" (the world is left-handed seen from above)
        const float up=dx*fx+dz*fz,right=dx*rx+dz*rz;
        const float angle=std::atan2(right,up);                // 0 = up, clockwise
        int sector=int(std::lround(angle/(3.14159265f/4)));
        return ((sector%8)+8)%8;
    }
    static bool is_exit(const Item &i){return i.cls==9&&i.sub!=0x32;}
    static bool solid(const Item &i){return i.cls==2||i.cls==3||i.cls==4||i.cls==10;}
    void choose_target(Player &p) {
        // Items lie on walkable ground, so the bot hops from item to item, preferring
        // the ones that lead toward the exit; the exit itself once it is close or
        // nothing else is left ("goal":"explore" visits everything first).
        const Item *exit=nullptr;float exit_d=1e30f;
        for(const auto &i:items)if(is_exit(i)) {
            auto av=p.avoid.find(i.index);
            if(av!=p.avoid.end()&&int(frames)<av->second)continue;
            const float d=std::hypot(i.x-p.x,i.z-p.z)+3.0f*std::fabs(i.y-p.y);
            if(d<exit_d){exit_d=d;exit=&i;}
        }
        const bool explore=goal=="explore";
        const Item *best=nullptr;float best_score=1e30f;
        for(const auto &i:items) {
            if(is_exit(i)||i.cls==8||i.cls==13||i.cls==10||i.cls==3||i.cls==4||items_visited.count(i.index))continue;
            auto av=p.avoid.find(i.index);
            if(av!=p.avoid.end()&&int(frames)<av->second)continue;
            const float d=std::hypot(i.x-p.x,i.z-p.z)+3.0f*std::fabs(i.y-p.y);
            float score=d;
            if(exit&&!explore)score+=0.6f*(std::hypot(i.x-exit->x,i.z-exit->z)+3.0f*std::fabs(i.y-exit->y));
            if(i.cls==1&&i.sub==2)score-=4;      // keys open doors and chests
            if(i.cls==5)score-=6;                // triggers build bridges and open gates
            if(score<best_score){best_score=score;best=&i;}
        }
        if(exit&&(!best||(!explore&&exit_d<12)))best=exit;
        if(best){p.target=best->index;p.tx=best->x;p.tz=best->z;}
        else {p.target=-1;p.tx=p.x+float(int(random()%41)-20);p.tz=p.z+float(int(random()%41)-20);}
        p.target_frames=0;p.target_best=1e9f;p.no_progress=0;p.replan_in=0;p.path.clear();
        if(log)log<<seconds()<<" P"<<(&p-pl.data()+1)<<" target "<<p.target<<' '<<(best?best->name:"free")<<" ("<<p.tx<<' '<<p.tz<<") from ("<<p.x<<' '<<p.y<<' '<<p.z<<")\n";
    }
    uint32_t play(Player &p,unsigned index) {
        const Cell here=cell_of(p.x,p.z,p.y);
        visited.insert(here);blocked_cells.erase(here);
        if(hold>>index&1u)return 0;   // "hold": this player stands still (split-screen separation runs)
        for(const auto &i:items)if(std::hypot(i.x-p.x,i.z-p.z)<(solid(i)?2.5f:1.2f)&&std::fabs(i.y-p.y)<4)items_visited.insert(i.index);
        if(mode=="probe") {
            // Eight directions, 45 frames each, without and with Fight; log the motion.
            const int step=p.probe_step/45,phase=p.probe_step%45;
            if(phase==0){p.probe_x=p.x;p.probe_z=p.z;}
            if(phase==44&&log) {
                const uint32_t cam=G_CAMERAS+CAMERA_STRIDE*(r32(G_CUR_CAMERA)%6);
                log<<seconds()<<" probe dir "<<(step%8)<<(step&8?" fight":"")<<" moved "<<(p.x-p.probe_x)<<' '<<(p.z-p.probe_z)
                   <<" yaw "<<rf(cam+0x80)<<" pitch "<<rf(cam+0x7C)<<" pos "<<p.x<<' '<<p.y<<' '<<p.z<<'\n'<<std::flush;
            }
            ++p.probe_step;
            return DIR_BUTTONS[step%8]|((step&8)?FIGHT:0);
        }
        // Target bookkeeping. Somebody already waiting on an exit decides the exit for
        // everyone; otherwise the first playing bot leads and the others share its
        // target (or walk to it when they have fallen behind), which keeps the group
        // inside one screen.
        int exit_wait=-1,leader=-1;
        const uint32_t item_base=r32(G_ITEMS);
        for(unsigned j=0;j<4;++j) {
            const uint32_t Q=G_PLAYERS+PLAYER_STRIDE*j;
            if(int(r32(Q+P_STATE))==PS_ON_EXIT&&ptr(r32(Q+P_ON_ITEM))&&ptr(item_base))exit_wait=int((r32(Q+P_ON_ITEM)-item_base)/ITEM_STRIDE);
            if(leader<0&&drive[j]&&!(hold>>j&1u)&&pl[j].state==PS_PLAY)leader=int(j);
        }
        bool follow=false;
        if(exit_wait>=0&&find_item(exit_wait)) {
            if(p.target!=exit_wait){p.target=exit_wait;p.path.clear();p.replan_in=0;}
            follow=true;
        } else if(leader>=0&&leader!=int(index)) {
            const Player &lead=pl[size_t(leader)];
            const bool behind=std::hypot(lead.x-p.x,lead.z-p.z)>5.0f||std::fabs(lead.y-p.y)>4.0f;
            const int want=behind?-3:lead.target;
            if(p.target!=want){p.target=want;p.path.clear();p.replan_in=0;}
            if(behind){p.tx=lead.x;p.tz=lead.z;}else{p.tx=lead.tx;p.tz=lead.tz;}
            follow=true;
        }
        const Item *t=p.target>=0?find_item(p.target):nullptr;
        if(follow){if(t){p.tx=t->x;p.tz=t->z;}}
        else if(p.target<=-2||(p.target>=0&&!t)||(p.target>=0&&t&&!(t->cls==9)&&items_visited.count(p.target))||(t&&!is_exit(*t)&&p.target_frames>1200))choose_target(p);
        else if(t){p.tx=t->x;p.tz=t->z;}
        const float dist=std::hypot(p.tx-p.x,p.tz-p.z);
        if(!follow) {
            if(p.target==-1&&(dist<1.5f||p.target_frames>300))choose_target(p);
            ++p.target_frames;
            if(visited.size()!=p.visited_mark){p.visited_mark=visited.size();p.no_progress=0;}   // still finding new ground
            if(dist<p.target_best-0.5f){p.target_best=dist;p.no_progress=0;}
            else if(++p.no_progress>750) { // 25 s without new ground or getting closer: try something else for a while
                if(log)log<<seconds()<<" P"<<index+1<<" stuck on target "<<p.target<<" dist "<<dist<<'\n';
                if(p.target>=0)p.avoid[p.target]=int(frames)+1800;
                choose_target(p);
            }
        }
        // Enemies: fight the nearest one when it is close, use magic in a crowd.
        const Enemy *near=nullptr;float near_d=1e9f;int crowd=0;
        for(const auto &e:enemies) {
            if(std::fabs(e.y-p.y)>6)continue;
            float ed=std::hypot(e.x-p.x,e.z-p.z);
            if(e.generator>=0) {
                auto av=generator_avoid.find(e.generator);
                if(av!=generator_avoid.end()&&int(frames)<av->second)continue;
                ed-=2.5f;                       // a generator is attacked from further away
            } else if(ed<8)++crowd;
            if(ed<near_d){near_d=ed;near=&e;}
        }
        if(crowd>=4&&int(frames)>p.magic_after){p.magic_after=int(frames)+300;tap(p,MAGIC,4,4);return MAGIC;}
        if(near&&near_d<3.0f&&p.fight_frames<150) { // stand and fight for five seconds, then push on
            ++p.fight_frames;p.dir=-1;p.edge_frames=0;p.edge_total=0;p.px=p.x;p.pz=p.z;
            if(near->generator>=0&&++generator_frames[near->generator]>360) {
                generator_frames[near->generator]=0;generator_avoid[near->generator]=int(frames)+1800;
                if(log)log<<seconds()<<" P"<<index+1<<" gave up on generator "<<near->generator<<'\n';
            }
            return DIR_BUTTONS[stick_for(near->x-p.x,near->z-p.z)]|((frames%40)?FIGHT:0)|((frames%90)<6?TURBO:0); // Fight held: it repeats by itself
        }
        if(!near||near_d>5.0f)p.fight_frames=0;
        else if(p.fight_frames>=150&&++p.fight_frames>210)p.fight_frames=0;
        // Path following.
        const Cell goal_cell=cell_of(p.tx,p.tz,p.y);   // planned on the player's own layer
        if(p.path.empty()||--p.replan_in<=0||p.path_at>=p.path.size()) {
            if(!plan(p,goal_cell)) {
                if(log)log<<seconds()<<" P"<<index+1<<" no path to target "<<p.target<<" from ("<<p.x<<' '<<p.y<<' '<<p.z<<"); forgetting blocked edges\n";
                blocked_edges.clear();blocked_cells.clear();strikes.clear();++enclosed;
                if(p.target>=0)p.avoid[p.target]=int(frames)+900;
                choose_target(p);
                return FIGHT;
            }
            p.replan_in=45;
        }
        while(p.path_at<p.path.size()&&p.path[p.path_at]==here)++p.path_at;
        float ax=p.tx,az=p.tz;Cell next=goal_cell;
        if(p.path_at<p.path.size()) {
            next=p.path[p.path_at];
            ax=(float(cell_x(next))+0.5f)*cell;az=(float(cell_z(next))+0.5f)*cell;
            if(next==goal_cell){ax=p.tx;az=p.tz;}
        }
        const float dx=ax-p.x,dz=az-p.z,d=std::hypot(dx,dz);
        // Blocked-edge detection: the distance to the next cell must keep shrinking.
        if(p.edge_from!=here||p.edge_to!=next){p.edge_from=here;p.edge_to=next;p.edge_frames=0;p.edge_total=0;p.edge_best=d;}
        else {
            ++p.edge_total;
            if(d<p.edge_best-0.05f&&p.edge_total<45){p.edge_best=d;p.edge_frames=0;}
            else if(++p.edge_frames>=10||p.edge_total>=45) {
                if(next!=here) {
                    if(log&&verbose)log<<seconds()<<" P"<<index+1<<" blocked at ("<<p.x<<' '<<p.y<<' '<<p.z<<") toward ("<<ax<<' '<<az<<") d "<<d<<" best "<<p.edge_best<<" frames "<<p.edge_frames<<'/'<<p.edge_total<<" stick "<<p.dir<<" enemies "<<enemies.size()<<'\n';
                    bool soft=false;
                    for(const auto &e:enemies)if(std::fabs(e.y-p.y)<6&&std::hypot(e.x-p.x,e.z-p.z)<4.0f)soft=true;
                    const uint32_t expiry=soft?frames+900:0xFFFFFFFFu;
                    blocked_edges[edge_key(here,next)]=expiry;
                    if(!visited.count(next))blocked_cells[next]=expiry;
                }
                p.edge_frames=0;p.edge_total=0;p.replan_in=0;
                // A short sidestep so the next attempt starts from a different spot.
                const int side=(stick_for(dx,dz)+((random()&1)?2:6))%8;
                p.queue.push_back({DIR_BUTTONS[side],6});
                return DIR_BUTTONS[side];
            }
        }
        // How well the last command matched the motion it produced (diagnostic).
        if(p.dir>=0) {
            const float mx=p.x-p.px,mz=p.z-p.pz,m=std::hypot(mx,mz);
            if(m>0.08f&&d>0.3f){agree_sum+=(mx*p.cmd_x+mz*p.cmd_z)/m;++agree_n;}
        }
        p.px=p.x;p.pz=p.z;
        if(d>1e-3f){p.cmd_x=dx/d;p.cmd_z=dz/d;}
        if(d<0.05f)return 0;
        p.dir=stick_for(dx,dz);
        uint32_t buttons=DIR_BUTTONS[p.dir];
        if(p.edge_frames>8&&((frames/3)&1))buttons|=FIGHT;       // something is in the way: hit it
        if(near&&near_d<7.0f&&((frames/5)&1))buttons|=FIGHT;      // shoot while closing in
        if((frames+index*7)%300==299)buttons|=TURBO;
        return buttons;
    }
    // Journey hub: turn the ring until the wanted realm is offered, then confirm.
    uint32_t journey(Player &p,unsigned index) {
        if(r32(G_HUB_PHASE)!=2||state_frames<45)return 0;
        if(index!=0){if(state_frames>600&&p.state_frames%60==30)tap(p,FIGHT);return 0;}
        if(assist&&have_target()) {
            // Put the wanted realm's portal in front (the hub then loads that realm's sounds itself).
            const uint32_t want=target()>>8;
            for(uint32_t i=0;i<12;++i)if(r32(G_HUB_TABLE+36*i)==want) {
                if(r32(G_HUB_INDEX)!=i){log<<seconds()<<" ASSIST hub: portal index "<<r32(G_HUB_INDEX)<<" -> "<<i<<" (realm "<<want<<")\n"<<std::flush;w32(G_HUB_INDEX,i);}
                break;
            }
            tap(p,FIGHT,5,40);
            return 0;
        }
        const int offered=int(r32(G_HUB_TABLE+36*(r32(G_HUB_INDEX)%12)));
        if(realm>=0&&offered!=realm&&p.cursor_done<24){++p.cursor_done;tap(p,RIGHT,5,25);return 0;}
        if(log)log<<seconds()<<" journey: offered realm "<<offered<<" wanted "<<realm<<" after "<<p.cursor_done<<" steps\n";
        tap(p,FIGHT,5,40);
        return 0;
    }
    // ---- per-frame decision ------------------------------------------------
    uint32_t decide(Player &p,unsigned index,uint32_t gs) {
        const uint32_t P=G_PLAYERS+PLAYER_STRIDE*index;
        p.state=int(r32(P+P_STATE));
        if(p.state!=p.prev_state) {
            if(log)log<<seconds()<<" P"<<index+1<<" state "<<p.prev_state<<" -> "<<p.state<<" (game "<<std::hex<<gs<<std::dec<<")\n"<<std::flush;
            p.prev_state=p.state;p.state_frames=0;p.queue.clear();p.menu_taps=0;p.cursor_done=0;
            if(p.state==PS_PLAY){p.target=-2;p.path.clear();}
        }
        ++p.state_frames;
        p.x=rf(P+P_POS);p.y=rf(P+P_POS+4);p.z=rf(P+P_POS+8);p.hp=rf(P+P_HEALTH);
        if(!p.queue.empty()) {
            Step &s=p.queue.front();const uint32_t b=s.buttons;
            if(--s.frames<=0)p.queue.pop_front();
            return b;
        }
        if(mode=="observe")return 0;
        if(assist&&(gs==0x4014||gs==0x4016)){if(p.state_frames%40==20)tap(p,(p.menu_taps++%3)?FIGHT:RIGHT);return 0;}   // score entry / final statistics
        const bool attract=gs==0||(gs&0x8000);
        switch(p.state) {
        case PS_NONE:
            // Join: at the title, or beside players already in a game.
            if(assist&&finished)return 0;      // the planned game is over: watch the attract loop
            if(tassist&&ta_start_at>0&&seconds()<ta_start_at)return 0;
            if(join_after>0&&index>0&&seconds()<join_after*double(index))return 0;   // late joins: player n+1 after n*join_after s
            if(state_frames>60&&p.state_frames>30&&(attract||gs==GS_PLAY||gs==GS_SELECT)){coin_and_start(p);p.queue.push_back({0,60});}
            return 0;
        case PS_PLAY:
            if(gs==GS_JOURNEY)return journey(p,index);
            if(gs!=GS_PLAY){if(p.state_frames%40==20)tap(p,FIGHT);return 0;}
            if(r32(G_PAUSED))return 0;
            if(assist&&in_level&&(dying||phase==A_EXIT||phase==A_FORCE))return 0;          // stick centred: exits need it
            if(assist&&in_level&&phase==A_TOUR)return ((frames/6)&1)?FIGHT:0;                // open what we land on
            if(!assist&&coin_health>0&&p.hp>0&&p.hp<coin_health&&p.state_frames%90==0){coin_and_start(p);return 0;}
            if(tassist&&ta_magic>0&&p.state_frames%ta_magic==0){tap(p,MAGIC,4,4);return 0;}
            if(tassist&&index==0&&ta.count("stand"))return 0;
            return play(p,index);
        case PS_ON_EXIT:
            return 0;                       // stand still: the level ends when everybody is on the exit
        case PS_LEFT:
            if(gs==GS_JOURNEY)return journey(p,index);     // back in the hub after a boss
            if(gs!=GS_PLAY&&p.state_frames%40==20)tap(p,FIGHT);
            return 0;
        case PS_CONTINUE:
            if(p.continues_used<continues&&p.state_frames%120==30){++p.continues_used;coin_and_start(p);}
            return 0;
        default:
            // Prompts between joining and playing (initials, password, character, journey).
            if(gs==GS_JOURNEY)return journey(p,index);
            if(gs==GS_SELECT&&p.state==4&&!p.cursor_done) {
                p.cursor_done=1;
                for(int i=0;i<char_down;++i)tap(p,DOWN,5,10);
                for(int i=0;i<char_steps+int(index);++i)tap(p,RIGHT,5,10);
                return 0;
            }
            if(p.state_frames%45==30)tap(p,FIGHT);
            return 0;
        }
    }
    void frame() {
        ++frames;
        const uint32_t state=r32(G_STATE);
        if(state!=last_state) {
            if(log)log<<seconds()<<" game state "<<std::hex<<last_state<<" -> "<<state<<std::dec<<" level "<<std::hex<<r32(G_LEVEL)<<std::dec<<'\n'<<std::flush;
            if(dumped_states.insert(state).second) {std::ostringstream n;n<<"state_"<<std::hex<<state<<".bin";dump(n.str());}
            if(assist)assist_state_change(last_state,state);
            last_state=state;state_frames=0;
            if(state==GS_PLAY){visited.clear();blocked_cells.clear();blocked_edges.clear();strikes.clear();items_visited.clear();for(auto &p:pl){p.target=-2;p.avoid.clear();p.path.clear();}}
        }
        ++state_frames;
        while(dump_next<dump_at.size()&&seconds()>=dump_at[dump_next]) {
            std::ostringstream n;n<<"t_"<<dump_at[dump_next]<<".bin";dump(n.str());++dump_next;
        }
        if(state==GS_PLAY&&(frames%15==0||items.empty()))read_items();
        if(state==GS_PLAY) {
            enemies.clear();
            for(uint32_t i=0;i<ENEMY_COUNT;++i) {
                const uint32_t e=G_ENEMIES+ENEMY_STRIDE*i;
                if(r32(e)!=0&&r16(e+0x2BA)!=0)enemies.push_back({rf(e+0x2C),rf(e+0x30),rf(e+0x34),-1});
            }
            // Class 3 items (generators / spawn points) are not attacked on purpose: most are
            // out of sight or out of reach, and standing to shoot at them stalls the run.
            if(frames%60==0) {
                for(auto it=blocked_edges.begin();it!=blocked_edges.end();)it=frames>it->second?blocked_edges.erase(it):std::next(it);
                for(auto it=blocked_cells.begin();it!=blocked_cells.end();)it=frames>it->second?blocked_cells.erase(it):std::next(it);
                // Doors open and bridges appear: start the map again every five minutes.
            }
            if(state_frames%9000==8999){blocked_edges.clear();blocked_cells.clear();}
        }
        if(assist)assist_frame(state);
        if(tassist)test_assist(state);
        for(unsigned i=0;i<4;++i)if(drive[i]) {
            Player &p=pl[i];
            steer_player=int(i);
            p.held=decide(p,i,state);
        }
        if(log&&frames%150==0) {
            log<<seconds()<<" t gs "<<std::hex<<state<<std::dec;
            for(unsigned i=0;i<4;++i)if(drive[i])log<<" | P"<<i+1<<" s"<<pl[i].state<<" ("<<pl[i].x<<' '<<pl[i].y<<' '<<pl[i].z<<") hp "<<pl[i].hp<<" tgt "<<pl[i].target<<" b "<<pl[i].held<<" vl "<<int(r32(G_PLAYERS+PLAYER_STRIDE*i+0x938u));
            for(unsigned i=0;i<4;++i)if(drive[i]){int n=0;for(const auto &e:enemies)if(std::hypot(e.x-pl[i].x,e.z-pl[i].z)<12.f&&std::fabs(e.y-pl[i].y)<6.f)++n;log<<" | P"<<i+1<<" near "<<n;}
            log<<" vis "<<visited.size()<<" blk "<<blocked_edges.size()<<'/'<<blocked_cells.size()<<" enemies "<<enemies.size()<<" gens "<<std::count_if(enemies.begin(),enemies.end(),[](const Enemy &e){return e.generator>=0;})
               <<" agree "<<(agree_n?agree_sum/float(agree_n):0.0f);
            if(assist)log<<" | assist level "<<std::hex<<r32(G_LEVEL)<<std::dec<<" phase "<<phase<<" target "<<target_i<<'/'<<targets.size()<<" hp writes "<<hp_writes<<" teleports "<<teleports<<" exit mode "<<int(r32(G_EXIT_MODE));
            log<<'\n'<<std::flush;
            agree_sum=0;agree_n=0;
        }
    }
public:
    explicit Bot(const std::string &path) {
        std::ifstream in(path);
        if(!in)throw std::runtime_error("cannot open GDL_AUTOPLAY script: "+path);
        std::stringstream all;all<<in.rdbuf();const std::string text=all.str();
        size_t i=0;
        auto skip=[&]{while(i<text.size()&&std::strchr(" \t\r\n,:{}",text[i]))++i;};
        auto token=[&]{std::string t;if(text[i]=='"'){++i;while(i<text.size()&&text[i]!='"')t+=text[i++];++i;}
                       else while(i<text.size()&&!std::strchr(" \t\r\n,:{}",text[i]))t+=text[i++];return t;};
        for(skip();i<text.size();skip()){std::string key=token();skip();if(i>=text.size())break;script[key]=token();}
        if(const char *p=std::getenv("GDL_AUTOPLAY_LOG"))log.open(p);
        if(const char *p=std::getenv("GDL_AUTOPLAY_RECORD");p&&*p) {
            record.open(p,std::ios::binary);
            if(!record)throw std::runtime_error(std::string("cannot open GDL_AUTOPLAY_RECORD: ")+p);
            record<<"GDL_INPUT_REPLAY_V1\n# Recorded by the auto-player (GDL_AUTOPLAY_RECORD, script "<<path<<").\n"
                  <<"# Each row is a pad change at the exact input-read cycle; replaying it reproduces the run.\n"<<std::flush;
        }
        if(const char *p=std::getenv("GDL_AUTOPLAY_DUMP")){dump_dir=p;std::error_code ec;std::filesystem::create_directories(dump_dir,ec);}
        if(const char *p=std::getenv("GDL_AUTOPLAY_DUMP_AT")){std::stringstream s(p);std::string t;while(std::getline(s,t,','))dump_at.push_back(std::strtod(t.c_str(),nullptr));}
        if(script.count("mode"))mode=script["mode"];
        if(script.count("goal"))goal=script["goal"];
        players=unsigned(std::clamp(num("players",1),0.0,4.0));hold=unsigned(num("hold",0));
        realm=int(num("realm",-1));char_steps=int(num("char_steps",0));char_down=int(num("char_down",0));
        coin_health=float(num("coin_health",400));continues=long(num("continues",1000000));join_after=num("join_after",0);
        cell=float(std::clamp(num("cell",1.0),0.25,8.0));rng=uint32_t(int64_t(std::clamp(num("seed",1),-4e9,4e9)));
        for(unsigned p=0;p<4;++p)drive[p]=p<players;
        assist=num("diagnostic_assist_writes_guest_ram",0)!=0&&mode=="play";
        {
            std::string spec=script.count("test_assist")?script["test_assist"]:std::string();
            if(const char *e=std::getenv("GDL_BOT_ASSIST")){if(*e){if(!spec.empty())spec+=',';spec+=e;}}
            std::stringstream list(spec);std::string t;
            while(std::getline(list,t,',')) {
                const size_t eq=t.find('=');
                if(eq==std::string::npos){if(!t.empty())ta[t]="1";continue;}
                ta[t.substr(0,eq)]=t.substr(eq+1);
            }
            if(ta.count("power")) {
                std::stringstream ps(ta["power"]);std::string one;
                while(std::getline(ps,one,'+')) {
                    TPower w{60.0f,0,1.0f,0};std::stringstream f(one);std::string x;int n=0;
                    while(std::getline(f,x,':')) {
                        const double v=std::strtod(x.c_str(),nullptr);
                        if(n==0)w.kind=int(std::strtol(x.c_str(),nullptr,0));
                        else if(n==1)w.flags=uint32_t(std::strtoul(x.c_str(),nullptr,0));
                        else if(n==2)w.t=float(v);else if(n==3)w.strength=float(v);
                        ++n;
                    }
                    ta_powers.push_back(w);
                }
            }
            if(ta.count("poke")) {
                std::stringstream ps(ta["poke"]);std::string one;
                while(std::getline(ps,one,'+')) {
                    const size_t c=one.find(':');
                    if(c!=std::string::npos)ta_pokes.push_back({uint32_t(std::strtoul(one.c_str(),nullptr,0)),uint32_t(std::strtoul(one.c_str()+c+1,nullptr,0))});
                }
            }
            ta_start_at=tnum("start_at",0);ta_bosscam_early=tnum("bosscam",0)>=2;ta_magic=int(tnum("magic",0));
            tassist=!ta.empty()&&mode=="play";
            if(tassist) {
                std::fprintf(stderr,"GDL_AUTOPLAY: TEST ASSIST ENABLED (%s) - this run writes guest RAM; for decompilation fixtures only\n",spec.c_str());
                if(log)log<<"TASSIST MODE: "<<spec<<"\n"<<std::flush;
            }
        }
        if(assist) {
            std::stringstream list(script.count("levels")?script["levels"]:std::string());std::string t;
            while(std::getline(list,t,','))if(!t.empty())targets.push_back(uint32_t(std::strtoul(t.c_str(),nullptr,0)));
            play_seconds=float(num("play_seconds",15));tour_seconds=float(num("tour_seconds",15));
            hp_floor=float(num("hp_floor",600));hp_top=float(num("hp_top",900));xp_step=uint32_t(num("xp",0));
            if(script.count("end"))end_mode=script["end"];
            approach_boss=num("approach_boss",0)!=0;
            std::fprintf(stderr,"GDL_AUTOPLAY: DIAGNOSTIC ASSIST ENABLED - this run writes guest RAM (health, position, level selection); it is not a gameplay-equivalence run\n");
            if(log)log<<"ASSIST MODE: the bot writes guest RAM in this run (health, position, level selection). Diagnostic only.\n"<<std::flush;
        }
    }
    bool sample(uint64_t now,std::array<PadState,4> &pads) override {
        cycle=now;
        if(!ram) {
            recomp_context *ctx=gdl_active_context();
            if(!ctx||!ctx->runtime)return false;
            auto &machine=*static_cast<gdl::Machine*>(ctx->runtime);
            ram=machine.ram.data();ram_bytes=machine.ram.size();
            if(assist||tassist)wram=machine.ram.data();     // the only writable view; null unless an assist is enabled
        }
        const uint32_t f=r32(G_FRAME);
        if(f==last_frame)return false;
        last_frame=f;
        frame();
        bool changed=false;
        for(unsigned p=0;p<4;++p)if(drive[p]&&(pads[p].buttons!=pl[p].held||!pads[p].connected)) {
            pads[p].buttons=pl[p].held;pads[p].digital_buttons=pl[p].held;pads[p].x=0;pads[p].y=0;pads[p].connected=true;changed=true;
            if(record)record<<now<<' '<<p+1<<' '<<pl[p].held<<" 0 0\n";
        }
        if(changed&&record)record.flush();
        return changed;
    }
};
std::unique_ptr<gdl::ReplayBot> make_bot() {
    const char *path=std::getenv("GDL_AUTOPLAY");
    if(!path||!*path)return nullptr;
    return std::make_unique<Bot>(path);
}
struct Register {Register(){gdl::register_replay_bot_factory(make_bot);}} registration;
}
