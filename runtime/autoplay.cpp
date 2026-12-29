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
//   "rally_interval" simulate P1 tapping LT every N gameplay frames for escort tests (default off)
//   "companions"     bit mask of slots played as AI team-mates beside the others (runtime/companions.h; tuning runs)
//   "forms"          "off/TRO3/IMPB/SKEA": the Bestiary body each companion slot wears (tools/companion/form_lab.py)
//   "t_NAME"         a companion tactic (Bot::Tactics, e.g. "t_leash": 5); tools/companion/tune.py searches them
//   "nav"            1 (default) = plan on the level collision triangles (walls, floors, heights); 0 = learn walls by bumping
//   "idle_exit"      1 = stand still on the exit until everybody is there (default 1)
//   "goal"           "exit" (default) | "explore" (visit items) | "finish" (direct portal and boss runs)
//   "party_trace"    1 = log all four players every six guest frames (tools/companion/campaign.py)
//   "seed"           seed of the deterministic tie-break generator (default 1)
//   "hold"           bit mask of players (1 = player 1) who join and then stand still in the level, while the others
//                    play on alone (split-screen: how far apart the players can get)
//   "companion_camera"  slot mask the arcade camera ignores, as the live game does for AI seats (default 0)
//   "pause_every","pause_for"  seconds: the scripted leader walks, then stands still, over and over (default 0)
//   "stop_at"        seconds into the level: the scripted leader stands still from then on (rejoin checks)
//   "world_trace"    1 = VIEW / HERO / FOE / SHOT / TRAP / GEN / PLACED / ITEM lines every six guest frames and a HURT
//                    line for every hit on a hero (reads guest RAM only)
//   "analog"         1 = the companions steer with the full analog stick, as they do in the live game with its default
//                    "smooth_analog" setting (default 0: eight directions, the only movement an input replay records)
//   "form_tactics"   0 = a companion in a Bestiary body fights like its donor hero (default 1: bestiary/tactics.h)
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
//   heroes=A/B/C/D    character of each player until the level starts: 0..7 the classes, 8..15 their alter egos (-1 as chosen)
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
#include "companion_brain.h"
#include "companion_scout.h"
#include "companion_teleport.h"
#include "companions.h"
#include "character_choices.h"
#include "bestiary/scripted_forms.h"
#include "bestiary/tactics.h"
#include "player_contact.h"
#include "first_person.h"
#include "analog_movement.h"
// Weak: the unit tests build this file alone, without the game's stick code.
namespace gdl {
AnalogMovement analog_movement(const PadState&,bool,int) __attribute__((weak));
void set_analog_movement(const std::array<AnalogMovement,4>&) __attribute__((weak));
}
#ifdef GDL_COMPANION_CAMERA
#include "splitscreen.h"
#endif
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
#include <limits>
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
constexpr uint32_t G_PLAYERS=0x8021E3F0,PLAYER_STRIDE=0x964,G_JOINED=0x8021CC44;
// Player transport state (src/game/enemy.h, EN_PL_*).
constexpr uint32_t P_TRANSPORT_WAIT=0x8D4,P_TRANSPORT_FADE=0x8D8,P_TRANSPORT_DEST=0x8DC;
constexpr uint32_t P_POS=0x34,P_STATE=0xC8,P_ACTION=0x228,P_HEALTH=0x758,P_PROBE_R=0x7E0,P_ON_ITEM=0x838;
constexpr uint32_t P_ACTION_CLASS=0x87C,P_SPEED_FACTOR=0x924; // game/player_action.h
constexpr uint32_t P_KEYS=0x774; // PlayerUseKey, game/item_effects.h
constexpr uint32_t P_SCREEN_X=0x830,P_SCREEN_Y=0x834,P_VIEW_LIMIT=0x938;
constexpr uint32_t G_SCREEN_LEFT=0x8021CECC,G_SCREEN_RIGHT=0x8021CF38,G_SCREEN_TOP=0x8021CF14,G_SCREEN_BOTTOM=0x8021CF28;
constexpr uint32_t G_ITEMS=0x8021CDA8,G_ITEM_COUNT=0x8021CDA0,ITEM_STRIDE=0xD8;
constexpr uint32_t G_PLACES=0x8022C058,G_PLACE_COUNT=0x8022C064,PLACE_STRIDE=0x3C;
constexpr uint32_t G_CUR_CAMERA=0x8021CF04,G_CAMERAS=0x8022C290,CAMERA_STRIDE=0x140;
constexpr uint32_t G_ENEMIES=0x80220BB0,ENEMY_STRIDE=0x368,ENEMY_COUNT=28;
constexpr uint32_t G_EXIT_MODE=0x8021CC08,G_NEXT_LEVEL=0x801524F4,G_LEVEL_RECORD=0x80154624,G_REALMS=0x801543E0,P_NEXT_LEVEL=0x768;
constexpr uint32_t G_HUB_PHASE=0x8021D05C,G_HUB_INDEX=0x8021D064,G_HUB_TABLE=0x80155850;
enum : uint32_t {GS_SELECT=0x400A,GS_START=0x400B,GS_JOURNEY=0x400C,GS_LOAD=0x400D,GS_MAP=0x400E,GS_PLAY=0x400F};
enum : int {PS_NONE=0,PS_PLAY=1,PS_CHOOSING=4,PS_ON_EXIT=6,PS_LEFT=7,PS_CONTINUE=11};

// Joystick directions, index 0 = up, clockwise in 45 degree steps.
constexpr uint32_t DIR_BUTTONS[8]={UP,UP|RIGHT,RIGHT,DOWN|RIGHT,DOWN,DOWN|LEFT,LEFT,UP|LEFT};
constexpr int DIR_DX[8]={0,1,1,1,0,-1,-1,-1},DIR_DZ[8]={-1,-1,0,1,1,1,0,-1}; // grid: "north" = -z

struct Item {int index,cls,sub;float x,y,z,r;char name[17];uint32_t record,definition,node;};
using Cell=int64_t;
// A cell is a square of ground on one height layer (levels stack floors above each other).
// x and z: 22 bits each, layer: 20 bits (with the level collision map: the floor height in quarter units).
inline Cell cell_key(int cx,int cz,int layer){return int64_t((uint64_t(uint32_t(cx)&0x3FFFFFu)<<42)|(uint64_t(uint32_t(cz)&0x3FFFFFu)<<20)|uint64_t(uint32_t(layer)&0xFFFFFu));}
inline int cell_x(Cell c){return int(c>>42);}
inline int cell_z(Cell c){return int(int32_t(uint32_t(uint64_t(c)>>20)<<10)>>10);}
inline int cell_l(Cell c){return int(uint64_t(c)&0xFFFFFu);}
inline bool same_column(Cell a,Cell b){return (uint64_t(a)>>20)==(uint64_t(b)>>20);}

// Shared by the input tick and the UI's companion controller. Reading the
// published split yaw avoids a transient PlayerAction camera swap.
struct GuestView {
    const uint8_t* ram;
    size_t bytes;
    uint32_t r32(uint32_t a) const {a&=0x1FFFFFFF;if(a+4>bytes)return 0;uint32_t v;std::memcpy(&v,ram+a,4);return v;}
    float rf(uint32_t a) const {uint32_t v=r32(a);float f;std::memcpy(&f,&v,4);return std::isfinite(f)?f:0.0f;}
    float yaw(int seat) const {
        uint32_t cam=G_CAMERAS+CAMERA_STRIDE*(r32(G_CUR_CAMERA)%6);
        // A movie or boss camera takes over immediately, while the last
        // split header can still look current for another two frames.
        if(seat>=0&&r32(0x8000E000u)==0x314C5053u&&!r32(0x8021CC4Cu)&&
           !r32(0x80157168u)&&r32(G_FRAME)-r32(0x8000E014u)<=2u){
            const uint32_t panes=r32(0x8000E008u);
            const uint32_t k=(panes>>seat&1u)?uint32_t(seat):r32(0x8000E004u);
            if(k<4&&(panes>>k&1u))cam=0x8000E040u+0x140u*k;
        }
        return rf(cam+0x80);
    }
};

class Bot final : public gdl::ReplayBot {
    const uint8_t *ram=nullptr;size_t ram_bytes=0;
    std::map<std::string,std::string> script;
    std::ofstream log;
    std::ofstream record;   // GDL_AUTOPLAY_RECORD: the bot's pad changes as an input replay (docs/input_replay.md)
    std::string dump_dir;std::vector<double> dump_at;size_t dump_next=0;std::set<uint32_t> dumped_states;
    uint32_t last_frame=~0u,last_state=~0u,last_level=~0u,frames=0,state_frames=0;
    // Decisions and animation events are sampled on every game update. Age
    // movement and combat deadlines in 30 Hz ticks of *played* level time.
    // G_LEVEL_FIELDS counts actual 60 Hz fields even when the game changes
    // rate, or a frame takes longer. It stops while the game is paused.
    uint32_t samples=0,level_fields=0,field_carry=0,elapsed=1;
    bool fields_running=false;
    uint64_t cycle=0;
    std::string mode="play",goal="exit";
    unsigned players=1,hold=0,pause_every=0,pause_for=0,stop_at=0;bool world_trace=false,analog=false;int realm=-1,char_steps=0,char_down=0;float coin_health=400,cell=1.0f;long continues=1000000;double join_after=0;
    uint32_t rng=1;
    // Companion mode (runtime/companions.h): the bot plays beside humans instead of leading.
    // companion_mask: the slots played as companions (the others are the humans, or in a tuning run the leading bot).
    uint8_t companion_mask=0;bool self_join=false;   // presses its own coin/START (a scripted tuning run without a host)
    bool live_companions=false;
    uint32_t join_wanted=0;std::array<int,4> want_class{-1,-1,-1,-1};
    bool is_comp(unsigned i) const {return (companion_mask>>i)&1u;}
    // Dismissed companions still have a player record until the arcade
    // finishes retirement. They obstruct movement but cannot lead a squad.
    unsigned departing=0,human_seats=15;
    unsigned joined_humans() const {return r32(G_JOINED)&human_seats&~(companion_mask|departing);}
    bool is_human(unsigned i) const {return !is_comp(i)&&((human_seats&~departing)&(1u<<i));}
    // Companion tactics: every number a tuning run (tools/companion/tune.py) may change; defaults are the tuned ones.
    struct Tactics {
        float leash=6.0f;          // catch up when the nearest human is farther than this
        float guard=11.0f;         // monsters this close to a human are the companion's business
        float engage=9.5f;         // ... and are chased when they are this close to the companion
        float melee_reach=2.2f;    // attack range (body surface) of Warrior, Valkyrie, Dwarf, Knight
        float ranged_reach=6.0f;   // ... of Wizard, Archer, Sorceress, Jester (they shoot from range)
        float keep_away=2.5f;      // ranged classes step back from a monster closer than this
        float turbo_crowd=3;       // monsters within 6 before a full gauge (100) is spent
        float magic_crowd=4;       // monsters within 6 before a potion is used
        float potion_range=6;      // fetch a potion this close when it holds none
        float eat_health=350;      // look for food below this health (when no hungrier human is near it)
        float retreat_health=150;  // fall back to the human below this, with monsters close
        float item_cost=8;         // route cost of stepping on an item kept for the humans
        float step_reach=4.2f;     // the stick is held at a monster this close: step attacks (0: never)
        float run_gap=6.5f;        // throw while walking along, this far behind a human at most (0: never)
        float keep_up=1.f;         // a human walks on: this much more than the usual gap, and nothing is worth a stop
        float guard_cut=1;         // a tick of guard ends a recovery (0: never)
        float dodge=1;             // step out of the way of missiles (0: never)
        float trap_wait=90;        // ticks to wait beside a trap that is out
        void set(const std::string &k,double v) {
            float *f=k=="leash"?&leash:k=="guard"?&guard:k=="engage"?&engage:k=="melee_reach"?&melee_reach:k=="ranged_reach"?&ranged_reach:
                     k=="keep_away"?&keep_away:k=="turbo_crowd"?&turbo_crowd:k=="magic_crowd"?&magic_crowd:k=="eat_health"?&eat_health:
                     k=="retreat_health"?&retreat_health:k=="item_cost"?&item_cost:k=="potion_range"?&potion_range:k=="step_reach"?&step_reach:
                     k=="run_gap"?&run_gap:k=="keep_up"?&keep_up:k=="guard_cut"?&guard_cut:k=="dodge"?&dodge:k=="trap_wait"?&trap_wait:nullptr;
            // Adjacent reserved cells must not form a negative-cost cycle
            // in the A* parent chain. Ignore invalid penalties from either tuning source.
            if(f==&item_cost&&!(v>=0&&v<=std::numeric_limits<float>::max()))return;
            if(f)*f=float(v);
        }
    } tactics;
    // Tuning statistics per companion slot (logged as COMPANION_STATS; tools/companion/tune.py reads them).
    struct CStats {uint32_t play=0,far=0,deaths=0,turbos=0,magics=0,food=0,blocked_shots=0,low=0,potions=0,dodges=0,guards=0,trap_waits=0;int prev_potions=-1;float hp_lost=0,human_hp_lost=0,prev_hp=-1;std::array<float,4> prev_human{-1,-1,-1,-1};};
    std::array<CStats,4> cstats;

    struct Step {uint32_t buttons;int frames;};
    // History is in world space. A camera turn can change the pad sector
    // without changing which way the hero is walking.
    struct Heading {float x=0,z=0;};
    struct Footwork {
        Heading last,turn,escape,blocked;
        float run_x=0,run_z=0;
        unsigned run_start=0,blocked_until=0,rejoin_until=0,yield_since=0;
        float trail_x=0,trail_z=0;
        unsigned trail_since=0,detour_until=0,trail_retries=0;
        unsigned last_step=0,turn_since=0,escape_until=0,aim_until=0;bool forced=false;
        unsigned bearing_since=0;
        Heading order_offset;
        bool order_assigned=false,order_rejoin=false;
        unsigned fighting_until=0,rest_until=0,approach_until=0,press_until=0,aside_until=0,footsteps_until=0;
        float ride_gap=0;
        unsigned flanking=0,flank_retry=0,spread_since=0,spread_retry=0,strike_ready=0,slip_retry=0,slip_frame=0;
        int slip_side=0;   // which way round a player who shuts it in (slip_past)
        float clearance=0;
        Heading lane_forward;
        unsigned lane_peers=0,crowded_since=0;
        // A short walk to a clear shot. Keep the chosen side through the turn.
        struct FiringSpot {uint32_t foe=0;unsigned until=0;float x=0,y=0,z=0;bool found=false;} spot;
        unsigned view_since=0,view_until=0,view_retry=0;
        unsigned foe_at=0;                              // last frame it struck at a monster or had one to go for
        unsigned hop=0,trap_wait=0,trap_since=0;        // last step out of harm's way; waiting at a trap, and since when
        unsigned hop_since=0,hop_shut_until=0;float hop_x=0,hop_z=0;int hop_dir=-1,hop_shut=0;   // ways off a trap that led nowhere
        unsigned run_shot=0;                            // the last throw begun while walking
        bool on_the_run=false,striking=false;           // this tick belongs to such a throw; its stick only aims a blow
        Heading aim;unsigned struck=0;                  // where the last blow went, and when
        int aim_next=0;unsigned aim_since=0;            // the side the foe has changed to, and since when
        int lane=0;
        bool closing=false,covering=false,tight=false;
        unsigned bridge_retry=0;
        bool crossing=false;
        Heading vel{},want_vel{};
        bool has_want=false;
    };
    struct Player {
        std::deque<Step> queue;          // scripted presses (menus, coins)
        uint32_t held=0;int hold_left=0;
        int state=0,prev_state=-1,state_frames=0;
        long continues_used=0;int menu_taps=0,cursor_done=0;
        // navigation
        float x=0,y=0,z=0,hp=0;
        float face_x=0,face_z=0,rage=0;int potions=0;   // facing (+0x28), rage (+0x75C), magic potions (+0x778)
        int target=-2;float tx=0,tz=0;   // item index, -1 = free target, -2 = none
        std::vector<Cell> path;size_t path_at=0;
        // Diagnostic leader: preserve long detours when a nearby mob or
        // door temporarily interrupts a complete route to a portal.
        std::vector<Cell> guide;
        size_t guide_at=0;
        unsigned guide_progress=0;
        Cell edge_from=0,edge_to=0;int edge_frames=0;float edge_best=0;
        int replan_in=0,target_frames=0;float target_best=1e9f;int no_progress=0;
        float stuck_x=0,stuck_z=0,stuck_gap=0;unsigned stuck_since=0,wedged=0;   // where a companion last got anywhere
        int dir=-1;float px=0,pz=0,cmd_x=0,cmd_z=0;int magic_after=0,fight_frames=0,edge_total=0;size_t visited_mark=0;
        std::unordered_map<int,int> avoid;   // item index -> frame until which it is not chosen
        int probe_step=0;float probe_x=0,probe_z=0;
        int pick=-1;                     // companion: class chosen on the select screen
        uint32_t focus=0,blocked_focus=0;
        struct Volley {
            float life=0,x=0,z=0,enemy_x=0,enemy_z=0;
            unsigned attacks=0,last=0,retry=0;
            uint32_t attack_time=0;
            unsigned events=0,pause_until=0,tracking=0;
            bool probing=false;
        };
        uint32_t shot_zone=0;
        std::unordered_map<uint32_t,Volley> volleys;
        unsigned retry_focus=0;
        int pickup=-1,join_in=0,anchor=-1;
        float planned_x=0,planned_z=0,goal_y=0;
        unsigned recoveries=0,shut_at=0;                  // shut_at: last frame this hero marked an edge blocked
        unsigned transport_attempt=0;
        // Measure progress independently of the grid. Physics can push a hero
        // across the same boundary repeatedly, resetting per-edge timers.
        float regroup_x=0,regroup_z=0;
        unsigned regroup_since=0;
        unsigned lane_since=0,lane_retry=0;
        float lane_x=0,lane_z=0;
        std::unordered_set<uint64_t> kept_columns;
        int kept_policy=-1;
        int disengage_until=0;
        bool returning=false;
        uint32_t deck=0,waiting_for=0;
        float dock_x=0,dock_y=0,dock_z=0;
        unsigned wait_until=0;
        unsigned evade_steps=0,volley_until=0;
        Footwork motion;
        uint32_t boss_focus=0;
        unsigned boss_until=0,dodge_until=0,dodge_ready=0;
        uint32_t dodging=0;
        Heading dodge_step;
        int turbo_until=-1;              // companion: frame until which Fight+Turbo is held
        int16_t stick_x=0,stick_y=0;
        // Away from the squad on the Brain's decision. Exits, pads, lifts and
        // the humans' loot are closed ground then, not just expensive.
        bool roving=false,unreachable=false;
        struct Look {float far=-2;int crowd=0;bool clear=false,ready=false;} look;   // the target of this decision, for the trace
        bool deferred=false;             // the last search ran out of this tick's share; ask again
        unsigned deferrals=0,deck_seen=0;
    };
    std::array<Player,4> pl;
    // ---- decision layer (companion_brain.h, companion_scout.h) ----
    // Farthest useful distance from the leader: the group is the unit, and a
    // hero steps out only for threats near it (companion_brain.h, tether).
    static constexpr float brain_range=10.f;
    static constexpr unsigned think_every=6,foe_rest=240;
    struct Mind {
        gdl::companion::Brain brain;
        gdl::companion::Intent intent;
        std::vector<gdl::companion::Place> places;
        std::unordered_map<uint32_t,unsigned> lost;   // foe -> frame until which no route is assumed
        unsigned next=0,seen=0,home_until=0;
        // Progress of the present walk: displacement, and distance to its goal.
        unsigned moved_at=0,closer_at=0,stand_until=0;
        float mark_x=0,mark_z=0,closest=1e9f;
        float walk=0;unsigned walk_at=0;
        bool homing=false,recalled=false,alarm=false;
        const char* busy=nullptr;                     // last reason the Brain was set aside (trace)
    };
    std::array<Mind,4> minds;
    gdl::companion::ScoutMap scout_map;
    gdl::companion::View view;                        // scratch, refilled for every decision
    std::unordered_set<uint32_t> sighted;
    std::unordered_map<uint32_t,unsigned> lit;        // foe -> frame it was last on screen
    unsigned survey_at=0;
    // Uncached searches are dear: up to 15 ms where many walls overlap. The
    // Brain's own walks share this many wall tests a tick and carry on in the
    // next one. Counted, not timed, so every machine decides alike.
    static constexpr uint64_t search_share=15000;
    mutable uint64_t wall_tests=0;
    uint64_t search_end=0;
    bool search_spent() const {return wall_tests>=search_end;}
    // All companions' route searches in one tick: wall tests plus each node's
    // own upkeep (about 120 tests' worth), so no tick pays much over 0.7 ms.
    static constexpr uint64_t node_cost=120,slice_call=24000,slice_tick=36000;
    uint64_t slice_spent=0;
    bool brain_on=[]{const char* v=std::getenv("GDL_COMPANION_BRAIN");return !v||std::strcmp(v,"0")!=0;}();
    bool teleport_failsafe=[]{const char* v=std::getenv("GDL_COMPANION_TELEPORT");return !v||std::strcmp(v,"0")!=0;}();
    std::array<gdl::companion_teleport::SlotTracker,4> rescue_track{};
    std::array<unsigned,4> landing_retry{};
    std::array<bool,4> rescue_was_active{},recall_arrived{};
    unsigned rescue_last_any=0;
    bool rescue_any_prior=false;
    std::vector<gdl::companion_teleport::Request> rescue_requests;
    struct Band {float lo,hi;bool leaves=false;};
    std::unordered_map<uint64_t,Band> closed_ground;  // column -> item heights to stay off; `leaves`: an exit or a transporter
    struct Shut {float x,y,z,ux,uz,wide,deep;};       // a closed door: centre, direction across, half sizes
    std::vector<Shut> shut;
    std::unordered_map<uint64_t,Band> shut_ground;    // the columns they stand in
    int magic_ready=0;
    unsigned turbo_ready=0;
    bool can_team_turbo(unsigned index) const {
        return frames>=turbo_ready||(pl[index].held&(FIGHT|TURBO))==(FIGHT|TURBO);     // Turbo alone is a guard
    }
    bool can_cast(const Player& p,unsigned index) const {
        return p.potions>0&&!getting_up(index)&&int(frames)>p.magic_after&&int(frames)>=magic_ready;
    }
    uint32_t cast_magic(Player& p,unsigned index,bool thrown=false){
        magic_ready=int(frames)+15;
        p.magic_after=int(frames)+(thrown?300:240);
        ++cstats[index].magics;
        if(thrown)return MAGIC|FIGHT; // validate the throw on this tick only
        tap(p,MAGIC,4,4);
        return MAGIC;
    }
    // Read the same threats once for the entire party before choosing pads.
    // One escort can cover a retreat. The others stay with their player.
    struct Support {
        unsigned counter_until=0,strike_until=0,retreat_until=0,guard=4;
        uint32_t counter=0;
        bool helpless=false,powered=false,searching=false,turbo_ready=false;
        float rage=0;
    };
    std::array<Support,4> support{};
    struct Rally {
        int caller=-1;
        unsigned left=0,responders=0;
        bool directed=false,pending=false;
        // RT captures the caller's ray once. A moving target can change
        // position, but turning the caller never redirects an existing order.
        float x=0,y=0,z=0,ux=0,uz=0;
        uint32_t id=0,zone=0,kind=0,node=0,level=0;
        int generator=-1;
        enum OrderKind : uint8_t { ORD_NONE, ORD_ENEMY, ORD_DOOR, ORD_SWITCH, ORD_BREAKABLE } order_kind=ORD_NONE;
        int item_index=-1,assignee=-1;
    } rally;
    uint8_t victory_cue=0;
    bool celebrated=false;
    void end_rally(){
        rally={};
        for(unsigned i=0;i<4;++i)if(is_comp(i)&&pl[i].target==-7){
            auto& p=pl[i];p.returning=false;p.path.clear();p.focus=0;p.target=-2;
        }
    }
    unsigned rally_interval=0;
    uint32_t turn_and_fire(const Player& p,float tx,float tz){
        const float dx=tx-p.x,dz=tz-p.z,len=std::hypot(dx,dz);
        const float facing=std::hypot(p.face_x,p.face_z);
        // 8-way sectors are 45 deg apart (max error 22.5 deg, cos=0.924).
        // Using 0.86 (0.80 while already firing) prevents sector-boundary jiggle.
        const float thresh=(p.held&FIGHT)?0.80f:0.86f;
        if(len<=0.1f||(facing>0.01f&&dx*p.face_x+dz*p.face_z>=thresh*len*facing))return FIGHT;
        uint32_t buttons=0;
        // Only tap a direction when turning. Holding it would walk a ranged
        // hero away from the caller and potentially over the edge.
        if(elapsed&&frames/3!=(frames-elapsed)/3){
            const int dir=stick_for(dx,dz);
            const auto step=heading(dir);
            if(rally.directed?order_step_clear(p,step,1.f):safe_to_turn(p,step))
                buttons|=DIR_BUTTONS[dir];
        }
        return buttons;
    }
    // A tap on the stick turns the hero. A wall there only stops the feet;
    // what it must not do is walk him off a ledge.
    bool safe_to_turn(const Player& p,Heading v) const {
        if(!nav.ready||!use_nav)return true;
        const float x=p.x+0.6f*v.x,z=p.z+0.6f*v.z;
        if(p.deck)return deck_at(x,p.y,z)==p.deck;
        if(const int col=column(int(std::floor(x/cell)),int(std::floor(z/cell)));col>=0)
            for(const float f:nav.floors[size_t(col)])if(std::fabs(f-p.y)<=1.3f)return true;
        return wall_between(p.x,p.y,p.z,p.x+1.8f*v.x,p.y,p.z+1.8f*v.z);
    }
    // Stay at the caller's shoulder (or forward RT point) and cover immediate threats.
    uint32_t guard_caller(Player& p,float hx,float hy,float hz,float radius=3.f){
        const Enemy* target=nullptr;
        float best=100.f;
        const auto* form=gdl::bestiary::active_form(unsigned(&p-pl.data()));
        const float reach=form&&form_tactics?form_plan(unsigned(&p-pl.data()),*form).strike:
            form&&!form->specialist()?tactics.melee_reach:tactics.ranged_reach+1.5f;
        for(const auto& e:enemies){
            if(e.critter||(!rally.directed&&e.generator>=0)||!can_target(p,e)||resting_target(p,e)||
               std::fabs(e.y-hy)>2.5f||std::fabs(e.y-p.y)>2.5f)continue;
            const float er=e.generator>=0?1.f:e.r;
            const float d=std::hypot(e.x-hx,e.z-hz)-er;
            const float dc=std::hypot(e.x-p.x,e.z-p.z)-er;
            const float score=d-(e.victim==p.anchor?2.5f:0.f)+(e.generator>=0?1.f:0.f);
            if(d>radius||score>=best||dc>reach||
               potion_in_line(p,e.x,e.z)||(nav.ready&&use_nav&&wall_between(p.x,p.y,p.z,e.x,e.y,e.z)))continue;
            best=score;target=&e;
        }
        if(!target)return 0;
        p.focus=target->id;
        return turn_and_fire(p,target->x,target->z);
    }
    // Recent ground actually traversed by each player. Cleared at scene and seat changes.
    struct Trail {
        struct Point {float x,y,z;bool moving=false;};
        std::array<Point,128> points{};
        unsigned head=0,count=0;
        Point dock{},last_on_deck{},landing{};
        uint32_t departed=0,adjacent=0;
        std::array<float,12> departure_pose{};
        bool have_pose=false;
        int pad=-1;
        unsigned pad_frame=0;
        unsigned last_step=0,edge_until=0;
        unsigned width_sample=0;
        float left_room=0,right_room=0;
        uint32_t deck=0;
        Point back(unsigned n) const {return points[(head+points.size()-1-n)%points.size()];}
        void add(Point q){
            if(count){
                const auto prev=back(0);
                const float d=std::hypot(q.x-prev.x,q.z-prev.z)+std::fabs(q.y-prev.y);
                if(d<0.85f)return;
                if(d>8.f)count=0;
            }
            points[head]=q;head=(head+1)%points.size();
            if(count<points.size())++count;
        }
    };
    std::array<Trail,4> trails{};
    std::array<Trail::Point,4> rider_pos{};
    std::array<bool,4> rider_pending{};
    bool at_screen_edge(uint32_t player) const {
        // PlayerAction negates the result after wall contact. In the normal
        // camera +/-1 means inside, while the boss frustum returns 1 on clamp.
        const int limit=int(r32(player+P_VIEW_LIMIT));
        if(r32(0x80157168u))return limit==1||limit==-1;
        if((limit>=2&&limit<=5)||(limit<=-2&&limit>=-5))return true;
        if(limit!=1&&limit!=-1)return false; // disabled or separate cameras
        const float x=rf(player+P_SCREEN_X),y=rf(player+P_SCREEN_Y);
        const float l=int(r32(G_SCREEN_LEFT)),r=int(r32(G_SCREEN_RIGHT));
        const float t=int(r32(G_SCREEN_TOP)),b=int(r32(G_SCREEN_BOTTOM));
        // Start closing a little before the 30/40/20 pixel play-area limits
        // in camera_edge.c. Ignore uninitialised screen positions.
        return r>l+100&&b>t+100&&x>=l&&x<=r&&y>=t&&y<=b&&
               (x-l<48||r-x<48||y-t<58||b-y<38);
    }
    void remember_routes(){
        for(unsigned i=0;i<4;++i){
            auto& t=trails[i];
            // Keep the approach while the human waits on a portal. The
            // rear rank may still need the last turn, stair or landing.
            if(player_state(i)==PS_ON_EXIT&&is_human(i)){
                const auto a=G_PLAYERS+PLAYER_STRIDE*i+P_POS;
                const Trail::Point q{rf(a),rf(a+4),rf(a+8)};
                if(!r32(a-P_POS+0x850)&&!deck_at(q.x,q.y,q.z))t.deck=pl[i].deck=0;
                continue;
            }
            if(player_state(i)!=PS_PLAY){rider_pending[i]=false;t={};pl[i].deck=pl[i].waiting_for=0;continue;}
            const auto a=G_PLAYERS+PLAYER_STRIDE*i+P_POS;
            Trail::Point q{rf(a),rf(a+4),rf(a+8)};
            // The guest contact survives fast translation between grid updates.
            const auto surface=r32(a-P_POS+0x850);
            const auto deck=ptr(surface)&&(r32(surface+0x10)&4u)&&
                std::any_of(nav.movers.begin(),nav.movers.end(),[&](const auto& m){return m.active&&m.object==surface;})
                ?surface:deck_at(q.x,q.y,q.z);
            // A guest tick can catch a rider in deck-local coordinates.
            // Accept a conversion only on uninterrupted contact when the
            // transformed sample agrees with the last world position.
            const bool pending=rider_pending[i];
            rider_pending[i]=false;
            if(deck&&deck==pl[i].deck&&deck==surface&&!r32(a-P_POS+P_TRANSPORT_FADE)){
                const auto prev=rider_pos[i];
                auto delta=[&](Trail::Point v){
                    const float x=v.x-prev.x,y=v.y-prev.y,z=v.z-prev.z;
                    return x*x+y*y+z*z;
                };
                std::array<float,12> m;
                if(delta(q)>64.f&&mover_matrix(deck,m)){
                    auto axis=[&](unsigned j){return m[j]*q.x+m[j+3]*q.y+m[j+6]*q.z+m[j+9];};
                    const Trail::Point world{axis(0),axis(1),axis(2)};
                    if(delta(world)<9.f){
                        if(verbose&&log)log<<"RIDER "<<frames<<' '<<i+1<<' '<<q.x<<' '<<q.y<<' '<<q.z<<' '<<world.x<<' '<<world.y<<' '<<world.z<<'\n';
                        q=world;
                    }else if(!pending){
                        // A transform can also be sampled mid-write. Wait
                        // just one tick before accepting a discontinuity.
                        if(verbose&&log)log<<"RIDER_WAIT "<<frames<<' '<<i+1<<' '<<q.x<<' '<<q.y<<' '<<q.z<<'\n';
                        rider_pending[i]=true;q=prev;
                    }
                }
            }
            q.moving=deck!=0;
            if(deck)pl[i].deck_seen=frames+1;
            if(is_human(i)&&t.deck&&!deck){
                const auto from=rider_pos[i];
                t.departed=std::hypot(q.x-from.x,q.z-from.z)<1.6f&&std::fabs(q.y-from.y)<1.3f?t.deck:0;
                t.last_on_deck=from;t.landing=q;
                t.have_pose=t.departed&&mover_matrix(t.departed,t.departure_pose);
            }
            if(deck){
                t.departed=0;
                // A lift may have separate moving collision objects for
                // its rim and centre. Record only an observed crossing.
                if(deck!=t.deck){
                    const auto prev=rider_pos[i];
                    t.adjacent=std::hypot(q.x-prev.x,q.z-prev.z)<1.6f&&
                        std::fabs(q.y-prev.y)<1.f?t.deck:0;
                }
            }
            rider_pos[i]=q;
            if(deck!=pl[i].deck){
                if(log&&verbose)log<<"DECK "<<frames<<' '<<i+1<<' '<<deck<<' '<<q.x<<' '<<q.y<<' '<<q.z<<'\n';
                pl[i].deck=deck;
                if(is_comp(i)){pl[i].path.clear();pl[i].queue.clear();pl[i].replan_in=0;pl[i].motion={};}
            }
            // A transporter starts its fade before changing the player's
            // position. Remember the entrance, not the moving destination.
            if(!transport_slots.empty()){
                const auto player=a-P_POS,fade=r32(player+P_TRANSPORT_FADE);
                if(fade&&fade<=60){
                    if(is_comp(i)){
                        pl[i].transport_attempt=frames;
                        pl[i].motion={};
                        pl[i].path.clear();
                    }
                    else if(fade>=30)for(auto slot:transport_slots){
                        const auto& pad=items[slot];
                        const auto source=r32(G_ITEMS)+ITEM_STRIDE*pad.index;
                        if(r32(player+P_ON_ITEM)!=source)continue;
                        const auto link=r32(source+0xCC);
                        // Match the live destination of Item::u.transporter.link,
                        // not the pad underfoot after landing on a two-way link.
                        if(!ptr(link)||std::hypot(rf(link+0x2C)-rf(player+P_TRANSPORT_DEST),
                                                 rf(link+0x34)-rf(player+P_TRANSPORT_DEST+8))>3.f)continue;
                        if(t.pad!=pad.index||frames-t.pad_frame>90){
                            t.pad=pad.index;t.pad_frame=frames;
                            if(verbose&&log)log<<"TRANSPORT "<<frames<<' '<<i+1<<' '<<pad.index<<'\n';
                        }
                    }
                }
            }
            if(is_comp(i)){
                // A mate who got up a ramp can show a stuck follower another line.
                // Never replay a ride or an approach to a moving platform.
                if(!brain_on||deck||pl[i].waiting_for){t.count=0;continue;}
            }else if(at_screen_edge(a-P_POS))t.edge_until=frames+30;
            if(!deck||!t.count)t.dock=q;
            t.deck=deck;
            const auto head=t.head;
            t.add(q);
            if(t.head!=head)t.last_step=frames;
        }
    }
    std::array<bool,4> drive{};
    // Level map shared by the players: what was walked on and what stopped us.
    // Walls stay known for the level; what was found blocked with an enemy next to the
    // player may have been the enemy and is forgotten after 30 s (value = expiry frame).
    std::unordered_set<Cell> visited;
    std::unordered_map<Cell,uint32_t> blocked_cells;
    // Coarse exploration memory for the scripted leader only. A few
    // adjacent cells against one locked door count as the same dead end.
    std::unordered_map<Cell,int> strikes;
    static Cell sector(Cell c){return cell_key(cell_x(c)>>3,cell_z(c)>>3,cell_l(c)>>4);}
    std::unordered_map<uint64_t,uint32_t> blocked_edges;   // edge -> expiry frame
    struct Enemy {float x,y,z;int generator;float r=0.5f;uint32_t id=0;int victim=-1;bool critter=false;uint32_t kind=0,action=0;bool fuse=false;};   // generator: item index, -1 for a monster; r: body radius; fuse: blows up on its victim, or where it dies
    // ---- level collision map (docs/game_state_map.md, src/game/collision.h, world.c) ----
    // The level header 0x8022BFF0 holds the collision objects (+0x00 array of 0x3C-byte records, +0x5C count), their
    // triangles (+0x04 array of 0x28-byte CollTri, +0x60 count) and the bounds (+0x14 min x,y,z, +0x20 max x,y,z).
    // An object (CollTraceObject 0x8007697C) has +0x10 flags, +0x28 node, +0x36 s16 triangle count, +0x38 first
    // triangle; its triangles are in world space unless flag 0x1000 (node matrix at node +0x3C, or with flag 1 only the
    // node offset +0x60) or 0x1000000 (the node's world matrix) is set. A triangle's corners 2 and 3 are (x, 0, z)/64
    // in the frame whose up axis is its normal (VecAlignToNormal 0x80078BCC turns them into offsets from corner 1).
    // World-space floors (normal.y >= 0.64) give each column of the cell grid its walkable heights; everything steeper
    // is a wall tested against the step between two cells at knee and chest height. Node-placed objects (doors,
    // gates, lifts) supply a separate, replaceable set of walls and walkable surfaces.
    static constexpr float floor_slope=0.5f;     // a surface at least this level carries a hero (its normal's height)
    struct WallTri {
        static constexpr uint8_t bodies=1,shots=2;
        float o[3],e1[3],e2[3],lo[3],hi[3];   // corner, edges (e1 x e2 points out of the front side), bounding box
        uint8_t stops=bodies|shots;
        void bound(){for(int i=0;i<3;++i){lo[i]=std::min({o[i],o[i]+e1[i],o[i]+e2[i]});hi[i]=std::max({o[i],o[i]+e1[i],o[i]+e2[i]});}}
        void face(const float n[3]){
            if((e1[1]*e2[2]-e1[2]*e2[1])*n[0]+(e1[2]*e2[0]-e1[0]*e2[2])*n[1]+(e1[0]*e2[1]-e1[1]*e2[0])*n[2]<0.f)std::swap(e1,e2);
        }
        bool before(float x,float y,float z) const {        // is the point on its front side?
            return (x-o[0])*(e1[1]*e2[2]-e1[2]*e2[1])+(y-o[1])*(e1[2]*e2[0]-e1[0]*e2[2])+(z-o[2])*(e1[0]*e2[1]-e1[1]*e2[0])>=0.f;
        }
        // By the flags of its object, as the game's traces take them: a walking body 0x13A
        // (0x100 is a barrier nobody sees), a missile 0x3E and surfaces of any slope.
        static uint8_t stops_of(uint32_t flags,float ny){
            return uint8_t(((flags&0x13Au)&&std::fabs(ny)<=0.866f?bodies:0)|((flags&0x3Eu)&&ny<floor_slope?shots:0));
        }
    };
    // Steps already checked. A flat table of fixed size: growing or clearing a
    // map of this size took up to 5 ms in a single tick.
    struct StepCache {
        struct Entry {uint64_t key=0;float y=0;uint32_t generation=0;};
        std::vector<Entry> slots;
        size_t used=0;
        uint32_t generation=1;
        void allocate(){slots.resize(size_t(1)<<18);}     // with the level, not in play
        void clear(){used=0;if(!++generation){slots.assign(slots.size(),{});generation=1;}}
        Entry& slot(uint64_t key){
            const size_t mask=slots.size()-1;
            size_t i=size_t((key^key>>29)*0xBF58476D1CE4E5B9ull>>32)&mask;
            while(slots[i].generation==generation&&slots[i].key!=key)i=(i+1)&mask;
            return slots[i];
        }
        const float* find(uint64_t key){
            if(slots.empty())allocate();
            const auto& e=slot(key);
            return e.generation==generation?&e.y:nullptr;
        }
        void put(uint64_t key,float y){
            if(used*4>=slots.size()*3)clear();
            auto& e=slot(key);
            if(e.generation!=generation)++used;
            e={key,y,generation};
        }
    };
    struct Nav {
        bool ready=false;uint32_t base=0,count=0;int retry=0;
        int x0=0,z0=0,w=0,h=0;
        std::vector<std::vector<float>> floors;          // per column, ascending heights
        std::vector<uint8_t> clearance;                  // per column: 0 wall/drop-adj, 1 margin, 2 open
        std::vector<WallTri> walls;std::vector<std::vector<int>> bins;int bw=0,bh=0;   // walls by 4x4 column bins
        StepCache steps;        // (from cell, to column) -> floor height reached, NaN = shut
        StepCache mover_steps;  // the same next to a mover: forgotten when one moves
        std::vector<uint8_t> moving;                     // per bin: a mover's floor or wall is in or beside it
        struct Mover {
            uint32_t object;
            std::array<float,12> matrix{};
            bool active=false;
        };
        struct DeckCell {int col;float y;uint32_t object;bool inserted;};
        std::vector<Mover> movers;
        std::vector<WallTri> mover_walls;
        std::vector<std::vector<int>> mover_bins;std::vector<size_t> mover_used;   // mover_walls by the bins of `moving`; which are filled
        std::vector<DeckCell> decks;
        bool has_decks=false;
        std::vector<uint8_t> trapped;                    // per column: a trap strikes whoever stands there
    } nav;
    std::unordered_map<int,int> generator_frames,generator_avoid;
    struct AimPoint : Enemy {
        uint32_t key;
        float reach,weight;
    };
    std::vector<AimPoint> boss_aim;
    std::vector<Enemy> enemies,boss_zones;
    float agree_sum=0;int agree_n=0,enclosed=0;
    bool verbose=std::getenv("GDL_AUTOPLAY_VERBOSE")!=nullptr,party_trace=false;
    std::set<int> items_visited;
    std::vector<Item> items;
    std::vector<size_t> food_slots,potion_slots,generator_slots,transport_slots,party_switches,doors;
    std::vector<size_t> prop_slots,explosive_slots,switch_slots,breakable_slots;
    struct LootOffer {
        uint32_t record=0,definition=0,node=0,seen=0,since=0;
        int sub=0;
        unsigned nearby=0,approached=0;
        float distance[4]={};
    };
    std::vector<LootOffer> loot_offers; // indexed by guest slot, shared by all companions
    // A trap as the game tests it (ItemTraceDist): round, or a box along its own
    // axes. It strikes every body that touches it, up to `high` above and below.
    struct Trap {uint32_t record,definition;float x,y,z,reach,high;bool box;Heading along;float a,b;};
    std::vector<Trap> traps;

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
                if(ta.count("heroes")&&st>=2&&st<=5) {
                    std::stringstream list(ta["heroes"]);std::string one;
                    for(unsigned k=0;k<=j&&std::getline(list,one,'/');++k)if(k==j) {
                        const int c=std::atoi(one.c_str());
                        if(c>=0&&c<16){w32(P+4,uint32_t(c&7));w32(P+8,uint32_t(c));tlog("player "+std::to_string(j+1)+" is character "+std::to_string(c));}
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
    float die_at=0;bool died=false;   // "die_at": seconds into the level at which player 1 falls once (companion runs)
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
                else if(j==0&&die_at>0&&!died&&t>=die_at){wf(P+P_HEALTH,1.0f);died=true;log<<now<<" ASSIST player 1 falls (die_at)\n";}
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

    uint32_t r32(uint32_t a) const {return GuestView{ram,ram_bytes}.r32(a);}
    int16_t r16(uint32_t a) const {a&=0x1FFFFFFF;if(a+2>ram_bytes)return 0;int16_t v;std::memcpy(&v,ram+a,2);return v;}
    float rf(uint32_t a) const {return GuestView{ram,ram_bytes}.rf(a);}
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
    // The floor map leads through a closed door. Its half sizes are in the
    // definition (+0x14 across, +0x18 deep), its heading in the node's matrix.
    void close_door(const Item& d){
        if(!ptr(d.node))return;
        const float ux=rf(d.node+0x3C),uz=rf(d.node+0x44),len=std::hypot(ux,uz);
        const float wide=std::min(rf(d.definition+0x14),12.f),deep=std::min(rf(d.definition+0x18),3.f);
        if(!(len>0.5f)||!(wide>0.f)||!(deep>0.f))return;
        const Shut q{d.x,d.y,d.z,ux/len,uz/len,wide,deep};
        shut.push_back(q);
        const int n=int(std::ceil((wide+deep)/cell)),cx=int(std::floor(d.x/cell)),cz=int(std::floor(d.z/cell));
        for(int dz=-n;dz<=n;++dz)for(int dx=-n;dx<=n;++dx){
            const float x=(float(cx+dx)+0.5f)*cell-q.x,z=(float(cz+dz)+0.5f)*cell-q.z;
            if(std::fabs(x*q.ux+z*q.uz)>wide+0.5f*cell||std::fabs(z*q.ux-x*q.uz)>deep+0.5f*cell)continue;
            auto& band=shut_ground.try_emplace(column_key(cx+dx,cz+dz),Band{d.y,d.y}).first->second;
            band.lo=std::min(band.lo,d.y);band.hi=std::max(band.hi,d.y);
        }
    }
    bool behind_door(float ax,float y,float az,float bx,float bz) const {
        for(const auto& q:shut){
            if(std::fabs(q.y-y)>4.f)continue;
            const float a=(az-q.z)*q.ux-(ax-q.x)*q.uz,b=(bz-q.z)*q.ux-(bx-q.x)*q.uz;
            if(a*b>=0.f)continue;                        // both on one side
            const float t=a/(a-b),x=ax+t*(bx-ax)-q.x,z=az+t*(bz-az)-q.z;
            if(std::fabs(x*q.ux+z*q.uz)<=q.wide)return true;
        }
        return false;
    }
    // World position of a scene node: its translation carried up through its parents
    // (items riding on a boat or a lift are children of that object).
    bool node_position(uint32_t node,float& x,float& y,float& z) const {
        if(!ptr(node))return false;
        x=rf(node+0x60);y=rf(node+0x64);z=rf(node+0x68);
        uint32_t up=r32(node+0x18);
        for(int depth=0;depth<8&&ptr(up);++depth) {
            const uint32_t m=up+0x3C;
            const float nx=rf(m)*x+rf(m+12)*y+rf(m+24)*z+rf(m+36),ny=rf(m+4)*x+rf(m+16)*y+rf(m+28)*z+rf(m+40),nz=rf(m+8)*x+rf(m+20)*y+rf(m+32)*z+rf(m+44);
            x=nx;y=ny;z=nz;up=r32(up+0x18);
        }
        return true;
    }
    void read_items() {
        if(items.empty())loot_offers.clear(); // level entry can reuse the same guest addresses
        items.clear();transport_slots.clear();food_slots.clear();potion_slots.clear();generator_slots.clear();party_switches.clear();
        doors.clear();prop_slots.clear();explosive_slots.clear();switch_slots.clear();breakable_slots.clear();
        traps.clear();
        for(auto& hero:pl)hero.kept_policy=-1;
        closed_ground.clear();shut.clear();shut_ground.clear();
        const uint32_t base=r32(G_ITEMS),places=r32(G_PLACES);const int n=int(r32(G_ITEM_COUNT)),nplace=int(r32(G_PLACE_COUNT));
        if(!ptr(base)||n<=0||n>4096)return;
        for(int i=0;i<n;++i) {
            const uint32_t it=base+ITEM_STRIDE*uint32_t(i);
            if(r16(it+0xAC)==-1)continue;
            const uint32_t info=r32(it),node=r32(it+4);
            if(!ptr(info))continue;
            Item item{};item.index=i;item.cls=int(r32(info));item.sub=int(r32(info+4));
            item.record=it;item.definition=info;item.node=node;
            if(node_position(node,item.x,item.y,item.z)){}
            else if(i<nplace&&ptr(places)){const uint32_t pr=places+PLACE_STRIDE*uint32_t(i)+0x18;item.x=rf(pr);item.y=rf(pr+4);item.z=rf(pr+8);}
            else continue;
            for(int k=0;k<16;++k)item.name[k]=char(ram[((info+0x28+uint32_t(k))&0x1FFFFFFF)%ram_bytes]);
            item.r=std::clamp(rf(info+0x0C),0.f,12.f);   // the size its hit test uses; +0xBC is only a culling radius
            const size_t slot=items.size();
            if(item.cls==11)transport_slots.push_back(slot);
            if(item.cls==5){
                if(r16(it+0xC8)&0x400)party_switches.push_back(slot);
                if(!(r16(it+0xC8)&0x200))switch_slots.push_back(slot);
            }
            const bool closed_door=item.cls==7&&!(r16(it+0xAC)&1)&&!(r16(it+0xB0)&0xff);
            if(closed_door){doors.push_back(slot);if(companion_mask)close_door(item);}
            if(closed_door||ends_shots(item))prop_slots.push_back(slot);
            if(const int shape=r16(info+8);item.cls==8&&companion_mask&&shape>=1&&shape<=3){
                Trap t{it,info,rf(it+0x48),rf(it+0x4C),rf(it+0x50),rf(info+0x0C),rf(info+0x10),shape==3,
                       {rf(it+0x08),rf(it+0x10)},rf(info+0x14),rf(info+0x18)};
                // A stale record may say anything. Real ones are a few units wide.
                if(std::isfinite(t.x)&&std::isfinite(t.y)&&std::isfinite(t.z)&&std::isfinite(t.reach)&&std::isfinite(t.high)&&
                   (!t.box||(std::isfinite(t.along.x)&&std::isfinite(t.along.z)&&std::isfinite(t.a)&&std::isfinite(t.b)))){
                    for(float* size:{&t.reach,&t.high,&t.a,&t.b})*size=std::clamp(*size,0.f,24.f);
                    traps.push_back(t);
                }
            }
            if((item.cls==10||item.cls==2)&&(item.sub==0x2C||item.sub==0x2D))explosive_slots.push_back(slot);
            if((item.cls==2&&item.sub>=0x2B&&item.sub<=0x2D)||
               (item.cls==10&&item.sub!=0x29&&item.sub!=0x28&&item.sub!=0x31&&item.sub!=0x33&&item.sub!=0x34&&item.sub!=0x35))
                breakable_slots.push_back(slot);
            if(food(item))food_slots.push_back(slot);
            if(item.cls==1&&item.sub==4)potion_slots.push_back(slot);
            if(item.cls==3)generator_slots.push_back(slot);
            if(companion_mask&&(is_exit(item)||item.cls==11||(item.cls==1&&current_item(item)))){
                const int cx=int(std::floor(item.x/cell)),cz=int(std::floor(item.z/cell));
                const float reach=item.cls==1?1.35f:2.f;
                const int n=int(std::ceil(reach/cell));
                for(int dz=-n;dz<=n;++dz)for(int dx=-n;dx<=n;++dx){
                    // To the nearest point of the cell: a hero may stand anywhere in it.
                    const float nx=std::clamp(item.x,float(cx+dx)*cell,float(cx+dx+1)*cell)-item.x;
                    const float nz=std::clamp(item.z,float(cz+dz)*cell,float(cz+dz+1)*cell)-item.z;
                    if(std::hypot(nx,nz)>=reach)continue;
                    auto& band=closed_ground.try_emplace(column_key(cx+dx,cz+dz),Band{item.y,item.y}).first->second;
                    band.lo=std::min(band.lo,item.y);band.hi=std::max(band.hi,item.y);band.leaves|=item.cls!=1;
                }
            }
            items.push_back(item);
        }
        mark_traps();
    }
    const Item *find_item(int index) const {for(const auto &i:items)if(i.index==index)return &i;return nullptr;}
    Cell cell_of(float x,float z,float y) const {
        const int cx=int(std::floor(x/cell)),cz=int(std::floor(z/cell));
        return cell_key(cx,cz,(use_nav&&nav.ready)?snap_layer(cx,cz,y):int(std::floor(y/8.0f))+64);
    }
    static uint64_t edge_key(Cell a,Cell b){if(a>b)std::swap(a,b);return uint64_t(a)*0x9E3779B97F4A7C15ull^uint64_t(b);}

    static void align_from_normal(const float v[3],float out[3],float nx,float ny,float nz,float k) {
        if(ny>0.999999f){out[0]=v[0];out[1]=v[1];out[2]=v[2];return;}
        if(ny<-0.999999f){out[0]=v[0];out[1]=-v[1];out[2]=-v[2];return;}   // as the original
        // VecAlignToNormal 0x80078BCC: the corners are checked to lie in the plane (edge . normal = 0) on real levels.
        const float nxk=nx*k,nzk=nz*k,x=v[0],y=v[1],z=v[2];
        out[0]=(-z*nxk)*ny+(-x*nzk+y*nx);
        out[1]=y*ny+z*(1.0f-ny*ny)*k;
        out[2]=(-z*ny)*nzk+(x*nxk+y*nz);
    }
    static int layer_of(float y){return int(std::lround(y*4.0f))+0x40000;}
    static float height_of(int layer){return float(layer-0x40000)*0.25f;}
    // In one column nobody stands on two floors less than a climb apart: the game lifts to the upper one.
    static bool same_storey(Cell a,Cell b){return std::abs(cell_l(a)-cell_l(b))<=int(climb*4.f);}
    int column(int cx,int cz) const {const int x=cx-nav.x0,z=cz-nav.z0;return (x<0||z<0||x>=nav.w||z>=nav.h)?-1:z*nav.w+x;}
    void add_floor(int col,float y) {
        auto &f=nav.floors[size_t(col)];
        for(const float v:f)if(std::fabs(v-y)<0.3f)return;
        f.insert(std::upper_bound(f.begin(),f.end(),y),y);
    }
    // A collision triangle in world space: corner o, edges e1 and e2, normal n. m: the object's 3x4 node matrix
    // (rows x, y, z, translation; world = local * rotation + translation), null for world-space triangles.
    void tri_world(uint32_t t,const float *m,float o[3],float e1[3],float e2[3],float n[3]) const {
        const float k=rf(t+4),ln[3]={rf(t+8),rf(t+12),rf(t+16)},lo[3]={rf(t+20),rf(t+24),rf(t+28)};
        const float c1[3]={float(r16(t+32))/64.0f,0,float(r16(t+34))/64.0f},c2[3]={float(r16(t+36))/64.0f,0,float(r16(t+38))/64.0f};
        float l1[3],l2[3];align_from_normal(c1,l1,ln[0],ln[1],ln[2],k);align_from_normal(c2,l2,ln[0],ln[1],ln[2],k);
        if(!m){for(int i=0;i<3;++i){o[i]=lo[i];e1[i]=l1[i];e2[i]=l2[i];n[i]=ln[i];}return;}
        for(int j=0;j<3;++j) {
            o[j]=lo[0]*m[j]+lo[1]*m[3+j]+lo[2]*m[6+j]+m[9+j];
            e1[j]=l1[0]*m[j]+l1[1]*m[3+j]+l1[2]*m[6+j];
            e2[j]=l2[0]*m[j]+l2[1]*m[3+j]+l2[2]*m[6+j];
            n[j]=ln[0]*m[j]+ln[1]*m[3+j]+ln[2]*m[6+j];
        }
    }
    // Mirror MBNodeWorldMatrix for platforms attached to animated parents.
    bool mover_matrix(uint32_t ob,std::array<float,12>& m) const {
        const uint32_t flags=r32(ob+0x10),node=r32(ob+0x28);
        if(!ptr(node)||(flags&0x10000000u))return false;
        for(unsigned i=0;i<12;++i)m[i]=rf(node+0x3C+4*i);
        if(flags&0x1000000u){
            uint32_t parent=r32(node+0x18);
            for(int depth=0;ptr(parent)&&depth<16;++depth,parent=r32(parent+0x18)){
                const auto local=m;
                for(unsigned j=0;j<3;++j){
                    const auto a=parent+0x3C+4*j;
                    if(!(r32(parent+4)&4u)){
                        const float x=rf(a),y=rf(a+12),z=rf(a+24);
                        for(unsigned r=0;r<12;r+=3)m[r+j]=local[r]*x+local[r+1]*y+local[r+2]*z;
                    }
                    m[9+j]+=rf(a+36);
                }
            }
            if(parent)return false;
        }else if(flags&1u)for(int i=0;i<9;++i)m[i]=(i%4==0)?1.f:0.f;
        for(float f:m)if(!std::isfinite(f)||std::fabs(f)>100000.f)return false;
        return true;
    }

    void deck_triangle(uint32_t ob,const WallTri& w,const float n[3]){
        const float det=w.e1[0]*w.e2[2]-w.e1[2]*w.e2[0];
        if(std::fabs(det)<1e-5f||!std::isfinite(det))return;
        if(w.hi[0]-w.lo[0]>128.f||w.hi[2]-w.lo[2]>128.f)return;
        if(std::fabs(w.lo[0]/cell)>1e9f||std::fabs(w.hi[0]/cell)>1e9f||std::fabs(w.lo[2]/cell)>1e9f||std::fabs(w.hi[2]/cell)>1e9f)return;   // must fit an int
        // Only count cells whose centres are supported. Slivers along the
        // leading edge of an approaching deck aren't safe boarding points.
        for(int z=int(std::floor(w.lo[2]/cell));z<=int(std::floor(w.hi[2]/cell));++z)
            for(int x=int(std::floor(w.lo[0]/cell));x<=int(std::floor(w.hi[0]/cell));++x){
                const int col=column(x,z);if(col<0)continue;
                const float dx=(x+0.5f)*cell-w.o[0],dz=(z+0.5f)*cell-w.o[2];
                const float u=(dx*w.e2[2]-dz*w.e2[0])/det,v=(dz*w.e1[0]-dx*w.e1[2])/det;
                if(u<0||v<0||u+v>1.f)continue;
                const float y=w.o[1]-(dx*n[0]+dz*n[2])/n[1];
                if(!std::isfinite(y)||std::fabs(y)>100000.f)continue;
                const size_t before=nav.floors[col].size();
                add_floor(col,y);
                nav.decks.push_back({col,y,ob,nav.floors[col].size()!=before});
            }
    }
    // Which bins the movers' walls and floors lie in or beside, and the walls of each.
    void index_movers(){
        for(const size_t bin:nav.mover_used)nav.mover_bins[bin].clear();
        nav.mover_used.clear();nav.mover_bins.resize(nav.bins.size());
        nav.moving.assign(nav.bins.size(),0);
        auto mark=[&](int x0,int z0,int x1,int z1,int wall=-1){
            x0=std::clamp((x0-nav.x0-1)/4,0,nav.bw-1);x1=std::clamp((x1-nav.x0+1)/4,0,nav.bw-1);
            z0=std::clamp((z0-nav.z0-1)/4,0,nav.bh-1);z1=std::clamp((z1-nav.z0+1)/4,0,nav.bh-1);
            for(int z=z0;z<=z1;++z)for(int x=x0;x<=x1;++x){
                const size_t bin=size_t(z)*size_t(nav.bw)+size_t(x);
                nav.moving[bin]=1;
                if(wall<0)continue;
                if(nav.mover_bins[bin].empty())nav.mover_used.push_back(bin);
                nav.mover_bins[bin].push_back(wall);
            }
        };
        auto index=[this](float v){return int(std::floor(std::clamp(v/cell,-1e8f,1e8f)));};
        for(size_t i=0;i<nav.mover_walls.size();++i){
            const auto& w=nav.mover_walls[i];
            mark(index(w.lo[0]),index(w.lo[2]),index(w.hi[0]),index(w.hi[2]),int(i));
        }
        for(const auto& d:nav.decks){const int x=nav.x0+d.col%nav.w,z=nav.z0+d.col/nav.w;mark(x,z,x,z);}
    }
    void refresh_movers(){
        bool changed=false;
        for(auto& mover:nav.movers){
            std::array<float,12> m{};
            const bool active=mover_matrix(mover.object,m);
            if(active!=mover.active||(active&&m!=mover.matrix))changed=true;
            mover.active=active;mover.matrix=m;
        }
        if(!changed)return;
        // Withdraw only samples we added, preserving the landing and floors below.
        for(const auto& d:nav.decks)if(d.inserted){
            auto& f=nav.floors[d.col];
            auto i=std::find(f.begin(),f.end(),d.y);
            if(i!=f.end())f.erase(i);
        }
        nav.decks.clear();nav.mover_walls.clear();
        for(const auto& mover:nav.movers){
            if(!mover.active)continue;
            const uint32_t ob=mover.object,first=r32(ob+0x38),flags=r32(ob+0x10);
            const int n=r16(ob+0x36);
            if(n<=0||first>=nav.count||uint32_t(n)>nav.count-first)continue;
            for(int i=0;i<n;++i){
                WallTri w;float normal[3];
                tri_world(nav.base+0x28u*(first+uint32_t(i)),mover.matrix.data(),w.o,w.e1,w.e2,normal);
                w.bound();
                if(!std::isfinite(w.hi[0]+w.hi[1]+w.hi[2]+w.lo[0]+w.lo[1]+w.lo[2]))continue;
                if((flags&4u)&&normal[1]>=floor_slope)deck_triangle(ob,w,normal);
                else if((w.stops=WallTri::stops_of(flags,normal[1]))!=0){w.face(normal);nav.mover_walls.push_back(w);}
            }
        }
        std::sort(nav.decks.begin(),nav.decks.end(),[](const auto& a,const auto& b){return a.col<b.col;});
        index_movers();
        nav.mover_steps.clear();nav_fail.clear();++mover_gen;
        // A distant rotating object shouldn't force a full A* search every update.
        for(auto& hero:pl)if(!nav.has_decks||hero.returning){
            if(goal=="finish"&&!is_comp(unsigned(&hero-pl.data()))&&hero.path_at+12<hero.path.size())continue;
            hero.replan_in=std::min(hero.replan_in,6);
        }
    }
    uint32_t deck_at(float x,float y,float z) const {
        if(nav.decks.empty())return 0;
        const int col=column(int(std::floor(x/cell)),int(std::floor(z/cell)));
        auto it=std::lower_bound(nav.decks.begin(),nav.decks.end(),col,[](const auto& d,int c){return d.col<c;});
        for(;it!=nav.decks.end()&&it->col==col;++it)if(std::fabs(it->y-y)<0.85f)return it->object;
        return 0;
    }
    void build_nav() {
        constexpr uint32_t H=0x8022BFF0u;
        // The two step tables (4 MB each) are kept from level to level and emptied,
        // not freed and allocated again: no heap churn over a long session.
        StepCache steps=std::move(nav.steps),mover_steps=std::move(nav.mover_steps);
        nav=Nav{};nav_fail.clear();
        for(auto& r:resumes)r=RouteResume{};
        steps.clear();mover_steps.clear();nav.steps=std::move(steps);nav.mover_steps=std::move(mover_steps);
        nav.base=r32(H+4);nav.count=r32(H+0x60);
        if(!ptr(nav.base)||nav.count==0||nav.count>400000)return;
        const float minx=rf(H+0x14),minz=rf(H+0x1C),maxx=rf(H+0x20),maxz=rf(H+0x28);
        if(!(maxx>minx)||!(maxz>minz))return;
        // Finite but huge bounds: the cell index must fit an int (and the width below must not overflow).
        if(std::fabs(minx/cell)>1e9f||std::fabs(maxx/cell)>1e9f||std::fabs(minz/cell)>1e9f||std::fabs(maxz/cell)>1e9f)return;
        nav.x0=int(std::floor(minx/cell))-2;nav.z0=int(std::floor(minz/cell))-2;
        nav.w=int(std::ceil(maxx/cell))+3-nav.x0;nav.h=int(std::ceil(maxz/cell))+3-nav.z0;
        if(nav.w<=0||nav.h<=0||int64_t(nav.w)*nav.h>8000000)return;
        nav.floors.assign(size_t(nav.w)*size_t(nav.h),{});
        nav.bw=(nav.w+3)/4;nav.bh=(nav.h+3)/4;nav.bins.assign(size_t(nav.bw)*size_t(nav.bh),{});
        size_t floors=0;
        const uint32_t objs=r32(H),nobj=r32(H+0x5C);
        if(!ptr(objs)||nobj>100000)return;
        std::vector<uint32_t> statics;
        std::vector<uint32_t> of(nav.count);                // the flags of each triangle's object
        struct Rim {int col;float y;};
        std::vector<Rim> rims;
        for(uint32_t j=0;j<nobj;++j) {
            const uint32_t ob=objs+0x3Cu*j;const int n=r16(ob+0x36);const uint32_t first=r32(ob+0x38),fl=r32(ob+0x10);
            if(n<=0||int32_t(first)<0||first+uint32_t(n)>nav.count)continue;
            // A water surface (0x200): the game's trace only notes where it was crossed
            // (CollTraceObject), nobody stands on it or is stopped by it.
            if(fl&0x200u)continue;
            if(fl&0x1001000u){
                if(!(fl&0x1000000u)||(fl&4u))nav.movers.push_back({ob});
                if(fl&4u)nav.has_decks=true;
                continue;
            }
            for(int i=0;i<n;++i){statics.push_back(first+uint32_t(i));of[first+uint32_t(i)]|=fl;}
        }
        std::sort(statics.begin(),statics.end());statics.erase(std::unique(statics.begin(),statics.end()),statics.end());
        for(const uint32_t i:statics) {
            float o[3],e1[3],e2[3],nrm[3];
            tri_world(nav.base+0x28u*i,nullptr,o,e1,e2,nrm);
            const float nx=nrm[0],ny=nrm[1],nz=nrm[2];
            const float xs[3]={o[0],o[0]+e1[0],o[0]+e2[0]},zs[3]={o[2],o[2]+e1[2],o[2]+e2[2]};
            const float bx0=std::min({xs[0],xs[1],xs[2]}),bx1=std::max({xs[0],xs[1],xs[2]}),bz0=std::min({zs[0],zs[1],zs[2]}),bz1=std::max({zs[0],zs[1],zs[2]});
            // Checked before the casts: a finite but huge coordinate does not fit an int.
            if(!std::isfinite(bx0+bx1+bz0+bz1)||std::fabs(bx0/cell)>1e9f||std::fabs(bx1/cell)>1e9f||std::fabs(bz0/cell)>1e9f||std::fabs(bz1/cell)>1e9f)continue;
            const int cx0=int(std::floor(bx0/cell)),cx1=int(std::floor(bx1/cell)),cz0=int(std::floor(bz0/cell)),cz1=int(std::floor(bz1/cell));
            if((cx1-cx0)>4000||(cz1-cz0)>4000)continue;
            // Heroes stand on these objects only (CollProbeVertical: flags 0x23C). The top
            // of a plain wall or block (0x2) is no floor: they fall inside it (castle-a2).
            if(ny>=floor_slope&&(of[i]&0x3Cu)) {
                // Floor: every column with a sample point inside gets the plane height at its centre.
                auto side=[](float px,float pz,float ax,float az,float bx,float bz){return (px-bx)*(az-bz)-(ax-bx)*(pz-bz);};
                for(int cz=cz0;cz<=cz1;++cz)for(int cx=cx0;cx<=cx1;++cx) {
                    const int col=column(cx,cz);if(col<0)continue;
                    bool in=false,middle=false;
                    for(int s=0;s<5&&!in;++s) {
                        static constexpr float off[5][2]={{0.5f,0.5f},{0.15f,0.15f},{0.85f,0.15f},{0.15f,0.85f},{0.85f,0.85f}};
                        const float px=(float(cx)+off[s][0])*cell,pz=(float(cz)+off[s][1])*cell;
                        const float d1=side(px,pz,xs[0],zs[0],xs[1],zs[1]),d2=side(px,pz,xs[1],zs[1],xs[2],zs[2]),d3=side(px,pz,xs[2],zs[2],xs[0],zs[0]);
                        in=!((d1<0||d2<0||d3<0)&&(d1>0||d2>0||d3>0));
                        middle=in&&s==0;
                    }
                    if(!in)continue;
                    const float px=(float(cx)+0.5f)*cell,pz=(float(cz)+0.5f)*cell,y=o[1]-(nx*(px-o[0])+nz*(pz-o[2]))/ny;
                    if(middle)add_floor(col,y);else rims.push_back({col,y});
                    ++floors;
                }
            }
            if(const uint8_t stops=WallTri::stops_of(of[i],ny)) {
                const int idx=int(nav.walls.size());
                WallTri w{{o[0],o[1],o[2]},{e1[0],e1[1],e1[2]},{e2[0],e2[1],e2[2]},{},{},stops};w.bound();w.face(nrm);
                nav.walls.push_back(w);
                for(int bz=(cz0-nav.z0)/4;bz<=(cz1-nav.z0)/4;++bz)for(int bx=(cx0-nav.x0)/4;bx<=(cx1-nav.x0)/4;++bx)
                    if(bx>=0&&bz>=0&&bx<nav.bw&&bz<nav.bh)nav.bins[size_t(bz)*size_t(nav.bw)+size_t(bx)].push_back(idx);
            }
        }
        // A floor that only touches a column counts where none of the same storey lies under its
        // middle: whoever crosses the column stands on that one, not on the edge beside it.
        for(auto& rim:rims)for(const float f:nav.floors[size_t(rim.col)])if(std::fabs(f-rim.y)<=climb){rim.col=-1;break;}
        for(const auto& rim:rims)if(rim.col>=0)add_floor(rim.col,rim.y);
        nav.ready=floors>0;
        if(nav.ready){nav.steps.allocate();nav.mover_steps.allocate();}
        nav.clearance.clear();nav.trapped.clear();
        if(nav.ready&&nav.w>0&&nav.h>0){
            const size_t total_cols=size_t(nav.w)*size_t(nav.h);
            nav.clearance.assign(total_cols,2);
            // Pass 1: mark borders, void-adjacent cells, drop-offs and static wall-adjacent cells as 0.
            for(int z=0;z<nav.h;++z)for(int x=0;x<nav.w;++x){
                const size_t col=size_t(z)*size_t(nav.w)+size_t(x);
                if(x==0||z==0||x==nav.w-1||z==nav.h-1||nav.floors[col].empty()){
                    nav.clearance[col]=0;
                    for(int dz=-1;dz<=1;++dz)for(int dx=-1;dx<=1;++dx){
                        const int nx=x+dx,nz=z+dz;
                        if(nx>=0&&nz>=0&&nx<nav.w&&nz<nav.h)
                            nav.clearance[size_t(nz)*size_t(nav.w)+size_t(nx)]=0;
                    }
                }
            }
            for(int z=1;z<nav.h-1;++z)for(int x=1;x<nav.w-1;++x){
                const size_t col=size_t(z)*size_t(nav.w)+size_t(x);
                if(!nav.clearance[col])continue;
                for(int d=0;d<8;++d){
                    const size_t nb=size_t(z+DIR_DZ[d])*size_t(nav.w)+size_t(x+DIR_DX[d]);
                    bool linked=false;
                    for(float fy:nav.floors[col])for(float ny:nav.floors[nb])
                        if(ny-fy<=climb&&fy-ny<=drop){linked=true;break;}
                    if(!linked){nav.clearance[col]=0;break;}
                }
            }
            for(const auto& w:nav.walls)if(w.stops&WallTri::bodies){
                const int cx0=std::max(0,int(std::floor(w.lo[0]/cell))-nav.x0);
                const int cx1=std::min(nav.w-1,int(std::floor(w.hi[0]/cell))-nav.x0);
                const int cz0=std::max(0,int(std::floor(w.lo[2]/cell))-nav.z0);
                const int cz1=std::min(nav.h-1,int(std::floor(w.hi[2]/cell))-nav.z0);
                for(int z=cz0;z<=cz1;++z)for(int x=cx0;x<=cx1;++x){
                    const size_t col=size_t(z)*size_t(nav.w)+size_t(x);
                    if(!nav.clearance[col])continue;
                    for(float fy:nav.floors[col])
                        if(w.hi[1]>fy+2.f&&w.lo[1]<fy+5.f){nav.clearance[col]=0;break;}
                }
            }
            // Pass 2: cells 1 step away from a wall/drop get margin 1; open interior stays 2.
            for(int z=1;z<nav.h-1;++z)for(int x=1;x<nav.w-1;++x){
                const size_t col=size_t(z)*size_t(nav.w)+size_t(x);
                if(nav.clearance[col]!=2)continue;
                for(int d=0;d<8;++d)
                    if(nav.clearance[size_t(z+DIR_DZ[d])*size_t(nav.w)+size_t(x+DIR_DX[d])]==0){
                        nav.clearance[col]=1;break;
                    }
            }
        }
        refresh_movers();mark_traps();
        if(log)log<<seconds()<<" nav: "<<nav.count<<" triangles, "<<nav.w<<'x'<<nav.h<<" columns, "<<floors<<" floor samples, "<<nav.walls.size()<<" walls"<<(nav.ready?"":" (not used)")<<'\n'<<std::flush;
    }
    // Segment a->b against one wall triangle (Moller-Trumbore), from its front side only, like
    // the game's own trace: whoever is inside a block walks out of it.
    static bool seg_hits(const WallTri &t,const float a[3],const float b[3]) {
        const float d[3]={b[0]-a[0],b[1]-a[1],b[2]-a[2]};
        const float pv[3]={d[1]*t.e2[2]-d[2]*t.e2[1],d[2]*t.e2[0]-d[0]*t.e2[2],d[0]*t.e2[1]-d[1]*t.e2[0]};
        const float det=t.e1[0]*pv[0]+t.e1[1]*pv[1]+t.e1[2]*pv[2];
        if(det<1e-9f)return false;
        const float inv=1.0f/det,tv[3]={a[0]-t.o[0],a[1]-t.o[1],a[2]-t.o[2]};
        const float u=(tv[0]*pv[0]+tv[1]*pv[1]+tv[2]*pv[2])*inv;if(u<0||u>1)return false;
        const float q[3]={tv[1]*t.e1[2]-tv[2]*t.e1[1],tv[2]*t.e1[0]-tv[0]*t.e1[2],tv[0]*t.e1[1]-tv[1]*t.e1[0]};
        const float v=(d[0]*q[0]+d[1]*q[1]+d[2]*q[2])*inv;if(v<0||u+v>1)return false;
        const float s=(t.e2[0]*q[0]+t.e2[1]*q[1]+t.e2[2]*q[2])*inv;
        return s>=0&&s<=1;
    }
    // Is a wall in the way from a to b (both at the feet)? Two questions, as in the game. A body
    // that walks there is stopped by what reaches into 2 to 5 over its feet (a ball of 1.5 round
    // the chest is swept along): it climbs lower things and passes under higher ones. A shot or
    // a look goes from chest to chest, over low walls and through barriers nobody sees.
    bool wall_between(float ax,float ay,float az,float bx,float by,float bz,bool walking=false,float shoulder=-1.f) const {
        static constexpr float body[4]={2.05f,3.f,4.f,4.95f},shot[2]={2.f,3.f};
        const float* const heights=walking?body:shot;
        const int rays=walking?4:2;
        const uint8_t kind=walking?WallTri::bodies:WallTri::shots;
        if(shoulder<0.f)shoulder=walking?0.3f:0.6f;
        const float dx=bx-ax,dz=bz-az,len=std::hypot(dx,dz);
        // Steeper than any ramp: a climb or a drop, which comes at the end of the step.
        if(walking&&std::fabs(by-ay)>1.3f*std::max(1.f,len))by=ay;
        const float px=len>0?-dz/len*shoulder*cell:0,pz=len>0?dx/len*shoulder*cell:0;   // side offsets: the hero is not a point
        const int c0x=int(std::floor((std::min(ax,bx)-cell)/cell))-nav.x0,c1x=int(std::floor((std::max(ax,bx)+cell)/cell))-nav.x0;
        const int c0z=int(std::floor((std::min(az,bz)-cell)/cell))-nav.z0,c1z=int(std::floor((std::max(az,bz)+cell)/cell))-nav.z0;
        // Box of the test segments; most triangles of the bins fail this test at once.
        const float lo[3]={std::min(ax,bx)-std::fabs(px),std::min(ay,by)+heights[0],std::min(az,bz)-std::fabs(pz)};
        const float hi[3]={std::max(ax,bx)+std::fabs(px),std::max(ay,by)+heights[rays-1],std::max(az,bz)+std::fabs(pz)};
        // A shot is as wide as its shoulders only on the way: at its end the target is met first.
        const float full=walking?1.f:1.f-std::min(1.f/std::max(len,0.01f),0.5f);
        auto test=[&](const WallTri &t) {
            for(int i=0;i<3;++i)if(t.hi[i]<lo[i]||t.lo[i]>hi[i])return false;
            if(!(t.stops&kind)||!t.before(ax,ay+0.5f*(heights[0]+heights[rays-1]),az))return false;
            for(int r=0;r<rays;++r)for(const float side:{-1.0f,0.0f,1.0f}) {
                const float hgt=heights[r],end=side==0.f?1.f:full,a[3]={ax+px*side,ay+hgt,az+pz*side},
                    b[3]={ax+dx*end+px*side,ay+(by-ay)*end+hgt,az+dz*end+pz*side};
                if(seg_hits(t,a,b))return true;
            }
            return false;
        };
        // The walls of doors and platforms lie in bins too. Every step beside one
        // used to test all of them (438 in sky-k2): a search or the squad's floor
        // map there ran out of its share after a node or two and took seconds.
        const bool all=c0x<0||c0z<0||c1x>=nav.w||c1z>=nav.h||nav.mover_bins.size()!=nav.bins.size();
        for(int bzi=std::max(0,c0z/4);bzi<=std::min(nav.bh-1,c1z/4);++bzi)for(int bxi=std::max(0,c0x/4);bxi<=std::min(nav.bw-1,c1x/4);++bxi){
            const size_t bin=size_t(bzi)*size_t(nav.bw)+size_t(bxi);
            wall_tests+=nav.bins[bin].size()+4;
            for(const int i:nav.bins[bin])if(test(nav.walls[size_t(i)]))return true;   // a repeat in two bins costs only the box test
            if(all)continue;
            wall_tests+=nav.mover_bins[bin].size();
            for(const int i:nav.mover_bins[bin])if(test(nav.mover_walls[size_t(i)]))return true;
        }
        if(!all)return false;
        wall_tests+=nav.mover_walls.size();
        for(const WallTri &t:nav.mover_walls)if(test(t))return true;
        return false;
    }
    // Floor height reached stepping from cell `from` into column (cx, cz); NaN when there is none or a wall is in the way.
    // The game's own rule (player_action.c): the highest floor up to 2.5 over the feet carries the
    // body at once, whatever leads there; a floor more than 3 below is refused.
    static constexpr float climb=2.45f,drop=3.f;
    float nav_step(Cell from,int cx,int cz) {
        const uint64_t key=uint64_t(from)*0x9E3779B97F4A7C15ull^(uint64_t(uint32_t(cx))<<32|uint32_t(cz));
        // Only steps beside a mover change when it moves. (A step longer than
        // one cell could pass one unnoticed.)
        auto beside=[&](int x,int z){
            x-=nav.x0;z-=nav.z0;
            return x<0||z<0||x>=nav.w||z>=nav.h||nav.moving[size_t(z/4)*size_t(nav.bw)+size_t(x/4)]!=0;
        };
        auto& steps=!nav.moving.empty()&&(beside(cx,cz)||beside(cell_x(from),cell_z(from))||
            std::abs(cx-cell_x(from))>1||std::abs(cz-cell_z(from))>1)?nav.mover_steps:nav.steps;
        if(const float* known=steps.find(key))return *known;
        wall_tests+=8;
        const float nan=std::numeric_limits<float>::quiet_NaN();
        float best=nan;
        const int col=column(cx,cz);
        if(col>=0) {
            const float ya=height_of(cell_l(from));
            for(const float y:nav.floors[size_t(col)])if(y<=ya+climb)best=y;     // ascending heights
            if(best<ya-drop||(std::isfinite(best)&&
               wall_between((cell_x(from)+0.5f)*cell,ya,(cell_z(from)+0.5f)*cell,(cx+0.5f)*cell,best,(cz+0.5f)*cell,true)))best=nan;
        }
        steps.put(key,best);
        return best;
    }
    // A step down that cannot be climbed again: too high, or against a wall from below.
    bool one_way(Cell from,Cell to){
        const float above=height_of(cell_l(from));
        if(above-height_of(cell_l(to))<=1.3f)return false;
        const float y=nav_step(to,cell_x(from),cell_z(from));
        return !std::isfinite(y)||y<above-1.3f;
    }
    bool boss_level() const {
        const auto kind=r32(0x8021D16Cu);
        return kind>=0x1e&&kind<=0x28;
    }
    // The floor of column (cx, cz) a hero at height y stands on (or the nearest one below it).
    int snap_layer(int cx,int cz,float y) const {
        const int col=column(cx,cz);
        if(col>=0){float best=1e9f;for(const float f:nav.floors[size_t(col)])if(f<=y+0.6f&&y-f<1.5f&&std::fabs(f-y)<std::fabs(best-y))best=f;if(best<1e8f)return layer_of(best);}
        return layer_of(y);
    }
    // A* over the cell grid; unknown cells are assumed free (without the collision map).
    bool use_nav=true;
    std::unordered_map<uint64_t,uint32_t> nav_fail;   // goal column -> frame until which the map is not asked again
    static uint64_t column_key(int x,int z){return (uint64_t(uint32_t(x))<<32)|uint32_t(z);}
    bool plan(Player &p,Cell goal) {
        p.deferred=false;   // only a search cut short now counts, not one left over from another goal
        if(p.kept_policy<0)p.kept_columns.clear();
        if(use_nav&&nav.ready) {
            // A goal the map cannot reach (behind a door, on a moving platform) is tried again after 10 s; meanwhile
            // the free planner walks toward it, so a failed search does not repeat every replan.
            // A failed approach from another storey does not rule out this one.
            const uint64_t key=edge_key(cell_of(p.x,p.z,p.y),goal)^uint64_t(careful(p)?1:homeward(p)?2:0);
            auto it=nav_fail.find(key);
            if(it==nav_fail.end()||frames>=it->second) {
                if(plan_nav(p,goal))return true;
                if(p.deferred)return false;
                if(nav_fail.size()>4096)nav_fail.clear();
                nav_fail[key]=frames+(is_comp(unsigned(&p-pl.data()))?30:300);
            }
        }
        // A failed pursuit isn't permission to ignore the collision mesh.
        // Keep the exploration fallback for following a real player's trail
        // across incompletely mapped ground, but never for a missing landing.
        const bool crossing=p.target==-3&&p.motion.crossing;
        if(is_comp(unsigned(&p-pl.data()))&&(p.deck||p.waiting_for||
           (use_nav&&nav.ready&&(p.target==-4||careful(p)||p.pickup>=0||crossing))))return false;
        return plan_free(p,goal);
    }
    // Both A* planners run serially. Reuse a flat table across searches so
    // detours don't allocate and free a hash node for every visited cell.
    // A generation change discards the previous search, including its parents.
    struct SearchVisits {
        struct Entry { Cell cell,parent;float cost;uint32_t generation; };
        std::vector<Entry> slots;
        size_t used=0;
        uint32_t generation=0;

        Entry& slot(Cell c) {
            // Fold in all coordinates: nearby cells often share all 20 layer bits.
            const uint64_t hash=uint64_t(c)*0x9E3779B97F4A7C15ull;
            const size_t mask=slots.size()-1;
            size_t i=size_t(hash>>42)&mask;   // include x, packed into the high 22 bits
            while(slots[i].generation==generation&&slots[i].cell!=c)i=(i+1)&mask;
            return slots[i];
        }
        void begin(Cell start) {
            if(++generation==0){
                slots.clear();
                generation=1;
            }
            if(slots.empty())slots.resize(128);
            used=1;
            slot(start)={start,start,0,generation};
        }
        const Entry* find(Cell c) {
            const auto& e=slot(c);
            return e.generation==generation?&e:nullptr;
        }
        bool improve(Cell c,float cost,Cell parent) {
            auto& e=slot(c);
            if(e.generation!=generation)++used;
            else if(cost>=e.cost-0.0001f)return false;
            e={c,parent,cost,generation};
            if(used*2>=slots.size()){
                std::vector<Entry> old(slots.size()*2);
                slots.swap(old);
                for(const auto& v:old)if(v.generation==generation)slot(v.cell)=v;
            }
            return true;
        }
    } search_visits;
    bool squad_route(const Player& p) const {
        return !p.deck&&!p.waiting_for&&__builtin_popcount(companion_mask)>1&&
               (p.target==-3||p.target==-4||p.target==-7||p.target==-9);
    }
    // Smooth the staircase of an eight-way route, but keep real bends
    // around wall edges and teammates. Compare grid centres so a moving
    // endpoint or an off-centre footstep doesn't create a false bend.
    bool cuts_bend(const Player& p,size_t end) const {
        if(p.deck||p.waiting_for||end<=p.path_at+2)return false;
        if(!squad_route(p)&&(p.target!=-3&&p.target!=-4&&p.target!=-7&&p.target!=-9))return false;
        const Cell from=p.path[p.path_at],to=p.path[end-1];
        const float dx=float(cell_x(to)-cell_x(from)),dz=float(cell_z(to)-cell_z(from));
        const float limit=1.15f*std::hypot(dx,dz);
        for(size_t i=p.path_at;i+1<end;++i){
            const Cell c=p.path[i];
            if(std::fabs((cell_x(c)-cell_x(from))*dz-(cell_z(c)-cell_z(from))*dx)>limit)return true;
        }
        return false;
    }
    struct RouteNode {float f;Cell c;bool operator<(const RouteNode &o)const{return f>o.f;}};
    // A companion's route search that ran out of its tick's share, carried on
    // in the next tick with the same inputs: the same result as one search.
    // Started afresh when the hero's cell, the goal, its manners (outing, way
    // home, pickup), the ways (doors, blocked steps, items) or, if it came
    // near one, a moving platform change.
    struct RouteResume {
        bool live=false,mover=false,spread=false,catch_up=false;
        Cell start=0,goal=0,partial=0,frontier=0;int target=0;uint32_t focus=0;uint64_t ways=0;unsigned flags=0,mover_gen=0;
        SearchVisits visits;std::vector<RouteNode> open;
        int expanded=0,budget=0;float remaining=0,frontier_cost=0;
        std::array<Cell,30> lanes{};size_t count=0;
        std::array<Trail::Point,4> human_at{};std::array<float,4> human_room{};size_t nhumans=0;
    };
    std::array<RouteResume,4> resumes;
    unsigned mover_gen=0;
    bool beside_mover(Cell c) const {
        if(nav.moving.empty())return false;
        const int x=cell_x(c)-nav.x0,z=cell_z(c)-nav.z0;
        return x<0||z<0||x>=nav.w||z>=nav.h||nav.moving[size_t(z/4)*size_t(nav.bw)+size_t(x/4)]!=0;
    }
    bool plan_nav(Player &p,Cell goal) {
        std::vector<Cell> old_path;old_path.swap(p.path);
        const size_t old_at=p.path_at;
        p.path_at=0;p.unreachable=p.deferred=false;
        const Cell here=cell_of(p.x,p.z,p.y);
        Cell start=here;
        const unsigned seat=unsigned(&p-pl.data());
        const bool companion=is_comp(seat);
        // A companion's search can run over several ticks (RouteResume): its
        // own open set and visits, and the inputs as they were at the start.
        // Resumed next tick from where it stopped while the hero and the goal
        // are still within two cells of where it began, so a share at a time
        // costs nothing but a tick or two. A search still unfinished after
        // 60 ticks runs to the end (an outing is given up instead, play()).
        auto& r=resumes[seat];
        // After 60 ticks it no longer waits for the squad's share, but still takes
        // at most a slice a tick, so no tick pays for a whole maze (i3). On a
        // deck too (400000 wall tests, 1.9 ms on i3), but it never waits for the share.
        const bool sliced=brain_on&&companion;
        const bool patient=sliced&&!p.deck&&(p.roving||p.deferrals<60);
        constexpr int slice_nodes=320;
        const unsigned flags=unsigned(careful(p))|unsigned(homeward(p))<<1|unsigned(p.pickup+1)<<2;
        // Behind a leader on the run the goal leaves those two cells before a
        // long search can end, and it would begin again for ever. After a few
        // slices it may finish for where he was; the next one starts from there.
        const bool late=p.deferrals>=8&&r.target==p.target&&r.focus==p.focus,overdue=late&&p.deferrals>=30;
        const int goal_slack=overdue?48:12;   // any way towards him beats standing there
        auto near=[&](Cell a,Cell b,int late_cells){return std::max(std::abs(cell_x(a)-cell_x(b)),std::abs(cell_z(a)-cell_z(b)))<=(late?late_cells:2)&&std::abs(cell_l(a)-cell_l(b))<=5;};
        // Doors, blocked steps and items that keep changing (sky-k2) did the same:
        // for a hundred seconds no search ended. After a second it goes on with
        // what it knew; a step found shut on the way is marked and replanned.
        // Platforms that never rest (ice-i1) would restart it every tick for
        // ever: after a few slices it carries on, and the walk checks the steps.
        const bool resume=sliced&&r.live&&near(r.start,start,6)&&near(r.goal,goal,goal_slack)&&r.flags==flags&&(r.ways==ways()||overdue)&&
            (!r.mover||r.mover_gen==mover_gen||p.deferrals>=8);
        if(sliced&&r.live&&!resume&&party_trace&&log)   // why: 1 hero moved, 2 goal moved, 4 manners, 8 ways, 16 platform
            log<<"ROUTE_RESTART "<<frames<<' '<<seat+1<<' '<<r.expanded<<' '<<p.deferrals<<' '
               <<(unsigned(!near(r.start,start,6))|unsigned(!near(r.goal,goal,goal_slack))<<1|unsigned(r.flags!=flags)<<2|
                  unsigned(r.ways!=ways()&&!overdue)<<3|unsigned(r.mover&&r.mover_gen!=mover_gen&&p.deferrals<8)<<4)<<'\n';
        const unsigned waited=p.deferrals;
        r.live=false;
        if(resume){start=r.start;goal=r.goal;}
        const bool pilot=!companion&&this->goal=="finish";
        // The arena approach is a group trigger, not an exploration goal.
        // Keep heading for it instead of diverting to an unvisited branch.
        const bool explore=pilot&&!boss_level();
        auto arrived=[&](Cell c){return same_column(c,goal)&&(!(companion||pilot)||same_storey(c,goal));};
        if(arrived(start)){p.path.push_back(start);return true;}
        using Node=RouteNode;
        std::vector<Node> local_open;
        auto& open=companion?r.open:local_open;
        auto& g=companion?r.visits:search_visits;
        auto h=[&](Cell c){const float dx=float(std::abs(cell_x(c)-cell_x(goal))),dz=float(std::abs(cell_z(c)-cell_z(goal)));return std::max(dx,dz)+0.41f*std::min(dx,dz);};
        if(!resume){
            open.clear();r.mover=false;r.mover_gen=mover_gen;
            g.begin(start);open.push_back({h(start),start});
        }
        int expanded=0;Cell reached=0;bool found=false;
        // A companion routes around the items it leaves for the humans (the column of each and its four neighbours).
        auto& reserved=p.kept_columns;
        // Only exempt the accepted pickup. Other food and potions may still
        // belong to a human or another companion, even when we need the same kind.
        const int policy=p.pickup+1;
        if(companion&&p.kept_policy!=policy){
            reserved.clear();p.kept_policy=policy;
            // A transporter pad too: crossing one by chance strands the hero far away.
            for(const auto &i:items)if(kept_for_humans(i,p)||(brain_on&&i.cls==11)) {
                const int cx=int(std::floor(i.x/cell)),cz=int(std::floor(i.z/cell));
                for(const auto &o:{std::pair{0,0},std::pair{1,0},std::pair{-1,0},std::pair{0,1},std::pair{0,-1}})
                    reserved.insert(column_key(cx+o.first,cz+o.second));
            }
        }
        // A distant dock may be beyond the bounded search. Make progress
        // along supported ground even before a full boarding route exists.
        const bool escort=p.returning&&p.target==-3&&!p.waiting_for;
        bool catch_up=companion&&!p.deck&&(escort||(p.target==-6&&p.waiting_for))&&
            (h(start)>9.f||std::abs(cell_l(start)-cell_l(goal))>12);
        if(resume)catch_up=r.catch_up;
        auto remaining_distance=[&](Cell c){
            const float height_cost=explore?1.5f:catch_up?0.75f:pilot?0.45f:0.f;
            return h(c)+height_cost*std::fabs(height_of(cell_l(c))-height_of(cell_l(goal)));
        };
        float remaining=remaining_distance(start)-3.f;
        Cell partial=start,frontier=start;
        float frontier_cost=1e9f;
        // The diagnostic leader can afford a longer search when selecting
        // a destination. Replanning a distant goal every step is expensive.
        int budget=companion?(frames<p.motion.detour_until?2048:1280):
            explore?(p.target_frames<2?48000:8500):pilot?4500:12000;
        // Decisions run in seat order. Give the first walker priority, so
        // two replans cannot both yield to each other and swap lanes again.
        // Only reserve the immediate approach, not an entire maze or bridge.
        // Local steering already picks distinct short-range formation goals.
        bool spread=companion&&squad_route(p)&&h(start)>7.f;
        constexpr size_t ahead=10;
        std::array<Cell,3*ahead> lanes;
        size_t count=0;
        if(spread&&!resume)for(unsigned i=0;i<seat;++i){
            const auto& q=pl[i];
            if(!is_comp(i)||q.state!=PS_PLAY||!squad_route(q))continue;
            for(size_t j=q.path_at;j<std::min(q.path.size(),q.path_at+ahead);++j)
                lanes[count++]=q.path[j];
        }
        std::array<Trail::Point,4> human_at{};std::array<float,4> human_room{};size_t nhumans=0;
        if(p.roving&&!resume)for(unsigned i=0;i<4;++i)if(is_human(i)&&player_state(i)==PS_PLAY){
            human_room[nhumans]=contact_distance(seat,i)+1.4f;human_at[nhumans++]=rider_pos[i];   // never brush past them
        }
        if(resume){
            expanded=r.expanded;remaining=r.remaining;partial=r.partial;frontier=r.frontier;frontier_cost=r.frontier_cost;
            budget=r.budget;spread=r.spread;lanes=r.lanes;count=r.count;human_at=r.human_at;human_room=r.human_room;nhumans=r.nhumans;
        }
        // A long wait for a share of the search ends in a full one on the way
        // home (patient). An outing is given up instead (play()).
        int this_tick=0;const uint64_t tests_at=wall_tests;
        auto units=[&]{return wall_tests-tests_at+node_cost*uint64_t(this_tick);};
        while(!open.empty()&&expanded<budget) {
            if(sliced&&((patient&&search_spent())||this_tick>=slice_nodes||units()>=slice_call||
                        (this_tick>=4&&slice_spent+units()>=slice_tick))){
                slice_spent+=units();
                p.path.swap(old_path);p.path_at=old_at;
                p.deferred=true;++p.deferrals;
                r.live=true;r.start=start;r.goal=goal;r.target=p.target;r.focus=p.focus;r.flags=flags;r.ways=ways();
                r.expanded=expanded;r.remaining=remaining;r.partial=partial;r.frontier=frontier;r.frontier_cost=frontier_cost;
                r.budget=budget;r.spread=spread;r.catch_up=catch_up;r.lanes=lanes;r.count=count;
                r.human_at=human_at;r.human_room=human_room;r.nhumans=nhumans;
                return false;
            }
            std::pop_heap(open.begin(),open.end());
            const Node n=open.back();open.pop_back();
            if(arrived(n.c)){reached=n.c;found=true;break;}
            wall_tests+=12;++this_tick;
            const float gc=g.find(n.c)->cost;
            if(catch_up||pilot||(companion&&!p.deck)){
                const auto history=explore?strikes.find(sector(n.c)):strikes.end();
                const float penalty=history!=strikes.end()?std::min(40.f,history->second*0.25f):0.f;
                const float score=remaining_distance(n.c)+penalty+(explore&&visited.count(n.c)?8.f:0.f);
                if(score<remaining){partial=n.c;remaining=score;}
                if(explore&&history==strikes.end()){
                    const float merit=score+0.5f*std::fabs(gc-28.f);
                    if(gc>10.f&&merit<frontier_cost){frontier=n.c;frontier_cost=merit;}
                }
            }
            if(n.f>gc+(pilot?1.35f:1.f)*h(n.c)+0.001f)continue;
            ++expanded;
            if(companion&&!r.mover&&beside_mover(n.c))r.mover=true;
            // Charge once on leaving a cell. Reuse the cardinal probes
            // for diagonal checks. A narrow doorway always stays usable.
            float cardinal[4],edge_cost=0.f,lane_cost=0.f;
            for(int d=0;d<8;d+=2){
                cardinal[d/2]=nav_step(n.c,cell_x(n.c)+DIR_DX[d],cell_z(n.c)+DIR_DZ[d]);
                if(spread&&!std::isfinite(cardinal[d/2]))edge_cost=0.65f;
            }
            for(size_t j=0;j<count;++j){
                const Cell q=lanes[j];
                if(std::abs(cell_l(q)-cell_l(n.c))>5)continue;
                const int dist=std::max(std::abs(cell_x(q)-cell_x(n.c)),std::abs(cell_z(q)-cell_z(n.c)));
                if(dist<3)lane_cost=std::max(lane_cost,0.2f*(3-dist));
            }
            for(int d=0;d<8;++d) {
                const int cx=cell_x(n.c)+DIR_DX[d],cz=cell_z(n.c)+DIR_DZ[d];
                const float y=(d&1)?nav_step(n.c,cx,cz):cardinal[d/2];
                if(std::isnan(y))continue;
                const Cell c=cell_key(cx,cz,layer_of(y));
                if(blocked_cells.count(c)||blocked_edges.count(edge_key(n.c,c)))continue;
                // No drop on an outing: there may be no way back up.
                if((careful(p)&&one_way(n.c,c))||((careful(p)||homeward(p))&&closed_to_rovers(p,cx,cz,y)))continue;
                if(d&1){
                    auto open_side=[&](int side_dir){
                        const float floor=cardinal[side_dir/2];
                        if(!std::isfinite(floor))return false;
                        if(!companion&&!pilot)return true;
                        const Cell side=cell_key(cell_x(n.c)+DIR_DX[side_dir],cell_z(n.c)+DIR_DZ[side_dir],layer_of(floor));
                        return !blocked_cells.count(side)&&!blocked_edges.count(edge_key(n.c,side));
                    };
                    if(!open_side(d-1)||!open_side((d+1)&7))continue;
                }
                float clear_cost=0.f;
                if(companion&&!nav.clearance.empty()){
                    const int ncol=column(cx,cz);
                    const uint8_t clr=ncol>=0?nav.clearance[size_t(ncol)]:0;
                    clear_cost=clr==0?0.6f:clr==1?0.2f:0.f;
                }
                float ng=gc+((d&1)?1.41f:1.0f)+0.3f*std::fabs(y-height_of(cell_l(n.c)))+std::max(edge_cost,clear_cost)+lane_cost;
                // A trap costs a wait or 20 health: worth a few steps round it.
                if(companion&&!nav.trapped.empty())if(const int col=column(cx,cz);col>=0&&size_t(col)<nav.trapped.size()&&nav.trapped[size_t(col)])ng+=1.2f;
                if(!reserved.empty()&&reserved.count(column_key(cx,cz)))ng+=tactics.item_cost;
                for(size_t j=0;j<nhumans;++j){
                    const auto& q=human_at[j];
                    if(std::fabs(q.y-y)<1.5f){
                        const float hdx=(cx+0.5f)*cell-q.x,hdz=(cz+0.5f)*cell-q.z,hr=human_room[j];
                        if(hdx*hdx+hdz*hdz<hr*hr)ng+=8.f;
                    }
                }
                if(explore&&visited.count(c))ng+=0.45f;
                if(!g.improve(c,ng,n.c))continue;
                open.push_back({ng+(pilot?1.35f:1.f)*h(c),c});std::push_heap(open.begin(),open.end());
            }
        }
        if(sliced)slice_spent+=units();
        if(sliced&&waited&&party_trace&&log)log<<"ROUTE_DONE "<<frames<<' '<<seat+1<<' '<<expanded<<' '<<waited<<' '<<resume<<' '<<found<<'\n';
        // Prefer real walkable progress over a straight line through a wall
        // when the full destination exceeds the bounded search.
        if(!found){
            p.unreachable=open.empty();p.deferrals=0;
            // A partial route on this bank only leads to the rim. Wait for
            // a bridge instead of edging closer to an unreachable leader.
            if(p.unreachable&&p.target==-3&&p.motion.crossing)return false;
            // An unopened gate or missing bridge can separate the exit
            // from all reachable ground. Explore toward a reachable switch,
            // key or new area instead of repeatedly walking into the gate.
            if(explore&&(partial==start||open.empty())&&remaining_distance(start)>5.f){
                float score=1e9f;
                for(const auto& item:items){
                    if(items_visited.count(item.index)||(item.cls!=5&&item.cls!=11&&
                       !(item.cls==1&&item.sub==2)))continue;
                    const auto av=p.avoid.find(item.index);
                    if(av!=p.avoid.end()&&int(frames)<av->second)continue;
                    // Keys and switch nodes float a little above the floor.
                    // Match the reachable floor rather than the item origin.
                    const int x=int(std::floor(item.x/cell)),z=int(std::floor(item.z/cell));
                    const Cell c=cell_key(x,z,snap_layer(x,z,item.y));
                    const auto* visit=g.find(c);
                    if(!visit||visit->cost<3.f||visited.count(c))continue;
                    const float cost=visit->cost+0.5f*remaining_distance(c);
                    if(cost<score){partial=c;score=cost;}
                }
                if(partial==start)partial=frontier;
            }
            if(partial==start)return false;
            reached=partial;
        }
        for(Cell c=reached;c!=start;c=g.find(c)->parent)p.path.push_back(c);
        std::reverse(p.path.begin(),p.path.end());
        // Begun a step or two back: start from where the hero is now.
        if(std::max(std::abs(cell_x(here)-cell_x(start)),std::abs(cell_z(here)-cell_z(start)))>2){
            // Farther on: join the route where it passes the hero, never walk back to its start.
            size_t join=p.path.size();
            for(size_t i=0;i<std::min<size_t>(p.path.size(),24);++i){
                const int dx=cell_x(p.path[i])-cell_x(here),dz=cell_z(p.path[i])-cell_z(here);
                if(std::max(std::abs(dx),std::abs(dz))>1||std::abs(cell_l(p.path[i])-cell_l(here))>5)continue;
                if(p.path[i]==here)join=i+1;
                else if(std::isfinite(nav_step(here,cell_x(p.path[i]),cell_z(p.path[i]))))join=i;
            }
            if(join==p.path.size()&&(p.path.empty()||p.path.back()!=here)){   // it doesn't: search again from here
                p.path.swap(old_path);p.path_at=old_at;p.unreachable=false;
                p.deferred=true;p.deferrals=waited+1;
                return false;
            }
            p.path.erase(p.path.begin(),p.path.begin()+std::ptrdiff_t(join));
            if(p.path.empty())p.path.push_back(here);
        }else if(here!=start){
            for(size_t i=0;i<std::min<size_t>(p.path.size(),4);++i)
                if(p.path[i]==here){p.path.erase(p.path.begin(),p.path.begin()+std::ptrdiff_t(i)+1);break;}
            if(p.path.empty())p.path.push_back(here);
        }
        if(sliced)p.deferrals=0;
        if(explore&&found&&p.guide.empty()&&p.path.size()>48&&p.path.back()==goal){
            const auto* portal=find_item(p.target);
            if(portal&&is_exit(*portal)){
                p.guide=p.path;p.guide_at=0;p.guide_progress=frames;
            }
        }
        return true;
    }
    bool plan_free(Player &p,Cell goal) {
        p.path.clear();p.path_at=0;
        const Cell start=cell_of(p.x,p.z,p.y);const int layer=cell_l(start);
        goal=cell_key(cell_x(goal),cell_z(goal),layer);   // planned on the player's own layer
        if(start==goal){p.path.push_back(goal);return true;}
        struct Node {float f;Cell c;bool operator<(const Node &o)const{return f>o.f;}};
        std::priority_queue<Node> open;
        auto& g=search_visits;
        auto h=[&](Cell c){const float dx=float(std::abs(cell_x(c)-cell_x(goal))),dz=float(std::abs(cell_z(c)-cell_z(goal)));return std::max(dx,dz)+0.41f*std::min(dx,dz);};
        g.begin(start);open.push({h(start),start});
        int expanded=0;
        const int cap=is_comp(unsigned(&p-pl.data()))?512:60000;
        while(!open.empty()&&expanded<cap) {
            const Node n=open.top();open.pop();
            if(n.c==goal)break;
            const float gc=g.find(n.c)->cost;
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
                if(!g.improve(c,ng,n.c))continue;
                open.push({ng+h(c),c});
            }
        }
        if(!g.find(goal))return false;
        for(Cell c=goal;c!=start;c=g.find(c)->parent)p.path.push_back(c);
        std::reverse(p.path.begin(),p.path.end());
        return true;
    }
    bool item_column(int cx,int cz,float y,bool leaves=false) const {
        const auto it=closed_ground.find(column_key(cx,cz));
        return it!=closed_ground.end()&&(!leaves||it->second.leaves)&&y>it->second.lo-3.f&&y<it->second.hi+3.f;
    }
    bool closed_column(int cx,int cz,float y) const {
        if(item_column(cx,cz,y))return true;
        const auto door=shut_ground.find(column_key(cx,cz));
        if(door!=shut_ground.end()&&y>door->second.lo-3.f&&y<door->second.hi+3.f)return true;
        return deck_at((cx+0.5f)*cell,y,(cz+0.5f)*cell)!=0;
    }
    // Walks that stay off such ground and never take a drop that cannot be
    // climbed again: outings, and the ones a human ordered with RT.
    static bool careful(const Player& p) {return p.roving||p.target==-7;}
    // The walk back may drop off a ledge, but still not onto an exit or a pad.
    bool homeward(const Player& p) const {return p.target==-3&&minds[unsigned(&p-pl.data())].homing;}
    // A hero shoved onto such ground may still walk off it.
    bool closed_to_rovers(const Player& p,int cx,int cz,float y) const {
        if(!p.roving){
            const bool leaves=homeward(p);               // loot only costs extra on the way home
            return item_column(cx,cz,y,leaves)&&!item_column(int(std::floor(p.x/cell)),int(std::floor(p.z/cell)),p.y,leaves);
        }
        return closed_column(cx,cz,y)&&!closed_column(int(std::floor(p.x/cell)),int(std::floor(p.z/cell)),p.y);
    }
    // A hero on a block above the leader's floor may step down to it (a hunt
    // would otherwise never start from there).
    bool down_to_leader(const Player& p,float y) const {
        if(!brain_on||!p.roving||p.anchor<0||p.anchor>3)return false;
        const float floor=rider_pos[p.anchor].y;
        return p.y-floor<2.f&&std::fabs(y-floor)<0.5f;
    }
    // Joystick direction that moves the player along world direction (dx,dz).
    int steer_player=-1;   // player being steered (split-screen camera choice)
    // Setting off on an outing, go round the player instead of shouldering past.
    bool brushes_human(const Player& p,float dx,float dz,bool combat=false) const {
        const float d2=dx*dx+dz*dz;
        if(d2<1e-4f)return false;
        const unsigned self=unsigned(&p-pl.data());
        for(unsigned j=0;j<4;++j){
            if(!is_human(j)||player_state(j)!=PS_PLAY||std::fabs(rider_pos[j].y-p.y)>1.5f)continue;
            const float x=rider_pos[j].x-p.x,z=rider_pos[j].z-p.z;
            const float along=x*dx+z*dz;
            if(along<=0.f)continue;                     // moving apart
            const float t=std::min(1.f,along/d2);
            const float margin=(!combat&&brain_on)?1.1f:0.3f;
            if(std::hypot(x-t*dx,z-t*dz)<contact_distance(self,j)+margin)return true;
        }
        return false;
    }
    // A clear shot to the leader does not put us on their bank. Only test the
    // terrain here: loot, traffic and a temporarily blocked step should not
    // break formation. nav_step caches the floor links used by the planner.
    bool same_bank(const Player& p,float x,float y,float z){
        const float dx=x-p.x,dz=z-p.z;
        const int n=int(std::ceil(std::max(std::fabs(dx),std::fabs(dz))*2.f/cell));
        Cell from=cell_of(p.x,p.z,p.y);
        for(int i=1;i<=n;++i){
            const float t=float(i)/n;
            const int cx=int(std::floor((p.x+dx*t)/cell)),cz=int(std::floor((p.z+dz*t)/cell));
            if(cx==cell_x(from)&&cz==cell_z(from))continue;
            const float floor=nav_step(from,cx,cz);
            if(!std::isfinite(floor))return false;
            from=cell_key(cx,cz,layer_of(floor));
        }
        return std::fabs(height_of(cell_l(from))-y)<1.5f;
    }
    // Sweep a short steering segment through the same floor and wall map as A*.
    // Quarter-cell probes bound the cost; test both side cells on diagonal steps.
    bool corridor(const Player& p,Cell from,float x,float z,Cell goal,bool check_height,bool ordered=false) {
        const float dx=x-p.x,dz=z-p.z;
        const float span=std::max(std::fabs(dx),std::fabs(dz))*4.f/cell;
        if(!(span<=32))return false;
        const int steps=int(std::ceil(span));
        const bool mapped=use_nav&&nav.ready;
        if(p.roving&&brushes_human(p,dx,dz,ordered||p.target==-4))return false;
        for(int i=1;i<=steps;++i){
            const float t=float(i)/steps;
            const int cx=int(std::floor((p.x+dx*t)/cell)),cz=int(std::floor((p.z+dz*t)/cell));
            const int ox=cell_x(from),oz=cell_z(from);
            if(cx==ox&&cz==oz)continue;
            // A shortcut must not undo the planner's detour around human loot.
            if(check_height&&p.kept_columns.count(column_key(cx,cz)))return false;
            auto pass=[&](int a,int b,Cell& result){
                int layer=cell_l(from);
                if(mapped){
                    const float y=nav_step(from,a,b);
                    if(!std::isfinite(y)||((ordered||careful(p))&&one_way(from,cell_key(a,b,layer_of(y)))&&!down_to_leader(p,y)))return false;
                    layer=layer_of(y);
                }
                result=cell_key(a,b,layer);
                return !blocked_cells.count(result)&&!blocked_edges.count(edge_key(from,result));
            };
            if((careful(p)||homeward(p))&&closed_to_rovers(p,cx,cz,height_of(cell_l(from))))return false;
            Cell next,side;
            if(cx!=ox&&cz!=oz&&(!pass(cx,oz,side)||!pass(ox,cz,side)))return false;
            if(!pass(cx,cz,next))return false;
            from=next;
        }
        if(!mapped)return true;
        if(check_height&&std::abs(cell_l(from)-cell_l(goal))>5)return false;
        return !wall_between(p.x,p.y,p.z,x,height_of(cell_l(from)),z,true);
    }

    static Heading heading(int dir,float sn,float cs) {
        const float scale=(dir&1)?0.70710678f:1.f;
        return {(DIR_DZ[dir]*sn-DIR_DX[dir]*cs)*scale,(DIR_DZ[dir]*cs+DIR_DX[dir]*sn)*scale};
    }
    Heading heading(int dir) const {
        const float yaw=steering_yaw();
        return heading(dir,std::sin(yaw),std::cos(yaw));
    }
    static float dot(Heading a,Heading b){return a.x*b.x+a.z*b.z;}
    float body_spacing(unsigned i,unsigned j) const {
        const float sum=rf(G_PLAYERS+PLAYER_STRIDE*i+P_PROBE_R)+rf(G_PLAYERS+PLAYER_STRIDE*j+P_PROBE_R);
        return std::clamp(sum,0.f,3.4f);
    }
    float contact_distance(unsigned i,unsigned j) const {
        return body_spacing(i,j)*gdl::player_contact_scale;
    }
    // How much further than a hero a big body reaches out past its collision
    // circle: a golem's arms, a gargoyle's wings. The game stops only the
    // circle, so nobody walks into the rest, but it stands in the way of the
    // picture and looms over whoever is next to it. Zero for ordinary bodies.
    float bulk(unsigned i) const {
        const auto* form=form_tactics&&is_comp(i)?gdl::bestiary::active_form(i):nullptr;
        return form?std::max(0.f,form->girth()-1.5f):0.f;
    }
    // The room two heroes leave each other when there is a choice. In a
    // passage or a scrum the contact distance alone counts.
    float elbow_room(unsigned i,unsigned j) const {return body_spacing(i,j)+0.5f*(bulk(i)+bulk(j));}
    // A tall body between the camera and the player covers the player up.
    bool hides_player(unsigned index,int seat,float ax,float az,float margin=0.f) const {
        const float extra=bulk(index);
        if(extra<0.75f||first_person(seat))return false;
        const float yaw=stick_yaw(seat);
        const auto lens=heading(4,std::sin(yaw),std::cos(yaw));   // stick down: towards the camera
        const float along=ax*lens.x+az*lens.z,side=std::fabs(ax*lens.z-az*lens.x);
        return along>0.3f&&along<5.5f+extra&&side<1.f+extra+margin;
    }
    static constexpr float formation_range=8.5f,far_gap=10.5f;
    // A missed step in formation can just be a teammate crossing. When
    // separated, start the detour sooner so the leader can't pull away.
    static int stall_limit(float gap){return gap>=far_gap?7:10;}
    bool getting_up(unsigned index) const {
        const auto action=r32(G_PLAYERS+PLAYER_STRIDE*index+P_ACTION);
        return action>=0x6A&&action<=0x6E; // ACT_FALLDOWN through ACT_FLYUP
    }
    // Work from the same snapshot for all followers, independently of pad
    // evaluation order. Ignore heroes on another floor or behind a wall.
    struct Neighbours {
        unsigned peers=0;
        float nearest=100.f;
    };
    Neighbours neighbours(const Player& p,unsigned index) const {
        Neighbours group;
        for(unsigned i=0;i<4;++i){
            if(i==index||is_human(i)||player_state(i)!=PS_PLAY)continue;
            const auto& q=rider_pos[i];
            if(q.moving||std::fabs(q.y-p.y)>1.5f)continue;
            const float d=std::hypot(q.x-p.x,q.z-p.z);
            if(d>11.f||(use_nav&&nav.ready&&wall_between(p.x,p.y,p.z,q.x,q.y,q.z)))continue;
            group.peers|=1u<<i;
            group.nearest=std::min(group.nearest,d-elbow_room(index,i));
        }
        return group;
    }
    // Rank the whole group across the direction of travel. Use the same
    // snapshot for every seat, including a deterministic tie at a shared spawn.
    int travel_side(unsigned index,unsigned peers,Heading forward,bool mirror=false) const {
        const auto& p=rider_pos[index];
        int rank=0;
        for(unsigned j=0;j<4;++j)if(peers&(1u<<j)){
            const auto& q=rider_pos[j];
            const float side=(p.z-q.z)*forward.x-(p.x-q.x)*forward.z;
            rank+=side>0||(side==0&&(mirror?index<j:index>j))?1:-1;
        }
        return (rank>0)-(rank<0);
    }
    // Sample a strip from the leader, so every follower sees the same
    // available width even when they are still rounding the previous bend.
    // Leave shoulder room at the last supported sample. A negative width
    // moves the inside wing slightly inboard of a player hugging the wall.
    float shoulder_width(float x,float y,float z,Heading side) const {
        for(int i=1;i<=7;++i){
            const float tx=x+i*side.x,tz=z+i*side.z;
            const int col=column(int(std::floor(tx/cell)),int(std::floor(tz/cell)));
            if(col<0||std::none_of(nav.floors[col].begin(),nav.floors[col].end(),
                [y](float h){return std::fabs(h-y)<1.25f;})||
               wall_between(tx-side.x,y,tz-side.z,tx,y,tz,true))
                return std::max(-0.25f,i-2.25f);
        }
        return 5.75f;
    }
    // A clear line parallel to a wall can still leave a shoulder scraping
    // along it. Prefer open footing, but keep narrow passages traversable.
    bool against_wall(float x,float y,float z,float radius) const {
        for(int k=0;k<8;k+=2){
            const float tx=x+radius*DIR_DX[k],tz=z+radius*DIR_DZ[k];
            if(wall_between(x,y,z,tx,y,tz,true))return true;
        }
        return false;
    }
    // A player who stops with a companion between them and a wall, a corner or
    // the end of a ledge shuts it in: no step away from them leads anywhere.
    // Then it goes round them, close by, to the nearest side with room.
    int slip_past(Player& p,unsigned index,const Neighbours& group,float hx,float hz,float radius){
        auto& m=p.motion;
        const float contact=contact_distance(index,unsigned(p.anchor));
        const float dx=p.x-hx,dz=p.z-hz,dist=std::hypot(dx,dz);
        const float reach=std::min((first_person(p.anchor)?4.6f:3.8f)+bulk(index),radius-0.3f);
        if(!brain_on||contact<=0.f||dist<0.2f||dist>=(m.slip_side?reach-0.4f:std::max(2.8f,contact+0.8f))||frames<m.slip_retry||
           frames-trails[p.anchor].last_step<12){m.slip_side=0;return -1;}
        const auto clear=[&](float ax,float az,float bx,float bz){
            for(unsigned j=0;j<4;++j)if((group.peers&(1u<<j))||
                (int(j)!=p.anchor&&is_human(j)&&player_state(j)==PS_PLAY&&std::fabs(rider_pos[j].y-p.y)<1.5f)){
                const auto& q=rider_pos[j];
                const float now=std::hypot(ax-q.x,az-q.z),then=std::hypot(bx-q.x,bz-q.z);
                if(then<now&&then<contact_distance(index,j)+0.2f)return false;
            }
            const float x=p.x,z=p.z;
            p.x=ax;p.z=az;                       // corridor() starts where the companion stands
            const bool open=corridor(p,cell_of(ax,az,p.y),bx,bz,cell_of(bx,bz,p.y),true);
            p.x=x;p.z=z;
            return open;
        };
        const float at=std::atan2(dz,dx);
        const auto out=[&](float x,float z,float angle){return clear(x,z,hx+reach*std::cos(angle),hz+reach*std::sin(angle));};
        // The stick has eight directions: the one nearest to (tx,tz) that stays on the floor and off the player.
        const auto walk=[&](float tx,float tz){
            const float yaw=steering_yaw(),sn=std::sin(yaw),cs=std::cos(yaw),len=std::max(0.01f,std::hypot(tx-p.x,tz-p.z));
            int pick=-1;float best=0.15f;
            // Pressed against an edge only a short step fits, and the bodies may brush: the game slides them apart.
            for(const float reach:{0.5f,0.25f}){
              const float keep=std::min(dist-(reach<0.5f?0.12f:0.02f),contact+0.12f);
              for(int d=0;d<8;++d){
                const auto v=heading(d,sn,cs);
                const float merit=(v.x*(tx-p.x)+v.z*(tz-p.z))/len;
                if(merit<=best)continue;
                if(std::hypot(p.x+0.5f*reach*v.x-hx,p.z+0.5f*reach*v.z-hz)<keep||std::hypot(p.x+reach*v.x-hx,p.z+reach*v.z-hz)<keep||
                   !clear(p.x,p.z,p.x+reach*v.x,p.z+reach*v.z))continue;
                best=merit;pick=d;
              }
              if(pick>=0)break;
            }
            if(pick>=0)m.slip_frame=frames;       // polite_step lets it by at arm's length
            return pick;
        };
        for(float turn:{0.f,0.5f,-0.5f})if(out(p.x,p.z,at+turn)){
            if(!m.slip_side)return -1;            // never shut in: make_room finds the best place
            return walk(hx+reach*std::cos(at+turn),hz+reach*std::sin(at+turn));
        }
        int best=0,side=0;float tx=0,tz=0;
        for(const float ring:{std::max(contact+0.3f,std::min(dist,contact+0.6f)),contact+0.18f})if(!side)for(const int s:{1,-1}){
            float x=p.x,z=p.z,first_x=0,first_z=0;
            for(int k=1;k<=6;++k){
                const float angle=at+0.5f*float(s*k),nx=hx+ring*std::cos(angle),nz=hz+ring*std::sin(angle);
                if(!clear(x,z,nx,nz))break;
                x=nx;z=nz;
                if(k==1){first_x=x;first_z=z;}
                if(!out(x,z,angle))continue;
                const int cost=k+(m.slip_side&&m.slip_side!=s?3:0);   // no dithering between two equal ways
                if(!side||cost<best){best=cost;side=s;tx=first_x;tz=first_z;}
                break;
            }
        }
        m.slip_side=side;
        if(!side){m.slip_retry=frames+20;return -1;}
        return walk(tx,tz);
    }
    // Take a few steps into open ground when shoulder to shoulder. Score
    // the least clearance to ANY neighbour so we never trade one pile-up
    // for another. Keeping a wider release band lets the party settle.
    int make_room(Player& p,unsigned index,const Neighbours& group,float hx,float hy,float hz,float radius){
        auto& m=p.motion;
        const bool wide=radius>5.f;
        const float clearance=wide?(m.spread_since?2.4f:1.6f):(m.spread_since?1.35f:0.65f);
        const float dist=std::hypot(hx-p.x,hz-p.z);
        const float guard_space=contact_distance(index,unsigned(p.anchor))+0.4f;
        const bool eye=first_person(p.anchor);
        const float personal=contact_distance(index,unsigned(p.anchor))>0.f&&!rally.left?
            (brain_on?std::max(eye?4.6f:3.8f,guard_space+1.4f):std::max(3.4f,guard_space+1.0f))+bulk(index):0.f;
        const bool hiding=personal>0.f&&wide&&hides_player(index,p.anchor,p.x-hx,p.z-hz);
        const bool too_close_human=personal>0.f&&(dist<personal||hiding);
        const float eff_nearest=personal>0.f?std::min(group.nearest,dist-body_spacing(index,unsigned(p.anchor))):group.nearest;
        const bool pinned=wide&&against_wall(p.x,p.y,p.z,1.15f);
        if((group.nearest>=clearance&&!too_close_human&&!pinned)||frames<m.spread_retry){
            m.spread_since=0;
            return -1;
        }
        // Let the others finish arriving before adjusting a safe position.
        // Actual overlaps still get an immediate separation attempt.
        if(wide&&!m.spread_since&&eff_nearest>=0.f&&!too_close_human&&frames-m.last_step<6)return -1;
        if(!m.spread_since||eff_nearest>m.clearance+0.4f){
            m.clearance=eff_nearest;m.spread_since=frames;
        }
        if(frames-m.spread_since>=10+unsigned(8.f*bulk(index))){  // the big ones have further to go
            m.spread_since=0;m.spread_retry=frames+35;
            return -1;
        }
        const Cell here=cell_of(p.x,p.z,p.y);
        const float yaw=steering_yaw(),sn=std::sin(yaw),cs=std::cos(yaw);
        float probe=pinned?1.25f:std::clamp((wide?2.7f:1.5f)-eff_nearest,0.5f,1.25f);
        // A shared spawn point has no separation vector. Send the outer
        // two heroes to opposite sides, with the third backing off.
        int side=0;
        for(unsigned j=0;j<4;++j)if(group.peers&(1u<<j)){
            const auto& q=rider_pos[j];
            if(std::hypot(q.x-p.x,q.z-p.z)<0.5f)side+=index>j?1:-1;
        }
        const Heading away=dist>0.1f?Heading{(p.x-hx)/dist,(p.z-hz)/dist}:Heading{1,0};
        // Off a wall first, even if that brings it no further from the player.
        const float inner=std::min(dist+(pinned&&dist>4.f?-0.25f:0.1f),rally.left?guard_space:
            wide?std::max((brain_on?3.8f:3.4f)+(hiding||group.nearest<0.f?0.f:bulk(index)),guard_space):std::max(brain_on?3.5f:2.8f,body_spacing(index,unsigned(p.anchor))+0.8f));
        float best=-1e6f;int pick=-1;
        // Where a full stride leaves the stair, a half one may not.
        const int tries=brain_on&&too_close_human&&dist<2.8f+bulk(index)?16:8;
        for(int n=0;n<tries;++n){
            if(n==8){if(pick>=0)break;probe=0.5f;}
            const int dir=(n+int(index)*3)%8;
            const auto v=heading(dir,sn,cs);
            // A neighbour moving away can reverse the best escape from
            // one tick to the next. Once clear, settle before changing sides.
            if(wide&&m.last_step&&frames-m.last_step<=6&&dot(v,m.last)<0.25f)continue;
            const float x=p.x+v.x*probe,z=p.z+v.z*probe;
            const float gap=std::hypot(hx-x,hz-z);
            if(gap>radius||gap<inner)continue;
            float space=personal>0.f?gap-body_spacing(index,unsigned(p.anchor)):100.f,touch=space;   // touch: bodies, not wings
            for(unsigned j=0;j<4;++j)if((group.peers&(1u<<j))||
                (int(j)!=p.anchor&&is_human(j)&&player_state(j)==PS_PLAY&&std::fabs(rider_pos[j].y-p.y)<1.5f)){
                const auto& q=rider_pos[j];
                const float apart=std::hypot(x-q.x,z-q.z);
                space=std::min(space,apart-elbow_room(index,j));
                touch=std::min(touch,apart-body_spacing(index,j));
            }
            const bool ledge=wide&&use_nav&&nav.ready&&!corridor(p,here,x+v.x*1.2f,z+v.z*1.2f,cell_of(x+v.x*1.2f,z+v.z*1.2f,p.y),true);
            const bool cramped=(wide&&against_wall(x,p.y,z,1.35f))||ledge;
            // On a stair or a ledge every way is a tight one. Back off along
            // it rather than stand against the player.
            if(cramped&&!pinned&&eff_nearest>=0.f&&!(brain_on&&too_close_human&&dist<2.8f+bulk(index)))continue;
            const bool covers=hides_player(index,p.anchor,x-hx,z-hz,0.4f);
            if(space<eff_nearest+0.2f*probe&&(!pinned||cramped||touch<0.f)&&(!hiding||touch<0.f))continue;
            float merit=space-0.2f*std::fabs(gap-(brain_on?(wide?5.2f:4.5f):wide?6.8f:5.4f)-bulk(index));
            if(covers)merit-=hiding?0.6f:1.5f;
            if(hiding) { // round the player to the nearer side, out of the camera's line
                const float yaw=stick_yaw(p.anchor);
                const auto lens=heading(4,std::sin(yaw),std::cos(yaw));
                const float across=(p.x-hx)*lens.z-(p.z-hz)*lens.x,turn=v.x*lens.z-v.z*lens.x;
                merit+=1.2f*(std::fabs(across)>0.2f?(across>0?turn:-turn):(index&1)?turn:-turn)-0.4f*(v.x*lens.x+v.z*lens.z);
            }
            if(cramped)merit-=pinned?2.5f:1.25f;
            if(eye&&gap<7.f&&before_eye(p.anchor,x-hx,z-hz,0.6f))merit-=1.5f;
            if(side)merit+=side*(v.x*away.z-v.z*away.x);
            if(m.last_step&&frames-m.last_step<=5)merit+=0.45f*dot(m.last,v);
            if(merit<=best||(frames<m.blocked_until&&dot(v,m.blocked)>0.8f)||
               !corridor(p,here,x,z,cell_of(x,z,p.y),true)||
               wall_between(x,p.y,z,hx,hy,hz))continue;
            bool on_pad=false;
            for(size_t slot:transport_slots){
                const auto& pad=items[slot];
                if(std::fabs(pad.y-p.y)<1.5f&&std::hypot(x-pad.x,z-pad.z)<3.5f){on_pad=true;break;}
            }
            if(on_pad)continue;
            best=merit;pick=dir;
        }
        if(pick<0){m.spread_since=0;m.spread_retry=frames+(wide&&eff_nearest<0.f?10:24);}
        return pick;
    }
    // A standing hero close in front of a first-person player fills the picture.
    // Once the view rests on it, it walks round the player to the nearer side.
    int leave_view(Player& p,unsigned index,const Neighbours& group,float hx,float hz){
        auto& m=p.motion;
        const float ax=p.x-hx,az=p.z-hz,gap=std::hypot(ax,az);
        if(!first_person(p.anchor)||gap<0.5f||gap>7.f||!before_eye(p.anchor,ax,az,frames<m.view_until?0.5f:0.7f)){
            m.view_since=0;return -1;
        }
        if(!m.view_since)m.view_since=frames;
        if(frames-m.view_since<15||frames<m.view_retry)return -1;
        const float yaw=gdl::fp::views[p.anchor].yaw.load();
        const float across=ax*std::cos(yaw)-az*std::sin(yaw),facing=(-ax*std::sin(yaw)-az*std::cos(yaw))/gap;
        const float side=std::fabs(across)>0.05f?(across>0?1.f:-1.f):(index&1)?1.f:-1.f;
        for(const float s:{side,-side})for(const float out:{0.f,0.6f}){
            // Across the line to the player, or a little away from it.
            const int dir=stick_for(-s*az+out*ax,s*ax+out*az);
            const auto v=heading(dir);
            const float x=p.x+v.x,z=p.z+v.z;
            if(std::hypot(x-hx,z-hz)<std::min(gap,3.6f)-0.1f||before_eye(p.anchor,x+v.x-hx,z+v.z-hz,facing-0.12f))continue;
            bool taken=false;
            for(unsigned j=0;j<4;++j)if(group.peers&(1u<<j)){
                const auto& q=rider_pos[j];
                const float now=std::hypot(p.x-q.x,p.z-q.z),next=std::hypot(x-q.x,z-q.z);
                if(next<now&&next<body_spacing(index,j)+0.3f)taken=true;
            }
            // Real room, or a narrow walk has it shuffle from edge to edge.
            if(taken||!polite_step(p,index,v)||!room_to_step(p,v,2.f))continue;
            m.view_until=frames+8;
            return dir;
        }
        m.view_retry=frames+60;
        return -1;
    }
    // Clear a walking player's lane before body contact. A single escort
    // needs this too, even when there are no other followers to spread out.
    int yield_to_player(const Player& p,unsigned index,const Trail& route,float fx,float fz,float contact){
        if(!route.count||frames-route.last_step>8||route.deck||getting_up(index)||getting_up(p.anchor))return -1;
        const auto& human=rider_pos[p.anchor];
        const auto prev=route.back(0);
        float dx=human.x-prev.x,dz=human.z-prev.z;
        // The newest breadcrumb can be the current position. Use the
        // previous segment then; the player may be shooting backwards.
        if(dx*dx+dz*dz<0.04f&&route.count>1){
            const auto q=route.back(1);
            if(q.moving)return -1;
            dx=human.x-q.x;dz=human.z-q.z;
        }
        const float travel=std::hypot(dx,dz);
        if(travel<0.05f||travel>2.f)return -1;
        if(travel>=0.1f||dx*fx+dz*fz<=0){fx=dx;fz=dz;}
        const float len=std::hypot(fx,fz);
        if(!(len>0.01f))return -1;
        fx/=len;fz/=len;
        const float ax=p.x-human.x,az=p.z-human.z;
        const float across=ax*fz-az*fx;
        const float clearance=brain_on?std::max(first_person(p.anchor)?2.6f:2.2f,contact+0.85f)+0.5f*bulk(index):std::max(1.55f,contact+0.35f);
        const float ahead=ax*fx+az*fz;
        if(ahead<=0.f||std::fabs(across)>=clearance)return -1;
        const float yaw=steering_yaw(),sn=std::sin(yaw),cs=std::cos(yaw);
        int best=-1;float score=-100.f;
        for(int dir=0;dir<8;++dir){
            const auto v=heading(dir,sn,cs);
            const float side=v.x*fz-v.z*fx;
            // Keep moving out on the same side. On a narrow bridge leave
            // a little space ahead instead, only if neither side is safe.
            const bool lateral=std::fabs(side)>=0.8f&&across*side>=-0.15f;
            const float forward=v.x*fx+v.z*fz;
            if(!lateral&&(ahead>=clearance+0.55f||forward<0.85f))continue;
            if(frames<p.motion.blocked_until&&dot(v,p.motion.blocked)>0.8f)continue;
            const float probe=lateral?(clearance-std::fabs(across))/std::fabs(side)+0.35f:1.f;
            float merit=lateral?std::fabs(side)+0.04f*((index&1)?side:-side):forward-1.f;
            if(p.motion.last_step&&frames-p.motion.last_step<=2)merit+=0.18f*dot(v,p.motion.last);
            if(merit<=score)continue;
            bool clear=true;
            auto passes=[&](float x,float z,float radius){
                const float u=x-p.x,w=z-p.z,t=std::clamp(u*v.x+w*v.z,0.f,probe);
                return t>0.f&&std::hypot(u-t*v.x,w-t*v.z)<radius;
            };
            for(unsigned j=0;j<4;++j)if(j!=index&&player_state(j)==PS_PLAY){
                const auto& q=rider_pos[j];
                if(std::fabs(q.y-p.y)>=1.5f)continue;
                if(passes(q.x,q.z,contact_distance(index,j)+0.2f)){clear=false;break;}
                // When the leader doubles back, yield toward the wider gap.
                if(is_comp(j))merit-=0.25f*std::max(0.f,4.f-std::hypot(q.x-p.x-v.x*probe,q.z-p.z-v.z*probe));
            }
            if(!clear||merit<=score||!room_to_step(p,v,probe))continue;
            // The reservation grid may not exist yet on a short escort.
            for(const auto& item:items)if((item.cls==1||item.cls==11)&&std::fabs(item.y-p.y)<1.5f&&
                passes(item.x,item.z,item.cls==11?3.5f:1.6f)){clear=false;break;}
            if(clear){score=merit;best=dir;}
        }
        return best;
    }
    // Check for a teammate between us and the target, close enough to
    // obstruct the next step. The obstruction moves with the teammate.
    bool hero_in_lane(const Player& p,unsigned index,float dx,float dz,float len) const {
        if(len<1.f)return false;
        for(unsigned j=0;j<4;++j){
            if(j==index||player_state(j)!=PS_PLAY||std::fabs(rider_pos[j].y-p.y)>1.5f)continue;
            const float x=rider_pos[j].x-p.x,z=rider_pos[j].z-p.z;
            const float along=(x*dx+z*dz)/len;
            if(along<=0.f||along>=len-0.4f)continue;
            const float radius=body_spacing(index,j);
            if(x*x+z*z<(radius+0.9f)*(radius+0.9f)&&std::fabs(x*dz-z*dx)<0.75f*radius*len)return true;
        }
        return false;
    }
    // The stick has eight directions and no independent aim. When a new
    // decision calls for an about-face, brake rather than stepping backwards
    // for one tick. Never coast on a stale input across a wall or ledge.
    uint32_t commit_step(Player& p,uint32_t buttons) {
        auto& m=p.motion;
        const unsigned index=unsigned(&p-pl.data());
        const auto asked=buttons;
        if(buttons&FIGHT)p.motion.foe_at=frames;
        buttons=mind_shots(p,index,mind_traps(p,index,buttons));
        if(m.striking&&buttons==asked){                 // it only aims: no walk to smooth out or to brake
            m.vel={};m.turn_since=0;m.run_start=frames;
            point_stick(p,m.want_vel);
            return buttons;
        }
        m.striking=false;
        const auto move=buttons&(LEFT|RIGHT|UP|DOWN);
        if(!move){m.turn_since=0;m.run_start=frames;m.vel={};p.stick_x=p.stick_y=0;return buttons;}
        int dir=0;
        while(dir<8&&DIR_BUTTONS[dir]!=move)++dir;
        if(dir==8){m.vel={};p.stick_x=p.stick_y=0;return buttons;}
        auto desired=heading(dir);
        bool overrode=false;
        const bool urgent=p.deck||p.waiting_for||p.target==-8||
            frames<p.dodge_until||frames<m.escape_until||(m.hop&&m.hop==frames);
        // A teammate just ahead at a doorway gets right of way. A short
        // gap is enough to let both through without a collision or a detour.
        if(!urgent&&buttons==move&&p.target==-3&&p.anchor>=0&&!rally.left&&
           !m.lane_peers&&use_nav&&nav.ready&&trails[p.anchor].count>=4&&frames-trails[p.anchor].last_step<=8){
            const auto& h=rider_pos[p.anchor];
            for(unsigned j=0;j<4;++j){
                if(j==index||!is_comp(j)||player_state(j)!=PS_PLAY)continue;
                const auto& q=rider_pos[j];
                const float x=q.x-p.x,z=q.z-p.z;
                if(x*x+z*z>4.f||std::fabs(q.y-p.y)>1.5f||x*desired.x+z*desired.z<=0.f||
                   x*(h.x-p.x)+z*(h.z-p.z)<=x*x+z*z)continue;
                if(std::hypot(x-0.35f*desired.x,z-0.35f*desired.z)>=contact_distance(index,j)+0.15f)continue;
                if(shoulder_width(p.x,p.y,p.z,{-desired.z,desired.x})>=2.f&&
                   shoulder_width(p.x,p.y,p.z,{desired.z,-desired.x})>=2.f)continue;
                if(!m.yield_since)m.yield_since=frames;
                if(frames-m.yield_since<8){m.vel={};return 0;}
                break;
            }
        }
        if(m.yield_since&&frames-m.yield_since>=24)m.yield_since=0;
        // Opposing diagonals are only 90 degrees apart. Require a sustained
        // change there too, including during an order (a new tap clears motion).
        float alignment=dot(desired,m.last);
        bool pending=false;
        if(!urgent&&m.last_step&&frames-m.last_step<=5&&alignment<0.25f){
            if(!m.turn_since||dot(desired,m.turn)<0.55f){
                m.turn_since=frames;m.turn=desired;
            }
            if(frames-m.turn_since<2){
                // Opposing diagonals share a forward step. Take it during
                // ordinary squad travel if both shoulders and the floor are
                // clear. Brake for a true reversal or a blocked corner.
                if(alignment< -0.25f||buttons!=move||p.focus||p.dir<0||p.target!=-3||
                   m.tight||!nav.ready||!use_nav||__builtin_popcount(companion_mask)<2){m.vel={};return 0;}
                const int mid=stick_for(desired.x+m.last.x,desired.z+m.last.z);
                const auto v=heading(mid);
                if(dot(v,desired)<0.5f||dot(v,m.last)<0.5f||
                   !order_step_clear(p,v,1.f)||!room_to_step(p,v,1.f)){m.vel={};p.stick_x=p.stick_y=0;return 0;}
                buttons=DIR_BUTTONS[mid];desired=v;alignment=dot(v,m.last);overrode=true;
            }
        }else if(!urgent&&buttons==move&&m.last_step&&frames-m.last_step==elapsed&&
                 alignment>0.5f&&alignment<0.9f&&(p.focus||frames-m.bearing_since<5)&&!getting_up(index)){
            // Left diagonal -> straight -> right diagonal bypasses the
            // reversal check. Confirm any one-sector correction for one tick
            // during normal walking or aiming so 1-frame diagonal blips never jiggle.
            if(!m.turn_since||dot(desired,m.turn)<0.9f){
                m.turn_since=frames;m.turn=desired;
            }
            if(frames==m.turn_since){
                const int keep=stick_for(m.last.x,m.last.z);
                const auto v=heading(keep);
                if(dot(v,m.last)>0.93f&&dot(v,desired)>0.5f&&
                   (frames>=m.blocked_until||dot(v,m.blocked)<=0.8f)&&
                   order_step_clear(p,v,1.f)&&room_to_step(p,v,1.f)){
                    buttons=DIR_BUTTONS[keep];desired=v;alignment=dot(v,m.last);pending=true;overrode=true;
                }
            }
        }
        // A contact with scenery can stop movement even on a walkable
        // cell. Stop pressing into it and remember that bearing briefly.
        const bool walking=!urgent&&p.target!=-7&&nav.ready&&use_nav&&
            r32(G_PLAYERS+PLAYER_STRIDE*index+P_ACTION_CLASS)==0&&!getting_up(index);
        if(!walking||frames-m.last_step!=elapsed||dot(desired,m.last)<0.5f||
           (p.x-m.run_x)*desired.x+(p.z-m.run_z)*desired.z>0.4f){
            m.run_start=frames;m.run_x=p.x;m.run_z=p.z;
        }
        if(walking&&frames-m.run_start>=5){
            m.blocked=desired;m.blocked_until=frames+32;
            m.flank_retry=frames+20;m.flanking=0;p.replan_in=0;
        }
        if(walking&&frames<m.blocked_until&&dot(desired,m.blocked)>0.8f){
            m.vel={};p.stick_x=p.stick_y=0;
            return buttons&FIGHT;
        }
        if(!m.last_step||frames-m.last_step>3||alignment<0.9f)m.bearing_since=frames;
        if(!pending)m.turn_since=0;
        m.last=desired;m.last_step=frames;
        // Smooth 360-degree continuous analog vector (world-space damped, projected to camera stick).
        const Heading target=(m.has_want&&!overrode)?m.want_vel:desired;
        const float vlen=std::hypot(m.vel.x,m.vel.z);
        const float alpha=(urgent||vlen<0.05f)?1.f:1.f-std::pow(1.f-0.34f,float(std::clamp(elapsed,1u,4u)));
        m.vel.x+=alpha*(target.x-m.vel.x);
        m.vel.z+=alpha*(target.z-m.vel.z);
        const float nlen=std::hypot(m.vel.x,m.vel.z);
        if(nlen>1.f){m.vel.x/=nlen;m.vel.z/=nlen;}
        if(nlen>0.1f&&!urgent&&use_nav&&nav.ready){
            const Cell ch=cell_of(p.x,p.z,p.y);
            if(!corridor(p,ch,p.x+m.vel.x*0.72f,p.z+m.vel.z*0.72f,ch,false))m.vel=target;
        }
        // Check the actual analog course after damping. A safe button turn
        // can still carry the previous frame's momentum into a passing player.
        if(brain_on&&use_nav&&nav.ready&&!rally.left&&!p.deck&&!p.waiting_for&&nlen>0.1f){
            const float len=std::hypot(m.vel.x,m.vel.z);
            if(len>0.1f&&!polite_step(p,index,{m.vel.x/len,m.vel.z/len})){
                if(!polite_step(p,index,desired)||!room_to_step(p,desired,0.8f)){
                    m.vel={};p.stick_x=p.stick_y=0;return buttons&~move;
                }
                m.vel=desired;
            }
        }
        // A trap is out in the next step or two, or about to be: wait beside it. The
        // chance to pass comes within two seconds. One that stays out is not waited for.
        if(!traps.empty()&&!p.deck&&!p.waiting_for&&nlen>0.1f){
            const float len=std::hypot(m.vel.x,m.vel.z);
            if(len>0.1f&&trap_ahead(p,index,{m.vel.x/len,m.vel.z/len})){
                if(!m.trap_wait||frames-m.trap_wait>30)m.trap_since=frames;
                m.trap_wait=frames;
                if(float(frames-m.trap_since)<tactics.trap_wait){
                    ++cstats[index].trap_waits;
                    m.run_start=frames;m.vel={};p.stick_x=p.stick_y=0;
                    return buttons&~move;
                }
            }
        }
        point_stick(p,m.vel);
        return buttons;
    }
    void point_stick(Player& p,Heading v) const {
        const float cyaw=steering_yaw(),fx=-std::sin(cyaw),fz=-std::cos(cyaw);
        const float up=v.x*fx+v.z*fz,right=v.x*fz-v.z*fx;
        p.stick_x=int16_t(std::clamp(std::lround(right*32767.f),-32767l,32767l));
        p.stick_y=int16_t(std::clamp(std::lround(-up*32767.f),-32767l,32767l));
    }
    // Commit to a flank briefly. Reproject it if the camera moves and
    // recheck every step against the current floor and wall map.
    uint32_t escape_step(Player& p,Cell here,float dx,float dz,unsigned ticks){
        if(p.returning||p.waiting_for)p.motion.rejoin_until=frames+60;
        const int dir=steer_walk(p,here,dx,dz,true);
        ++p.recoveries;
        p.path.clear();p.dir=-1;p.replan_in=0;p.regroup_since=0;
        p.edge_frames=p.edge_total=0;
        if(dir<0)return 0;
        p.motion.escape=heading(dir);p.motion.escape_until=frames+ticks;
        return DIR_BUTTONS[dir];
    }
    // Failsafe landing finder for a stuck companion: picks up to 4 verified static-floor spots near the human leader.
    bool pick_teleport_landing(unsigned index,int anchor,gdl::companion_teleport::Request& req) const {
        if(anchor<0||anchor>3)return false;
        const auto& h=rider_pos[anchor];
        if(!std::isfinite(h.x+h.y+h.z))return false;
        const uint32_t H=G_PLAYERS+PLAYER_STRIDE*unsigned(anchor);
        const auto& trail=trails[anchor];
        // The human can fire backwards while running. Come in on a trailing
        // shoulder, leaving the middle of their path clear for a reversal.
        float fx=rf(H+0x28),fz=rf(H+0x30);
        if(trail.count>=3&&frames-trail.last_step<=9){
            const auto prev=trail.back(2);
            if(!prev.moving&&std::hypot(h.x-prev.x,h.z-prev.z)>1.f){fx=h.x-prev.x;fz=h.z-prev.z;}
        }
        const float len=std::hypot(fx,fz);
        if(std::isfinite(len)&&len>0.1f){fx/=len;fz/=len;}else{fx=0;fz=1;}
        const float back_ang=std::atan2(-fx,-fz);
        const float wing=(index&1)?1.f:-1.f;
        const auto vis=gdl::companion_teleport::read_visual();
        req={};
        req.seat=uint8_t(index);
        req.leader=uint8_t(anchor);
        req.level_id=r32(G_LEVEL);
        req.from[0]=pl[index].x;req.from[1]=pl[index].y;req.from[2]=pl[index].z;

        auto static_floor_at=[&](float x,float z,float ref_y,float& fy)->bool {
            if(!use_nav||!nav.ready)return false;
            const int cx=int(std::floor(x/cell)),cz=int(std::floor(z/cell)),col=column(cx,cz);
            if(col<0||size_t(col)>=nav.floors.size())return false;
            float best=1e9f,found=ref_y;
            for(const float f:nav.floors[size_t(col)]){
                const float d=std::fabs(f-ref_y);
                if(d<=1.5f&&d<best){best=d;found=f;}
            }
            if(best>1.5f)return false;
            if(deck_at(x,found,z)!=0u)return false;
            const auto door=shut_ground.find(column_key(cx,cz));
            if(door!=shut_ground.end()&&found>door->second.lo-3.f&&found<door->second.hi+3.f)return false;
            fy=found;
            return true;
        };
        auto spot_ok=[&](float x,float y,float z,bool breadcrumb,bool strict_enemies)->bool {
            if(!std::isfinite(x+y+z))return false;
            const float dh=std::hypot(x-h.x,z-h.z);
            if(dh<1.9f||dh>7.5f||std::fabs(y-h.y)>1.5f)return false;
            if(use_nav&&nav.ready){
                if(deck_at(x,y,z)!=0u)return false;
                if(wall_between(h.x,h.y,h.z,x,y,z,true))return false;
                const int cx=int(std::floor(x/cell)),cz=int(std::floor(z/cell)),col=column(cx,cz);
                if(col<0)return false;
                if(!breadcrumb&&size_t(col)<nav.clearance.size()&&!nav.clearance[size_t(col)])return false;
                const auto door=shut_ground.find(column_key(cx,cz));
                if(door!=shut_ground.end()&&y>door->second.lo-3.f&&y<door->second.hi+3.f)return false;
            }
            for(unsigned j=0;j<4;++j){
                if(j==index)continue;
                const int st=player_state(j);
                if(st!=PS_PLAY&&st!=PS_ON_EXIT)continue;
                const auto& q=rider_pos[j];
                const float min_d=std::max(2.15f,contact_distance(index,j)+0.75f);
                if(std::fabs(y-q.y)<3.f&&std::hypot(x-q.x,z-q.z)<min_d)return false;
            }
            for(unsigned j=0;j<4;++j){
                if(j==index||vis.slots[j].stage==gdl::companion_teleport::VisualStage::Idle)continue;
                const float* od=vis.slots[j].dest;
                if(std::fabs(y-od[1])<3.f&&std::hypot(x-od[0],z-od[2])<2.1f)return false;
            }
            for(const auto& r:rescue_requests){
                if(r.seat==index||!r.dest_count)continue;
                if(std::fabs(y-r.dest[0][1])<3.f&&std::hypot(x-r.dest[0][0],z-r.dest[0][2])<2.1f)return false;
            }
            for(const auto& e:enemies){
                if(std::fabs(y-e.y)>=3.f)continue;
                const float pad=strict_enemies?1.5f:0.65f;
                if(std::hypot(x-e.x,z-e.z)<e.r+pad)return false;
            }
            for(const auto& bz:boss_zones){
                if(std::fabs(y-bz.y)<4.f&&std::hypot(x-bz.x,z-bz.z)<bz.r+1.8f)return false;
            }
            for(size_t slot:transport_slots){
                const auto& it=items[slot];
                if(std::fabs(y-it.y)<3.f&&std::hypot(x-it.x,z-it.z)<2.6f)return false;
            }
            if(!clear_of_traps(x,y,z,trap_body(index)))return false;
            for(const auto& it:items){
                if(std::fabs(y-it.y)>=3.f)continue;
                if(is_exit(it)||it.cls==5||it.cls==7){
                    if(std::hypot(x-it.x,z-it.z)<2.6f)return false;
                }else if(it.cls==1&&std::hypot(x-it.x,z-it.z)<2.f&&current_item(it))return false;
            }
            for(uint8_t k=0;k<req.dest_count;++k){
                if(std::hypot(x-req.dest[k][0],z-req.dest[k][2])<1.25f)return false;
            }
            return true;
        };
        struct Landing {float x,y,z,cost;bool trail;};
        std::vector<Landing> candidates;
        auto offer=[&](float x,float y,float z,bool walked){
            const float dx=x-h.x,dz=z-h.z,d=std::hypot(dx,dz);
            if(!std::isfinite(d+y)||d<1.9f||d>7.5f||std::fabs(y-h.y)>1.5f)return;
            const float back=-(dx*fx+dz*fz),side=dx*fz-dz*fx;
            float cost=std::fabs(back-3.8f)+std::fabs(std::fabs(side)-2.8f)+std::fabs(y-h.y);
            if(side*wing<0)cost+=0.4f;
            if(walked)cost-=0.65f;
            candidates.push_back({x,y,z,cost,walked});
        };
        for(unsigned i=0;i<trail.count;++i){
            const auto q=trail.back(i);
            if(!q.moving)offer(q.x,q.y,q.z,true);
        }
        if(use_nav&&nav.ready){
            for(float rad:{4.4f,3.6f,5.2f,2.8f})for(int k=0;k<16;++k){
                const float angle=back_ang+float(k)*0.39269908f;
                const float x=h.x+std::sin(angle)*rad,z=h.z+std::cos(angle)*rad;
                float y=h.y;
                if(static_floor_at(x,z,h.y,y))offer(x,y,z,false);
            }
        }
        std::stable_sort(candidates.begin(),candidates.end(),[](const Landing& a,const Landing& b){return a.cost<b.cost;});
        for(bool strict:{true,false}){
            for(const auto& q:candidates){
                if(!spot_ok(q.x,q.y,q.z,q.trail,strict))continue;
                auto& d=req.dest[req.dest_count++];
                d[0]=q.x;d[1]=q.y;d[2]=q.z;
                if(req.dest_count==req.kMaxDests)break;
            }
            if(req.dest_count)break;
        }
        if(req.dest_count==0)return false;
        req.dest_yaw=std::atan2(h.x-req.dest[0][0],h.z-req.dest[0][2]);
        req.has_yaw=true;
        return true;
    }
    void update_failsafe_teleport(Player& p,unsigned index){
        if(!live_companions||!teleport_failsafe||!is_comp(index))return;
        auto& tr=rescue_track[index];
        const uint32_t self=G_PLAYERS+PLAYER_STRIDE*index;
        const bool world_ok=r32(G_STATE)==GS_PLAY&&r32(G_PAUSED)==0&&r32(G_EXIT_MODE)==0&&
                            r32(0x8021CC4Cu)==0&&r32(0x8021CF40u)==0&&r32(0x8021D0C4u)==0;
        const bool self_ok=world_ok&&p.state==PS_PLAY&&!(departing&(1u<<index))&&
                           !r32(self+P_TRANSPORT_FADE)&&!r32(self+P_TRANSPORT_WAIT)&&
                           !gdl::companion_teleport::slot_active(index)&&
                           !(uint16_t(r16(self+0x8FE))&0x20u)&&r32(self+0x610)==0;
        const int anchor=p.anchor;
        const bool anchor_ok=self_ok&&anchor>=0&&anchor<4&&is_human(unsigned(anchor))&&
                             (player_state(unsigned(anchor))==PS_PLAY||player_state(unsigned(anchor))==PS_ON_EXIT);
        bool leader_ok=false;
        float hx=0,hy=0,hz=0;
        if(anchor_ok){
            const uint32_t H=G_PLAYERS+PLAYER_STRIDE*unsigned(anchor);
            const bool h_static=!pl[anchor].deck&&!trails[anchor].deck;
            leader_ok=h_static&&!r32(H+P_TRANSPORT_FADE)&&!r32(H+P_TRANSPORT_WAIT)&&!(uint16_t(r16(H+0x8FE))&0x20u);
            hx=rider_pos[anchor].x;hy=rider_pos[anchor].y;hz=rider_pos[anchor].z;
        }
        const bool busy_action=rally.directed||p.roving||getting_up(index)||
                               ((p.held&(FIGHT|MAGIC|TURBO))!=0u&&p.focus!=0u);
        gdl::companion_teleport::Sample s;
        s.frame=frames;
        s.leader=anchor;
        s.dt=elapsed;
        s.self_x=p.x;s.self_y=p.y;s.self_z=p.z;
        s.leader_x=hx;s.leader_y=hy;s.leader_z=hz;
        s.eligible=leader_ok&&!busy_action;
        s.leader_still=anchor_ok&&(frames-trails[anchor].last_step>=60u);
        s.on_lift=(p.deck!=0u||p.waiting_for!=0u);
        if(!tr.update(s,rescue_last_any,rescue_any_prior)||frames<landing_retry[index])return;
        gdl::companion_teleport::Request req;
        landing_retry[index]=frames+15;
        if(!pick_teleport_landing(index,anchor,req))return;
        rescue_requests.push_back(req);
        tr.note_teleported(frames);
        rescue_last_any=frames;
        rescue_any_prior=true;
        if(log){
            float flat=0,dy=0;
            const float eff=gdl::companion_teleport::SlotTracker::effective_dist(s,flat,dy);
            log<<"TELEPORT_FAILSAFE "<<frames<<' '<<index+1<<" from ("<<p.x<<','<<p.y<<','<<p.z
               <<") to ("<<req.dest[0][0]<<','<<req.dest[0][1]<<','<<req.dest[0][2]<<") eff "<<eff
               <<" flat "<<flat<<" dy "<<dy<<'\n';
        }
    }
    // Prefer a supported run back into open space over the first free
    // eight-way tap. Remember the world direction while the camera turns.
    uint32_t find_way_out(Player& p,Cell here,unsigned ticks){
        int pick=-1;
        float best=-1e9f;
        const float yaw=steering_yaw(),sn=std::sin(yaw),cs=std::cos(yaw);
        for(unsigned i=0,first=++p.recoveries*3;i<8;++i){
            const int dir=int((first+i)%8);
            const auto v=heading(dir,sn,cs);
            if(!order_step_clear(p,v,0.72f))continue;
            float score=0;
            for(float reach:{1.4f,2.4f,3.4f}){
                if(!order_step_clear(p,v,reach))break;
                score=reach;
            }
            if(room_to_step(p,v,1.25f))score+=1.f;
            if(frames<p.motion.blocked_until&&dot(v,p.motion.blocked)>0.8f)score-=4.f;
            if(dot(v,p.motion.escape)>0.8f)score-=2.f;
            if(score>best){pick=dir;best=score;}
        }
        if(pick<0)return 0;
        p.path.clear();p.dir=-1;p.replan_in=0;p.edge_frames=p.edge_total=0;
        p.motion.escape=heading(pick,sn,cs);p.motion.escape_until=frames+ticks;
        return DIR_BUTTONS[pick];
    }
    // Following a leader far off with a route, and four seconds without getting
    // anywhere: caught on scenery the map does not have. Try another way out
    // (a new direction each time) and plan again from there.
    void unstick(Player& p,unsigned index){
        // Waiting at a rim for a bridge is not being caught. A hero who has just
        // bumped into something is no such case, even if the edges that bumping
        // closed leave no route and the leader stands right behind a wall.
        const bool at_rim=p.motion.crossing&&p.unreachable&&(!p.shut_at||frames-p.shut_at>=180);
        if(p.anchor<0||p.anchor>3||p.target!=-3||p.roving||p.deck||p.waiting_for||at_rim||rally.directed){
            p.stuck_since=0;return;
        }
        const auto& h=rider_pos[p.anchor];
        const float gap=std::hypot(h.x-p.x,h.z-p.z)+2.f*std::fabs(h.y-p.y);
        // Progress: net movement while the leader walks; closing in once the leader stands
        // (shuffling to and fro, or round a long loop that never nears, is not).
        // A leader who comes back is no progress of ours.
        const bool still=frames-trails[p.anchor].last_step>=60;
        const float moved=std::hypot(p.x-p.stuck_x,p.z-p.stuck_z);
        if(!p.stuck_since||(gap<p.stuck_gap-2.f&&moved>1.f)||(p.wedged&&moved>1.f)||(!still&&moved>3.f)){
            p.stuck_x=p.x;p.stuck_z=p.z;p.stuck_gap=gap;p.stuck_since=frames;p.wedged=0;return;
        }
        if(frames-p.stuck_since<(p.wedged?14u:120u)||!p.queue.empty()||
           !use_nav||!nav.ready||getting_up(index)||gap<8.f||std::hypot(h.x-p.x,h.z-p.z)<8.f)return;
        p.stuck_since=frames;
        const Cell here=cell_of(p.x,p.z,p.y);
        if(moved<=1.f&&p.wedged++){
            // Pushed into a wall's margin, where the game lets a body out only
            // straight away from it, whatever the map thinks. Try that, then every way.
            Heading away;
            for(int k=0;k<8;++k){
                const Heading v{std::sin(k*0.7853982f),std::cos(k*0.7853982f)};
                if(wall_between(p.x,p.y,p.z,p.x+1.6f*v.x,p.y,p.z+1.6f*v.z,true)){away.x-=v.x;away.z-=v.z;}
            }
            const float turn=std::hypot(away.x,away.z)>0.1f?std::atan2(away.x,away.z):0.f,
                        angle=turn+float((p.wedged-2)*3%8)*0.7853982f;
            p.path.clear();p.dir=-1;p.replan_in=0;p.edge_frames=p.edge_total=0;
            p.motion.escape={std::sin(angle),std::cos(angle)};p.motion.escape_until=frames+12;p.motion.forced=true;
            if(party_trace&&log)log<<"WEDGED "<<frames<<' '<<index+1<<' '<<p.x<<' '<<p.z<<' '<<angle<<'\n';
            return;
        }
        // The step the route keeps asking for is the one that fails.
        if(p.path_at<p.path.size()&&p.path[p.path_at]!=here)blocked_edges[edge_key(here,p.path[p.path_at])]=frames+300;
        p.motion.footsteps_until=frames+300;
        if(find_way_out(p,here,12)&&party_trace&&log)
            log<<"UNSTICK "<<frames<<' '<<index+1<<' '<<stick_for(p.motion.escape.x,p.motion.escape.z)<<'\n';
    }
    // In a narrow notch the edge just marked as blocked can be the only way
    // out, and the hero would stand there until it expires, push and mark it
    // again. Forget it and try from another spot.
    uint32_t leave_notch(Player& p,Cell here){
        if(!brain_on||!use_nav||!nav.ready||!p.shut_at||frames-p.shut_at>=150)return 0;
        p.shut_at=0;
        // One trapped hero shouldn't erase the whole party's obstacle map.
        for(int d=0;d<8;++d){
            const int x=cell_x(here)+DIR_DX[d],z=cell_z(here)+DIR_DZ[d];
            const float y=nav_step(here,x,z);
            if(!std::isfinite(y))continue;
            const Cell next=cell_key(x,z,layer_of(y));
            if(blocked_edges.erase(edge_key(here,next)))blocked_cells.erase(next);
        }
        const Cell goal=cell_of(p.tx,p.tz,p.goal_y);
        nav_fail.erase(edge_key(here,goal)^uint64_t(careful(p)?1:homeward(p)?2:0));
        return find_way_out(p,here,8);
    }
    bool on_shared_plate(const Player& p) const {
        if(p.target!=-3||party_switches.empty())return false;
        for(auto slot:party_switches){
            const auto& sw=items[slot];
            if(std::fabs(sw.y-p.y)<1.5f&&std::hypot(sw.x-p.tx,sw.z-p.tz)<1.8f)return true;
        }
        return false;
    }
    bool unlocking_door(const Player& p) const {
        if(p.target!=-3||doors.empty())return false;
        for(auto slot:doors){
            const auto& d=items[slot];
            if(std::fabs(d.y-p.y)<=2.f&&std::hypot(d.x-p.tx,d.z-p.tz)<1.8f)return true;
        }
        return false;
    }
    int steer_walk(Player& p,Cell here,float dx,float dz,bool escape) {
        const float d=std::hypot(dx,dz);
        if(d<0.001f)return -1;
        const float yaw=steering_yaw(),sn=std::sin(yaw),cs=std::cos(yaw);
        const float stride=escape?1.2f:std::min(d,0.72f);
        // Begin separating before contact.
        // In a staggered formation allow for a rear wing coming alongside.
        // Elsewhere keep the blind spot behind us so someone approaching a
        // doorway can't steer the front hero away from it.
        float avoid_x=0,avoid_z=0,avoid_limit=0.45f;
        const auto index=unsigned(&p-pl.data());
        const bool shared_plate=on_shared_plate(p);
        const bool close_goal=shared_plate||unlocking_door(p)||p.pickup>=0||p.target==-8||p.target==-4;
        const bool in_formation=!escape&&!p.motion.tight&&!p.deck&&!p.waiting_for&&
            (p.target==-3||p.target==-4||p.target==-7||p.target==-9)&&p.anchor>=0&&
            std::hypot(p.x-rider_pos[p.anchor].x,p.z-rider_pos[p.anchor].z)<12.f;
        const float rear_margin=p.motion.lane_peers?2.5f:1.5f;
        const float peer_margin=p.motion.lane_peers?2.6f:2.2f;
        const auto lane=p.motion.lane_forward;
        const float offset=dz*lane.x-dx*lane.z;
        const bool recenter=in_formation&&p.motion.crowded_since&&frames-p.motion.crowded_since>=9&&
            frames-p.motion.bearing_since>6&&p.motion.last_step&&frames-p.motion.last_step<=4&&std::fabs(offset)>0.5f;
        for(unsigned j=0;j<4;++j){
            if(&p==&pl[j]||player_state(j)!=PS_PLAY)continue;
            if(shared_plate&&is_human(j))continue;
            const float x=p.x-rider_pos[j].x,z=p.z-rider_pos[j].z;
            const float dist2=x*x+z*z;
            const bool peer=in_formation&&!is_human(j);
            const bool wide_human=brain_on&&!escape&&!p.motion.tight&&!rally.left&&!p.deck&&!p.waiting_for&&!close_goal&&is_human(j);
            if(dist2>=36.f||dist2<0.001f||std::fabs(p.y-rider_pos[j].y)>1.5f||
               x*dx+z*dz>=(peer?rear_margin*d:0.f))continue;
            const float margin=peer?peer_margin:wide_human?(first_person(int(j))?3.0f:2.5f):1.0f;
            const float clearance=std::max(1.5f,contact_distance(index,j)+margin);
            if(dist2>=clearance*clearance)continue;
            if(peer||wide_human){
                const auto& q=rider_pos[j];
                if(q.moving||(use_nav&&nav.ready&&wall_between(p.x,p.y,p.z,q.x,q.y,q.z)))continue;
                avoid_limit=std::max(avoid_limit,wide_human?0.78f:0.72f);
            }
            const float distance=std::sqrt(dist2);
            const float strength=(clearance/distance-1.f)*((peer||wide_human)?1.65f:1.f);
            avoid_x+=x*strength;avoid_z+=z*strength;
            // Directly head-on, repulsion alone points straight backwards.
            // Both heroes pass on the same side relative to their own heading.
            if(!escape&&(int(j)!=p.anchor||wide_human)&&std::fabs(x*dz-z*dx)<0.55f*d){
                const float pass=std::min(1.f,clearance-distance)/d;
                avoid_x-=dz*pass;avoid_z+=dx*pass;
            }
        }
        int best=-1;
        float score=-10.f;
        for(int dir=0;dir<8;++dir){
            const auto v=heading(dir,sn,cs);
            const float vx=v.x,vz=v.z;
            const float alignment=(vx*dx+vz*dz)/d;
            if(escape?alignment>0.6f:alignment<0.3f)continue;
            float merit=escape?-std::fabs(alignment):alignment;
            if(!escape&&p.motion.last_step&&frames-p.motion.last_step<=4){
                const float same=dot(v,p.motion.last);
                // Ride out small changes in the preferred stick sector so heroes walk
                // steadily without refusing 45-degree turns onto bridges or doorways.
                merit+=0.23f*same;
                if(same>0.93f)merit+=frames-p.motion.bearing_since<6?0.34f:0.13f;
                if(recenter)merit+=0.85f*std::copysign(1.f,offset)*(vz*lane.x-vx*lane.z);
            }
            if(escape&&((vx*dz-vz*dx>0)==bool(p.recoveries&1)))merit+=0.1f;
            merit+=std::clamp((vx*avoid_x+vz*avoid_z)*0.4f,-avoid_limit,avoid_limit);
            if(!escape&&frames<p.motion.blocked_until&&dot(v,p.motion.blocked)>0.8f)continue;
            if(merit<=score)continue;
            if(in_formation){
                for(unsigned j=0;j<4;++j)if(j!=index&&(is_comp(j)||(brain_on&&!rally.left&&!close_goal&&is_human(j)))&&player_state(j)==PS_PLAY){
                    const auto& q=rider_pos[j];
                    const float x=q.x-p.x,z=q.z-p.z;
                    if(std::fabs(q.y-p.y)>1.5f||x*vx+z*vz<=0||x*x+z*z>36.f)continue;
                    const float separation=std::hypot(x-vx*1.35f,z-vz*1.35f);
                    const float target_sep=is_human(j)?(first_person(int(j))?5.0f:4.5f):4.f;
                    merit-=std::max(0.f,target_sep-separation)*(is_human(j)?0.24f:0.18f);
                }
                if(merit<=score)continue;
            }
            if(!corridor(p,here,p.x+vx*stride,p.z+vz*stride,here,false))continue;
            if(in_formation&&use_nav&&nav.ready&&__builtin_popcount(companion_mask)>1&&
               against_wall(p.x+vx*stride,p.y,p.z+vz*stride,1.f))merit-=0.65f;
            // Prefer a clear run over a step that just fits. Keep the short
            // step as an option on tight bends and near the path endpoint.
            if(!escape&&d>2.5f&&!room_to_step(p,v,1.85f))merit-=0.35f;
            if(merit<=score)continue;
            best=dir;score=merit;
        }
        // A shove can strand a hero in a corner where every cell-centre
        // edge is blocked. Probe one short escape from the actual foot
        // position. Keep the wall sweep and require continuous level ground.
        if(best<0&&escape&&p.returning&&use_nav&&nav.ready&&!p.deck&&!p.waiting_for){
            const int preferred=stick_for(dx,dz);
            for(int offset:{0,1,-1,2,-2,3,-3,4}){
                const int dir=(preferred+offset+8)%8;
                const float step=(dir&1)?0.85f:1.2f;
                const float vx=(DIR_DZ[dir]*sn-DIR_DX[dir]*cs)*step;
                const float vz=(DIR_DZ[dir]*cs+DIR_DX[dir]*sn)*step;
                auto supported=[&](float t){
                    const int col=column(int(std::floor((p.x+t*vx)/cell)),int(std::floor((p.z+t*vz)/cell)));
                    if(col<0)return false;
                    for(float y:nav.floors[size_t(col)])if(std::fabs(y-p.y)<0.7f)return true;
                    return false;
                };
                if(supported(0.5f)&&supported(1.f)&&!wall_between(p.x,p.y,p.z,p.x+vx,p.y,p.z+vz,true))
                    return dir;
            }
        }
        if(best>=0){
            if(escape){
                p.motion.want_vel=heading(best,sn,cs);
                p.motion.has_want=true;
            }else{
                // Blend continuous 360-degree path tangent + social-force spacing + wall repulsion.
                float rx=dx/d,rz=dz/d;
                const float alen=std::hypot(avoid_x,avoid_z);
                if(alen>0.001f){
                    const float cap=std::min(alen*0.4f,avoid_limit);
                    rx+=avoid_x/alen*cap;rz+=avoid_z/alen*cap;
                }
                if(use_nav&&nav.ready&&!p.deck&&!p.waiting_for){
                    float wx=0,wz=0;
                    for(int k=0;k<8;k+=2){
                        const float ux=float(DIR_DX[k]),uz=float(DIR_DZ[k]);
                        if(wall_between(p.x,p.y,p.z,p.x+1.25f*ux,p.y,p.z+1.25f*uz,true)){wx-=ux*0.35f;wz-=uz*0.35f;}
                    }
                    const float wlen=std::hypot(wx,wz);
                    if(wlen>0.001f){
                        const float wcap=std::min(wlen,0.5f);
                        rx+=wx/wlen*wcap;rz+=wz/wlen*wcap;
                    }
                }
                const float rlen=std::hypot(rx,rz);
                Heading cont=heading(best,sn,cs);
                if(rlen>0.05f&&!recenter){
                    const Heading cand{rx/rlen,rz/rlen};
                    if((frames>=p.motion.blocked_until||dot(cand,p.motion.blocked)<=0.8f)&&
                       corridor(p,here,p.x+cand.x*stride,p.z+cand.z*stride,here,false))
                        cont=cand;
                }
                float speed=(p.path_at+1>=p.path.size()&&!p.focus&&d<1.5f)?std::clamp(d/1.5f,0.35f,1.f):1.f;
                // Ease off when catching a wing in a folded formation.
                // A small speed change preserves the heading through the pass.
                if(in_formation&&p.motion.lane_peers){
                    for(unsigned j=0;j<4;++j)if(p.motion.lane_peers&(1u<<j)){
                        const auto& q=rider_pos[j];
                        const float x=q.x-p.x,z=q.z-p.z;
                        const float room=body_spacing(index,j)+0.5f;
                        if(x*x+z*z<room*room&&x*cont.x+z*cont.z>0.4f&&
                           x*lane.x+z*lane.z>0.6f){
                            speed*=std::clamp(1.f-0.5f*(room-std::hypot(x,z)),0.7f,1.f);
                            break;
                        }
                    }
                }
                p.motion.want_vel={cont.x*speed,cont.z*speed};
                p.motion.has_want=true;
            }
        }
        return best;
    }

    float steering_yaw() const {return GuestView{ram,ram_bytes}.yaw(steer_player);}
    // "Up" on a human's own stick: their pane's camera, or their eye in first
    // person. Neither has to be the camera that steers a companion.
    float stick_yaw(int seat) const {
        return first_person(seat)?gdl::fp::views[seat].yaw.load():GuestView{ram,ram_bytes}.yaw(seat);
    }
    static bool first_person(int seat){return seat>=0&&seat<4&&(gdl::fp::active.load()&gdl::fp::requested.load()&(1u<<seat))!=0;}
    // Within `cosine` of the middle of that seat's first-person view.
    static bool before_eye(int seat,float dx,float dz,float cosine){
        const float yaw=gdl::fp::views[seat].yaw.load();
        return -dx*std::sin(yaw)-dz*std::cos(yaw)>cosine*std::hypot(dx,dz);
    }
    int stick_for(float dx,float dz) const {
        const float yaw=steering_yaw();
        const float fx=-std::sin(yaw),fz=-std::cos(yaw);     // screen "up" on the ground
        const float rx=fz,rz=-fx;                              // screen "right" (the world is left-handed seen from above)
        const float up=dx*fx+dz*fz,right=dx*rx+dz*rz;
        const float angle=std::atan2(right,up);                // 0 = up, clockwise
        int sector=int(std::lround(angle/(3.14159265f/4)));
        return ((sector%8)+8)%8;
    }
    static bool is_exit(const Item &i){return i.cls==9&&i.sub!=0x32;}
    // PlayerPostTimer counts only neutral stick polls on a real exit post.
    int held_exit(unsigned index) const {
        const uint32_t base=r32(G_ITEMS),held=r32(G_PLAYERS+PLAYER_STRIDE*index+P_ON_ITEM);
        if(!ptr(base)||!ptr(held)||held<base||(held-base)%ITEM_STRIDE)return -1;
        const uint32_t slot=(held-base)/ITEM_STRIDE,def=r32(held);
        if(slot>=r32(G_ITEM_COUNT)||!ptr(def)||r32(def)!=9||r32(def+4)==0x32||!r16(held+0xC4))return -1;
        return int(slot);
    }
    static bool solid(const Item &i){return i.cls==2||i.cls==3||i.cls==4||i.cls==10;}
    void choose_target(Player &p) {
        p.guide.clear();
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
        if(exit&&(goal=="finish"||!best||(!explore&&exit_d<12)))best=exit;
        // A projected route through a locked gate is useless without a
        // key. Pick one up on our floor before committing to a long route.
        if(goal=="finish"&&!doors.empty()&&!boss_level()&&
           !r32(G_PLAYERS+PLAYER_STRIDE*unsigned(&p-pl.data())+P_KEYS)){
            float nearest=48.f;
            for(const auto& i:items){
                if(i.cls!=1||i.sub!=2||items_visited.count(i.index)||std::fabs(p.y-i.y)>3)continue;
                const auto av=p.avoid.find(i.index);
                if(av!=p.avoid.end()&&int(frames)<av->second)continue;
                const float d=std::hypot(i.x-p.x,i.z-p.z);
                if(d<nearest&&(!nav.ready||!wall_between(p.x,p.y,p.z,i.x,i.y,i.z,true))){
                    nearest=d;best=&i;
                }
            }
        }
        if(best){p.target=best->index;p.tx=best->x;p.tz=best->z;p.goal_y=best->y;}
        else {p.target=-1;p.tx=p.x+float(int(random()%41)-20);p.tz=p.z+float(int(random()%41)-20);p.goal_y=p.y;}
        p.target_frames=0;p.target_best=1e9f;p.no_progress=0;p.replan_in=0;p.path.clear();
        if(log)log<<seconds()<<" P"<<(&p-pl.data()+1)<<" target "<<p.target<<' '<<(best?best->name:"free")<<" ("<<p.tx<<' '<<p.tz<<") from ("<<p.x<<' '<<p.y<<' '<<p.z<<")\n";
    }
    void companion_stats() {
        for(unsigned i=0;i<4;++i) {
            if(!is_comp(i)||!drive[i])continue;
            CStats &c=cstats[i];const Player &p=pl[i];
            if(p.state==PS_PLAY) {
                ++c.play;
                float hd=1e9f;
                for(unsigned j=0;j<4;++j)if(!is_comp(j)&&player_state(j)==PS_PLAY){
                    const auto& leader=rider_pos[j];
                    hd=std::min(hd,std::hypot(leader.x-p.x,leader.z-p.z));
                }
                if(hd<1e8f&&hd>8)++c.far;
                // One sample per guest logic frame, independent of render rate.
                if(verbose&&log&&hd<1e8f)
                    log<<"ESCORT "<<frames<<' '<<i+1<<' '<<hd<<' '<<p.x<<' '<<p.y<<' '<<p.z
                       <<' '<<p.target<<' '<<p.held<<' '<<p.focus<<' '<<p.recoveries<<' '<<p.hp<<'\n';
                if(c.prev_hp>=0&&p.hp<c.prev_hp-2)c.hp_lost+=c.prev_hp-p.hp;      // hits, not the slow drain
                if(c.prev_hp>=0&&p.hp>c.prev_hp+50)++c.food;
                if(p.hp<150)++c.low;
                if(c.prev_potions>=0&&p.potions>c.prev_potions)c.potions+=uint32_t(p.potions-c.prev_potions);
                c.prev_potions=p.potions;
            }
            if(p.state==PS_CONTINUE&&p.prev_state==PS_CONTINUE&&p.state_frames==1)++c.deaths;
            c.prev_hp=p.state==PS_PLAY?p.hp:-1;
            for(unsigned j=0;j<4;++j) {
                if(is_comp(j))continue;
                const float h=player_state(j)==PS_PLAY?rf(G_PLAYERS+PLAYER_STRIDE*j+P_HEALTH):-1;
                if(i==unsigned(__builtin_ctz(companion_mask))&&c.prev_human[j]>=0&&h>=0&&h<c.prev_human[j]-2)c.human_hp_lost+=c.prev_human[j]-h;
                c.prev_human[j]=h;
            }
        }
        if(log&&frames%900==0)log_companion_stats();
    }
    void log_companion_stats() {
        for(unsigned i=0;i<4;++i)if(is_comp(i)) {
            const CStats &c=cstats[i];
            log<<seconds()<<" COMPANION_STATS P"<<i+1<<" play "<<c.play<<" far "<<c.far<<" hp_lost "<<c.hp_lost<<" human_hp_lost "<<c.human_hp_lost
               <<" deaths "<<c.deaths<<" turbos "<<c.turbos<<" magics "<<c.magics<<" food "<<c.food<<" blocked_shots "<<c.blocked_shots<<" low "<<c.low<<" potions "<<c.potions<<" dodges "<<c.dodges<<" guards "<<c.guards<<" trap_waits "<<c.trap_waits<<'\n'<<std::flush;
        }
    }
    // ---- companion play (runtime/companions.h) --------------------------------
    // Returns true with the buttons in `out`, or false with (p.tx, p.tz) set: walk there on the collision map.
    static bool melee_class(int c){return (c&2)==0;}   // Warrior, Valkyrie, Dwarf, Knight
    bool melee_seat(unsigned seat,int c) const {
        if(const auto* f=gdl::bestiary::active_form(seat))
            return form_tactics?!form_plan(seat,*f).shoots:!f->specialist();
        return melee_class(c);
    }
    static bool food(const Item &i){return i.cls==1&&i.sub==3;}
    // Item scans are spaced 15 ticks apart. A pickup or generator can
    // disappear and its slot be recycled between the scan and a decision.
    bool current_item(const Item& i) const {
        const auto it=i.record;
        return unsigned(i.index)<r32(G_ITEM_COUNT)&&it==r32(G_ITEMS)+ITEM_STRIDE*i.index&&
               !(r16(it+0xAC)&0x100)&&!(r16(it+0xB5)&0xff)&&
               r32(it)==i.definition&&r32(it+4)==i.node&&
               int(r32(i.definition))==i.cls&&int(r32(i.definition+4))==i.sub;
    }
    bool kept_for_humans(const Item &i,const Player &p) const {
        return i.cls==1&&(i.index!=p.pickup||(i.sub!=3&&i.sub!=4));
    }
    // Give every nearby human a chance to take a drop. Count only continuous
    // opportunities, so time spent fighting or elsewhere on the map doesn't count.
    bool passed_over(const Item &i,const Player &p,float d) {
        const size_t slot=size_t(i.index);
        if(slot>=loot_offers.size())loot_offers.resize(slot+1);
        auto &offer=loot_offers[slot];
        if(samples-offer.seen>1||offer.record!=i.record||offer.definition!=i.definition||
           offer.node!=i.node||offer.sub!=i.sub){
            offer={i.record,i.definition,i.node,frames,frames,i.sub};
        }
        offer.seen=samples;
        unsigned nearby=0;
        bool shared_claimed=false,claimed=false;
        for(unsigned j=0;j<4;++j)if(is_human(j)&&player_state(j)==PS_PLAY){
            const auto& q=rider_pos[j];
            if(std::fabs(q.y-i.y)>=3.f)continue;
            const float gap=std::hypot(q.x-i.x,q.z-i.z);
            const float hp=rf(G_PLAYERS+PLAYER_STRIDE*j+P_HEALTH);
            if(food(i)&&hp<=p.hp&&gap<d+2.f)claimed=true;
            if(gap>4.f)continue;
            nearby|=1u<<j;
            // Renew the offer as a player moves toward the pickup. Accumulate
            // small steps while ignoring tiny position jitter.
            if(gap+0.05f<offer.distance[j]){
                offer.approached=offer.since=frames;
                offer.distance[j]=gap;
            }else if(gap>offer.distance[j])offer.distance[j]=gap;
            if(gap<1.75f||hp<tactics.retreat_health)shared_claimed=true;
        }
        if(nearby!=offer.nearby||shared_claimed)offer.since=frames;
        offer.nearby=nearby;
        claimed|=shared_claimed;
        // An emergency meal can skip the 1.5 s wait unless someone is
        // actively reaching for it. Keep that claim between their steps.
        const bool urgent=food(i)&&p.hp<tactics.retreat_health;
        if(urgent&&offer.approached&&frames-offer.approached<6)return false;
        return nearby&&!claimed&&(urgent||frames-offer.since>=45);
    }
    // Things a shot ends at for nothing (ItemIsHittable): chests, signs, rocks.
    // Barrels, generators and cracked walls give way, food cannot be hit, and
    // most other class 10 items are invisible regions.
    bool ends_shots(const Item& i) const {
        if(i.cls==2)return i.sub<0x2B||i.sub>0x2D;
        if(i.cls!=10)return false;
        if(i.sub==0x29)return r16(i.record+0xC6)>0;
        return i.sub!=0x1E&&i.sub!=0x28&&(i.sub<0x2A||i.sub>0x2D)&&i.sub!=0x31&&(i.sub<0x33||i.sub>0x35);
    }
    // Predict a shot from a possible firing position using the same collision
    // rules as a real attack. Only the current position has a touched item.
    struct ShotOrigin {
        float x,y,z;
        const Player* player=nullptr;
        ShotOrigin(const Player& p):x(p.x),y(p.y),z(p.z),player(&p){}
        ShotOrigin(float x,float y,float z):x(x),y(y),z(z){}
    };
    // Would a shot from the hero to (tx,tz) meet the item first? Judged by the
    // shape the game tests, a cylinder or a box, grown by the missile. The
    // last stretch is the target's own body.
    bool stops_shot(const Item& i,const ShotOrigin& p,float tx,float tz) const {
        if(std::fabs(i.y-p.y)>3.f)return false;
        float dx=tx-p.x,dz=tz-p.z;
        const float len=std::hypot(dx,dz),part=len>1.5f?(len-1.5f)/len:0.f;
        if(part<=0.f)return false;
        dx*=part;dz*=part;
        const float ox=p.x-i.x,oz=p.z-i.z,rad=i.r+0.5f;
        const float t=std::clamp(-(ox*dx+oz*dz)/(dx*dx+dz*dz),0.f,1.f),x=ox+t*dx,z=oz+t*dz;
        if(t<=0.f||x*x+z*z>=rad*rad)return false;
        if(r16(i.definition+8)!=3)return current_item(i);
        const float ax=rf(i.record+0x08),az=rf(i.record+0x10);
        float in=0.f,out=1.f;
        const auto slab=[&](float o,float d,float half){
            if(std::fabs(d)<1e-4f)return std::fabs(o)<half;
            const float a=(-half-o)/d,b=(half-o)/d;
            in=std::max(in,std::min(a,b));out=std::min(out,std::max(a,b));
            return in<out;
        };
        return slab(ox*ax+oz*az,dx*ax+dz*az,rf(i.definition+0x14)+0.5f)&&
               slab(oz*ax-ox*az,dz*ax-dx*az,rf(i.definition+0x18)+0.5f)&&current_item(i);
    }
    // A hit sets a potion on the ground off: a weak blast, and nobody gets it.
    bool potion_in_line(const ShotOrigin& p,float tx,float tz) const {
        for(size_t slot:potion_slots)if(stops_shot(items[slot],p,tx,tz))return true;
        return false;
    }
    // How far inside the ground a trap strikes this body stands; below 0 outside.
    static float trap_depth(const Trap& t,float x,float y,float z,float body) {
        if(std::fabs(y-t.y)>t.high+body)return -100.f;
        const float dx=x-t.x,dz=z-t.z;
        if(!t.box)return t.reach+body-std::hypot(dx,dz);
        return body+std::min(t.a-std::fabs(dx*t.along.x+dz*t.along.z),t.b-std::fabs(dz*t.along.x-dx*t.along.z));
    }
    // 2 out, 1 out again before anyone is past it, 0 time enough. It rests for
    // 0.7 to 2 seconds and stays out for about one; most give no warning.
    int trap_state(const Trap& t) const {
        const int flags=uint16_t(r16(t.record+0xAC));
        if(r32(t.record)!=t.definition||flags==0xFFFF||!(flags&1)||!(flags&0x4040))return 0;
        const int shown=r16(t.record+0xB0)&0xFF;
        if(shown==2||shown==4)return 2;
        return shown==1||(shown==0&&r16(t.record+0xAE)<26)?1:0;   // the timer counts 60 a second
    }
    float trap_body(unsigned index) const {return std::max(1.5f,0.5f*body_spacing(index,index))+0.15f;}
    bool clear_of_traps(float x,float y,float z,float body) const {
        for(const auto& t:traps)if(trap_depth(t,x,y,z,body)>0.f)return false;
        return true;
    }
    // Would this step lead under a trap that is out, or comes out too soon?
    // Once under one the quickest way is on.
    bool trap_ahead(const Player& p,unsigned index,Heading v) const {
        const float body=trap_body(index);
        for(const auto& t:traps){
            const float now=trap_depth(t,p.x,p.y,p.z,body);
            if(now>0.f||now<-1.f)continue;
            if((trap_depth(t,p.x+0.5f*v.x,p.y,p.z+0.5f*v.z,body)>0.f||trap_depth(t,p.x+v.x,p.y,p.z+v.z,body)>0.f)&&trap_state(t))
                return true;
        }
        return false;
    }
    // Does the straight way there cross ground that traps strike?
    bool crosses_trap(float ax,float az,float bx,float bz) const {
        if(nav.trapped.empty())return false;
        const int n=int(std::ceil(std::hypot(bx-ax,bz-az)/0.7f));
        for(int i=1;i<=n;++i){
            const int col=column(int(std::floor((ax+(bx-ax)*float(i)/float(n))/cell)),int(std::floor((az+(bz-az)*float(i)/float(n))/cell)));
            if(col>=0&&size_t(col)<nav.trapped.size()&&nav.trapped[size_t(col)])return true;
        }
        return false;
    }
    void mark_traps() {
        if(!nav.ready||(traps.empty()&&nav.trapped.empty()))return;
        nav.trapped.assign(traps.empty()?0:size_t(nav.w)*size_t(nav.h),0);
        for(const auto& t:traps){
            const float wide=t.reach+1.65f;
            const auto from=[&](float mid,int first,int n){return int(std::clamp(std::floor((mid-wide)/cell),float(first),float(first+n)));};
            const auto to=[&](float mid,int first,int n){return int(std::clamp(std::floor((mid+wide)/cell),float(first-1),float(first+n-1)));};
            for(int z=from(t.z,nav.z0,nav.h),z1=to(t.z,nav.z0,nav.h);z<=z1;++z)
                for(int x=from(t.x,nav.x0,nav.w),x1=to(t.x,nav.x0,nav.w);x<=x1;++x)
                    if(const int col=column(x,z);col>=0&&trap_depth(t,(x+0.5f)*cell,t.y,(z+0.5f)*cell,1.65f)>0.f)
                        nav.trapped[size_t(col)]=1;
        }
    }
    // A monster in the way stops a hero as a wall does, and holds him under the trap.
    bool foe_bars(const Player& p,Heading v,float far) const {
        for(const auto& e:enemies){
            if(e.critter||e.generator>=0)break;
            const float x=e.x-p.x,z=e.z-p.z,on=x*v.x+z*v.z;
            if(on>0.f&&on<far+e.r+0.9f&&std::fabs(x*v.z-z*v.x)<e.r+0.9f&&std::fabs(e.y-p.y)<3.f)return true;
        }
        return false;
    }
    // The shortest open way off ground that traps strike, or -1.
    int way_off_trap(const Player& p,unsigned index) {
        const float body=trap_body(index),yaw=steering_yaw(),sn=std::sin(yaw),cs=std::cos(yaw);
        int best=-1;float cost=1e9f;
        for(int dir=0;dir<8;++dir){
            if(frames<p.motion.hop_shut_until&&(p.motion.hop_shut>>dir&1))continue;
            const auto v=heading(dir,sn,cs);
            float far=0;
            for(float s=0.7f;s<=4.3f&&far<=0.f;s+=0.7f)if(clear_of_traps(p.x+s*v.x,p.y,p.z+s*v.z,body))far=s;
            if(far<=0.f)continue;
            float price=far;
            if(p.motion.last_step&&frames-p.motion.last_step<=2)price-=0.6f*dot(v,p.motion.last);
            if(!polite_step(p,index,v))price+=3.f;
            if(foe_bars(p,v,far))price+=3.f;
            if(price>=cost||(use_nav&&nav.ready&&!room_to_step(p,v,far)))continue;
            best=dir;cost=price;
        }
        return best;
    }
    // Nobody rests or fights on ground a trap is about to strike. Walking
    // through is fine: the step onto it waits for the right moment (commit_step).
    uint32_t mind_traps(Player& p,unsigned index,uint32_t buttons) {
        if(traps.empty()||p.deck||p.waiting_for||getting_up(index))return buttons;
        const float body=trap_body(index);
        bool under=false,due=false;
        for(const auto& t:traps)if(trap_depth(t,p.x,p.y,p.z,body)>0.f){under=true;due|=trap_state(t)>0;}
        const auto move=buttons&(LEFT|RIGHT|UP|DOWN);
        if(!under||(!due&&buttons)||(buttons&MAGIC))return buttons;
        if(move&&!(buttons&FIGHT)){
            int dir=0;
            while(dir<8&&DIR_BUTTONS[dir]!=move)++dir;
            if(dir<8){
                const auto v=heading(dir);
                for(float s=0.7f;s<=2.9f;s+=0.7f)if(clear_of_traps(p.x+s*v.x,p.y,p.z+s*v.z,body)&&!foe_bars(p,v,s))return buttons;
            }
        }
        int dir=way_off_trap(p,index);
        // Something the map does not show can bar the way (the trap's own housing, desert-c1): then another one.
        // A body thrown about by the fire itself does not count.
        auto& m=p.motion;
        if(dir!=m.hop_dir||frames-m.hop>2||std::hypot(p.x-m.hop_x,p.z-m.hop_z)>0.3f||
           r32(G_PLAYERS+PLAYER_STRIDE*index+P_ACTION)==104u){
            m.hop_dir=dir;m.hop_since=frames;m.hop_x=p.x;m.hop_z=p.z;
        }else if(dir>=0&&frames-m.hop_since>=8){
            if(frames>=m.hop_shut_until)m.hop_shut=0;
            m.hop_shut|=1<<dir;m.hop_shut_until=frames+150;
            dir=m.hop_dir=way_off_trap(p,index);m.hop_since=frames;
        }
        if(dir<0)return buttons;
        p.motion.has_want=false;p.motion.hop=frames;
        return DIR_BUTTONS[dir];
    }
    // Arrows, fireballs and poison clouds that can hurt a hero (effect slots, src/game/effects.h).
    struct Shot {
        float x,y,z,vx,vy,vz,fall,reach,left,harm;bool cloud;
        float height(float t) const {return y+t*(vy-0.5f*fall*t);}
    };
    std::vector<Shot> shots;
    // The ring of a blast: a barrel, a bomb, a monster with a fuse (effects.c, "ending area"). It starts at a third
    // of its size with full force and has none left when it is there.
    struct Blast {
        float x,y,z,size,harm,left,span;
        // What it costs a hero (rx, rz) off its middle who goes on at (vx, vz) units a second, and when.
        float toll(float rx,float rz,float vx,float vz,float body,float& when) const {
            for(float t=0;t<left;t+=1.f/30.f){
                const float f=(left-t)/span;
                if(f<=0.33f)break;
                if(f<=1.05f&&std::hypot(rx+t*vx,rz+t*vz)<=size*(1.33f-f)+body){when=t;return harm*std::min(1.f,1.5f*(f-0.33f));}
            }
            return 0.f;
        }
    };
    std::vector<Blast> blasts;
    void read_shots() {
        shots.clear();blasts.clear();
        const float now=rf(0x8021CF4Cu);
        for(uint32_t i=0,n=std::min(r32(0x8021CF88u),48u);i<n;++i){
            const uint32_t e=0x8022D610u+0xD8u*i;
            Shot s;
            s.left=rf(e+0x54)-now;s.harm=rf(e+0x98);
            if(!(s.left>0.f)||!(r32(e+0x50)&1u)||!(s.harm>2.f))continue;
            if((r32(e+0x50)&0x230u)==0x20u){
                Blast b{0,0,0,rf(e+0xA4),s.harm,s.left,rf(e+0x58)-rf(e+0x68)};
                // A ring lasts under a second. The clock of a stale record would keep toll() counting for ever.
                if(b.size>0.f&&b.harm>5.f&&b.span>0.1f&&b.left<10.f&&node_position(r32(e),b.x,b.y,b.z))blasts.push_back(b);
                continue;
            }
            s.vx=rf(e+0x6C);s.vy=rf(e+0x70);s.vz=rf(e+0x74);s.cloud=r32(e+0x4C)==0x15u;
            s.fall=r32(e+0x50)&0x40000000u?0.f:rf(e+0x8C);      // arrows drop; a homing shot has its speed there
            // A cloud grows to its area while it thins, and is harmless in its last third.
            if(s.cloud?s.left<1.4f:s.vx*s.vx+s.vz*s.vz<25.f)continue;
            if(!node_position(r32(e),s.x,s.y,s.z))continue;
            s.reach=s.cloud?rf(e+0xA4):std::clamp(rf(e+0x84),0.2f,2.f);
            shots.push_back(s);
        }
    }
    // A monster with a fuse is upon us: its blast takes fifty points of who touches it.
    bool fuse_at_hand(const Player& p) const {
        for(const auto& e:enemies){
            if(e.critter||e.generator>=0)break;
            if(e.fuse&&e.action==4&&std::fabs(e.y-p.y)<4.f&&std::hypot(e.x-p.x,e.z-p.z)<6.f&&
               (!use_nav||!nav.ready||!wall_between(p.x,p.y,p.z,e.x,e.y,e.z)))return true;
        }
        return false;
    }
    // A step to the side lets most arrows pass and leads out of a poison cloud. From the ring of a blast one can
    // run. Too late for it: the guard (Turbo alone) pays for the hit out of the gauge.
    uint32_t mind_shots(Player& p,unsigned index,uint32_t buttons) {
        if(tactics.dodge<=0.f||p.deck||p.waiting_for||getting_up(index)||(buttons&(MAGIC|TURBO)))return buttons;
        const auto self=G_PLAYERS+PLAYER_STRIDE*index,doing=r32(self+P_ACTION_CLASS);
        if(p.rage>=25.f&&doing<2&&fuse_at_hand(p)){++cstats[index].guards;p.motion.has_want=false;return TURBO;}
        if(shots.empty()&&blasts.empty())return buttons;
        // Trading blows, the lost swing costs more than an arrow.
        const bool busy=(buttons&FIGHT)&&!p.motion.on_the_run&&melee_seat(index,int(r32(self+8)&7));
        // Half as fast while a throw winds up, rooted while it leaves the hand.
        const bool winding=(buttons&FIGHT)&&r32(self+P_ACTION)-0x4Au<2u;
        const float pace=doing<2?9.f:6.8f*std::clamp(rf(self+P_SPEED_FACTOR),0.f,1.f),body=rf(self+P_PROBE_R)>0.5f?rf(self+P_PROBE_R):1.5f;
        float when=0;       // until it is nearest
        const auto depth=[&](const Shot& s,Heading v){      // into the body, going that way
            const float rx=p.x-s.x,rz=p.z-s.z,ux=pace*v.x-s.vx,uz=pace*v.z-s.vz;
            when=s.cloud?0.4f:std::clamp(-(rx*ux+rz*uz)/std::max(1.f,ux*ux+uz*uz),0.f,std::min(s.left,0.8f));
            const float up=s.height(when)-p.y;
            return up<(s.cloud?-4.f:-1.f)||up>5.f?0.f:std::max(0.f,s.reach+body+0.45f-std::hypot(rx+when*ux,rz+when*uz));
        };
        const auto move=buttons&(LEFT|RIGHT|UP|DOWN);
        Heading want;
        for(int dir=0;dir<8;++dir)if(DIR_BUTTONS[dir]==move)want=heading(dir);
        float deep=0,harm=0,soon=1;
        bool fog=false;
        // The ring passes a hero once, and leaves alone whoever was struck a moment ago.
        const bool sore=rf(0x8021CF58u)<rf(self+0x874);
        const auto burn=[&](Heading v){
            float sum=0;
            if(!sore)for(const auto& b:blasts)if(std::fabs(b.y-p.y)<=4.5f)sum+=b.toll(p.x-b.x,p.z-b.z,pace*v.x,pace*v.z,body,when);
            return sum;
        };
        const float scorch=burn(want);
        if(scorch>3.f){deep+=0.1f*scorch;harm+=0.5f*scorch;soon=std::min(soon,when);}
        for(const auto& s:shots){
            const float d=busy&&!s.cloud?0.f:depth(s,want);
            // Along its own way: many a wall that hides the shooter is too low to stop it.
            if(d<=0.f||(!s.cloud&&use_nav&&nav.ready&&wall_between(s.x,s.y-2.f,s.z,
                s.x+when*s.vx,s.height(when)-2.f,s.z+when*s.vz)))continue;
            deep+=d;harm+=s.harm;soon=std::min(soon,when);fog|=s.cloud;
        }
        if(deep<=0.f)return buttons;
        int best=8;
        float cost=fog?deep-0.3f:std::min(0.6f,deep-0.3f);
        if(pace>0.f)for(int dir=move?-1:0;dir<8;++dir){     // -1: stand
            const auto v=dir<0?Heading{}:heading(dir);
            float price=0.1f*(1.f-dot(v,want))+0.1f*burn(v);
            for(const auto& s:shots)if(!busy||s.cloud)price+=depth(s,v);
            if(price<cost&&dir>=0&&!polite_step(p,index,v))price+=1.f;
            if(price>=cost||(dir>=0&&((!traps.empty()&&!clear_of_traps(p.x+1.2f*v.x,p.y,p.z+1.2f*v.z,trap_body(index)))||
               (use_nav&&nav.ready&&!room_to_step(p,v,1.2f)))))continue;
            best=dir;cost=price;
        }
        if(best<8){
            ++cstats[index].dodges;
            p.motion.has_want=false;p.motion.hop=frames;
            // A throw let go early would fly at half its speed: it winds up on the way.
            return (best<0?0u:DIR_BUTTONS[best])|(winding?FIGHT:0u);
        }
        if(doing<2&&!busy&&soon<0.3f&&p.rage>=harm){++cstats[index].guards;p.motion.has_want=false;return TURBO;}
        return buttons;
    }
    // Would its blast hurt a hero? It grows to 6 units, a poison cloud to 8,
    // weaker towards the rim, and reaches for the body.
    bool explosive_near_player(const Item& i) const {
        const float radius=i.sub==0x2D?8.5f:7.f;
        for(unsigned j=0;j<4;++j)if(player_state(j)==PS_PLAY){
            const auto& q=rider_pos[j];
            if(std::fabs(q.y-i.y)<=3.f&&std::hypot(q.x-i.x,q.z-i.z)<radius)return true;
        }
        return false;
    }
    // The game turns an attack to the nearest thing within 45 degrees and takes
    // an explosive barrel for a tenth nearer than it is (PlayerTargetFront,
    // ItemAimAssist). So one beside the line goes off just the same. What a hero touches
    // it strikes up to 60 degrees off, whatever else stands in front, at any distance d.
    bool sets_off_barrel(float px,float py,float pz,uint32_t touched,Heading v,float d) const {
        for(size_t slot:explosive_slots){
            const auto& i=items[slot];
            const bool held=i.record==touched;
            const float x=i.x-px,z=i.z-pz,far=std::hypot(x,z);
            if((!held&&0.9f*far>=d)||std::fabs(i.y-py)>6.f||x*v.x+z*v.z<(held?0.45f:0.707f+0.0098f*far)*far)continue;
            if(!(r16(i.record+0xAC)&1)&&!(r16(i.record+0xB0)&0xff)&&explosive_near_player(i)&&hittable_item(i))return true;
        }
        return false;
    }
    bool barrel_draws_fire(const ShotOrigin& p,float tx,float tz) const {
        if(explosive_slots.empty())return false;
        const float dx=tx-p.x,dz=tz-p.z,d=std::max(0.01f,std::hypot(dx,dz));
        const auto touched=p.player?r32(G_PLAYERS+PLAYER_STRIDE*uint32_t(p.player-pl.data())+0x838):0u;
        return sets_off_barrel(p.x,p.y,p.z,touched,{dx/d,dz/d},d)||sets_off_barrel(p.x,p.y,p.z,touched,heading(stick_for(dx,dz)),d);
    }
    // Go round a target to where no barrel draws the blow: the shorter way, and away from the barrel.
    bool round_barrel(Player& p,unsigned index,const Enemy& tgt,float hx,float hz,float limit) const {
        const float dx=p.x-tgt.x,dz=p.z-tgt.z,d=std::max(0.5f,std::hypot(dx,dz)),far=std::max(d,(tgt.generator>=0?1.f:tgt.r)+2.f);
        for(int step=2;step<=9;++step){
            float best=3.f;
            for(const float side:{1.f,-1.f}){
                const float a=side*0.349f*float(step),sn=std::sin(a),cs=std::cos(a);
                const float ux=(dx*cs-dz*sn)/d,uz=(dx*sn+dz*cs)/d,x=tgt.x+far*ux,z=tgt.z+far*uz;
                float clear=1e9f;
                for(size_t slot:explosive_slots){
                    const auto& i=items[slot];
                    const float wx=x-p.x,wz=z-p.z,ix=i.x-p.x,iz=i.z-p.z,now=std::hypot(ix,iz);
                    const float t=std::clamp((ix*wx+iz*wz)/std::max(0.01f,wx*wx+wz*wz),0.f,1.f);
                    if(std::hypot(ix-t*wx,iz-t*wz)<std::min(2.6f,now-0.2f))clear=0;       // not through it
                    clear=std::min(clear,std::hypot(i.x-x,i.z-z));
                }
                if(clear<=best||std::hypot(x-hx,z-hz)>limit||sets_off_barrel(x,p.y,z,0,{-ux,-uz},far)||
                   sets_off_barrel(x,p.y,z,0,heading(stick_for(-ux,-uz)),far))continue;
                bool free=true;
                for(unsigned j=0;j<4;++j)if(j!=index&&player_state(j)==PS_PLAY)
                    free=free&&std::hypot(rider_pos[j].x-x,rider_pos[j].z-z)>contact_distance(index,j)+0.3f;
                if(free&&use_nav&&nav.ready){
                    const int col=column(int(std::floor(x/cell)),int(std::floor(z/cell)));
                    free=false;
                    if(col>=0&&!wall_between(x,p.y,z,tgt.x,tgt.y,tgt.z))
                        for(const float f:nav.floors[size_t(col)])free|=std::fabs(f-p.y)<1.5f;
                }
                if(free){best=clear;p.target=-4;p.tx=x;p.tz=z;p.goal_y=p.y;}
            }
            if(best>3.f)return true;
        }
        return false;
    }
    // The last word on a blow or a throw: it goes where the stick points, or else where the hero looks.
    bool strikes_barrel(const Player& p,uint32_t buttons) const {
        if(explosive_slots.empty()||(buttons&(FIGHT|TURBO))!=FIGHT)return false;
        const auto move=buttons&(LEFT|RIGHT|UP|DOWN);
        const float fl=std::max(0.01f,std::hypot(p.face_x,p.face_z));
        Heading v{p.face_x/fl,p.face_z/fl};
        for(int dir=0;dir<8;++dir)if(move&&DIR_BUTTONS[dir]==move)v=heading(dir);
        float first=30.f;
        for(const auto& e:enemies){
            const float x=e.x-p.x,z=e.z-p.z,d=std::hypot(x,z);
            if(d<first&&std::fabs(e.y-p.y)<=8.f&&x*v.x+z*v.z>=(0.707f+0.0098f*d)*d)first=d;
        }
        return sets_off_barrel(p.x,p.y,p.z,r32(G_PLAYERS+PLAYER_STRIDE*uint32_t(&p-&pl[0])+0x838),v,first);
    }
    bool shot_obstructed(const ShotOrigin& p,float tx,float tz,bool melee_close=false) const {
        if(barrel_draws_fire(p,tx,tz)||potion_in_line(p,tx,tz))return true;
        for(size_t slot:prop_slots){
            const auto& i=items[slot];
            if(i.cls==7?(r16(i.record+0xAC)&1)||(r16(i.record+0xB0)&0xff):melee_close)continue; // door opened
            if(stops_shot(i,p,tx,tz))return true;
        }
        return false;
    }
    // Golems, gargoyles and bosses. Every other monster's radius is 0.75 to 2.0,
    // the weakest included, so a radius says nothing about them.
    static bool big_foe(const Enemy& e){return e.critter||(e.generator<0&&e.r>=2.5f);}
    // Is Fight+Turbo worth the gauge, and looking which way? -1: not now, 8: as we look, 0 to 7: turn to that
    // stick direction first. The gauge alone picks the tier, so count whom its blast would really hurt (tactics.h):
    // from 30 those at arm's length, from 60 all within ten units or so, at 100 those near and in the wide wave
    // ahead. With somebody of ours straight ahead it becomes a grab from 60 on: look past them.
    int turbo_look(const Player& p,int cls,bool pressed) const {
        int tier=gdl::bestiary::turbo_tier(p.rage),look=-1;
        if(tier==2&&boss_level())tier=1;
        const float fl=std::hypot(p.face_x,p.face_z);
        if(!tier||fl<0.1f)return -1;
        // The second tier waits for one more: it reaches far, more may be coming. A full gauge gains
        // nothing by waiting. Two of the weakest are cheaper to strike down.
        const int many=std::max(2,int(tactics.turbo_crowd)),want=pressed?2:tier==2?many:std::max(2,many-1);
        std::array<gdl::bestiary::Near,ENEMY_COUNT> near_us{};
        for(const bool walls:{false,true}){      // look for walls only once the number would do
            size_t n=0;
            for(const auto& e:enemies){
                if(e.critter||e.generator>=0||n==near_us.size())break;
                const float dx=e.x-p.x,dz=e.z-p.z;
                if(std::fabs(e.y-p.y)>3.f||dx*dx+dz*dz>14.f*14.f||!can_target(p,e))continue;
                if(walls&&use_nav&&nav.ready&&wall_between(p.x,p.y,p.z,e.x,e.y,e.z))continue;
                near_us[n++]={dx,dz,e.r,target_life(e.id,0)};
            }
            const auto caught=[&](Heading v)->float{
                if(p.rage>=55.f&&partner_towards(p,v))return -1.f;
                const auto y=gdl::bestiary::turbo_yield(cls&7,tier,v.x,v.z,near_us.data(),n);
                return y.foes<want||(y.foes<many&&y.life<30.f&&!pressed)?-1.f:float(y.foes);
            };
            const Heading now{p.face_x/fl,p.face_z/fl};
            look=-1;
            float best=-1.f;
            if(const float y=caught(now);y>=0.f){look=8;best=y+1.5f;}      // a turn takes a moment
            if(form_rage(p)>=60.f)for(int dir=0;dir<8;++dir){
                const auto v=heading(dir);
                if(const float y=caught(v);y>=0.f&&y+0.5f*dot(v,now)>best){look=dir;best=y+0.5f*dot(v,now);}
            }
            if(look<0)return -1;
        }
        return look;
    }
    // One of ours in the reach of a grab if we looked that way (PlayerPartnerAhead, with a little room).
    bool partner_towards(const Player& p,Heading v) const {
        for(unsigned j=0;j<4;++j)if(&p!=&pl[j]&&player_state(j)==PS_PLAY){
            const float x=rider_pos[j].x-p.x,z=rider_pos[j].z-p.z,d=std::hypot(x,z);
            if(std::fabs(rider_pos[j].y-p.y)<=3.5f&&d<=5.5f&&x*v.x+z*v.z>=0.56f*d)return true;
        }
        return false;
    }
    // The blast sets barrels off too.
    bool turbo_near_barrel(const Player& p) const {
        const float area=p.rage>=100?8.f:p.rage>=60&&!boss_level()?12.f:5.f;
        for(size_t slot:explosive_slots){
            const auto& i=items[slot];
            if(std::hypot(i.x-p.x,i.z-p.z)<area+1.f&&std::fabs(i.y-p.y)<5.f&&!(r16(i.record+0xAC)&1)&&
               !(r16(i.record+0xB0)&0xff)&&explosive_near_player(i)&&hittable_item(i))return true;
        }
        return false;
    }
    // ---- Bestiary bodies: what runtime/bestiary/tactics.h needs to know ----
    gdl::bestiary::Tracks tracks;   // how the monsters move
    bool form_tactics=true;
    float game_time() const {return rf(0x8021CF58u);}
    gdl::bestiary::Plan form_plan(unsigned seat,const gdl::bestiary::Form& f) const {
        return gdl::bestiary::plan(f,gdl::bestiary::lasts(gdl::bestiary::loaded_until[seat],game_time(),gdl::bestiary::loaded_time));
    }
    // Player shots go through heroes, but for a few levels (MissileLaunch, level flags 1 and 2).
    bool shots_hurt_heroes() const {return (r32(r32(G_LEVEL_RECORD))&3u)!=0;}
    // A hero in the line of fire or, for a bomb, near where it goes off.
    bool hero_in_fire(const ShotOrigin& p,unsigned index,const gdl::bestiary::Plan& plan,const Enemy& e,bool humans) const {
        const float dx=e.x-p.x,dz=e.z-p.z,len=std::max(0.01f,std::hypot(dx,dz));
        for(unsigned j=0;j<4;++j){
            if(j==index||player_state(j)!=PS_PLAY||(humans&&is_comp(j))||std::fabs(rider_pos[j].y-e.y)>4.f)continue;
            const float x=rider_pos[j].x-p.x,z=rider_pos[j].z-p.z,along=(x*dx+z*dz)/len;
            if(plan.blast>0.f?std::hypot(x-dx,z-dz)<plan.blast+1.5f:along>0.5f&&along<len&&std::fabs(x*dz-z*dx)<1.2f*len)return true;
        }
        return false;
    }
    // A bomb is lobbed (MissileAimArc: gravity 35, the enemies' bomb flies 20 units a second): over
    // chests, potions and barrels near the thrower, not over what stands at the target's feet.
    bool lob_obstructed(const ShotOrigin& p,unsigned index,const Enemy& e) const {
        if(barrel_draws_fire(p,e.x,e.z))return true;
        const float dx=e.x-p.x,dz=e.z-p.z,len=std::max(0.01f,std::hypot(dx,dz)),apex=35.f/3200.f*len*len;
        const uint32_t pdata=r32(0x80226C30u+4*index);
        const float hand=p.y+2.5f+(ptr(pdata)?rf(pdata+0x5Cu):0.f);      // PlayerData +0x58: where it lets go
        const auto stops=[&](const Item& i){
            if(!stops_shot(i,p,e.x,e.z))return false;
            const float ax=rf(i.record+0x08),az=rf(i.record+0x10),ux=dx/len,uz=dz/len;
            const float at=((i.x-p.x)*ux+(i.z-p.z)*uz)/len,half=0.3f/len+(r16(i.definition+8)!=3?i.r:
                std::fabs(ux*ax+uz*az)*rf(i.definition+0x14)+std::fabs(uz*ax-ux*az)*rf(i.definition+0x18))/len;
            for(const float side:{at-half,at+half}){
                const float t=std::clamp(side,0.f,1.f),y=hand+(e.y+1.f-hand)*t+4.f*apex*t*(1.f-t);
                if(y-rf(i.record+0x4C)<rf(i.definition+0x10)+0.5f)return true;
            }
            return false;
        };
        for(size_t slot:potion_slots)if(stops(items[slot]))return true;
        for(size_t slot:prop_slots)if(items[slot].cls==7?shut_item(items[slot])&&stops_shot(items[slot],p,e.x,e.z):stops(items[slot]))return true;
        return false;
    }
    bool shut_item(const Item& i) const {return !(r16(i.record+0xAC)&1)&&!(r16(i.record+0xB0)&0xff);}
    // Look past cover before turning to face the target. Turning moves a
    // hero forward, undoing a blind sidestep every few frames. Try both
    // sides and reject points that would put the shot or the walk at risk.
    bool line_up_shot(Player& p,unsigned index,const Enemy& e,const gdl::bestiary::Plan& plan,
                      float range,float least,float limit){
        if(!brain_on||!use_nav||!nav.ready||p.anchor<0||p.anchor>=4||p.deck||p.waiting_for||e.fuse)return false;
        const float dx=e.x-p.x,dz=e.z-p.z,d=std::hypot(dx,dz);
        if(d<1.f||std::fabs(e.y-p.y)>3.f)return false;
        const auto& leader=rider_pos[p.anchor];
        const float radius=e.generator>=0?1.f:e.r;
        const Cell here=cell_of(p.x,p.z,p.y);
        const auto clear=[&](const ShotOrigin& q){
            const float gap=std::hypot(e.x-q.x,e.z-q.z)-radius;
            const Cell at=cell_of(q.x,q.z,q.y);
            if(gap<least||gap>range||std::hypot(q.x-leader.x,q.z-leader.z)>limit||
               std::fabs(q.y-e.y)>3.f||std::fabs(q.y-p.y)>1.25f||closed_column(cell_x(at),cell_z(at),q.y)||
               !clear_of_traps(q.x,q.y,q.z,trap_body(index))||crosses_trap(p.x,p.z,q.x,q.z))return false;
            for(unsigned j=0;j<4;++j)if(j!=index&&player_state(j)==PS_PLAY){
                const auto& mate=rider_pos[j];
                if(std::fabs(q.y-mate.y)<2.f&&std::hypot(mate.x-q.x,mate.z-q.z)<contact_distance(index,j)+.5f)return false;
            }
            if(brushes_human(p,q.x-p.x,q.z-p.z,true)||(shots_hurt_heroes()&&hero_in_fire(q,index,plan,e,false)))return false;
            if(plan.blast>0.f?lob_obstructed(q,index,e):shot_obstructed(q,e.x,e.z))return false;
            return !wall_between(q.x,q.y,q.z,e.x,e.y,e.z)&&corridor(p,here,q.x,q.z,at,true,true);
        };
        auto& spot=p.motion.spot;
        const auto walk=[&]{
            p.target=-4;p.tx=spot.x;p.tz=spot.z;p.goal_y=spot.y;
            return true;
        };
        if(spot.foe==e.id&&frames<spot.until){
            if(!spot.found)return false;
            if(std::hypot(p.x-spot.x,p.z-spot.z)>.35f&&clear({spot.x,spot.y,spot.z}))return walk();
        }
        spot={e.id,frames+think_every};
        const float side=(index&1)?1.f:-1.f,ux=dx/d,uz=dz/d;
        for(float offset:{1.5f,3.f,4.5f,6.f})for(float advance:{0.f,.5f,1.f})for(float sign:{side,-side}){
            if(search_spent())return false;
            const float x=p.x+offset*(advance*ux-sign*uz),z=p.z+offset*(advance*uz+sign*ux);
            const float y=ground_under(x,p.y,z);
            if(!clear({x,y,z}))continue;
            spot={e.id,frames+30,x,y,z,true};
            return walk();
        }
        return false;
    }
    gdl::bestiary::Target form_target(const Player& p,unsigned index,const gdl::bestiary::Plan& plan,const Enemy& e,float dc,float dh) const {
        gdl::bestiary::Target t;
        const unsigned slot=(e.id-G_ENEMIES)/ENEMY_STRIDE;
        t.distance=dc;t.leader=dh;t.life=target_life(e.id,0);t.big=big_foe(e);
        t.mine=e.victim==int(index);t.his=e.victim==p.anchor;
        t.taken=!t.mine&&!t.his&&e.victim>=0&&e.victim<4&&player_state(unsigned(e.victim))==PS_PLAY;
        t.held=int(r32(e.id+0x1F0))>0;                 // staggered, bound or chilled
        t.marked=slot<ENEMY_COUNT&&gdl::bestiary::lasts(gdl::bestiary::marked_until[slot],game_time(),gdl::bestiary::mark_time);
        const uint32_t mind=r32(e.id+0x2EC);           // archers, bombers, fire throwers
        t.shoots=mind==0xFu||mind==0x10u||mind==0x11u||mind==0x17u||mind==0x1Au||(mind>=0x1Cu&&mind<=0x1Fu);
        t.drift=tracks.drift(slot,r32(e.id+4),e.x-p.x,e.z-p.z,plan.speed);
        t.human=plan.shoots&&hero_in_fire(p,index,plan,e,true);
        if(plan.group>0.f)for(const auto& o:enemies){
            if(o.critter||o.generator>=0)break;
            t.group+=&o!=&e&&std::fabs(o.y-e.y)<3.f&&std::hypot(o.x-e.x,o.z-e.z)<plan.group;
        }
        return t;
    }
    float form_rage(const Player& p) const {return boss_level()&&p.rage<100.f?std::min(p.rage,59.f):p.rage;}
    // Is Fight+Turbo worth the gauge in this body, and looking which way? Its own blast, rush, spread or bite decides
    // (bestiary::turbo_pays). -1: not now, 8: as we look, 0 to 7: turn to that stick direction first. From 60 on
    // somebody of ours straight ahead makes it a grab (PlayerPartnerAhead). In a party there often is, and the second
    // tier is a ring round us, the third a ring and a wave ahead: they need not go where the target stands.
    int form_turbo(const Player& p,const gdl::bestiary::Form& f,const Enemy& tgt,gdl::bestiary::Need need) const {
        const float fl=std::hypot(p.face_x,p.face_z),rage=form_rage(p);
        if(rage<30.f||fl<0.1f)return -1;
        if((big_foe(tgt)||tgt.generator>=0)&&std::fabs(tgt.y-p.y)<=3.f)need.tough={tgt.x-p.x,tgt.z-p.z,tgt.generator>=0?1.f:tgt.r,target_life(tgt.id,0)};
        std::array<gdl::bestiary::Near,ENEMY_COUNT> near_us{};
        int look=-1;
        for(const bool walls:{false,true}){      // look for walls only once the number would do
            size_t n=0;
            for(const auto& e:enemies){
                if(e.critter||e.generator>=0||n==near_us.size())break;
                const float dx=e.x-p.x,dz=e.z-p.z;
                if(std::fabs(e.y-p.y)>3.f||dx*dx+dz*dz>20.f*20.f||!can_target(p,e))continue;
                if(walls&&use_nav&&nav.ready&&wall_between(p.x,p.y,p.z,e.x,e.y,e.z))continue;
                near_us[n++]={dx,dz,e.r,target_life(e.id,0),int(r32(e.id+0x1F0))>0};
            }
            const auto worth=[&](Heading v)->float{      // monsters it catches, -1 if it does not pay
                if(p.rage>=60.f)for(unsigned j=0;j<4;++j)if(&p!=&pl[j]&&player_state(j)==PS_PLAY){
                    const float x=rider_pos[j].x-p.x,z=rider_pos[j].z-p.z,d=std::hypot(x,z);
                    if(std::fabs(rider_pos[j].y-p.y)<=3.5f&&d<=5.5f&&x*v.x+z*v.z>=0.56f*d)return -1.f;
                }
                if(rage>=60.f){                  // the game turns us to the nearest one in front
                    float first=1e9f;
                    const auto stick=v;
                    for(size_t i=0;i<n;++i){
                        const float x=near_us[i].dx,z=near_us[i].dz,d=std::hypot(x,z);
                        if(d>0.1f&&d<first&&x*stick.x+z*stick.z>0.71f*d){first=d;v={x/d,z/d};}
                    }
                }
                if(!gdl::bestiary::turbo_pays(f,rage,v.x,v.z,near_us.data(),n,need))return -1.f;
                return float(gdl::bestiary::turbo_yield(f.turbo_hero(),gdl::bestiary::turbo_tier(rage),v.x,v.z,near_us.data(),n).foes);
            };
            const Heading now{p.face_x/fl,p.face_z/fl};
            look=-1;
            float best=-1.f;
            if(const float y=worth(now);y>=0.f){look=8;best=y+1.5f;}      // a turn takes a moment
            if(rage>=60.f)for(int dir=0;dir<8;++dir){
                const auto v=heading(dir);
                if(const float y=worth(v);y>=0.f&&y+0.5f*dot(v,now)>best){look=dir;best=y+0.5f*dot(v,now);}
            }
            if(look<0)return -1;
        }
        return look;
    }
    // CreatureInCone excludes kind 0x1B without the player's special grab.
    // Critter roots are for the scripted leader. Companions use boss_aim.
    bool can_target(const Player& p,const Enemy& e) const {
        if(e.critter)return false;
        if(e.generator>=0||r32(e.id)!=0x1B)return true;
        return (r32(G_PLAYERS+PLAYER_STRIDE*unsigned(&p-pl.data())+0xF8)&0x80000u)!=0;
    }
    // Focus IDs are guest creature addresses or one-based generator slots.
    float target_life(uint32_t id,uint32_t zone) const {
        if(zone&&zone!=id)return rf(zone+0x44)-rf(zone+0x48);
        if(!ptr(id))return float(r16(r32(G_ITEMS)+(id-1)*ITEM_STRIDE+0xB8));
        if(!zone&&r32(id)==0x1B&&r32(id+0x9C)==8)return float(r16(id+0x2B0));
        return rf(id+(id>=0x80236990u?0x23C:0x1E4));
    }
    bool resting_target(const Player& p,const Enemy& e,uint32_t zone=0) const {
        const auto it=p.volleys.find(zone?zone:e.id);
        if(it==p.volleys.end())return false;
        const auto& v=it->second;
        // Either end of the line can clear a corner. Boss animation alone
        // should not restart a failed volley at the same weak point.
        return frames<v.retry&&std::hypot(p.x-v.x,p.z-v.z)<2.f&&
            (zone||e.generator>=0||std::hypot(e.x-v.enemy_x,e.z-v.enemy_z)<2.f)&&
            target_life(e.id,zone)==v.life;
    }
    void rest_hands(Player& p) const {
        p.held&=~(FIGHT|TURBO|MAGIC);
        if(p.motion.striking){p.held&=~(LEFT|RIGHT|UP|DOWN);p.stick_x=p.stick_y=0;}
    }
    void record_attack(Player& p,unsigned index){
        auto& v=p.volleys[p.shot_zone?p.shot_zone:p.focus];
        const float life=target_life(p.focus,p.shot_zone);
        if(v.life!=life||frames-v.last>30||v.retry){
            // If nothing changed, try a short burst instead of repeating
            // a full attack sequence against the same obstruction.
            const bool probe=v.retry&&frames>=v.retry&&life==v.life&&std::hypot(p.x-v.x,p.z-v.z)<2.f;
            v={life,p.x,p.z};
            v.probing=probe;
        }
        // PA_ATTACK_TIME changes on the guest's attack event. Only credit
        // consecutive ticks on this target, never a previous target's shot.
        const auto self=G_PLAYERS+PLAYER_STRIDE*index;
        const auto stamp=r32(self+0x888);
        if(v.tracking&&samples==v.tracking+1&&stamp&&stamp!=v.attack_time)++v.events;
        v.attack_time=stamp;v.tracking=samples;
        if(!p.shot_zone&&!melee_seat(index,int(r32(self+8)&7))){
            // Allow two releases to land. Fall back to input time if the
            // animation never fires. A hit resets this wait immediately.
            if(!v.pause_until&&(v.events>=2||(!v.events&&v.attacks>=20)))v.pause_until=frames+6;
            // Not in the middle of a wind-up: a throw let go early flies at half its speed.
            if(frames<v.pause_until&&!rally.directed&&!(p.held&(TURBO|MAGIC))&&r32(self+P_ACTION)-0x4Au>1u){
                rest_hands(p);
                return;
            }
        }
        v.last=frames;
        const unsigned budget=p.shot_zone?(v.probing?30u:120u):(v.probing?12u:45u);
        const bool complete=!p.shot_zone&&v.events>=(v.probing?1u:4u);
        if(!complete)v.attacks+=elapsed;
        if(complete||v.attacks>=budget){
            // The last guest event has already happened. Release now
            // rather than buffering another attack during recovery.
            if(complete)rest_hands(p);
            v.x=p.x;v.z=p.z;
            if(!p.shot_zone&&ptr(p.focus)){
                v.enemy_x=rf(p.focus+0x2C);v.enemy_z=rf(p.focus+0x34);
            }
            v.retry=frames+150;
            p.turbo_until=-1;
        }
    }
    // ItemAimAssist excludes hidden and indestructible items. Destroyed
    // generators may keep their scene node long after their life reaches zero.
    bool hittable_item(const Item& item) const {
        const auto it=item.record;
        const bool indestructible=r16(it+0xB6)<0; // signed armour byte at +0xB7
        return current_item(item)&&!indestructible&&
            (item.cls!=3||r16(it+0xB8)>0);
    }
    // ---- The hands: how a wish to strike becomes pads (src/game/player_action.c, texmod.c) ----
    // The recoveries after blows and throws: five to fourteen ticks in which a hero neither walks nor strikes.
    static bool recovers(uint32_t act) {
        switch(act){
        case 0x19:case 0x1D:case 0x1E:case 0x21:case 0x22:case 0x25:case 0x26:case 0x29:case 0x2A:case 0x2D:case 0x2E:
        case 0x32:case 0x33:case 0x35:case 0x37:case 0x3A:case 0x3C:case 0x4E:case 0x4F:return true;
        default:return false;
        }
    }
    // Would a throw along the way (v) hit something? The game aims at the nearest creature or
    // generator within 45 degrees, walls or not (PlayerTargetFront), and lets the throw
    // turn off the heading by 30 at most.
    bool fair_game_ahead(const Player& p,unsigned index,Heading v) const {
        const Enemy* first=nullptr;
        float nearest=14.f,turn=0;
        for(const auto& e:enemies){
            const float dx=e.x-p.x,dz=e.z-p.z,d=std::max(0.1f,std::hypot(dx,dz)),cos=(dx*v.x+dz*v.z)/d;
            if(d>=nearest||std::fabs(e.y-p.y)>8.f||cos<0.707f+0.0098f*d)continue;
            nearest=d;first=&e;turn=cos;
        }
        if(!first||first->critter||turn<0.88f||!can_target(p,*first)||resting_target(p,*first)||
           (use_nav&&nav.ready&&wall_between(p.x,p.y,p.z,first->x,first->y,first->z))||shot_obstructed(p,first->x,first->z))return false;
        return !shots_hurt_heroes()||!hero_in_fire(p,index,{},*first,false);
    }
    // Decisions say what to strike; this strikes it well, with the pad alone:
    // - The stick held at a body in reach turns blows into step attacks: half as strong again, in
    //   seven or eight ticks rather than seventeen, and from a body's length farther off.
    // - A guard (Turbo alone, one tick) ends a recovery at once. An archer's next arrow
    //   is on its way after 12 ticks, not 20, and who has to walk on walks on.
    // - Walking along costs no chance to throw at what lies ahead: some two steps each time.
    uint32_t wield(Player& p,unsigned index,uint32_t buttons) {
        p.motion.on_the_run=p.motion.striking=false;
        const auto act=r32(G_PLAYERS+PLAYER_STRIDE*index+P_ACTION);
        const auto move=buttons&(LEFT|RIGHT|UP|DOWN);
        if(!buttons||(buttons&(TURBO|MAGIC))||p.deck||p.waiting_for||getting_up(index)||gdl::bestiary::active_form(index))return buttons;
        if(recovers(act)&&tactics.guard_cut>0.f)return TURBO;
        const auto* foe=p.focus&&(buttons==FIGHT||(buttons==move&&p.target==-4))?find_enemy(p.focus):nullptr;
        if(foe&&!foe->fuse&&std::fabs(foe->y-p.y)<=3.f){
            // Shooters only where their throw would turn into a slow blow anyway: they keep their distance.
            // Badly hurt, nobody takes a step forward for it.
            const float dx=foe->x-p.x,dz=foe->z-p.z,d=std::hypot(dx,dz);
            const bool melee=melee_seat(index,int(r32(G_PLAYERS+PLAYER_STRIDE*index+8)&7));
            if(d-foe->r<=(p.hp<tactics.retreat_health?tactics.melee_reach:foe->generator<0&&melee?tactics.step_reach:std::min(3.2f,tactics.step_reach))){
                const int dir=stick_for(dx,dz);
                const auto v=heading(dir);
                if((!move||move==DIR_BUTTONS[dir])&&!strikes_barrel(p,FIGHT|DIR_BUTTONS[dir])&&clear_of_traps(p.x+1.2f*v.x,p.y,p.z+1.2f*v.z,trap_body(index))&&
                   polite_step(p,index,v)&&(!use_nav||!nav.ready||room_to_step(p,v,1.2f))){
                    auto& m=p.motion;
                    auto aim=d>0.1f?Heading{dx/d,dz/d}:v;
                    // It may dance round us: turn once it has stayed on that side for two ticks.
                    const int held=m.struck&&frames-m.struck<=3?stick_for(m.aim.x,m.aim.z):dir;
                    if(dir==held)m.aim_since=0;
                    else if(!m.aim_since||m.aim_next!=dir){m.aim_since=frames;m.aim_next=dir;}
                    if(dir!=held&&frames-m.aim_since<2)aim=m.aim;
                    m.struck=frames;m.aim=m.want_vel=aim;m.striking=true;
                    return FIGHT|DIR_BUTTONS[stick_for(aim.x,aim.z)];
                }
                return buttons;
            }
        }
        if(buttons!=move||!brain_on||rally.left||p.target==-5||(p.target<=-6&&p.target!=-9)||p.anchor<0||p.anchor>3||
           p.hp<tactics.retreat_health||minds[index].recalled||frames<minds[index].home_until)return buttons;
        const bool winding=act-0x4Au<2u;
        if(winding&&p.motion.run_shot&&frames-p.motion.run_shot<=12){p.motion.on_the_run=true;return buttons|FIGHT;}
        const auto& h=rider_pos[p.anchor];
        const float gap=std::hypot(h.x-p.x,h.z-p.z);
        const bool led=p.target==-3&&frames-trails[size_t(p.anchor)].last_step<=9;     // behind a human who walks on
        if(act>=0x17u||gap<2.6f||gap>(led?tactics.run_gap:14.f)||tactics.run_gap<=0.f||(p.motion.run_shot&&frames-p.motion.run_shot<(led?24u:12u)))return buttons;
        int dir=0;
        while(dir<8&&DIR_BUTTONS[dir]!=move)++dir;
        if(dir==8||!fair_game_ahead(p,index,heading(dir))||strikes_barrel(p,buttons|FIGHT))return buttons;
        p.motion.run_shot=frames;p.motion.on_the_run=true;
        return buttons|FIGHT;
    }
    // One swing through a blocker, then leave enough time to walk again.
    // A route waypoint may be very close even when the leader is far away.
    bool clear_follow_lane(Player& p,unsigned index,float gap){
        if(p.deck||p.waiting_for||frames<p.motion.strike_ready||
           r32(G_PLAYERS+PLAYER_STRIDE*index+P_ACTION_CLASS)!=0)return false;
        const bool stalled=p.edge_frames>=stall_limit(gap)-2;
        // Commit to the new direction before attacking. Starting another
        // swing on the turn can chain the attack we are trying to leave.
        const auto v=heading(p.dir);
        if(!stalled&&(gap<far_gap||!(p.held&(UP|DOWN|LEFT|RIGHT))||dot(v,p.motion.last)<0.55f))return false;
        auto in_lane=[&](float x,float y,float z,float radius){
            const float dx=x-p.x,dz=z-p.z,along=dx*v.x+dz*v.z;
            return std::fabs(y-p.y)<2.f&&along>0&&along<=tactics.melee_reach+radius&&
                std::fabs(dx*v.z-dz*v.x)<radius+0.8f&&
                (!use_nav||!nav.ready||!wall_between(p.x,p.y,p.z,x,y,z));
        };
        bool blocked=false;
        for(const auto& e:enemies){
            if(e.generator>=0&&!stalled)break;
            if(can_target(p,e)&&!resting_target(p,e)&&in_lane(e.x,e.y,e.z,e.r)){blocked=true;break;}
        }
        if(stalled&&!blocked)for(const auto& item:items){
            if(item.sub==0x2C||item.sub==0x2D)continue;   // it would go off in our face
            const bool barrel=item.cls==2&&item.sub==0x2B;
            const bool breakable=item.cls==10&&item.sub!=0x29;
            if((barrel||breakable)&&hittable_item(item)&&in_lane(item.x,item.y,item.z,1.f)){blocked=true;break;}
        }
        if(!blocked||shot_obstructed(p,p.x+6.f*v.x,p.z+6.f*v.z,true))return false;
        p.motion.strike_ready=frames+18;
        return true;
    }
    // Critter hit zones move with the animation. Attack a live surface,
    // including airborne bosses whose root is well outside ordinary mob range.
    const Enemy* boss_target(const Player& p) const {
        const Enemy* best=nullptr;
        float distance=48.f;
        for(const auto& e:boss_zones){
            const float d=std::hypot(e.x-p.x,e.z-p.z)-e.r+0.35f*std::fabs(e.y-p.y);
            if(d>=distance||potion_in_line(p,e.x,e.z))continue;
            if(use_nav&&nav.ready&&wall_between(p.x,p.y,p.z,e.x,e.y,e.z))continue;
            best=&e;distance=d;
        }
        return best;
    }
    // Use the guest's live aim surfaces (CritterAimScore). Prefer shots
    // requiring less turning, and hold a moving point through small changes
    // in animation. Range and occlusion always override that preference.
    const AimPoint* companion_boss(const Player& p,float approach=0) const {
        const AimPoint* best=nullptr;
        float best_score=1e9f;
        const float facing=std::hypot(p.face_x,p.face_z);
        for(const auto& e:boss_aim){
            if(resting_target(p,e,e.key))continue;
            const float x=e.x-p.x,z=e.z-p.z,flat=std::hypot(x,z);
            const float dist=std::hypot(flat,e.y-p.y);
            if(!(dist<48.f+e.r+approach)||(e.reach>0&&dist>e.reach+approach))continue;
            const float cos=flat*facing>0.01f?(x*p.face_x+z*p.face_z)/(flat*facing):0.f;
            float score=(std::max(0.f,dist-e.r)+2.f*(1.f-cos))/e.weight;
            if(p.boss_focus==e.key&&frames<p.boss_until)score*=0.78f;
            if(score>=best_score||potion_in_line(p,e.x,e.z))continue;
            if(use_nav&&nav.ready&&wall_between(p.x,p.y,p.z,e.x,e.y,e.z))continue;
            best=&e;best_score=score;
        }
        return best;
    }
    struct BossFormation {
        float dodge_range;
        unsigned sweep_steps;
    };
    // A breath sweep can hit multiple heroes. Use the same animation
    // frame (+0x74) and first event (+0x58) as CritterMoveEffects.
    bool dodge_boss(Player& p,unsigned index,const AimPoint& boss,float hx,float hz,
                    const BossFormation& formation,uint32_t& out){
        const auto c=boss.id;
        const int move=r16(c+0x100);
        const auto type=r32(c),table=r32(type+0x100);
        if(!nav.ready||!use_nav||!ptr(table)||move<0||move>=r16(type+0xEC))return false;
        const auto action=table+0x80u*unsigned(move);
        const int victim=r16(c+0x10C);
        const auto kind=r32(action);
        const bool sweep=kind==0x83;
        const bool starting=frames>=p.dodge_until||p.dodging!=c;
        const float dx=boss.x-p.x,dz=boss.z-p.z,len=std::hypot(dx,dz);
        if(len<0.5f)return false;
        if(starting){
            const int hit=r16(action+0x58);
            const float frame=rf(c+0x74);
            if(frames<p.dodge_ready||victim<0||victim>=4||hit<0||kind<0x80||kind>0x87||
               (r16(c+0x1A0)&1)||!std::isfinite(frame)||hit-frame>(sweep?16.f:10.f))return false;
            // CritterMoveEvents uses an inclusive first hit window for these moves.
            if((kind==0x80||kind==0x81||sweep||kind==0x85)&&frame>=hit&&
               frame>=r16(action+0x60)+1.f)return false;
            if(victim!=int(index)){
                const auto& q=rider_pos[victim];
                if(!sweep||player_state(victim)!=PS_PLAY||std::fabs(q.y-p.y)>2.f||
                   (boss.x-q.x)*dx+(boss.z-q.z)*dz<=0.f||
                   std::fabs((q.x-p.x)*dz-(q.z-p.z)*dx)>len*4.f)return false;
            }
        }
        // Choose a lateral step once. Reproject the world direction as the
        // camera moves, braking if terrain or another hero closes the lane.
        const int side=stick_for(-dz,dx);
        int best=-1;
        float score=-1e9f;
        for(int offset:{0,4,-1,1,3,5}){
            if(!starting&&offset)break;
            const int dir=starting?(side+offset+8)%8:stick_for(p.dodge_step.x,p.dodge_step.z);
            const auto v=heading(dir);
            const float x=p.x+1.4f*v.x,z=p.z+1.4f*v.z;
            const float gap=std::hypot(x-hx,z-hz);
            if(gap>formation.dodge_range||gap<1.6f||!room_to_step(p,v,1.4f))continue;
            float room=2.f;
            for(unsigned j=0;j<4;++j)if(j!=index&&player_state(j)==PS_PLAY){
                const auto& q=rider_pos[j];
                if(std::fabs(q.y-p.y)>1.5f)continue;
                const float d=std::hypot(x-q.x,z-q.z),old=std::hypot(p.x-q.x,p.z-q.z);
                if(d<old)room=std::min(room,d-contact_distance(index,j));
            }
            if(room<0.f)continue;
            const float merit=3.f*std::fabs(dx*v.z-dz*v.x)/len+0.4f*room+0.2f*gap;
            if(merit>score){best=dir;score=merit;}
        }
        if(best<0){p.dodge_until=0;return false;}
        if(starting){
            p.dodging=c;p.dodge_step=heading(best);
            p.dodge_until=frames+(sweep?formation.sweep_steps:6);p.dodge_ready=frames+45;
            if(verbose&&log)log<<"EVADE "<<frames<<' '<<index+1<<' '<<move<<'\n';
        }
        p.focus=c;p.path.clear();p.replan_in=0;
        out=DIR_BUTTONS[best];return true;
    }
    // Test the travel line and both shoulders. The short steering probes
    // by themselves miss the sides of pillars and the end of a stride.
    // Decision layer on: a step that would close on a human to less than an
    // arm's length turns aside to the nearest direction that keeps clear, or
    // the hero stands. Moving off, or passing at a safe distance, is fine.
    bool polite_step(const Player& p,unsigned index,Heading v) const {
        const bool shared_plate=on_shared_plate(p);
        const bool door_goal=unlocking_door(p);
        const bool pickup_goal=p.pickup>=0;
        const bool tight_goal=door_goal||pickup_goal||p.target==-8;
        const bool tight_room=!brain_on||p.motion.tight||shared_plate||tight_goal||p.target==-4||p.focus!=0;
        const float base_look=tight_goal?std::min(1.2f,std::max(0.35f,std::hypot(p.tx-p.x,p.tz-p.z))):tight_room?1.2f:1.5f;
        if(!shared_plate)for(unsigned j=0;j<4;++j){
            if(!is_human(j)||player_state(j)!=PS_PLAY)continue;
            if(p.motion.slip_frame==frames&&int(j)==p.anchor)continue;   // slip_past keeps its own distance
            const auto& q=rider_pos[j];
            const float x=q.x-p.x,z=q.z-p.z,now=std::hypot(x,z);
            if(std::fabs(q.y-p.y)>1.5f)continue;
            // When trailing an advancing human in the same direction they walk,
            // do not project a long static buffer ahead or FP followers stutter.
            bool trailing=false;
            if(!tight_room&&p.target==-3&&trails[j].count>=3&&frames-trails[j].last_step<=9){
                const auto prev=trails[j].back(std::min(3u,trails[j].count-1));
                const float tx=q.x-prev.x,tz=q.z-prev.z,travel=std::hypot(tx,tz);
                if(!prev.moving&&travel>=1.25f){
                    const float fx=tx/travel,fz=tz/travel;
                    trailing=x*fx+z*fz>0.35f*now&&v.x*fx+v.z*fz>0.5f;
                }
            }
            const float look=trailing?0.35f:base_look;
            const float room=pickup_goal?1.65f:
                (door_goal||p.target==-8)?std::min(1.65f,std::max(1.35f,contact_distance(index,j)+0.15f)):
                tight_room?1.95f:(first_person(int(j))?3.2f:2.6f);
            if(now>room+look)continue;
            const float t=std::clamp(x*v.x+z*v.z,0.f,look),after=std::hypot(x-t*v.x,z-t*v.z);
            if(after<now-0.01f&&after<room)return false;
        }
        // Just called home (LT): no step that takes it away from the leader's side.
        if(frames<minds[index].home_until&&p.anchor>=0&&p.anchor<4){
            const auto& h=rider_pos[p.anchor];
            const float gap=std::hypot(p.x-h.x,p.z-h.z),next=std::hypot(p.x+0.3f*v.x-h.x,p.z+0.3f*v.z-h.z);
            if(next>5.8f&&next>gap)return false;
        }
        // Never onto a transporter pad by chance: only to follow a human through it.
        if(p.target!=-8&&!transport_slots.empty()){
            // Far from the leader a pad can be the only way back (a room whose exit is one).
            if(p.anchor>=0&&p.anchor<4&&std::hypot(rider_pos[p.anchor].x-p.x,rider_pos[p.anchor].z-p.z)>12.f)return true;
            const float x=p.x+0.8f*v.x,z=p.z+0.8f*v.z;
            for(size_t slot:transport_slots){
                const auto& pad=items[slot];
                if(std::fabs(pad.y-p.y)>=1.5f)continue;
                const float then=std::hypot(x-pad.x,z-pad.z);
                // A pad carries a hero off from about 3 units out (castle-a1).
                if(then<3.5f&&then<std::hypot(p.x-pad.x,p.z-pad.z))return false;
            }
        }
        return true;
    }
    uint32_t keep_off_humans(Player& p,unsigned index,uint32_t buttons){
        const auto move=buttons&(LEFT|RIGHT|UP|DOWN);
        if(!move||rally.left||p.deck||p.waiting_for||getting_up(index))return buttons;
        int dir=0;
        while(dir<8&&DIR_BUTTONS[dir]!=move)++dir;
        if(dir==8)return buttons;
        const float yaw=steering_yaw(),sn=std::sin(yaw),cs=std::cos(yaw);
        if(polite_step(p,index,heading(dir,sn,cs)))return buttons;
        p.motion.has_want=false;
        p.motion.vel={};
        // Continue passing on the same side while the human crosses our route.
        const int side=dot(heading((dir+1)%8,sn,cs),p.motion.last)>=dot(heading((dir+7)%8,sn,cs),p.motion.last)?1:-1;
        const bool no_back=p.returning||p.motion.closing;
        for(int turn:{side,-side,2*side,-2*side,3*side,-3*side}){
            if(no_back&&std::abs(turn)>2)continue;
            const int d=(dir+turn+8)%8;
            const auto v=heading(d,sn,cs);
            if(polite_step(p,index,v)&&room_to_step(p,v,0.8f))return (buttons&~move)|DIR_BUTTONS[d];
        }
        return buttons&~move;
    }
    bool room_to_step(const Player& p,Heading v,float distance){
        const float x=p.x+distance*v.x,z=p.z+distance*v.z;
        if(!corridor(p,cell_of(p.x,p.z,p.y),x,z,cell_of(x,z,p.y),true))return false;
        for(float side:{-0.95f,0.95f}){
            const float ox=v.z*side,oz=-v.x*side;
            if(wall_between(p.x+ox,p.y,p.z+oz,x+ox,p.y,z+oz,true))return false;
        }
        return true;
    }
    // Pick open ground relative to the heroes already there. No moving
    // destination attached to the leader, so a good position stays good.
    int take_space(Player& p,unsigned index,const Neighbours& group,float hx,float hz,float radius,
                   const AimPoint* target=nullptr){
        auto& m=p.motion;
        const float gap=std::hypot(p.x-hx,p.z-hz);
        float nearest=gap;
        for(unsigned j=0;j<4;++j)if(group.peers&(1u<<j)){
            const auto& q=rider_pos[j];
            nearest=std::min(nearest,std::hypot(p.x-q.x,p.z-q.z));
        }
        if(nearest>=(m.flanking?8.5f:6.5f)){
            if(m.flanking)m.flank_retry=frames+50+index*5;
            m.flanking=0;return -1;
        }
        if(frames<m.flank_retry&&(nearest>4.7f||boss_aim.empty()))return -1;
        if(!m.flanking)m.flanking=frames;
        int best=-1;
        float score=-100.f;
        const bool timed_out=frames-m.flanking>=22;
        const float probe=std::clamp(8.8f-nearest,1.55f,3.5f);
        // Break ties differently for heroes starting on the same spot.
        for(unsigned k=0;!timed_out&&k<8;++k){
            const int dir=(k+index*3)%8;
            const auto v=heading(dir);
            const float x=p.x+probe*v.x,z=p.z+probe*v.z;
            const float to_leader=std::hypot(x-hx,z-hz);
            if(to_leader>radius)continue;
            if(target&&target->reach>0.f&&std::hypot(std::hypot(x-target->x,z-target->z),p.y-target->y)>target->reach)continue;
            float space=10.f,pressure=0;
            bool clear=true,packed=false;
            for(unsigned j=0;j<4;++j)if(j!=index&&player_state(j)==PS_PLAY){
                const auto& q=rider_pos[j];
                if(std::fabs(q.y-p.y)>1.8f)continue;
                const float dx=q.x-p.x,dz=q.z-p.z;
                const float along=std::clamp(dx*v.x+dz*v.z,0.f,probe);
                if(along>0&&std::hypot(dx-along*v.x,dz-along*v.z)<4.1f){
                    // On a stacked boss spawn, the two middle heroes can
                    // have someone just ahead in all eight directions.
                    // Allow a near-perpendicular exit from existing contact.
                    const float d=std::hypot(dx,dz);
                    if(boss_aim.empty()||d>=contact_distance(index,j)||along>0.35f*d){clear=false;break;}
                    packed=true;
                }
                const float d=std::hypot(q.x-x,q.z-z);
                pressure+=std::max(0.f,9.f-d);
                space=std::min(space,d);
            }
            if(!clear||space<nearest+0.12f)continue;
            float merit=space-0.3f*pressure-0.08f*std::fabs(to_leader-8.f);
            // Two trapped neighbours should peel off on opposite sides.
            if(packed&&gap>0.1f)merit+=((p.x-hx)*v.z-(p.z-hz)*v.x)*(index&1?0.5f:-0.5f)/gap;
            if(m.last_step&&frames-m.last_step<=3)merit+=1.75f*dot(v,m.last);
            if((frames<m.blocked_until&&dot(v,m.blocked)>0.7f)||merit<=score||!room_to_step(p,v,probe))continue;
            best=dir;score=merit;
        }
        if(best<0){
            // After a full move, give the hero time to shoot. A teammate
            // entering the inner radius can still force an earlier step.
            m.flank_retry=frames+(timed_out&&!boss_aim.empty()?70:32);
            m.flanking=0;
        }
        return best;
    }
    bool player_under_attack(float hx,float hy,float hz) const {
        for(const auto& e:enemies){
            if(e.generator>=0)break;
            if(!e.critter&&std::fabs(hy-e.y)<2.f&&std::hypot(e.x-hx,e.z-hz)<3.f+e.r)return true;
        }
        return false;
    }
    bool combo_partner_ahead(const Player& p) const {
        // PlayerPartnerAhead (enemy_player.c) changes Fight+Turbo into a
        // partner grab up to five units ahead, including other bots. Allow
        // for a step between the pad poll and the guest's cone test. While
        // turning, the facing vector can still describe the previous step.
        // The first tier never becomes a grab (a little room: a kill fills the gauge).
        if(p.rage<55.f)return false;
        const float len=std::hypot(p.face_x,p.face_z);
        for(unsigned j=0;j<4;++j)if(&p!=&pl[j]&&player_state(j)==PS_PLAY){
            const auto& q=rider_pos[j];
            if(std::fabs(q.y-p.y)>3.5f)continue;
            const float x=q.x-p.x,z=q.z-p.z,d=std::hypot(x,z);
            if(d<=5.5f&&(len<0.1f||(p.motion.last_step&&frames-p.motion.last_step<=2)||
               x*p.face_x+z*p.face_z>=0.56f*d*len))return true;
        }
        return false;
    }
    uint32_t engage_boss(Player& p,const Enemy& e){
        p.focus=e.id;p.path.clear();p.dir=-1;p.edge_frames=p.edge_total=0;
        const float x=e.x-p.x,z=e.z-p.z,d=std::hypot(x,z);
        const float facing=x*p.face_x+z*p.face_z;
        // Neutral fire holds formation. Re-aim as the target moves.
        const unsigned index=unsigned(&p-pl.data());
        const bool companion=is_comp(index);
        uint32_t b=(companion||frames%30)?FIGHT:0;
        const float len=std::hypot(p.face_x,p.face_z);
        const bool aimed=d<=0.25f||((len>0.01f||!companion)&&facing>=0.975f*d*len);
        // Let a good aim settle through a few ticks of animation. Reacquire
        // immediately on a large bearing change; only a clean aim earns Turbo.
        // An eight-way stick can be up to 22.5 degrees off even at its
        // closest heading. Don't keep walking forward trying to turn finer.
        const bool aligned=companion&&len>0.01f&&facing>=0.92387f*d*len;
        if(aligned)p.motion.aim_until=frames+6;
        const bool settling=companion&&len>0.01f&&facing>0.87f*d*len&&
            frames<p.motion.aim_until;
        if(!aimed&&!settling){
            if(companion)b=0;
            const int dir=stick_for(x,z);
            const auto step=heading(dir);
            if(!companion||safe_to_turn(p,step))
                b|=DIR_BUTTONS[dir];
        }
        if(!companion&&d>15.f){
            // The headless leader closes to effective range between volleys.
            b|=DIR_BUTTONS[stick_for(x,z)];
            if(frames%45<20)b&=~FIGHT;
        }
        if(aimed&&d<20.f&&(companion?p.rage>=60:(p.rage>=100&&frames%45<12))&&!combo_partner_ahead(p)){
            if(p.turbo_until<int(frames)){
                if(companion&&!can_team_turbo(index))return b;
                p.turbo_until=int(frames+(companion?11:11-frames%45));
                ++cstats[unsigned(&p-pl.data())].turbos;
            }
            b|=FIGHT|TURBO;
        }
        return b;
    }
    // The leader went up a passage and came back the same way: footstep `at`, the
    // nearest, may belong to the older pass, which leads away again (ice-i4: 13 s to and
    // fro on a ramp). Then the newest one the hero can walk straight over to.
    unsigned newer_pass(const Player& p,const Trail& t,unsigned at) {
        const auto off=[&](unsigned i){
            const auto q=t.back(i);
            return std::fabs(q.y-p.y)>1.25f?1e9f:std::hypot(q.x-p.x,q.z-p.z);
        };
        unsigned left=at,probes=0;
        while(left>0&&off(left)<=7.f)--left;            // where this pass leads away
        for(unsigned i=0;i<left&&probes<8;++i){
            if(off(i)>6.f)continue;
            ++probes;
            const auto q=t.back(i);
            if(corridor(p,cell_of(p.x,p.z,p.y),q.x,q.z,cell_of(q.x,q.z,q.y),true))return i;
        }
        return at;
    }
    // On steep stairs the grid can pick a floor under the treads. Use
    // consecutive footsteps as evidence of support, even after the leader
    // stops. Only join from the same height and keep the lookahead short.
    bool follow_slope(Player& p,const Trail& route,uint32_t& out,bool ascent=false) {
        if(!use_nav||!nav.ready||p.deck||route.deck||p.waiting_for||
           frames<p.lane_retry||route.count<4)return false;
        unsigned at=0;
        const bool retry=frames<p.motion.detour_until;
        float best=retry?6.f:3.5f;
        for(unsigned i=0;i<route.count;++i){
            const auto a=route.back(i);
            if(a.moving)break;
            const float dy=std::fabs(a.y-p.y);
            const float score=std::hypot(a.x-p.x,a.z-p.z)+dy;
            if(dy>1.25f||score>=best||wall_between(p.x,p.y,p.z,a.x,a.y,a.z,true))continue;
            best=score;at=i;
        }
        if(const unsigned newer=newer_pass(p,route,at);newer!=at){
            at=newer;
            best=std::hypot(route.back(at).x-p.x,route.back(at).z-p.z);
        }
        if(at<2)return false;
        const auto start=route.back(at);
        auto goal=start;
        for(unsigned i=at;i>0&&at-i<5;--i){
            const auto q=route.back(i-1);
            // On a steep riser the guest can resolve the last part of a
            // climb almost vertically. After a failed step, allow that
            // recorded rise and aim for the tread beyond it.
            const float span=std::hypot(q.x-goal.x,q.z-goal.z);
            const bool riser=frames<p.motion.rejoin_until&&span<0.8f&&q.y>goal.y;
            if(std::fabs(q.y-goal.y)>(riser?1.9f:1.3f)||span>1.6f||
               p.kept_columns.count(column_key(int(std::floor(q.x/cell)),int(std::floor(q.z/cell))))||
               (!(retry&&best<1.25f)&&wall_between(goal.x,goal.y,goal.z,q.x,q.y,q.z,true)))break;
            goal=q;
            if(std::hypot(q.x-start.x,q.z-start.z)>=2.2f)break;
        }
        if((ascent?goal.y-start.y:std::fabs(goal.y-start.y))<0.7f)return false;
        if(best>2.f)goal=start;
        return walk_trail(p,goal,out);
    }
    // How many of the leader's footsteps are newer than the one nearest to this
    // hero: those lead on towards the leader, older ones back along an earlier
    // pass. None when the footsteps from there loop far round (more than 2.5
    // times the straight distance): the floor graph knows the short way.
    static float trail_arc(const Trail& t,unsigned to){
        float arc=0;
        for(unsigned i=0;i<to&&i+1<t.count;++i){
            const auto a=t.back(i),b=t.back(i+1);
            arc+=std::hypot(a.x-b.x,a.z-b.z);
        }
        return arc;
    }
    unsigned trail_onward(const Player& p,const Trail& t,float gap) const {
        float best=1e9f;
        for(unsigned i=0;i<t.count;++i){
            const auto q=t.back(i);
            if(std::fabs(q.y-p.y)<=3.f)best=std::min(best,std::hypot(q.x-p.x,q.z-p.z));
        }
        if(best>=1e9f)return t.count;
        // Where the leader passed twice, the newer pass.
        unsigned at=0;
        while(at<t.count){
            const auto q=t.back(at);
            if(std::fabs(q.y-p.y)<=3.f&&std::hypot(q.x-p.x,q.z-p.z)<=best+1.5f)break;
            ++at;
        }
        // A loop far round a near leader: the floor graph has the short way.
        // Far behind, the footsteps are the one sure way (lifts, jumps).
        return gap<12.f&&trail_arc(t,at)>2.5f*gap+6.f?0:at;
    }
    // Replay only a short run of footsteps still supported by the current map.
    // A door or platform may have moved since the leader crossed.
    bool rejoin_trail(Player& p,const Trail& route,uint32_t& out){
        if(!use_nav||!nav.ready||p.deck||p.waiting_for||route.deck||
           route.count<4||frames<p.lane_retry||frames<p.motion.detour_until)return false;
        if(brain_on&&!trail_onward(p,route,std::hypot(route.back(0).x-p.x,route.back(0).z-p.z)))return false;
        float best=2.6f;
        unsigned at=0;
        for(unsigned i=0;i<route.count;++i){
            const auto q=route.back(i);
            if(q.moving)break;
            const float dy=std::fabs(q.y-p.y);
            const float cost=std::hypot(q.x-p.x,q.z-p.z)+dy;
            if(dy>1.f||cost>=best||wall_between(p.x,p.y,p.z,q.x,q.y,q.z,true))continue;
            best=cost;at=i;
        }
        at=newer_pass(p,route,at);
        if(at<2)return false;
        auto goal=route.back(at);
        unsigned reached=at;
        for(unsigned i=at;i>0&&at-i<4;--i){
            const auto q=route.back(i-1);
            if(std::hypot(q.x-goal.x,q.z-goal.z)>1.65f||std::fabs(q.y-goal.y)>1.3f||
               std::fabs(q.y-p.y)>1.3f)break;
            const float x=q.x-p.x,z=q.z-p.z,d=std::hypot(x,z);
            if(d>3.8f||p.kept_columns.count(column_key(int(std::floor(q.x/cell)),int(std::floor(q.z/cell)))))break;
            // Do not cut the inside of a bend or skip a recessed tread.
            if(d>1.f&&std::fabs(x*(goal.z-p.z)-z*(goal.x-p.x))>0.8f*d)break;
            goal=q;reached=i-1;
        }
        // If a long shortcut clips a corner, try the nearer tread before
        // discarding this whole section of the human's route.
        for(unsigned i=reached;i<=at;++i){
            if(rejoin_step(p,route.back(i),out))return true;
            if(frames<p.lane_retry)break;
        }
        return false;
    }
    // Sweep the intended bearing against the same player snapshot for
    // every responder. Allow separating from an existing overlap.
    bool order_body_in_way(const Player& p,Heading v,float distance) const {
        const unsigned self=unsigned(&p-pl.data());
        for(unsigned j=0;j<4;++j){
            if(j==self||player_state(j)!=PS_PLAY)continue;
            const auto& q=rider_pos[j];
            if(std::fabs(q.y-p.y)>1.5f)continue;
            const float dx=q.x-p.x,dz=q.z-p.z;
            const float along=std::min(distance,dx*v.x+dz*v.z);
            if(along<=0.001f)continue;
            // Another responder may be closing in on the very same tick.
            const float margin=(rally.responders&(1u<<j))?0.35f:0.02f;
            if(std::hypot(dx-along*v.x,dz-along*v.z)<std::max(1.f,contact_distance(self,j))+margin)return true;
        }
        return false;
    }
    // Aiming also moves the hero. Check the actual eight-way input even
    // when the continuous line from the hero to the waypoint was clear.
    bool order_step_clear(const Player& p,Heading v,float distance){
        const float x=p.x+v.x*distance,z=p.z+v.z*distance;
        if(order_body_in_way(p,v,distance)||deck_at(x,p.y,z)!=p.deck||
           !corridor(p,cell_of(p.x,p.z,p.y),x,z,cell_of(x,z,p.y),true,true))return false;
        for(const auto& item:items){
            if(item.cls!=1&&item.cls!=5&&item.cls!=7&&item.cls!=11&&!is_exit(item))continue;
            const float dx=item.x-p.x,dz=item.z-p.z;
            const float t=std::clamp(dx*v.x+dz*v.z,0.f,distance);
            if(std::fabs(item.y-p.y)<1.5f&&std::hypot(dx-v.x*t,dz-v.z*t)<2.f)return false;
        }
        return true;
    }
    bool rejoin_step(Player& p,Trail::Point goal,uint32_t& out,bool ordered=false){
        const Cell here=cell_of(p.x,p.z,p.y);
        const float dx=goal.x-p.x,dz=goal.z-p.z,d2=dx*dx+dz*dz;
        if(!(d2>=1.f)||!corridor(p,here,goal.x,goal.z,cell_of(goal.x,goal.z,goal.y),true,ordered))return false;
        if(!nav.decks.empty()){
            const int samples=int(std::ceil(3.f*std::sqrt(d2)/cell));
            for(int i=1;i<=samples;++i){
                const float t=float(i)/samples;
                if(deck_at(p.x+t*dx,p.y+t*(goal.y-p.y),p.z+t*dz))return false;
            }
        }
        // The stick is quantised to eight directions. Check the actual first
        // step too, particularly along the inside of a bend above a drop.
        const auto step=heading(stick_for(dx,dz));
        const float x=p.x+step.x*0.72f,z=p.z+step.z*0.72f;
        if(ordered){
            if(!order_step_clear(p,step,0.72f))return false;
        }else if(!corridor(p,here,x,z,cell_of(x,z,p.y),true)||deck_at(x,p.y,z))return false;
        for(const auto& item:items){
            if(item.cls!=5&&item.cls!=7&&item.cls!=11&&!is_exit(item)&&!(ordered&&item.cls==1))continue;
            const float t=std::clamp(((item.x-p.x)*dx+(item.z-p.z)*dz)/d2,0.f,1.f);
            if(std::fabs(item.y-(p.y+t*(goal.y-p.y)))<1.5f&&
               std::hypot(item.x-(p.x+t*dx),item.z-(p.z+t*dz))<2.f)return false;
        }
        return walk_trail(p,goal,out);
    }
    bool walk_trail(Player& p,Trail::Point goal,uint32_t& out){
        if(!p.lane_since||std::hypot(p.x-p.lane_x,p.z-p.lane_z)>1.f){
            p.lane_since=frames;p.lane_x=p.x;p.lane_z=p.z;
        }else if(frames-p.lane_since>=10){
            p.lane_retry=frames+15;p.lane_since=0;return false;
        }
        p.target=-3;p.tx=goal.x;p.tz=goal.z;p.goal_y=goal.y;
        p.path.clear();p.replan_in=0;p.returning=true;
        p.dir=stick_for(goal.x-p.x,goal.z-p.z);out=DIR_BUTTONS[p.dir];
        return true;
    }
    // Resolve the first live intersection once for the whole squad. Keep a
    // copy for this decision, never a pointer into next frame's enemy lists.
    Enemy ordered_enemy{};
    float ordered_reach=0;
    void resolve_order(){
        const Enemy* hit=nullptr;
        float best_score=1e9f;
        const Enemy* cone_hit=nullptr;
        float cone_score=1e9f;
        uint32_t cone_id=0,cone_zone=0;
        int cone_gen=-1;
        float cone_reach=0;
        auto consider=[&](const Enemy& e,uint32_t zone,float reach){
            if(e.critter)return;
            if(!rally.pending){
                if(e.id!=rally.id||zone!=rally.zone||e.generator!=rally.generator)return;
                hit=&e;ordered_reach=reach;
                return;
            }
            const float x=e.x-rally.x,z=e.z-rally.z,along=x*rally.ux+z*rally.uz;
            if(along<=0||along>=26.f||(!zone&&std::fabs(e.y-rally.y)>3.f))return;
            const float lateral=std::fabs(x*rally.uz-z*rally.ux);
            const bool tight=lateral<=e.r+0.85f+0.12f*along;
            const bool wide=along<=22.f&&lateral<=e.r+1.6f+0.25f*along;
            if(!tight&&!wide)return;
            // A special-grab enemy or a raised boss part outside the
            // whole squad's reach must not mask a valid target behind it.
            if((zone&&reach>0.f)||(!zone&&e.generator<0&&r32(e.id)==0x1B)){
                bool reachable=false;
                for(unsigned i=0;i<4&&!reachable;++i)if(rally.responders&(1u<<i)){
                    const auto& q=rider_pos[i];
                    reachable=zone?std::hypot(e.x-q.x,e.y-q.y,e.z-q.z)<=reach:can_target(pl[i],e);
                }
                if(!reachable)return;
            }
            if(use_nav&&nav.ready&&wall_between(rally.x,rally.y,rally.z,e.x,e.y,e.z))return;
            const float prio=(zone||e.generator>=0||big_foe(e))?-3.f:0.f;
            const float score=along+2.f*lateral+prio;
            if(tight&&score<best_score){
                best_score=score;
                rally.id=e.id;rally.zone=zone;rally.generator=e.generator;
                hit=&e;ordered_reach=reach;
            }else if(!hit&&wide&&score<cone_score){
                cone_score=score;cone_hit=&e;cone_id=e.id;cone_zone=zone;cone_gen=e.generator;cone_reach=reach;
            }
        };
        if(!rally.pending&&!rally.id&&rally.item_index<0)return;
        if(rally.pending||rally.id){
            if(rally.pending||!rally.zone)for(const auto& e:enemies)consider(e,0,0);
            if(rally.pending||rally.zone)for(const auto& point:boss_aim)consider(point,point.key,point.reach);
        }
        if(!hit&&rally.pending&&cone_hit){
            hit=cone_hit;rally.id=cone_id;rally.zone=cone_zone;rally.generator=cone_gen;ordered_reach=cone_reach;
        }
        if(hit){
            rally.order_kind=Rally::ORD_ENEMY;rally.item_index=-1;rally.assignee=-1;
        }else if(rally.pending){
            // Context-sensitive RT on non-enemy objects: locked doors (key holder), switches, breakables.
            float best_ctx=1e9f;
            auto try_item=[&](const Item& item,Rally::OrderKind kind,int who,float prio){
                const float x=item.x-rally.x,z=item.z-rally.z,along=x*rally.ux+z*rally.uz;
                if(along<=0.f||along>22.f||std::fabs(item.y-rally.y)>3.f)return;
                const float lat=std::fabs(x*rally.uz-z*rally.ux);
                if(lat>1.8f+0.15f*along)return;
                if(use_nav&&nav.ready&&wall_between(rally.x,rally.y,rally.z,item.x,item.y,item.z))return;
                const float score=along+2.f*lat+prio;
                if(score<best_ctx){
                    best_ctx=score;rally.order_kind=kind;rally.item_index=item.index;rally.assignee=who;
                }
            };
            for(size_t slot:doors){
                const auto& d=items[slot];
                if(!current_item(d)||(r16(d.record+0xAC)&1)||(r16(d.record+0xB0)&0xff))continue;
                int key_holder=-1;float kd=1e9f;
                for(unsigned i=0;i<4;++i)if((rally.responders&(1u<<i))&&r32(G_PLAYERS+PLAYER_STRIDE*i+P_KEYS)){
                    const float dist=std::hypot(rider_pos[i].x-d.x,rider_pos[i].z-d.z);
                    if(dist<kd){kd=dist;key_holder=int(i);}
                }
                if(key_holder>=0)try_item(d,Rally::ORD_DOOR,key_holder,-2.f);
            }
            for(size_t slot:switch_slots){
                const auto& sw=items[slot];
                if(!current_item(sw))continue;
                const bool party_sw=(r16(sw.record+0xC8)&0x400)!=0;
                int who=-1;
                if(!party_sw){
                    float sd=1e9f;
                    for(unsigned i=0;i<4;++i)if(rally.responders&(1u<<i)){
                        const float dist=std::hypot(rider_pos[i].x-sw.x,rider_pos[i].z-sw.z);
                        if(dist<sd){sd=dist;who=int(i);}
                    }
                }
                try_item(sw,Rally::ORD_SWITCH,who,-1.f);
            }
            for(size_t slot:breakable_slots){
                const auto& br=items[slot];
                if(!hittable_item(br))continue;
                const bool is_exp=(br.sub==0x2C||br.sub==0x2D);
                if(is_exp&&explosive_near_player(br))continue;
                try_item(br,Rally::ORD_BREAKABLE,-1,0.5f);
            }
            return;
        }else if(rally.item_index>=0){
            const auto* item=find_item(rally.item_index);
            const bool done=!item||!current_item(*item)||
                (rally.order_kind==Rally::ORD_DOOR&&((r16(item->record+0xAC)&1)||(r16(item->record+0xB0)&0xff)))||
                (rally.order_kind==Rally::ORD_BREAKABLE&&!hittable_item(*item));
            if(done)end_rally();
            return;
        }else{
            if(rally.id)end_rally();
            return;
        }
        // An item slot or creature record may be reused during the order.
        const auto* item=hit->generator>=0?find_item(hit->generator):nullptr;
        if(hit->generator>=0&&(!item||!hittable_item(*item))){end_rally();return;}
        const auto kind=item?item->definition:r32(hit->id);
        const auto node=item?item->node:rally.zone?r32(rally.zone):r32(hit->id+4);
        if(!rally.pending&&(kind!=rally.kind||node!=rally.node)){end_rally();return;}
        // Grant one fresh attempt when a human explicitly selects a target
        // that automatic combat was resting. Failed volleys still time out.
        if(rally.pending)for(unsigned i=0;i<4;++i)if(is_comp(i))
            pl[i].volleys.erase(rally.zone?rally.zone:hit->id);
        rally.kind=kind;rally.node=node;ordered_enemy=*hit;
    }
    // An empty lane means a short move, never blind fire. Only approach on
    // known ground. Recheck the actual stick step as doors and lifts change.
    bool direct_squad(Player& p,float hx,float hy,float hz,float gap,unsigned peers,uint32_t& out){
        if(p.target==-7)p.target=-2;
        if(p.deck||p.waiting_for||std::fabs(p.y-hy)>1.5f)return false;
        auto& motion=p.motion;
        if(gap>(motion.order_rejoin?20.f:22.f)){motion.order_rejoin=true;return false;}
        const unsigned self=unsigned(&p-pl.data());
        const bool melee=melee_seat(self,int(r32(G_PLAYERS+PLAYER_STRIDE*self+0x08)&7));
        const auto* form=gdl::bestiary::active_form(self);
        const bool close_only=melee && form;
        const float strike=form&&form_tactics?form_plan(self,*form).strike:tactics.melee_reach;
        const auto& e=ordered_enemy;
        if(rally.id){
            const float distance=std::hypot(e.x-p.x,e.z-p.z,e.y-p.y);
            const float dc=std::hypot(e.x-p.x,e.z-p.z)-(e.generator>=0?1.f:e.r);
            const bool visible=!nav.ready||!use_nav||!wall_between(p.x,p.y,p.z,e.x,e.y,e.z);
            const bool in_range=close_only?(rally.zone||can_target(p,e)) &&
                dc<=strike && std::fabs(e.y-p.y)<=3.f:
                rally.zone?(!ordered_reach||distance<=ordered_reach)&&distance<48.f+e.r:
                can_target(p,e)&&std::fabs(e.y-p.y)<=3.f&&(melee?dc<=tactics.melee_reach+1.2f:distance<(form&&form->specialist()?14.f:25.f)+e.r); // where an arrow or bomb comes down
            if(in_range&&visible&&!resting_target(p,e,rally.zone)&&!potion_in_line(p,e.x,e.z)){
                p.path.clear();p.dir=-1;p.edge_frames=p.edge_total=0;
                p.focus=e.id;p.shot_zone=rally.zone;p.target=-7;
                motion.order_rejoin=false;
                out=turn_and_fire(p,e.x,e.z);
                const float turbo_reach=p.rage>=100.f?8.f:(!boss_level()?12.f:5.f);
                if((out&FIGHT)&&!combo_partner_ahead(p)&&!turbo_near_barrel(p)&&dc<=turbo_reach&&p.rage>=60&&(big_foe(e)||e.generator>=0||rally.zone)&&can_team_turbo(self)){
                    p.turbo_until=int(frames)+30;out|=TURBO;
                }
                return true;
            }
            // Close in on an ordered enemy/generator using full pathfinding when out of reach or around a corner.
            if(!rally.zone&&can_target(p,e)&&!resting_target(p,e,0)&&std::hypot(e.x-hx,e.z-hz)<=24.f){
                p.focus=e.id;p.target=-7;p.tx=e.x;p.tz=e.z;p.goal_y=e.y;
                motion.order_rejoin=false;
                return false;
            }
        }else if(rally.item_index>=0){
            if(const auto* item=find_item(rally.item_index);item&&current_item(*item)){
                if(rally.assignee>=0&&rally.assignee!=int(self)){
                    p.path.clear();p.dir=-1;p.edge_frames=p.edge_total=0;
                    out=guard_caller(p,hx,hy,hz,5.5f);
                    return true;
                }
                const float d=std::hypot(item->x-p.x,item->z-p.z);
                if(rally.order_kind==Rally::ORD_BREAKABLE){
                    const bool is_exp=(item->sub==0x2C||item->sub==0x2D);
                    const bool visible=!nav.ready||!use_nav||!wall_between(p.x,p.y,p.z,item->x,item->y,item->z);
                    if(visible&&(!is_exp||!explosive_near_player(*item))&&
                       (!close_only||std::fabs(item->y-p.y)<=3.f)&&
                       d<=(close_only?tactics.melee_reach:melee?tactics.melee_reach+1.2f:tactics.ranged_reach+3.f)&&!potion_in_line(p,item->x,item->z)){
                        p.path.clear();p.dir=-1;p.edge_frames=p.edge_total=0;
                        p.target=-7;out=turn_and_fire(p,item->x,item->z);return true;
                    }
                    if(is_exp&&melee){p.path.clear();p.dir=-1;p.edge_frames=p.edge_total=0;out=guard_caller(p,hx,hy,hz,5.5f);return true;}
                }else if(rally.order_kind==Rally::ORD_SWITCH&&d<1.4f&&std::fabs(item->y-p.y)<1.5f){
                    p.path.clear();p.dir=-1;p.edge_frames=p.edge_total=0;
                    p.target=-7;out=guard_caller(p,p.x,p.y,p.z,5.5f);return true;
                }
                p.target=-7;p.tx=item->x;p.tz=item->z;p.goal_y=item->y;
                motion.order_rejoin=false;
                return false;
            }
        }
        if(!nav.ready||!use_nav||std::fabs(p.y-rally.y)>1.5f)return false;
        // Push 11.5 units ahead along the pointed ray (shortened cleanly before any wall).
        float push=11.5f;
        for(float d=11.5f;d>=2.5f;d-=1.f){
            const float px=rally.x+d*rally.ux,pz=rally.z+d*rally.uz;
            if(!wall_between(rally.x,rally.y,rally.z,px,rally.y,pz,true)){push=d;break;}
            push=d-1.f;
        }
        push=std::max(2.5f,push);
        const float x=rally.x+push*rally.ux,z=rally.z+push*rally.uz;
        // A caller moving across the leash used to alternate the goal
        // between the order and the caller on consecutive ticks.
        if(std::hypot(x-hx,z-hz)>(motion.order_rejoin?19.f:21.f)){motion.order_rejoin=true;return false;}
        motion.order_rejoin=false;
        // Keep the assignment through crossing paths and camera turns.
        // Each actual step still has to clear bodies, items and the floor.
        if(!motion.order_assigned){
            motion.order_assigned=true;
            peers&=rally.responders;
            const float width=__builtin_popcount(peers)>1?2.8f:1.05f;
            const float offset=width*travel_side(self,peers,{rally.ux,rally.uz});
            motion.order_offset={-rally.uz*offset,rally.ux*offset};
        }
        auto offset=motion.order_offset;
        if(wall_between(x,rally.y,z,x+offset.x,rally.y,z+offset.z,true))offset={};
        const float dx=x+offset.x-p.x,dz=z+offset.z-p.z;
        const float d=std::hypot(dx,dz);
        p.target=-7;
        if(d>(dot(offset,offset)>0.f?0.85f:1.35f)&&frames>=p.lane_retry){
            // Shorten a blocked order to the reachable part of the lane.
            const float step=std::clamp(d,1.1f,3.5f);
            const Heading toward{dx/d,dz/d};
            auto advance=[&](Heading v,float length){
                return rejoin_step(p,{p.x+v.x*length,p.y,p.z+v.z*length},out,true);
            };
            // Shared spawn points have no separation vector. Send the outer
            // responders to opposite sides until the party has spread out.
            int split=0;
            for(unsigned j=0;j<4;++j)if(j!=self&&(rally.responders&(1u<<j))&&player_state(j)==PS_PLAY){
                const auto& q=rider_pos[j];
                if(std::fabs(q.y-p.y)<1.5f&&std::hypot(q.x-p.x,q.z-p.z)<std::max(1.2f,contact_distance(self,j)))
                    split+=self>j?1:-1;
            }
            if(split||order_body_in_way(p,toward,step)||order_body_in_way(p,heading(stick_for(dx,dz)),0.72f)){
                // Pick a short tangent around a teammate. Prefer the last
                // world bearing through camera turns and stop near a full goal.
                int best=-1;float score=-1.f;
                const float yaw=steering_yaw(),sn=std::sin(yaw),cs=std::cos(yaw);
                for(int dir=0;d>1.65f&&dir<8;++dir){
                    const auto v=heading(dir,sn,cs);
                    const float forward=dot(v,toward);
                    if(forward< -0.4f)continue;
                    const float side=split?-float(split):((self&1)?0.04f:-0.04f);
                    float merit=forward+side*(v.x*toward.z-v.z*toward.x);
                    if(p.motion.last_step&&frames-p.motion.last_step<=4)merit+=0.42f*dot(p.motion.last,v);
                    if(merit<=score||!order_step_clear(p,v,1.25f))continue;
                    best=dir;score=merit;
                }
                if(best>=0&&advance(heading(best,sn,cs),1.25f)){p.target=-7;return true;}
            }else if(advance(toward,step)||(step>1.5f&&frames>=p.lane_retry&&advance(toward,1.1f))){
                p.target=-7;
                return true;
            }
            // Route around items or corners rather than stopping short of the RT point.
            if(d>2.f){
                p.target=-7;p.tx=x+offset.x;p.tz=z+offset.z;p.goal_y=rally.y;
                return false;
            }
        }
        p.path.clear();p.dir=-1;p.edge_frames=p.edge_total=0;
        out=guard_caller(p,p.x,p.y,p.z,7.f);
        return true;
    }
    void read_support(){
        for(unsigned j=0;j<4;++j){
            auto& s=support[j];
            if(!is_human(j)||player_state(j)!=PS_PLAY){s={};continue;}
            const auto base=G_PLAYERS+j*PLAYER_STRIDE;
            const auto act=r32(base+P_ACTION);
            const bool hurt=getting_up(j)||act==0x60||act==0x66||act==0x67;
            const bool power=(act>=0x3d&&act<=0x46)||(act>=0x5c&&act<=0x5f);
            if(power&&!s.powered)s.strike_until=frames+15;
            s.powered=power;
            s.rage=rf(base+0x75C);
            s.turbo_ready=s.rage>=60.f&&!hurt&&r32(base+0x610)==0&&!(r32(base+0xFC)&0x400u);
            const auto& h=rider_pos[j];
            const auto& trail=trails[j];
            // Cover a player who pauses to examine a wall, pickup or door.
            // Release at the first new step. No per-follower item scans.
            if(frames-trail.last_step<8||trail.deck||hurt||!boss_aim.empty())s.searching=false;
            else if(samples%6==0){
                s.searching=nav.ready&&use_nav&&wall_between(h.x,h.y,h.z,
                    h.x+2.f*rf(base+0x28),h.y,h.z+2.f*rf(base+0x30));
                if(!s.searching)for(const auto& item:items){
                    if(item.cls!=1&&item.cls!=7)continue;
                    const float dx=h.x-item.x,dz=h.z-item.z;
                    if(dx*dx+dz*dz<8.f&&std::fabs(h.y-item.y)<1.6f&&current_item(item)){
                        s.searching=true;break;
                    }
                }
            }
            const bool moving=trail.count>=3&&frames-trail.last_step<=5&&!trail.deck;
            if(moving||(hurt&&!s.helpless)){
                const auto old=moving?trail.back(2):h;
                const float dx=h.x-old.x,dz=h.z-old.z;
                float nearest=6.f;
                uint32_t attacker=0;
                for(const auto& e:enemies){
                    if(e.generator>=0||e.critter||std::fabs(e.y-h.y)>2.f)continue;
                    const float x=h.x-e.x,z=h.z-e.z,d2=x*x+z*z;
                    if(d2>81.f)continue;
                    if(moving&&e.victim==int(j)&&dx*x+dz*z>0.f&&
                       (dx*x+dz*z)*(dx*x+dz*z)>0.4f*(dx*dx+dz*dz)*d2)
                        s.retreat_until=frames+9;
                    // No definitive last-hit record survives a knockdown. Only
                    // counter a nearby threat committed to this player.
                    if(hurt&&!s.helpless&&e.victim==int(j)&&d2<nearest*nearest){
                        nearest=std::sqrt(d2);attacker=e.id;
                    }
                }
                if(hurt&&!s.helpless){s.counter=attacker;s.counter_until=frames+36;}
            }
            s.helpless=hurt;
            if(frames>=s.counter_until)s.counter=0;
            if(hurt||frames>=s.retreat_until){s.guard=4;continue;}
            float best=0.f;
            unsigned guard=4;
            for(unsigned i=0;i<4;++i)if(is_comp(i)&&player_state(i)==PS_PLAY&&!getting_up(i)){
                const auto& q=rider_pos[i];
                if(q.moving||std::fabs(q.y-h.y)>1.5f||rf(G_PLAYERS+i*PLAYER_STRIDE+P_HEALTH)<tactics.retreat_health)continue;
                const float d=std::hypot(q.x-h.x,q.z-h.z);
                if(d>8.f)continue;
                const float score=d+(i==s.guard?2.f:0.f);
                if(score>best){best=score;guard=i;}
            }
            s.guard=guard;
        }
    }
    // ---- companion decision layer ---------------------------------------------
    // companion_brain.h decides where a hero goes, companion_scout.h remembers
    // the level. Here: what they see, when they are in charge, and the failures.
    const Enemy* find_enemy(uint32_t id) const {
        for(const auto& e:enemies)if(e.id==id&&!e.critter)return &e;
        return nullptr;
    }
    // Only what the guest counts as in view is live: elsewhere no creature
    // strikes and no generator takes damage (EN_CR_SEEN_FAR; item flags on
    // screen / always active). The flags flicker at the edge of the view.
    void light_foes(){
        if(lit.size()>1024)lit.clear();
        const uint32_t base=r32(G_ITEMS);
        for(const auto& e:enemies)if(!e.critter&&(e.generator>=0?
            (r16(base+ITEM_STRIDE*uint32_t(e.generator)+0xAC)&0x4040)!=0:r16(e.id+0x2B8)!=0))lit[e.id]=frames;
    }
    bool live(uint32_t id) const {
        const auto it=lit.find(id);
        return it!=lit.end()&&frames-it->second<=15;
    }
    const Enemy* find_prey(uint32_t id) const {return live(id)?find_enemy(id):nullptr;}
    // Item origins and flying monsters float above the floor to walk to.
    float ground_under(float x,float y,float z) const {
        const int col=column(int(std::floor(x/cell)),int(std::floor(z/cell)));
        float best=-1e9f;
        if(col>=0)for(float f:nav.floors[size_t(col)])if(f<=y+0.7f&&y-f<6.f&&f>best)best=f;
        return best>-1e8f?best:y;
    }
    // One scouting step over the floor and wall map (ScoutMap::propose).
    bool scout_step(const gdl::companion::Vec& a,const gdl::companion::Vec& b,gdl::companion::Vec& landed,float& cost){
        Cell from=cell_of(a.x,a.z,a.y);
        const float dx=b.x-a.x,dz=b.z-a.z;
        const float span=std::max(std::fabs(dx),std::fabs(dz))*2.f/cell;
        if(!(span<=32.f))return false;
        const int steps=std::max(1,int(std::ceil(span)));
        const float ya=height_of(cell_l(from));
        for(int i=1;i<=steps;++i){
            const float t=float(i)/steps;
            const int cx=int(std::floor((a.x+dx*t)/cell)),cz=int(std::floor((a.z+dz*t)/cell));
            const int ox=cell_x(from),oz=cell_z(from);
            if(cx==ox&&cz==oz)continue;
            auto pass=[&](int x,int z,Cell& result){
                const float y=nav_step(from,x,z);
                // No drops that cannot be climbed again, and no step onto
                // closed ground. One already there may walk off it.
                if(!std::isfinite(y)||one_way(from,cell_key(x,z,layer_of(y)))||
                   (closed_column(x,z,y)&&!closed_column(cell_x(from),cell_z(from),height_of(cell_l(from)))))return false;
                result=cell_key(x,z,layer_of(y));
                return !blocked_cells.count(result)&&!blocked_edges.count(edge_key(from,result));
            };
            Cell next,side;
            if(cx!=ox&&cz!=oz&&(!pass(cx,oz,side)||!pass(ox,cz,side)))return false;
            if(!pass(cx,cz,next))return false;
            from=next;
        }
        landed={(cell_x(from)+0.5f)*cell,height_of(cell_l(from)),(cell_z(from)+0.5f)*cell};
        const int col=column(cell_x(from),cell_z(from));
        const bool rim=col>=0&&!nav.clearance.empty()&&!nav.clearance[size_t(col)];
        cost=std::hypot(dx,dz)+0.3f*std::fabs(landed.y-ya)+(rim?1.f:0.f);
        return true;
    }
    // ---- where a rover can go from the leader ----
    // Floor reachable from a human without a drop that cannot be climbed again
    // and without closed ground, up to reach_walk on foot: the ground the
    // squad fights on. Shared by the squad. A new one grows a share of the
    // search budget at a time beside the finished one, which answers until it
    // is replaced: when the human moves on, after a while, or when the ways
    // change (doors, blocked steps, items taken). A monster is fought
    // only when it stands on this floor, or, for a ranged hero, when a spot of
    // it within range has a clear line to it.
    static constexpr float reach_walk=16.f;
    static constexpr unsigned reach_rebuild=300;
    static constexpr uint64_t reach_share=3000;      // per tick, of the search budget
    struct Verdict {unsigned built=0;Cell at=0;bool ok=false;float x=0,y=0,z=0,radius=0;};
    struct ReachMap {
        Cell origin=0;bool live=false,done=false;
        unsigned since=0,built=0;uint64_t ways=0;
        std::unordered_map<Cell,float> cost;         // finished
        std::unordered_map<uint64_t,Verdict> approaches;
        bool growing=false,stand_closed=false;      // the next one
        Cell grow_origin=0;unsigned grow_since=0;uint64_t grow_ways=0;
        std::unordered_map<Cell,float> grow;
        std::vector<std::pair<float,Cell>> open;
    };
    std::array<ReachMap,4> squad_floor;              // by human seat
    unsigned reach_built=0;
    uint64_t ways() const {
        uint64_t h=uint64_t(blocked_edges.size())*0x9E3779B97F4A7C15ull^uint64_t(blocked_cells.size())*0xC2B2AE3D27D4EB4Full^
                   uint64_t(closed_ground.size())*0x165667B19E3779F9ull^uint64_t(items.size())<<7;
        for(const auto& s:shut){uint32_t x,z;std::memcpy(&x,&s.x,4);std::memcpy(&z,&s.z,4);h=(h^x)*0x100000001B3ull^z;}
        return h;
    }
    bool foes_near(unsigned seat) const {
        const auto& q=rider_pos[seat];
        const float r=reach_walk+brain_range;
        for(const auto& e:enemies)
            if(!e.critter&&std::fabs(e.x-q.x)<r&&std::fabs(e.z-q.z)<r&&std::fabs(e.y-q.y)<12.f)return true;
        return false;
    }
    void grow_reach(unsigned seat){
        auto& r=squad_floor[seat];
        const auto& q=rider_pos[seat];
        const Cell here=cell_of(q.x,q.z,q.y);
        const uint64_t now_ways=ways();
        // A map being grown is finished first, unless the ways changed under it:
        // a human on the move would otherwise never see one done.
        const bool moved=!r.live||std::max(std::abs(cell_x(here)-cell_x(r.origin)),std::abs(cell_z(here)-cell_z(r.origin)))>2||
            std::abs(cell_l(here)-cell_l(r.origin))>5;
        if(r.growing?r.grow_ways!=now_ways:(moved||r.ways!=now_ways||frames-r.since>=reach_rebuild)){
            r.growing=true;r.grow_origin=here;r.grow_since=frames;r.grow_ways=now_ways;
            r.stand_closed=closed_column(cell_x(here),cell_z(here),q.y);
            r.grow.clear();r.open.clear();
            r.grow[here]=0.f;r.open.push_back({0.f,here});
        }
        if(!r.growing)return;
        const bool stand_closed=r.stand_closed;
        const uint64_t stop=std::min(search_end,wall_tests+reach_share);
        auto later=[](const std::pair<float,Cell>& a,const std::pair<float,Cell>& b){return a.first!=b.first?a.first>b.first:a.second>b.second;};
        while(!r.open.empty()&&wall_tests<stop){
            std::pop_heap(r.open.begin(),r.open.end(),later);
            const auto [c,from]=r.open.back();r.open.pop_back();
            if(c>r.grow[from])continue;
            wall_tests+=4;
            const float above=height_of(cell_l(from));
            bool open_side[4]{};
            for(int d=0;d<8;++d){
                const int x=cell_x(from)+DIR_DX[d],z=cell_z(from)+DIR_DZ[d];
                if((d&1)&&(!open_side[d/2]||!open_side[((d+1)&7)/2]))continue;
                const float y=nav_step(from,x,z);
                // Both ways: a step down that cannot be climbed again splits the
                // floor, so every hero on it can walk to every other cell.
                bool ok=std::isfinite(y)&&(stand_closed||!closed_column(x,z,y));
                const Cell to=ok?cell_key(x,z,layer_of(y)):0;
                ok=ok&&!one_way(from,to)&&!blocked_cells.count(to)&&!blocked_edges.count(edge_key(from,to));
                if(!(d&1))open_side[d/2]=ok;
                if(!ok)continue;
                const float ng=c+((d&1)?1.41f:1.f)*cell+0.3f*std::fabs(y-above);
                if(ng>reach_walk)continue;
                auto [it,added]=r.grow.try_emplace(to,ng);
                if(!added){if(ng>=it->second-0.0001f)continue;it->second=ng;}
                r.open.push_back({ng,to});std::push_heap(r.open.begin(),r.open.end(),later);
            }
        }
        if(!r.open.empty())return;
        r.cost.swap(r.grow);r.grow.clear();r.growing=false;
        r.origin=r.grow_origin;r.since=r.grow_since;r.ways=r.grow_ways;
        r.live=r.done=true;r.built=++reach_built;r.approaches.clear();
    }
    // Walking cost from the human to a cell of this floor near (x, y, z), or -1.
    float reach_cost(const ReachMap& r,float x,float y,float z,int spread=1,Cell* at=nullptr) const {
        const int cx=int(std::floor(x/cell)),cz=int(std::floor(z/cell));
        float best=-1.f;
        for(int dz=-spread;dz<=spread;++dz)for(int dx=-spread;dx<=spread;++dx){
            const int col=column(cx+dx,cz+dz);
            if(col<0)continue;
            for(const float f:nav.floors[size_t(col)]){
                if(f>y+0.7f||y-f>2.f)continue;
                const auto it=r.cost.find(cell_key(cx+dx,cz+dz,layer_of(f)));
                if(it==r.cost.end()||(best>=0&&it->second>=best))continue;
                // A neighbouring cell only counts on the same side of a shut door.
                if((dx||dz)&&behind_door((cx+dx+0.5f)*cell,f,(cz+dz+0.5f)*cell,x,z))continue;
                best=it->second;
                if(at)*at=it->first;
            }
        }
        return best;
    }
    // Can a hero of the squad fight this monster from the squad's floor?
    // Unknown while the map still grows: no, unless the hero is already in reach.
    const Verdict& reach_foe(ReachMap& r,const Enemy& e,bool melee,const gdl::bestiary::Plan& weapon){
        // A bomber, an archer and a melee fighter can see the same monster
        // across a gap but need different ground to fight it from.
        const float reach=melee?0.f:weapon.shoots?weapon.strike:tactics.ranged_reach;
        uint32_t bits;std::memcpy(&bits,&reach,sizeof bits);
        auto& v=r.approaches[(uint64_t(bits)<<32)|e.id];
        const Cell at=cell_of(e.x,e.z,e.y);
        if(v.built==r.built&&v.at==at&&v.radius==e.r)return v;
        v={};
        if(!r.done)return v;                         // asked again next decision
        v.built=r.built;v.at=at;v.radius=e.r;
        const float ground=ground_under(e.x,e.y,e.z);
        // The floor cell to walk to: the monster's own, or one beside it.
        Cell stand=0;
        if(reach_cost(r,e.x,ground,e.z,melee?1:0,&stand)>=0.f){
            v.ok=true;v.x=e.x;v.y=ground;v.z=e.z;
            if(cell_x(stand)!=int(std::floor(e.x/cell))||cell_z(stand)!=int(std::floor(e.z/cell))){
                v.x=(cell_x(stand)+0.5f)*cell;v.z=(cell_z(stand)+0.5f)*cell;v.y=height_of(cell_l(stand));
            }
            return v;
        }
        if(melee)return v;
        // A spot within range with a clear line: the nearest few by walk, then by distance.
        const float range=reach+std::clamp(e.r,0.f,1.5f)-0.25f;   // to its body
        const int n=int(std::ceil(range/cell)),cx=int(std::floor(e.x/cell)),cz=int(std::floor(e.z/cell));
        struct Spot {float rank,x,y,z;};
        std::vector<Spot> spots;
        for(int dz=-n;dz<=n;++dz)for(int dx=-n;dx<=n;++dx){
            const float x=(cx+dx+0.5f)*cell,z=(cz+dz+0.5f)*cell,d=std::hypot(x-e.x,z-e.z);
            if(d>range||d<1.5f)continue;
            const int col=column(cx+dx,cz+dz);
            if(col<0)continue;
            for(const float f:nav.floors[size_t(col)]){
                if(std::fabs(f-ground)>3.f)continue;
                const auto it=r.cost.find(cell_key(cx+dx,cz+dz,layer_of(f)));
                if(it!=r.cost.end())spots.push_back({it->second+0.5f*d,x,f,z});
            }
        }
        const size_t probes=std::min<size_t>(spots.size(),6);
        std::partial_sort(spots.begin(),spots.begin()+probes,spots.end(),[](const Spot& a,const Spot& b){
            if(a.rank!=b.rank)return a.rank<b.rank;
            return a.x!=b.x?a.x<b.x:a.z!=b.z?a.z<b.z:a.y<b.y;
        });
        for(size_t i=0;i<probes;++i){
            const auto& s=spots[i];
            if(wall_between(s.x,s.y,s.z,e.x,e.y,e.z))continue;
            v.ok=true;v.x=s.x;v.y=s.y;v.z=s.z;break;
        }
        return v;
    }
    // Walking distance on the floor map, or the straight line when a short
    // search does not connect the two. Negative: no share of the search left.
    float walking_distance(const Player& p,float x,float y,float z){
        const float line=std::hypot(x-p.x,z-p.z);
        const Cell start=cell_of(p.x,p.z,p.y),goal=cell_of(x,z,y);
        struct Node {float f;Cell c;bool operator<(const Node &o)const{return f>o.f;}};
        std::priority_queue<Node> open;
        auto& g=search_visits;
        auto h=[&](Cell c){const float dx=float(std::abs(cell_x(c)-cell_x(goal))),dz=float(std::abs(cell_z(c)-cell_z(goal)));return std::max(dx,dz)+0.41f*std::min(dx,dz);};
        g.begin(start);open.push({h(start),start});
        for(int expanded=0;!open.empty()&&expanded<900;){
            if(search_spent())return -1.f;
            const Node n=open.top();open.pop();
            const float gc=g.find(n.c)->cost;
            if(same_column(n.c,goal)&&same_storey(n.c,goal))return std::max(line,gc*cell);
            if(n.f>gc+h(n.c)+0.001f)continue;
            ++expanded;wall_tests+=12;
            bool side[4];
            for(int d=0;d<8;d+=2)side[d/2]=std::isfinite(nav_step(n.c,cell_x(n.c)+DIR_DX[d],cell_z(n.c)+DIR_DZ[d]));
            for(int d=0;d<8;++d){
                if((d&1)?!side[d/2]||!side[((d+1)&7)/2]:!side[d/2])continue;
                const int cx=cell_x(n.c)+DIR_DX[d],cz=cell_z(n.c)+DIR_DZ[d];
                const float ny=nav_step(n.c,cx,cz);
                if(std::isnan(ny))continue;
                const Cell c=cell_key(cx,cz,layer_of(ny));
                if(blocked_cells.count(c)||blocked_edges.count(edge_key(n.c,c)))continue;
                const float ng=gc+((d&1)?1.41f:1.f)+0.3f*std::fabs(ny-height_of(cell_l(n.c)));
                if(g.improve(c,ng,n.c))open.push({ng+h(c),c});
            }
        }
        return line;
    }
    // A fight with a boss nearby belongs to the formation code. A critter
    // elsewhere on the level does not keep the squad at heel.
    bool boss_near(const Player& p,float hx,float hz) const {
        if(boss_level())return true;
        for(const auto& e:boss_aim)
            if(std::min(std::hypot(e.x-hx,e.z-hz),std::hypot(e.x-p.x,e.z-p.z))<30.f+e.r)return true;
        return false;
    }
    static bool chases(const gdl::companion::Intent& in){
        return in.target&&(in.goal==gdl::companion::Goal::Hunt||in.goal==gdl::companion::Goal::Rescue);
    }
    // After the distance: the place's key, whether the previous target is gone,
    // and the number of monsters within 4 units.
    void log_intent(unsigned index,float gap,bool killed=false){
        if(!party_trace||!log)return;
        const auto& in=minds[index].intent;
        log<<"BRAIN "<<frames<<' '<<index+1<<' '<<gdl::companion::goal_name(in.goal)<<' '<<in.target
           <<' '<<in.place.x<<' '<<in.place.y<<' '<<in.place.z<<' '<<in.score<<' ';
        for(const char* c=*in.why?in.why:"-";*c;++c)log<<(*c==' '?'_':*c);   // one word per field
        const auto& q=rider_pos[index];
        int near=0;
        for(const auto& e:enemies)near+=e.generator<0&&!e.critter&&std::fabs(e.y-q.y)<3.f&&std::hypot(e.x-q.x,e.z-q.z)<4.f;
        log<<' '<<gap<<' '<<in.place_key<<' '<<killed<<' '<<near<<'\n';
    }
    // Something ahead of the Brain is in charge: start afresh afterwards.
    void rest_mind(unsigned index,float gap,const char* why){
        auto& m=minds[index];
        if(m.busy!=why&&party_trace&&log)log<<"BUSY "<<frames<<' '<<index+1<<' '<<why<<'\n';
        m.busy=why;
        pl[index].roving=m.homing=m.alarm=false;m.next=0;m.walk_at=0;
        if(m.intent.goal==gdl::companion::Goal::Escort&&!m.intent.target)return;
        m.brain.reset();m.intent={};m.intent.why=why;
        log_intent(index,gap);
    }
    // A pool slot's creature is gone; the one that takes its place is not "unreachable" because of it.
    void forget_foe(uint32_t id){
        for(auto& p:pl)if(p.motion.spot.foe==id)p.motion.spot={};
        for(auto& m:minds){
            if(!m.lost.empty())m.lost.erase(id);
            m.brain.forget(id);
        }
    }
    // Companions decide on different ticks (guest frames and the seat only), so the sight tests of a whole
    // squad never land on one. A decision brought forward (an alarm, a dead target) falls back into step
    // within 3 to 8 frames.
    static unsigned next_think(unsigned now,unsigned index){
        constexpr unsigned phase[4]={1,2,4,0};
        const unsigned wait=think_every-(now+think_every-phase[index&3])%think_every;
        return now+(wait<think_every/2?wait+think_every:wait);
    }
    // No route, or no progress on one. Remember it and decide again.
    void rove_failed(unsigned index,bool no_route=false){
        auto& m=minds[index];
        if(chases(m.intent)){
            if(m.lost.size()>64)m.lost.clear();
            m.lost[m.intent.target]=frames+foe_rest;
            // Seen across a wall or a moat: the pack around it is no nearer,
            // so don't stand here trying them one after the other.
            const auto* foe=no_route?find_enemy(m.intent.target):nullptr;
            const auto& p=pl[index];
            const float far=foe?std::hypot(foe->x-p.x,foe->z-p.z):0.f;
            if(foe)for(const auto& e:enemies)if(!e.critter&&std::fabs(e.y-foe->y)<1.5f&&
                std::hypot(e.x-foe->x,e.z-foe->z)<5.f&&std::hypot(e.x-p.x,e.z-p.z)>far-1.f)m.lost[e.id]=frames+foe_rest;
        }else if(m.intent.place_key){scout_map.failed(frames,m.intent.place_key);}
        // Stand until the Brain has something else, rather than search again.
        m.next=0;m.stand_until=frames+20;m.moved_at=m.closer_at=frames;m.closest=1e9f;
        if(party_trace&&log)log<<"ROVE_FAILED "<<frames<<' '<<index+1<<' '<<m.intent.target<<' '<<m.intent.place_key<<'\n';
    }
    // What the squad has seen of the level, shared by every companion.
    void survey(){
        if(frames<survey_at)return;
        survey_at=frames+5;
        for(unsigned i=0;i<4;++i)if(player_state(i)==PS_PLAY){
            const auto& q=rider_pos[i];
            scout_map.observe(frames,{q.x,q.y,q.z},is_human(i));
            if(!is_human(i))continue;                  // companions report theirs in think()
            for(const auto& e:enemies)if(!e.critter&&std::fabs(e.y-q.y)<4.f&&std::hypot(e.x-q.x,e.z-q.z)<14.f&&
                !behind_door(q.x,q.y,q.z,e.x,e.z)&&!wall_between(q.x,q.y,q.z,e.x,e.y,e.z)){
                scout_map.saw_foe(frames,e.id,{e.x,e.y,e.z},e.generator>=0);sighted.insert(e.id);
            }
        }
        // Asleep is not gone: scouting still leads towards what was seen, and
        // a creature wakes once a hero is near it.
        for(auto it=sighted.begin();it!=sighted.end();)
            if(find_enemy(*it))++it;
            else {scout_map.foe_gone(*it);it=sighted.erase(it);}
    }
    void forget_level(){
        scout_map.reset();sighted.clear();lit.clear();survey_at=0;
        for(auto& r:squad_floor)r=ReachMap{};
        for(auto& r:resumes)r=RouteResume{};
        for(unsigned i=0;i<4;++i){minds[i]=Mind{};pl[i].roving=false;}
    }
    // The exit, or a key nearby while a locked door needs one.
    const Item* squad_objective(float hx,float hy,float hz) const {
        bool keys=doors.empty();
        for(unsigned i=0;i<4&&!keys;++i)keys=player_state(i)==PS_PLAY&&r32(G_PLAYERS+PLAYER_STRIDE*i+P_KEYS)!=0;
        const Item* best=nullptr;float bd=1e9f;
        for(const auto& i:items){
            const bool key=i.cls==1&&i.sub==2;
            if(!is_exit(i)&&!(key&&!keys&&current_item(i)))continue;
            float d=std::hypot(i.x-hx,i.z-hz)+3.f*std::fabs(i.y-hy);
            if(key){if(d>48.f)continue;d-=1000.f;}      // any near key before the exit
            if(d<bd){bd=d;best=&i;}
        }
        return best;
    }
    // The leader's camera (their own pane in split screen) sees about 40 units
    // up the screen, 20 to either side and 13 down. A hero
    // waiting beyond that is lost from sight.
    // Nor does anybody squeeze past the leader on a stair or in a passage for a look round.
    void keep_in_view(std::vector<gdl::companion::Place>& places,const Player& p,const Trail::Point& leader,unsigned seat) const {
        const float yaw=GuestView{ram,ram_bytes}.yaw(int(seat)),sn=std::sin(yaw),cs=std::cos(yaw);
        size_t kept=0;
        const float ax=leader.x-p.x,az=leader.z-p.z,gap=std::hypot(ax,az);
        const bool plugged=gap>0.5f&&std::fabs(leader.y-p.y)<5.f&&
            shoulder_width(leader.x,leader.y,leader.z,{az/gap,-ax/gap})<1.5f&&
            shoulder_width(leader.x,leader.y,leader.z,{-az/gap,ax/gap})<1.5f;
        for(auto place:places){
            if(plugged&&(place.at.x-leader.x)*ax+(place.at.z-leader.z)*az>-gap)continue;      // on the leader's far side
            const float x=place.at.x-leader.x,z=place.at.z-leader.z;
            const float up=-x*sn-z*cs,side=std::fabs(x*cs-z*sn);
            const float beyond=std::max({up-40.f,-13.f-up,side-20.f});
            if(beyond>3.f)continue;
            // Against a wall or a ledge the game's own collision can wedge a hero.
            const int col=column(int(std::floor(place.at.x/cell)),int(std::floor(place.at.z/cell)));
            if(col>=0&&size_t(col)<nav.clearance.size()&&!nav.clearance[size_t(col)])continue;
            if(beyond>0.f)place.value*=0.5f;
            places[kept++]=place;
        }
        places.resize(kept);
    }
    // Fill the View, ask the Brain and watch the walk it asked for. True
    // while this hero acts on its own, away from the escort code.
    bool think(Player& p,unsigned index,const Trail::Point& leader,float leader_hp,bool distress,
               const Support& team,const Trail& route,Heading travel,const char* busy,
               const gdl::bestiary::Form* form,const gdl::bestiary::Plan& weapon,bool melee,float fuse_range){
        using gdl::companion::Goal;
        using gdl::companion::Vec;
        auto& m=minds[index];
        m.seen=samples;m.homing=false;
        const float gap=std::hypot(leader.x-p.x,leader.z-p.z);
        if(m.recalled&&gap<7.5f){m.recalled=false;m.home_until=frames+150;}
        const auto self=G_PLAYERS+PLAYER_STRIDE*index;
        if(!busy){
            if(m.recalled||frames<m.home_until)busy="recalled";
            else if(r32(self+P_TRANSPORT_WAIT)||r32(self+P_TRANSPORT_FADE))busy="transporter";
            else if(boss_near(p,leader.x,leader.z))busy="boss";
        }
        if(busy){
            rest_mind(index,gap,busy);
            return false;
        }
        if(m.busy&&party_trace&&log)log<<"BUSY "<<frames<<' '<<index+1<<" none\n";
        m.busy=nullptr;
        const bool alarm=distress||p.hp<tactics.retreat_health;
        if(alarm&&!m.alarm)m.next=0;
        m.alarm=alarm;
        const auto* prey=chases(m.intent)?find_prey(m.intent.target):nullptr;
        if(m.intent.target&&!prey)m.next=0;
        // Stalled, or circling an obstacle without getting closer. Trading
        // blows on the spot and holding a post are not failures.
        const bool walking=prey||m.intent.goal==Goal::Scout;
        const float left=std::hypot((prey?prey->x:m.intent.place.x)-p.x,(prey?prey->z:m.intent.place.z)-p.z);
        if(std::hypot(p.x-m.mark_x,p.z-m.mark_z)>1.5f){m.mark_x=p.x;m.mark_z=p.z;m.moved_at=frames;}
        if(left<m.closest-1.f){m.closest=left;m.closer_at=frames;}
        if(!walking||((p.held&(FIGHT|MAGIC))&&p.path.empty())||getting_up(index)||(!prey&&left<1.6f))
            m.moved_at=m.closer_at=frames;
        if(walking&&(frames-m.moved_at>60||frames-m.closer_at>300))rove_failed(index);
        if(frames>=m.next){
            m.next=next_think(frames,index);
            view.frame=frames;view.seat=index;
            view.hero_class=int(r32(self+8)&7);view.melee=melee;
            view.form_reach=form?weapon.strike:0.f;
            view.self={p.x,p.y,p.z};view.health=p.hp;
            view.leader={leader.x,leader.y,leader.z};view.leader_health=leader_hp;view.leader_seat=p.anchor;
            view.leader_visible=std::fabs(leader.y-p.y)<3.f&&!wall_between(p.x,p.y,p.z,leader.x,leader.y,leader.z);
            view.leader_helpless=team.helpless;
            view.leader_attacked=player_under_attack(leader.x,leader.y,leader.z);
            view.leader_still=frames-route.last_step;
            view.leader_heading={travel.x,0,travel.z};
            view.max_range=brain_range;
            // On the squad's floor the walk is known at once; off it, ask the route map.
            auto* floor=p.anchor>=0&&p.anchor<4&&squad_floor[p.anchor].live?&squad_floor[p.anchor]:nullptr;
            const float on_floor=floor?reach_cost(*floor,p.x,p.y,p.z,0):-1.f;
            if(on_floor>=0.f)m.walk=std::max(gap,on_floor);
            else if(view.leader_visible||gap<6.f)m.walk=gap;
            else if(frames>=m.walk_at){
                const float walk=walking_distance(p,leader.x,leader.y,leader.z);
                if(walk>=0.f){m.walk=walk;m.walk_at=frames+30;}   // else ask again at the next decision
            }
            view.leader_walk=std::max(m.walk,gap);
            for(unsigned j=0;j<4;++j){
                auto& mate=view.mates[j];mate={};
                if(j==index||!is_comp(j)||player_state(j)!=PS_PLAY)continue;
                const auto& q=rider_pos[j];const auto& in=minds[j].intent;
                mate.active=true;mate.at={q.x,q.y,q.z};mate.health=rf(G_PLAYERS+PLAYER_STRIDE*j+P_HEALTH);
                mate.goal=in.goal;mate.target=in.target;mate.place=in.place;
            }
            view.foes.clear();
            for(const auto& e:enemies){
                if(!can_target(p,e)||std::fabs(e.y-p.y)>12.f)continue;
                const float d=std::hypot(e.x-p.x,e.z-p.z);
                const bool awake=live(e.id);
                if(!awake&&d>=14.f)continue;
                if(d>14.f&&std::hypot(e.x-leader.x,e.z-leader.z)>brain_range+6.f)continue;
                gdl::companion::Foe foe;
                foe.id=e.id;foe.at={e.x,e.y,e.z};foe.radius=e.generator>=0?1.f:e.r;
                foe.life=std::max(0.f,target_life(e.id,0));foe.spawner=e.generator>=0;foe.victim=e.victim;
                const bool locked=behind_door(p.x,p.y,p.z,e.x,e.z);
                foe.visible=d<32.f&&!locked&&!wall_between(p.x,p.y,p.z,e.x,e.y,e.z);
                // Cover the leader against a runner with a fuse, but only
                // when we can already shoot it without going to meet it.
                if(e.fuse&&(!foe.visible||fuse_range<=0.f||d-foe.radius>fuse_range||std::fabs(e.y-p.y)>8.f))continue;
                const auto it=m.lost.find(e.id);
                foe.reachable=!locked&&(it==m.lost.end()||frames>=it->second);
                // Decided before committing: a monster across a moat or a wall is no
                // prey, however near it looks, unless it can be shot from our floor.
                if(foe.reachable&&floor){
                    const float hit=(form?weapon.strike:melee?tactics.melee_reach:tactics.ranged_reach)+foe.radius;
                    const bool in_reach=foe.visible&&d<=hit&&std::fabs(e.y-p.y)<2.f;
                    foe.reachable=in_reach||(on_floor>=0.f&&reach_foe(*floor,e,melee,weapon).ok);
                }
                if(foe.visible&&d<14.f){scout_map.saw_foe(frames,e.id,foe.at,foe.spawner);sighted.insert(e.id);}
                if(form&&awake&&!foe.spawner&&!e.critter&&foe.reachable){
                    const auto target=form_target(p,index,weapon,e,d-foe.radius,std::hypot(e.x-leader.x,e.z-leader.z));
                    foe.preference=gdl::bestiary::taste(*form,weapon,target,p.hp<tactics.eat_health);
                }
                if(awake)view.foes.push_back(foe);      // only these can be fought
            }
            // Cached inside, and one full search a frame for the whole squad.
            const auto* item=squad_objective(leader.x,leader.y,leader.z);
            const Vec at=item?Vec{item->x,item->y,item->z}:Vec{};
            if(!search_spent())scout_map.propose(view,item?&at:nullptr,2.f,
                [this](const Vec& from,const Vec& to,Vec& landed,float& cost){return scout_step(from,to,landed,cost);},m.places);
            view.places=m.places;
            keep_in_view(view.places,p,leader,unsigned(p.anchor));
            const auto next=m.brain.decide(view);
            const auto& old=m.intent;
            // Called home in the middle of a chase by a leader who is standing
            // still: the way there is too long. Don't set out again at once.
            if(next.goal==Goal::Return&&!alarm&&chases(old)&&view.leader_still>30)
                m.lost[old.target]=frames+600;
            const bool killed=old.target&&!find_enemy(old.target);
            const bool changed=next.goal!=old.goal||next.target!=old.target||next.place_key!=old.place_key||
                ((next.goal==Goal::Scout||next.goal==Goal::Wait)&&
                 std::hypot(next.place.x-old.place.x,next.place.z-old.place.z)>0.5f);
            m.intent=next;
            if(changed){
                m.stand_until=0;m.moved_at=m.closer_at=frames;m.closest=1e9f;m.mark_x=p.x;m.mark_z=p.z;
                p.path.clear();p.replan_in=0;
                log_intent(index,gap,killed);
            }
            prey=chases(next)?find_prey(next.target):nullptr;
        }
        switch(m.intent.goal){
        case Goal::Escort:return false;
        // The trail, stairs and lift code already knows the way home.
        case Goal::Return:m.homing=true;return false;
        case Goal::Rescue:
            // Close to the leader the escort code has the better rescue.
            if(!prey||gap<9.f){m.homing=gap>=9.f;return false;}
            break;
        case Goal::Hunt:if(!prey)return false;break;
        default:break;
        }
        return p.roving=true;
    }
    bool companion_decide(Player &p,unsigned index,uint32_t &out) {
        const Tactics &k=tactics;
        p.motion.crossing=false;
        const uint32_t item_base=r32(G_ITEMS);
        // Secret choices store their actual class in the player record and
        // alter egos add eight to it. A picker index is never a class ID.
        const int archetype=int(r32(G_PLAYERS+PLAYER_STRIDE*index+0x08)&7);
        const auto* form=gdl::bestiary::active_form(index);
        // How this body fights. A loaded spread turns a claw into a shooter for one throw.
        const bool by_plan=form&&form_tactics;
        const auto plan=by_plan?form_plan(index,*form):gdl::bestiary::Plan{};
        const bool melee=by_plan?!plan.shoots:form?!form->specialist():melee_class(archetype);
        const bool close_only=melee && form;
        const bool shooter=form && !melee;
        const bool bomber=shooter && form->shot==gdl::bestiary::Bomb;
        // Allow a turn and a complete release before backing off again.
        const unsigned volley_ticks=bomber?25u:shooter?20u:10u;
        const uint32_t self_rec=G_PLAYERS+PLAYER_STRIDE*index;
        if(r32(self_rec+P_TRANSPORT_FADE)!=0u||gdl::companion_teleport::slot_active(index)){
            p.path.clear();p.dir=-1;p.edge_frames=p.edge_total=0;p.px=p.x;p.pz=p.z;
            out=0;return true;
        }
        // The nearest human, and an exit a human already stands on.
        int exit_wait=-1,exit_owner=-1;float hx=0,hy=0,hz=0,hd=1e9f,hfx=0,hfz=0;
        // Formation slots 4 to 5.5 units out: give the player breathing room (companion_brain.h).
        // Brain off: the escort distances of before.
        const float leash=std::min(brain_on?5.0f:5.2f,k.leash);
        constexpr float limit=7.4f;
        // A stable assignment bonus prevents two equally close heroes swapping escorts each tick.
        float best_anchor=1e9f,human_hp=1e9f;int anchor=-1;
        const uint32_t last_focus=p.focus;
        p.focus=0;p.pickup=-1;p.shot_zone=0;p.roving=minds[index].homing=false;p.look={};
        auto available=[&](const Item& item){
            if(!current_item(item))return false;
            const auto it=p.avoid.find(item.index);
            if(it!=p.avoid.end()&&it->second>int(frames))return false;
            for(unsigned j=0;j<4;++j)if(j!=index&&is_comp(j)&&pl[j].pickup==item.index)return false;
            return true;
        };
        int edge_leader=-1;
        // With several humans each has a share of the escort. An exit waits
        // while one of them still plays.
        unsigned playing=0,crew=0;
        for(unsigned j=0;j<4;++j)if(player_state(j)==PS_PLAY){
            playing+=is_human(j)&&(!rally.left||int(j)==rally.caller);crew+=is_comp(j);
        }
        for(unsigned j=0;j<4;++j) {
            const uint32_t Q=G_PLAYERS+PLAYER_STRIDE*j;const int st=int(r32(Q+P_STATE));
            if(rally.left&&int(j)!=rally.caller)continue;
            if(!is_human(j))continue;
            if(st==PS_ON_EXIT){
                if(playing)continue;
                const int post=held_exit(j);
                if(post>=0){exit_wait=post;exit_owner=int(j);}
            }
            if(st!=PS_PLAY&&st!=PS_ON_EXIT)continue;
            if(st==PS_PLAY&&frames<trails[j].edge_until&&edge_leader<0)edge_leader=int(j);
            if(edge_leader>=0&&int(j)!=edge_leader)continue;
            const auto q=pl[j].deck?rider_pos[j]:Trail::Point{rf(Q+P_POS),rf(Q+P_POS+4),rf(Q+P_POS+8)};
            const float x=q.x,y=q.y,z=q.z,d=std::hypot(x-p.x,z-p.z)+2.0f*std::fabs(y-p.y);
            const float hp=rf(Q+P_HEALTH);
            const bool trouble=hp<k.retreat_health||support[j].helpless;
            unsigned escorts=0;
            for(unsigned o=0;o<4;++o)escorts+=o!=index&&is_comp(o)&&player_state(o)==PS_PLAY&&pl[o].anchor==int(j);
            const float rank=d-(p.anchor==int(j)?1.2f:0.f)-(hp<k.retreat_health?2.f:0.f)-
                             (support[j].helpless&&d<7.f?3.f:0.f)+(playing>1&&!trouble&&escorts*playing>=crew?8.f:0.f);
            if(rank<best_anchor||int(j)==edge_leader){best_anchor=rank;anchor=int(j);human_hp=hp;hd=d;hx=x;hy=y;hz=z;hfx=rf(Q+0x28);hfz=rf(Q+0x30);}
        }
        const Item *post=exit_wait>=0?find_item(exit_wait):nullptr;
        if(post)anchor=exit_owner;
        if(p.anchor!=anchor){p.returning=false;p.waiting_for=p.stuck_since=0;p.motion={};p.dir=-1;p.path.clear();minds[index].walk_at=0;}
        p.anchor=anchor;
        if(post){
            if(held_exit(index)==exit_wait){out=0;return true;}
            const auto& approach=trails[anchor];
            if(approach.pad>=0&&frames-approach.pad_frame<240&&p.transport_attempt<approach.pad_frame&&
               (!p.deck||p.deck!=approach.deck)){
                if(const auto* pad=find_item(approach.pad);pad&&pad->cls==11&&
                   std::fabs(p.y-pad->y)<3.f&&std::hypot(p.x-pad->x,p.z-pad->z)<22.f){
                    p.waiting_for=0;p.target=-8;p.tx=pad->x;p.tz=pad->z;p.goal_y=pad->y;
                    if(std::hypot(p.x-p.tx,p.z-p.tz)<0.65f){p.path.clear();p.dir=-1;p.edge_frames=p.edge_total=0;out=0;return true;}
                    return false;
                }
            }
            if(!p.deck&&!p.waiting_for&&!deck_at(post->x,post->y,post->z)){
                p.returning=p.motion.tight=true;
                if(std::fabs(post->y-p.y)>1.5f&&follow_slope(p,approach,out))return true;
                if(frames<p.motion.rejoin_until&&rejoin_trail(p,approach,out))return true;
                p.target=-3;p.tx=post->x;p.tz=post->z;p.goal_y=post->y;return false;
            }
        }
        const bool have_human=hd<1e8f;
        if(!have_human){
            // Cover the continue countdown without pursuing the boss or
            // moving away from the last safe position.
            out=0;
            bool continuing=false;
            for(unsigned j=0;j<4;++j)if(is_human(j)&&player_state(j)==PS_CONTINUE)continuing=true;
            if(continuing&&!rally.left&&!p.deck&&!boss_aim.empty()){
                if(const auto* boss=companion_boss(p)){
                    p.focus=boss->id;
                    p.shot_zone=boss->key;
                    const float x=boss->x-p.x,z=boss->z-p.z;
                    if((!close_only||std::hypot(x,z)<=boss->r+k.melee_reach)&&x*p.face_x+z*p.face_z>0.9f*std::hypot(x,z)*std::hypot(p.face_x,p.face_z))
                        out=FIGHT;
                }
            }
            // An outing may have left the hero far from anyone. Hold the spot
            // and strike what comes near until the human is back.
            if(continuing&&!out&&brain_on&&!rally.left&&!p.deck&&!getting_up(index)){
                p.path.clear();p.dir=-1;p.edge_frames=p.edge_total=0;
                out=guard_caller(p,p.x,p.y,p.z,melee?k.melee_reach+1.f:6.f);
            }
            return true;
        }
        // Boarding takes priority over firing or looting, even when the
        // player is inside the normal leash on the other side of the lip.
        auto& route=trails[anchor];
        auto hold_position=[&]{
            p.path.clear();p.dir=-1;p.edge_frames=p.edge_total=0;out=0;
            return true;
        };
        const auto self=G_PLAYERS+PLAYER_STRIDE*index;
        // The boss waits for the farthest hero. Don't let the rear rank
        // spread out or stop on the lip of the arena while the group enters.
        const bool entering_arena=boss_level()&&r32(0x8021D15Cu)&&
            r32(0x80236994u)==0&&boss_aim.empty();
        if(entering_arena&&!rally.left&&!p.deck&&!route.deck&&route.count>=3&&
           std::hypot(hx-p.x,hz-p.z)>4.f){
            if(rejoin_trail(p,route,out))return true;
            // Probe toward the player directly for a few frames, then let
            // the regular planner take a detour if the guest stops the step.
            if(frames>=p.lane_retry&&walk_trail(p,{hx,hy,hz},out))return true;
        }
        // One attempt per crossing. Repeatedly walking onto a blocked pad
        // can cycle the squad back through it as the camera moves.
        if(route.pad>=0&&frames-route.pad_frame<240&&p.transport_attempt<route.pad_frame&&
           (!p.deck||p.deck!=route.deck)){
            if(const auto* pad=find_item(route.pad);pad&&pad->cls==11&&
               std::fabs(p.y-pad->y)<3.f&&std::hypot(p.x-pad->x,p.z-pad->z)<22.f){
                p.waiting_for=0;p.target=-8;p.tx=pad->x;p.tz=pad->z;p.goal_y=pad->y;
                if(std::hypot(p.x-p.tx,p.z-p.tz)<0.65f)return hold_position();
                return false;
            }
        }
        const bool riding=p.deck&&p.deck==route.deck&&hd<4.5f;
        if(p.deck)p.waiting_for=0;
        if(p.deck&&!riding){
            // A landing can be across a seam between two navigation cells.
            // Follow the human off at the same place while the platform is
            // still there. Never chase a distant shore from a departing lift.
            if(route.departed&&(route.departed==p.deck||route.adjacent==p.deck)&&frames>=p.lane_retry){
                const auto a=route.last_on_deck,b=route.landing;
                const float distance=std::hypot(a.x-p.x,a.z-p.z);
                const auto seam=deck_at(a.x,a.y,a.z);
                bool docked=seam&&(seam==route.departed||seam==route.adjacent);
                // At a thin rim there may be no grid centre under the
                // leader's final footstep. Reuse that crossing only while
                // the platform remains at its observed position and angle.
                if(!docked&&route.have_pose){
                    std::array<float,12> pose;
                    if(mover_matrix(route.departed,pose)){
                        docked=true;
                        for(unsigned j=0;j<12;++j)
                            if(std::fabs(pose[j]-route.departure_pose[j])>(j<9?0.001f:0.3f))docked=false;
                    }
                }
                if(party_trace&&log&&frames%12==0){
                    log<<"LANDING "<<frames<<' '<<index+1<<' '<<p.deck<<' '<<route.departed
                       <<' '<<route.adjacent<<' '<<seam<<' '<<docked<<' '<<distance
                       <<' '<<a.x<<' '<<a.y<<' '<<a.z<<' '<<wall_between(p.x,p.y,p.z,b.x,b.y,b.z,true);
                    const auto v=heading(stick_for(a.x-p.x,a.z-p.z));
                    for(int k=0;k<=4;++k)log<<' '<<deck_at(p.x+v.x*k,p.y,p.z+v.z*k);
                    log<<'\n';
                }
                if(distance<16.f&&std::fabs(a.y-p.y)<1.f&&docked&&
                   !wall_between(p.x,p.y,p.z,b.x,b.y,b.z,true)){
                    // A rider on the far side of a wide lift can be too
                    // far from the seam to find a route onto the next floor.
                    // Cross the deck first, checking support at each step.
                    if(distance>=7.f){
                        const auto v=heading(stick_for(a.x-p.x,a.z-p.z));
                        auto support=deck_at(p.x+v.x,p.y,p.z+v.z);
                        // A narrow rim may have guest contact but no grid
                        // sample. Probe the first cell inside the same lift.
                        if(!support&&!deck_at(p.x,p.y,p.z)&&r32(self+0x850)==p.deck){
                            // A passenger can be three cells out on the rim
                            // of a split lift. Stop at the first mapped surface.
                            for(int k=2;k<=3&&!support;++k)
                                support=deck_at(p.x+k*v.x,p.y,p.z+k*v.z);
                        }
                        if(support&&(support==route.departed||support==route.adjacent)&&walk_trail(p,a,out)){
                            p.target=-6;return true;
                        }
                    }else{
                        auto next=b;
                        // Aim just past the seam to avoid reboarding.
                        for(unsigned i=0;i<route.count;++i){
                            const auto q=route.back(i);
                            if(q.moving)break;
                            if(std::hypot(q.x-b.x,q.z-b.z)>2.5f||std::fabs(q.y-b.y)>1.f)continue;
                            if(!wall_between(p.x,p.y,p.z,q.x,q.y,q.z,true)){next=q;break;}
                        }
                        if(walk_trail(p,next,out)){p.target=-6;return true;}
                    }
                }
            }
            // The bow and stern can be many cells apart. The shore graph
            // may be disconnected even while both riders share a floor.
            // Try the nearest supported heading, then defer to normal routing
            // if a barrel, rail or another rider stops forward progress.
            if(p.deck==route.deck && frames>=p.lane_retry && std::fabs(hy-p.y)<1.f){
                const int aim=stick_for(hx-p.x,hz-p.z);
                for(int turn:{0,1,-1}){
                    const auto v=heading((aim+turn+8)%8);
                    const float x=p.x+2.f*v.x,z=p.z+2.f*v.z;
                    if(deck_at(p.x+v.x,p.y,p.z+v.z)!=p.deck || deck_at(x,p.y,z)!=p.deck ||
                       wall_between(p.x,p.y,p.z,x,p.y,z,true))continue;
                    if(walk_trail(p,{x,p.y,z},out)){p.target=-6;return true;}
                    break;
                }
            }
            // Ride until the actual floor graph connects to the destination.
            p.target=-6;p.tx=hx;p.tz=hz;p.goal_y=hy;
            return false;
        }
        if(route.deck&&!riding){
            p.waiting_for=route.deck;p.wait_until=frames+900;
            p.dock_x=route.dock.x;p.dock_y=route.dock.y;p.dock_z=route.dock.z;
        }else if(frames>=p.wait_until||hd<4.f||
                 (p.waiting_for&&route.departed==p.waiting_for&&
                  std::hypot(route.landing.x-p.dock_x,route.landing.z-p.dock_z)<6.f&&
                  std::fabs(route.landing.y-p.dock_y)<1.f&&std::fabs(p.y-p.dock_y)>2.f)){
            // The leader stepped back onto the same landing before this
            // follower even reached its floor. Resume the stair approach
            // instead of reserving the dock for the next 30 seconds.
            p.waiting_for=0;
        }
        if(p.waiting_for){
            p.target=-6;p.tx=p.dock_x;p.tz=p.dock_z;p.goal_y=p.dock_y;
            // Only try to board when the deck is at the recorded landing.
            // Prefer a couple of steps inside it over balancing on the edge.
            float best=1e9f;
            for(const auto& d:nav.decks){
                // The leader may already be on the second part of a
                // connected platform. The first part still serves the dock.
                const bool entry=d.object==route.adjacent&&
                    (route.deck==p.waiting_for||route.departed==p.waiting_for);
                if((d.object!=p.waiting_for&&!entry)||std::fabs(d.y-p.dock_y)>1.2f)continue;
                const float x=(nav.x0+d.col%nav.w+0.5f)*cell,z=(nav.z0+d.col/nav.w+0.5f)*cell;
                const float dist=std::hypot(x-p.dock_x,z-p.dock_z);
                if(dist>3.5f)continue;
                const float score=std::fabs(dist-2.f)+0.1f*std::hypot(x-p.x,z-p.z);
                if(score<best){best=score;p.tx=x;p.tz=z;p.goal_y=d.y;}
            }
            if(best==1e9f&&std::hypot(p.x-p.tx,p.z-p.tz)<1.2f&&std::fabs(p.y-p.goal_y)<1.f)return hold_position();
            // The grid can omit the half-step between dock and deck.
            // Only bridge that seam while the actual platform is aligned.
            if(best<1e9f&&frames<p.motion.rejoin_until&&frames>=p.lane_retry&&std::fabs(p.y-p.goal_y)<1.2f&&
               std::hypot(p.x-p.dock_x,p.z-p.dock_z)<2.5f&&
               !wall_between(p.x,p.y,p.z,p.tx,p.goal_y,p.tz,true)&&
               walk_trail(p,{p.tx,p.goal_y,p.tz},out)){
                p.target=-6;return true;
            }
            return false;
        }
        const auto& team=support[anchor];
        bool distress=human_hp<k.retreat_health||team.helpless;
        bool withdrawing=frames<team.retreat_until&&!distress;
        bool rear_guard=withdrawing&&team.guard==index;
        bool team_strike=frames<team.strike_until;
        const uint32_t avenger_target=team.counter;
        const float gap=std::hypot(hx-p.x,hz-p.z);
        const float contact=contact_distance(index,unsigned(anchor));
        // Distance on a shallow slope should not keep a hero pushing into
        // the leader. Keep the height penalty across railings and storeys.
        // Only a squad on navigable ground can spread out. Rallying,
        // boarding and single companions use the close escort distances.
        const bool independent=!rally.left&&use_nav&&nav.ready&&
            !p.deck&&!p.waiting_for&&__builtin_popcount(companion_mask)>1;
        const bool free_roam=independent&&boss_aim.empty();
        p.motion.crossing=brain_on&&use_nav&&nav.ready&&!riding&&!route.deck&&!p.deck&&
            gap<(free_roam?13.5f:10.5f)&&std::fabs(hy-p.y)<1.5f&&!same_bank(p,hx,hy,hz);
        const bool separated=p.motion.crossing&&frames>=p.motion.bridge_retry;
        // Up or down one continuous stair is the same floor. The penalty for
        // height would draw everybody in until they stood against the leader.
        const float climb=std::fabs(hy-p.y);
        const bool on_stair=brain_on&&climb>=1.5f&&climb<5.f&&climb<1.2f*gap&&gap<9.f&&!riding&&!p.deck&&!route.deck&&
            use_nav&&nav.ready&&corridor(p,cell_of(p.x,p.z,p.y),hx,hz,cell_of(hx,hz,hy),false);
        const bool nearby=!p.motion.crossing&&gap<(free_roam?13.5f:formation_range)&&(climb<1.5f||on_stair)&&!riding&&
            (!use_nav||!nav.ready||!wall_between(p.x,p.y,p.z,hx,hy,hz));
        if(nearby)hd=gap;
        const auto group=!riding?neighbours(p,index):Neighbours{};
        const bool spread=group.peers;
        const float extra=bulk(index);       // a golem keeps further out than a hero
        const float stop=free_roam?(brain_on?4.6f:6.2f)+0.6f*extra:
            std::max(body_spacing(index,unsigned(anchor))+(spread?1.5f:0.9f),leash-0.2f);
        // Once the party stops or a local fight starts, hold useful ground.
        // Return to travelling spacing when the encounter is over.
        if(nearby&&frames>=p.motion.fighting_until){
            for(const auto& e:enemies){
                if(e.generator>=0)break;
                if(!e.critter&&std::fabs(e.y-p.y)<3.f&&
                   std::hypot(e.x-p.x,e.z-p.z)<10.f+e.r&&std::hypot(e.x-hx,e.z-hz)<10.f){
                    p.motion.fighting_until=frames+55;break;
                }
            }
        }
        bool fighting=free_roam&&frames<p.motion.fighting_until;
        const bool settled_party=free_roam&&(fighting||frames-route.last_step>=8);
        // A fight can widen the formation while the human holds ground.
        // As soon as they leave, use travelling distances again.
        const auto prev_step=route.count>=3?route.back(std::min(3u,route.count-1)):rider_pos[anchor];
        const float tx=hx-prev_step.x,tz=hz-prev_step.z,travel=std::hypot(tx,tz);
        const bool travelling=route.count>=3&&frames-route.last_step<=9&&travel>=1.25f&&!prev_step.moving;
        const Heading forward=travelling?Heading{tx/travel,tz/travel}:Heading{};
        const float along=(hx-p.x)*forward.x+(hz-p.z)*forward.z;
        const float across=(hx-p.x)*forward.z-(hz-p.z)*forward.x;
        const bool advancing=travelling&&along>0.35f*gap;
        // Measure progress down the lane. A wing can be abreast of the
        // player but still outside the usual radial stop distance.
        int lane=travelling&&spread?travel_side(index,group.peers,forward):0;
        float offset=lane*(rally.left?2.85f:brain_on?4.2f+0.5f*extra:6.2f);
        bool stagger=false;
        if(free_roam&&travelling&&spread&&gap<14.f&&edge_leader<0){
            if(route.width_sample!=samples){
                route.left_room=shoulder_width(hx,hy,hz,{forward.z,-forward.x});
                route.right_room=shoulder_width(hx,hy,hz,{-forward.z,forward.x});
                route.width_sample=samples;
            }
            // Never farther out than the wings in the open.
            const float wide=brain_on?4.2f+0.5f*extra:6.2f;
            const float left=std::min(route.left_room,wide),right=std::min(route.right_room,wide);
            // Shift the whole formation into the open space. Put the
            // middle hero a few paces further back when the wings fold in.
            if(left+right>=4.5f&&std::min(route.left_room,route.right_room)<4.5f){
                auto& m=p.motion;
                if(m.lane_peers!=group.peers||dot(m.lane_forward,forward)<0.8f){
                    // A single file opening up beside a wall should fan out
                    // the same way on either side of a corridor.
                    m.lane_peers=group.peers;m.lane_forward=forward;
                    m.lane=travel_side(index,group.peers,forward,right<left);
                }
                lane=m.lane;
                offset=lane<0?-left:lane>0?right:0.5f*(right-left);
                stagger=true;
            }
        }
        // Only the middle rank corrects a sustained overlap. Let a wing
        // pass by without both heroes repeatedly dodging one another.
        bool crowded=false;
        if(stagger&&!lane&&nearby&&advancing&&!fighting){
            for(unsigned j=0;j<4;++j)if(group.peers&(1u<<j)){
                const auto& q=rider_pos[j];
                const float dx=q.x-p.x,dz=q.z-p.z;
                if(std::fabs(dx*forward.z-dz*forward.x)<1.5f||std::hypot(dx,dz)<body_spacing(index,j))crowded=true;
            }
        }
        if(!crowded)p.motion.crowded_since=0;
        else if(!p.motion.crowded_since)p.motion.crowded_since=frames;
        if(!stagger)p.motion.lane_peers=0;
        const bool wing=free_roam&&nearby&&travelling&&spread&&std::fabs(across)>(brain_on?3.2f:4.2f)&&gap<(brain_on?8.0f:8.8f);
        float resume=std::max(stop+(brain_on?1.4f:1.2f),leash+(brain_on?1.2f:1.0f));
        if(free_roam){
            resume=brain_on?(wing?6.6f:6.0f):wing?8.8f:7.5f;
            if(settled_party&&!advancing)resume=brain_on?(fighting?8.0f:6.6f):fighting?9.5f:9.0f;
        }
        if(!nearby||!group.peers||frames-route.last_step<6)p.motion.spread_since=0;
        if(stagger&&nearby&&along>0.f&&!fighting){
            const float back=brain_on?(lane?3.2f:5.0f):lane?3.4f:6.4f;
            if(along>back+1.5f||std::fabs(offset-across)>2.2f)p.motion.closing=true;
            else if(along<=back)p.motion.closing=false;
            resume=brain_on?7.0f:8.8f;
        }else if(settled_party&&!advancing&&nearby&&gap<=resume){p.motion.closing=false;p.returning=false;}
        else if(wing&&along<3.0f)p.motion.closing=false;
        // The leader walks away: set off now, not once the gap has opened.
        else if(brain_on&&advancing&&gap>std::max(4.0f,stop-0.6f)+(fighting?1.4f:0.f))p.motion.closing=true;
        else if(!nearby||gap>resume||(wing&&along>5.0f))p.motion.closing=true;
        else if(gap<=stop)p.motion.closing=false;
        // Try an open lane before taking a shortcut along the player's
        // breadcrumbs. Otherwise every returning hero uses the very same line.
        auto travel_lane=[&]{
            if(!spread||!use_nav||!nav.ready||p.motion.tight||p.deck||p.waiting_for||
               route.deck||!travelling||gap>14.f||
               std::fabs(hy-p.y)>1.5f||wall_between(p.x,p.y,p.z,hx,hy,hz))return false;
            if(along<0.75f)return false;
            // Stay inside the travel leash. Keep the rear guard back
            // and look several steps ahead even when closing from a distance:
            // drift into the lane on the way, not sideways into it first.
            const Cell here=cell_of(p.x,p.z,p.y);
            float tried=-1.f;
            for(float reach:{stagger&&!brain_on?2.4f:5.5f,stagger?2.4f:5.5f}){
                const float back=std::max(along-reach,lane?(brain_on?2.6f:1.5f):rally.left?0.8f:(brain_on?4.0f:3.2f));
                if(back==tried)break;
                tried=back;
                for(float scale:{1.f,0.65f}){
                    const float x=hx-back*forward.x-offset*scale*forward.z;
                    const float z=hz-back*forward.z+offset*scale*forward.x;
                    if((x-p.x)*(hx-p.x)+(z-p.z)*(hz-p.z)<0.1f*gap&&along<2.f)continue;
                    if(!corridor(p,here,x,z,cell_of(x,z,hy),true)||wall_between(hx,hy,hz,x,hy,z))continue;
                    p.tx=x;p.tz=z;
                    return true;
                }
            }
            return false;
        };
        auto follow=[&]{
            p.target=-3;p.tx=hx;p.tz=hz;p.goal_y=hy;
            const auto& trail=trails[anchor];
            if(travel_lane())return;
            // Look for the newest reachable part of the player's route. The
            // nearest point can be on the wrong side of a ramp railing or on
            // an earlier pass through a switchback. Bound the number of sweeps.
            // Footsteps from the one nearest to us onwards only: never back along
            // an older pass, and none when they loop far round (the floor graph
            // knows the short way).
            unsigned newer=0;
            if(p.returning&&hd>6.f&&use_nav&&nav.ready)newer=brain_on?trail_onward(p,trail,hd):trail.count;
            if(newer){
                const Cell here=cell_of(p.x,p.z,p.y);
                const bool open=std::fabs(hy-p.y)<1.5f&&!wall_between(p.x,p.y,p.z,hx,hy,hz);
                unsigned probes=0;
                for(unsigned i=0;i<newer&&probes<6;++i){
                    const auto q=trail.back(i);
                    const float dx=q.x-p.x,dz=q.z-p.z;
                    if(dx*dx+dz*dz>49.f||std::fabs(q.y-p.y)>3.f)continue;
                    if(dx*dx+dz*dz<2.25f)break;
                    // A knockback may land beside an older pass through the
                    // arena. Use the floor graph rather than running backwards
                    // to a stale waypoint. Keep switchbacks around walls.
                    if(open&&dx*(hx-p.x)+dz*(hz-p.z)<=0)continue;
                    ++probes;
                    if(!corridor(p,here,q.x,q.z,cell_of(q.x,q.z,q.y),true))continue;
                    p.tx=q.x;p.tz=q.z;p.goal_y=q.y;
                    return;
                }
            }
            // On long separations route to a manageable section of the
            // leader's actual path before attempting the entire maze.
            if(hd>18.f&&p.returning&&trail.count>12&&nav.ready&&use_nav&&(!brain_on||trail_onward(p,trail,hd))){
                float best=12.f;
                unsigned nearest=0;
                for(unsigned i=0;i<trail.count;++i){
                    const auto q=trail.back(i);
                    const float d=std::hypot(q.x-p.x,q.z-p.z)+2.f*std::fabs(q.y-p.y);
                    if(d<best){nearest=i;best=d;}
                }
                nearest=newer_pass(p,trail,nearest);
                if(nearest>12){
                    const auto q=trail.back(nearest-12);
                    p.tx=q.x;p.tz=q.z;p.goal_y=q.y;
                    return;
                }
            }
            // Stuck on the way back: the leader's own footsteps, whatever the floor graph says.
            const bool footsteps=brain_on&&frames<p.motion.footsteps_until;
            if(trail.count>=3&&hd>leash&&hd<=(footsteps?80.f:12.f)&&(footsteps||std::fabs(hy-p.y)>1.5f||
               (use_nav&&nav.ready&&wall_between(p.x,p.y,p.z,hx,hy,hz)))&&(!brain_on||trail_onward(p,trail,hd))){
                unsigned nearest=0;
                float best=hd;
                for(unsigned i=1;i<trail.count;++i){
                    const auto q=trail.back(i);
                    const float cost=std::hypot(p.x-q.x,p.z-q.z)+2.f*std::fabs(p.y-q.y);
                    if(cost<best){nearest=i;best=cost;}
                }
                nearest=newer_pass(p,trail,nearest);
                if(nearest>2){
                    // Prefer newer reachable points around bends and avoid looping
                    // back to old breadcrumbs when the player doubles back.
                    unsigned ahead=nearest-2;
                    const Cell here=cell_of(p.x,p.z,p.y);
                    for(unsigned i=nearest>6?nearest-6:0;i<ahead;++i){
                        const auto q=trail.back(i);
                        if(corridor(p,here,q.x,q.z,cell_of(q.x,q.z,q.y),true)){ahead=i;break;}
                    }
                    const auto waypoint=trail.back(ahead);
                    p.tx=waypoint.x;p.tz=waypoint.z;p.goal_y=waypoint.y;
                    return;
                }
            }
            // Facing can alternate on every attack. Orient the formation by
            // several actual footsteps, even when the leader fires backwards.
            if(spread||!nearby||p.motion.tight||rally.left||!nav.ready||!use_nav||!travelling)return;
            const float side=((index&1)?1.f:-1.f)*std::max(brain_on?3.5f:3.2f,contact+1.4f);
            const float back=brain_on?(melee?3.6f:4.2f):melee?3.8f:5.0f;
            const float x=hx-(back*tx+side*tz)/travel,z=hz+(side*tx-back*tz)/travel;
            // Fold into single file if the slot would take us backwards,
            // off the floor, through a teammate's loot or across a wall.
            if((x-p.x)*(hx-p.x)+(z-p.z)*(hz-p.z)<0.6f*gap)return;
            if(corridor(p,cell_of(p.x,p.z,p.y),x,z,cell_of(x,z,hy),true)&&
               !wall_between(hx,hy,hz,x,hy,z)){p.tx=x;p.tz=z;}
        };
        // A leader rounding a corner or pulling away takes priority over
        // holding a firing lane. Finish closing even if the camera pans back.
        const bool edge=edge_leader>=0;
        const bool around_bend=!nearby&&gap>4.0f&&gap<12.5f&&use_nav&&nav.ready&&
            std::fabs(hy-p.y)<1.5f&&wall_between(p.x,p.y,p.z,hx,hy,hz);
        const bool close=std::fabs(hy-p.y)<1.5f&&gap<=(edge?3.6f:5.8f)&&!around_bend;
        p.motion.tight=!riding&&!rally.left&&!close&&(edge||p.motion.tight||
            (boss_aim.empty()&&around_bend&&route.count>=3));
        // A nearby downed or critically wounded caller gets the same rescue
        // during a rally as in ordinary play. Only count threats on this floor
        // that can be reached, and allow at most one cast for the party.
        if(distress&&nearby&&gap<4.f&&!p.waiting_for&&can_cast(p,index)){
            unsigned threats=0;
            for(const auto& e:enemies){
                if(e.generator>=0||e.critter||std::fabs(e.y-hy)>2.f||
                   std::hypot(e.x-hx,e.z-hz)>3.f+e.r||std::hypot(e.x-p.x,e.z-p.z)>6.f+e.r||
                   (nav.ready&&use_nav&&wall_between(p.x,p.y,p.z,e.x,e.y,e.z)))continue;
                if(++threats==2){
                    hold_position();out=cast_magic(p,index);
                    return true;
                }
            }
        }
        // A cooperative pressure plate needs every active player at once.
        // The touch mask is cleared each tick, so use the human's position
        // on the pad rather than depending on the order of guest updates.
        if(!riding&&ptr(item_base)&&(rally.left||frames-route.last_step>=3)){
            // If the leader waits at a locked door, a nearby teammate who
            // already carries a spare key can open it without going looting.
            if(!rally.left&&r32(self+P_KEYS)&&!r32(G_PLAYERS+PLAYER_STRIDE*anchor+P_KEYS)&&gap<7.f){
                for(auto slot:doors){
                    const auto& door=items[slot];
                    if(std::fabs(door.y-hy)>2.f||std::fabs(door.y-p.y)>2.f||
                       std::hypot(door.x-hx,door.z-hz)>3.f||
                       (door.x-hx)*hfx+(door.z-hz)*hfz<=0.f)continue;
                    p.target=-3;p.tx=door.x;p.tz=door.z;p.goal_y=door.y;p.returning=true;
                    return false;
                }
            }
            for(auto slot:party_switches){
                const auto& item=items[slot];
                if(std::fabs(item.y-hy)>1.5f||std::hypot(item.x-hx,item.z-hz)>1.6f)continue;
                if(std::fabs(p.y-item.y)<1.5f&&std::hypot(item.x-p.x,item.z-p.z)<1.5f)return hold_position();
                p.target=-3;p.tx=item.x;p.tz=item.z;p.goal_y=item.y;p.returning=true;
                return false;
            }
        }
        // Everything above outranks the Brain: exits, lifts, pads, orders, rescue
        // spells and cooperative switches. So do boss fights (think()).
        // The rim of a ferry has no floor sample: for a moment after a deck,
        // assume that the hero or the leader is still on it.
        auto aboard=[&](const Player& q){return q.deck||(q.deck_seen&&frames-q.deck_seen<60);};
        const char* busy=!brain_on||!nav.ready||!use_nav?"off":rally.left?"orders":
            aboard(p)||aboard(pl[anchor])||route.deck?"lift":edge?"screen edge":
            player_state(anchor)!=PS_PLAY?"exit":nullptr;
        enum { Warrior, Valkyrie, Wizard, Archer, Dwarf, Knight, Sorceress, Jester };
        const float reach=by_plan?plan.strike:melee?k.melee_reach:archetype==Archer?
            std::max(k.ranged_reach,std::min(k.engage,k.ranged_reach+1.5f)):k.ranged_reach;
        // Every hero throws or shoots at what is out of arm's reach, and the game aims
        // the shot up to thirty units far and ten up or down (CreatureInCone).
        const float fire=form?reach:melee?k.engage:k.engage+3.5f;
        const bool level_only=form&&!(by_plan&&plan.shoots);      // a body that only strikes reaches nobody on a balcony
        const float fuse_range=level_only?0.f:fire+4.5f;
        const bool roving=think(p,index,{hx,hy,hz},human_hp,distress,team,route,forward,busy,
                                by_plan?form:nullptr,plan,melee,fuse_range);
        if(roving){
            // From here on the hero's own surroundings count, not the player's,
            // so every distance to the leader below measures zero.
            hx=p.x;hy=p.y;hz=p.z;hd=0.f;
            distress=withdrawing=rear_guard=team_strike=fighting=false;
            p.returning=p.motion.tight=p.motion.closing=p.motion.covering=false;
        }
        // A blocked breadcrumb can alternate with a second waypoint just
        // outside a gate. Give the floor graph time to route around it
        // without a short trail probe resetting the path every few ticks.
        auto& motion=p.motion;
        const bool leaving_us=brain_on&&!roving&&!riding&&!distress&&!rally.left&&advancing&&gap>stop+k.keep_up&&boss_aim.empty();
        // Walking home under attack, or badly hurt: strike whoever blocks the way,
        // and turn on a pursuer in short bursts. Monsters stop a hero as a wall does.
        const bool hurt=p.hp<k.retreat_health;
        bool defending=false;
        if(((p.returning&&minds[index].homing)||(hurt&&!roving))&&!riding&&!edge&&!rally.left&&!getting_up(index))for(const auto& e:enemies){
            if(e.generator>=0||e.critter||e.victim!=int(index)||!can_target(p,e)||resting_target(p,e))continue;
            // One in the way stands higher or lower on a stair, and a shooter need not walk up to it.
            const float x=e.x-p.x,z=e.z-p.z,d=std::hypot(x,z),home=x*(hx-p.x)+z*(hz-p.z);
            const bool barring=home>0.7f*d*gap;
            if(std::fabs(e.y-p.y)<=(barring?2.f+0.5f*d:2.f)&&d<=(barring&&!melee?5.f:k.melee_reach)+e.r&&
               (home>0.f||(frames+index*9)%30<12)){defending=true;break;}
        }
        if(riding||roving||rally.left||gap<=8.f||!nav.ready||!use_nav){
            motion.trail_since=motion.detour_until=0;
        }else if(p.returning){
            // Require larger displacement when far behind so back-and-forth pacing along
            // a fence or ledge cannot endlessly reset the detour timer.
            const float progress_span=gap>16.f?6.5f:3.f;
            if(!motion.trail_since||std::hypot(p.x-motion.trail_x,p.z-motion.trail_z)>progress_span){
                motion.trail_x=p.x;motion.trail_z=p.z;motion.trail_since=frames;
                motion.trail_retries=p.recoveries;
            }
            const unsigned stalled=frames-motion.trail_since;
            const bool retry_route=p.recoveries>=motion.trail_retries+2&&boss_aim.empty()&&
                                   !p.deck&&!p.waiting_for&&!route.deck;
            if(frames>=motion.detour_until&&(stalled>=90||(retry_route&&stalled>=54))){
                motion.detour_until=frames+150;motion.trail_since=0;
                p.path.clear();p.replan_in=0;
            }
            // The same ramp can be walked on or under. When the leader's
            // line stalls, try a recent ascent by a teammate already ahead.
            if(brain_on&&!defending&&hy>p.y+2.f&&!route.deck&&boss_aim.empty()&&
               (stalled>=18||frames<motion.detour_until)&&frames>=motion.escape_until){
                for(unsigned j=0;j<4;++j){
                    if(j==index||!is_comp(j)||pl[j].anchor!=anchor||player_state(j)!=PS_PLAY||
                       frames-trails[j].last_step>90||pl[j].deck||pl[j].waiting_for)continue;
                    const auto& mate=rider_pos[j];
                    if(mate.y<p.y+1.5f||std::hypot(mate.x-hx,mate.z-hz)+2.f>gap)continue;
                    if(follow_slope(p,trails[j],out,true))return true;
                }
            }
            if(frames<motion.detour_until&&!defending){
                // Prefer a demonstrated climb over a path under the stairs.
                if(std::fabs(hy-p.y)>3.f&&follow_slope(p,route,out))return true;
                p.target=-3;p.tx=hx;p.tz=hz;p.goal_y=hy;
                return false;
            }
            // Repeated side steps can bounce between the same two cells at
            // the foot of a ramp. Briefly try newer reachable footsteps
            // before committing to a longer route on the floor graph.
            if(retry_route&&stalled>=36&&frames>=p.lane_retry&&route.count>3){
                unsigned probes=0;
                for(unsigned i=0;i<route.count&&probes<6;++i){
                    const auto q=route.back(i);
                    if(q.moving)break;
                    const float d=std::hypot(q.x-p.x,q.z-p.z);
                    if(d<1.f||d>4.5f||std::fabs(q.y-p.y)>0.8f)continue;
                    ++probes;
                    if(rejoin_step(p,q,out)){
                        motion.escape_until=0;motion.rejoin_until=frames+45;
                        if(party_trace&&log)log<<"REJOIN "<<frames<<' '<<index+1<<' '<<i<<'\n';
                        return true;
                    }
                    if(frames<p.lane_retry)break;
                }
            }
        }else motion.trail_since=motion.detour_until=0;
        if(std::fabs(hy-p.y)>1.5f&&follow_slope(p,route,out)){
            // Queue on the steps instead of pushing a stopped leader into
            // the side rail or fanning out while still below the landing.
            if(gap<=contact+0.7f&&std::fabs(hy-p.y)<3.f)return hold_position();
            return true;
        }
        // With the decision layer on, give way in a boss fight too: the human
        // dodges about the arena and must never run into a team-mate.
        // Skip preempting distress rescue or active close combat unless nearly touching.
        bool close_combat=false;
        if(!distress&&gap>=contact+0.6f){
            const float close_r=std::max(k.melee_reach,by_plan&&!plan.shoots?plan.strike:0.f)+1.5f;
            for(const auto& e:enemies){
                if(e.generator>=0)break;
                if(!e.critter&&std::fabs(e.y-p.y)<3.f&&
                   std::hypot(e.x-p.x,e.z-p.z)<close_r+e.r&&can_target(p,e)){
                    close_combat=true;break;
                }
            }
        }
        if(!edge&&nearby&&gap<(brain_on?4.5f:3.55f)+0.5f*extra&&(!(distress||close_combat)||gap<contact+0.6f)&&
           use_nav&&nav.ready&&!p.deck&&!p.waiting_for&&
           (boss_aim.empty()||brain_on)&&player_state(anchor)==PS_PLAY){
            const int dir=yield_to_player(p,index,route,hfx,hfz,contact);
            if(dir>=0){hold_position();p.returning=motion.closing=false;out=DIR_BUTTONS[dir];return true;}
        }
        if(!rally.left&&!roving&&!defending&&gap>8.f&&(p.motion.tight||frames<p.motion.rejoin_until)&&rejoin_trail(p,route,out))return true;
        if(p.motion.tight&&!defending){
            p.returning=p.motion.closing=true;p.motion.covering=false;
            follow();return false;
        }
        if(edge&&close&&!rally.left&&!riding&&!distress)return hold_position();
        // Commit to catching up until back in formation. Otherwise a monster
        // just outside the escort radius can pull us back on every other tick.
        if(rally.left){
            // Stop at shoulder contact. Aiming at the centre of the caller
            // keeps pushing against player collision and triggers sidesteps.
            p.returning=true;
            if(rally.directed&&!riding&&!route.deck){
                out=0;
                if(direct_squad(p,hx,hy,hz,gap,group.peers,out))return true;
                if(p.target==-7)return false; // A* pathing to ordered target/object/point
            }
            const bool squad=spread&&nav.ready&&use_nav&&!riding;
            const bool tight_guard=!rally.directed&&(distress||human_hp<k.eat_health||player_under_attack(hx,hy,hz));
            const float reach_caller=tight_guard?std::max(1.8f,contact+0.25f):
                std::max(squad?3.8f:nav.ready&&use_nav&&contact>0.f?2.45f:1.15f,contact+0.2f);
            if(std::fabs(p.y-hy)<1.f&&gap<=reach_caller&&
               (!nav.ready||!use_nav||!wall_between(p.x,p.y,p.z,hx,hy,hz))){
                hold_position();p.target=-7;
                if(squad&&!tight_guard&&group.nearest<0.65f&&!getting_up(index)){
                    const int dir=make_room(p,index,group,hx,hy,hz,reach_caller);
                    if(dir>=0){out=DIR_BUTTONS[dir];return true;}
                }
                out=guard_caller(p,hx,hy,hz,tight_guard?5.5f:3.f);
                return true;
            }
            follow();p.target=-7;
            // A stationary caller has no trail heading. Spread the approach
            // across their shoulders using the captured direction of the call.
            if(squad&&!rally.directed&&!travelling&&gap<10.f&&gap>reach_caller&&std::fabs(p.y-hy)<1.f){
                if(!motion.order_assigned){
                    motion.order_assigned=true;
                    const Heading approach{(hx-p.x)/gap,(hz-p.z)/gap};
                    const float offset=(tight_guard?1.4f:2.85f)*travel_side(index,group.peers,approach);
                    motion.order_offset={-approach.z*offset,approach.x*offset};
                }
                const float x=hx+motion.order_offset.x,z=hz+motion.order_offset.z;
                if(corridor(p,cell_of(p.x,p.z,p.y),x,z,cell_of(x,z,hy),true)&&!wall_between(x,hy,z,hx,hy,hz)){
                    p.tx=x;p.tz=z;p.goal_y=hy;
                }
            }
            return false;
        }
        // While knocked down, line up the first walking step for when the
        // stick takes effect again. Do not buffer a throw or burn a potion.
        if(!roving&&gap>=formation_range&&getting_up(index)&&(!independent||boss_aim.empty())){
            p.motion.escape_until=p.regroup_since=p.lane_since=0;
            p.turbo_until=-1;
            p.motion.closing=p.returning=true;
            follow();return false;
        }
        auto fight_boss=[&](const AimPoint& boss){
            // Close only along verified floor and stay in the leader's leash.
            // Keep the ranged Turbo option when the weak point is out of reach.
            if(close_only && (std::hypot(boss.x-p.x,boss.z-p.z)>boss.r+k.melee_reach ||
                              std::fabs(boss.y-p.y)>=3.f)) {
                if(p.rage>=60.f){
                    const auto buttons=engage_boss(p,boss);
                    // The Turbo move, or the turn it takes first. Never the plain swing.
                    if((buttons&TURBO)||(buttons&&!(buttons&FIGHT))){
                        p.shot_zone=boss.key;p.boss_focus=boss.key;p.boss_until=frames+10;
                        out=buttons;return true;
                    }
                }
                const int dir=stick_for(boss.x-p.x,boss.z-p.z);
                const auto step=heading(dir);
                if(!riding && use_nav && nav.ready && std::fabs(boss.y-p.y)<3.f &&
                   std::hypot(p.x+step.x-hx,p.z+step.z-hz)<=limit && room_to_step(p,step,1.5f)) {
                    hold_position();out=DIR_BUTTONS[dir];return true;
                }
                return hold_position();
            }
            p.shot_zone=boss.key;
            p.boss_focus=boss.key;p.boss_until=frames+10;
            out=engage_boss(p,boss);
            return true;
        };
        if(independent&&!riding&&!roving&&!boss_aim.empty()){
            // A knockback can leave a hero able to hit the boss but too
            // far away to cover the player. Finish regrouping before the
            // next volley, and don't immediately flank out again.
            // Check the latest step too. After a turn the longer trail
            // can still point away while the player closes the gap.
            const bool leaving=(advancing&&
                (hx-route.back(1).x)*(hx-p.x)+(hz-route.back(1).z)*(hz-p.z)>0.f)||
                (withdrawing&&!rear_guard);
            if(gap>11.5f||(gap>8.f&&(p.returning||getting_up(index)))||
               (gap>formation_range&&leaving)){
                p.motion.flanking=p.dodge_until=0;
                p.motion.flank_retry=frames+24;
                p.returning=p.motion.closing=true;
                follow();return false;
            }
            if(std::fabs(hy-p.y)<3.f)p.returning=false;
        }
        if(!riding&&!roving&&!boss_aim.empty()&&gap<(independent?13.f:formation_range)&&
           std::fabs(hy-p.y)<(independent?3.f:1.6f)&&use_nav&&nav.ready){
            if(independent&&getting_up(index))return hold_position();
            const auto* boss=companion_boss(p);
            if(boss&&!getting_up(index)){
                auto formation=__builtin_popcount(companion_mask)>=3
                    ? BossFormation{5.9f,12}
                    : BossFormation{6.35f,10};
                if(independent)formation.dodge_range=11.5f;
                if(dodge_boss(p,index,*boss,hx,hz,formation,out))return true;
            }
            if(independent&&!player_under_attack(hx,hy,hz)){
                const int dir=advancing||withdrawing?-1:take_space(p,index,group,hx,hz,10.5f,boss);
                if(dir>=0){hold_position();out=DIR_BUTTONS[dir];return true;}
                if(boss)return fight_boss(*boss);
                if(last_focus)p.motion.rest_until=frames+20;
                if(frames<p.motion.rest_until&&gap<10.f)return hold_position();
            }
        }
        if(!fighting)p.motion.flanking=0;
        // When a boss pins the leader, stagger volleys so the squad
        // keeps closing between shots.
        if(!riding&&!boss_aim.empty()&&frames-route.last_step>=5&&
           std::fabs(hy-p.y)<2.5f&&hd>leash+0.4f&&std::hypot(hx-p.x,hz-p.z)<(melee?5.5f:7.f)&&
           (frames+index*9)%30<(melee?12u:20u)){
            if(const auto* boss=companion_boss(p);boss&&std::hypot(boss->x-hx,boss->z-hz)<boss->r+6.f){
                return fight_boss(*boss);
            }
        }
        // Sloped arenas: hold a firing position while the leader is still.
        const float formation_radius=spread?resume+0.25f:frames<p.boss_until?5.6f:5.2f;
        const bool firing_line=!riding&&!roving&&!boss_aim.empty()&&
            frames-route.last_step>=5&&std::fabs(hy-p.y)<1.6f&&gap<formation_radius;
        if(firing_line)hd=std::hypot(hx-p.x,hz-p.z);
        if(hd>(free_roam&&nearby?resume:limit)||(int(frames)<p.disengage_until&&hd>leash))p.returning=true;
        // Use horizontal spacing on slopes while still separating storeys.
        const float settled=spread?std::max(brain_on?5.8f:5.4f,stop):std::max(brain_on?5.0f:5.0f,contact+0.8f);
        if((nearby&&!p.motion.closing)||((hd<=limit||nearby)&&std::fabs(hy-p.y)<1.5f&&gap<=settled))p.returning=false;
        // Read the leader's recent travel, not their facing (they may be
        // firing backwards). Leave a fight early if the gap is opening.
        if(route.count>=3&&frames-route.last_step<=5&&hd>leash&&hd>(spread?resume:settled)){
            const auto prev=route.back(2);
            const float dx=hx-prev.x,dz=hz-prev.z;
            if(dx*dx+dz*dz>1.6f&&dx*(hx-p.x)+dz*(hz-p.z)>hd)p.returning=true;
        }
        // The Brain ends a walk back at 7 units on foot. Stopping short of that
        // would keep the hero in between: neither home nor free to leave again.
        const float home_gap=std::min(resume,minds[index].walk>gap+0.1f?6.4f:7.2f);
        if((separated&&!roving&&!firing_line)||(minds[index].homing&&(!nearby||gap>home_gap)))
            p.returning=p.motion.closing=true;
        if(riding){
            p.returning=false;
            // Leave a lane for the player at the gangway. Check the actual
            // selected stick sector before sidestepping on a narrow deck.
            const float len=std::hypot(hfx,hfz);
            if(len>0.1f&&hd<3.7f&&((p.x-hx)*hfx+(p.z-hz)*hfz)>0.78f*hd*len){
                const float sign=((p.x-hx)*hfz-(p.z-hz)*hfx)>0?1.f:-1.f;
                const int dir=stick_for(sign*hfz,-sign*hfx);
                const float yaw=steering_yaw(),sn=std::sin(yaw),cs=std::cos(yaw);
                const float x=p.x+(DIR_DZ[dir]*sn-DIR_DX[dir]*cs)*1.2f;
                const float z=p.z+(DIR_DZ[dir]*cs+DIR_DX[dir]*sn)*1.2f;
                if(deck_at(x,p.y,z)==p.deck&&!wall_between(p.x,p.y,p.z,x,p.y,z)){
                    out=DIR_BUTTONS[dir];return true;
                }
            }
            // A wide deck is walked on: when the human comes close, give way on the deck.
            // Closing on us across the deck (both carried alike keep their distance).
            const bool closing_in=hd<p.motion.ride_gap-0.03f;
            p.motion.ride_gap=hd;
            if(brain_on&&closing_in&&hd<std::max(3.0f,contact+1.6f)&&!getting_up(index)){
                const int dir=stick_for(p.x-hx,p.z-hz);
                const float yaw=steering_yaw(),sn=std::sin(yaw),cs=std::cos(yaw);
                for(int turn:{0,1,-1,2,-2}){
                    const int d=(dir+turn+8)%8;
                    const float x=p.x+(DIR_DZ[d]*sn-DIR_DX[d]*cs)*1.2f,z=p.z+(DIR_DZ[d]*cs+DIR_DX[d]*sn)*1.2f;
                    if(std::hypot(x-hx,z-hz)<=hd)continue;
                    const float x2=p.x+(x-p.x)*1.8f,z2=p.z+(z-p.z)*1.8f;   // and not onto the rim
                    if(deck_at(x,p.y,z)==p.deck&&deck_at(x2,p.y,z2)==p.deck&&!wall_between(p.x,p.y,p.z,x2,p.y,z2)){out=DIR_BUTTONS[d];return true;}
                }
            }
        }
        if(!p.returning||hd<8.f)p.regroup_since=0;
        if(!p.returning)p.lane_since=0;
        // The human presses toward us and gets nowhere: we are the wall. Step
        // out of the line, to the side we are already on, for a second. In a
        // hunt (hx is our own spot then) only for one who walks into our back:
        // a human who stands and fires aims with the same stick.
        const auto human=roving?rider_pos[anchor]:Trail::Point{hx,hy,hz};
        const float human_gap=roving?gap:hd;
        const bool give_way=frames<p.motion.aside_until||
            (roving?(gap<contact+1.2f&&!firing(unsigned(anchor))):(!firing(unsigned(anchor))||human_gap<contact+0.5f));
        if(brain_on&&give_way&&!riding&&human_gap<3.6f&&std::fabs(human.y-p.y)<1.5f&&!getting_up(index)&&
           (frames<p.motion.aside_until||frames-route.last_step>=15)){
            const uint32_t push=(drive[anchor]?pl[anchor].held:human_stick[anchor])&(UP|DOWN|LEFT|RIGHT);
            int pd=0;
            while(pd<8&&DIR_BUTTONS[pd]!=push)++pd;
            if(pd<8){
                const float eye=stick_yaw(anchor);
                const auto v=heading(pd,std::sin(eye),std::cos(eye));const float vl=std::max(0.01f,std::hypot(v.x,v.z));
                const float fx=v.x/vl,fz=v.z/vl,ax=p.x-human.x,az=p.z-human.z;
                const float ahead=ax*fx+az*fz,across=ax*fz-az*fx;
                if((ahead>0.2f||human_gap<0.4f)&&std::fabs(across)<std::max(2.1f,contact+0.7f)){
                    if(frames>=p.motion.aside_until)p.motion.aside_until=frames+30;
                    const float side=std::fabs(across)>0.05f?(across>0?1.f:-1.f):(index&1)?1.f:-1.f;
                    // Straight across can brush past the human's shoulder or be shut by scenery:
                    // then a little on ahead of them too.
                    const auto& m=p.motion;
                    for(const float s2:{side,-side})for(const float on:{0.f,0.7f,1.8f}){
                        const int d=stick_for(s2*fz+on*fx,-s2*fx+on*fz);
                        const auto v=heading(d);
                        if((frames>=m.blocked_until||dot(v,m.blocked)<=0.8f)&&polite_step(p,index,v)&&room_to_step(p,v,0.8f)){
                            out=DIR_BUTTONS[d];return true;
                        }
                    }
                }
            }
        }
        if(fighting&&!advancing&&nearby&&!p.returning&&!getting_up(index)&&!player_under_attack(p.x,p.y,p.z)){
            const int dir=take_space(p,index,group,hx,hz,resume);
            if(dir>=0){hold_position();out=DIR_BUTTONS[dir];return true;}
        }
        // The rear guard can be forced up against a wing while the human
        // runs back through the party. Also give the human personal space when
        // stopped, even for a single companion.
        const bool squeezed=travelling&&!advancing&&group.nearest<0.55f;
        // Monsters about but none this one can get at: that is no reason to stand against the human's side.
        if(p.focus||p.motion.closing)p.motion.foe_at=frames;
        const bool in_combat=frames<p.motion.fighting_until&&(!brain_on||frames-p.motion.foe_at<30||frames-route.last_step<30);
        const bool crowding_human=!roving&&contact>0.f&&!in_combat&&nearby&&!p.returning&&!riding&&!advancing&&
            frames-route.last_step>=(brain_on?4u:10u)&&
            (gap<std::max(brain_on?(first_person(anchor)?4.6f:3.8f):(first_person(anchor)?3.8f:3.2f),contact+(brain_on?1.4f:1.1f))+extra||
             hides_player(index,anchor,p.x-hx,p.z-hz))&&
            use_nav&&nav.ready;
        if(!roving&&!fighting&&nearby&&!p.returning&&!riding&&!p.motion.tight&&!getting_up(index)&&frames-route.last_step>=10&&use_nav&&nav.ready){
            const int dir=leave_view(p,index,group,hx,hz);
            if(dir>=0){hold_position();out=DIR_BUTTONS[dir];return true;}
        }else p.motion.view_since=0;
        if(((free_roam&&!roving&&!fighting&&nearby&&group.peers&&!p.returning&&(frames-route.last_step>=10||squeezed))||crowding_human)&&
           !getting_up(index)){
            int dir=crowding_human?slip_past(p,index,group,hx,hz,resume-0.1f):-1;
            if(dir<0)dir=make_room(p,index,group,hx,hy,hz,resume-0.1f);
            if(dir>=0){hold_position();out=DIR_BUTTONS[dir];return true;}
        }
        // A stopped leader plus a front-line ally can fill a whole corridor.
        // Let the second rank cover them while they fight. Never anchor here
        // if the human is leaving, out of sight or calling the party back.
        const bool second_rank=!separated&&!riding&&!roving&&gap>stop&&gap<(p.motion.covering?9.2f:8.4f)&&std::fabs(hy-p.y)<1.5f&&
            frames-route.last_step>=8&&hero_in_lane(p,index,hx-p.x,hz-p.z,gap)&&
            (!use_nav||!nav.ready||!wall_between(p.x,p.y,p.z,hx,hy,hz));
        p.motion.covering=second_rank;
        // One rear guard can cover the departing player in short bursts.
        // Only shoot from the current position and rejoin before falling behind.
        if(p.returning&&!second_rank&&rear_guard&&gap<6.f&&nearby&&!riding&&
           boss_aim.empty()&&(frames%12)<4&&!getting_up(index)){
            for(const auto& e:enemies){
                if(e.victim!=anchor||e.generator>=0||!can_target(p,e)||resting_target(p,e)||
                   std::fabs(e.y-p.y)>2.f)continue;
                const float x=e.x-p.x,z=e.z-p.z;
                const float d=std::hypot(x,z);
                if(d>(by_plan?plan.strike:close_only?k.melee_reach:k.ranged_reach)+e.r||x*(hx-p.x)+z*(hz-p.z)>=0||
                   x*p.face_x+z*p.face_z<0.91f*d*std::hypot(p.face_x,p.face_z)||
                   shot_obstructed(p,e.x,e.z)||(nav.ready&&use_nav&&wall_between(p.x,p.y,p.z,e.x,e.y,e.z)))continue;
                p.focus=e.id;out=FIGHT;return true;
            }
        }
        if(p.returning&&!second_rank&&!defending){
            // In a narrow lane the grid can mark a cell blocked while
            // another hero is passing through. Match the leader's actual
            // line when we are already on a continuous, straight stretch.
            if(!spread&&hd>6.f&&frames-route.last_step<=8&&route.count>=5&&!p.deck&&!route.deck&&use_nav&&nav.ready&&frames>=p.lane_retry){
                const auto& trail=route;
                for(unsigned i=4;i<trail.count;++i){
                    const auto a=trail.back(i);
                    const float ax=a.x-p.x,az=a.z-p.z;
                    if(a.moving||ax*ax+az*az>1.f||std::fabs(a.y-p.y)>1.f)continue;
                    if(newer_pass(p,trail,i)!=i)break;     // an older pass: follow() takes the newer
                    const auto b=trail.back(i-4);
                    const float dx=b.x-p.x,dz=b.z-p.z,d=std::hypot(dx,dz);
                    if(d<3.f||d>5.5f)break;
                    bool straight=true;
                    for(unsigned j=1;j<=4;++j){
                        const auto q=trail.back(i-j);
                        const float t=j*0.25f;
                        if(q.moving||std::fabs(q.y-p.y)>1.5f||
                           std::hypot(q.x-a.x-(b.x-a.x)*t,q.z-a.z-(b.z-a.z)*t)>0.6f||
                           p.kept_columns.count(column_key(int(std::floor(q.x/cell)),int(std::floor(q.z/cell))))){
                            straight=false;break;
                        }
                    }
                    const int lane_dir=stick_for(dx,dz);
                    const auto step=heading(lane_dir);
                    if(straight&&!wall_between(p.x,p.y,p.z,b.x,b.y,b.z)&&
                       corridor(p,cell_of(p.x,p.z,p.y),p.x+step.x,p.z+step.z,0,false)){
                        if(!p.lane_since||std::hypot(p.x-p.lane_x,p.z-p.lane_z)>1.f){
                            p.lane_since=frames;p.lane_x=p.x;p.lane_z=p.z;
                        }else if(frames-p.lane_since>=10){
                            p.lane_retry=frames+30;p.lane_since=0;break;
                        }
                        p.target=-3;p.tx=b.x;p.tz=b.z;p.goal_y=b.y;
                        p.path.clear();p.replan_in=0;
                        p.dir=lane_dir;out=DIR_BUTTONS[p.dir];
                        return true;
                    }
                    break;
                }
            }
            follow();return false;
        }
            // Step clear of Death (without anti-Death). Traps: see mind_traps.
            if(!riding&&!getting_up(index)&&use_nav&&nav.ready){
                for(const auto& e:enemies){
                    if(e.kind!=0x1B||can_target(p,e)||std::fabs(e.y-p.y)>2.5f)continue;
                    const float dx=p.x-e.x,dz=p.z-e.z,d=std::hypot(dx,dz);
                    if(d<4.5f+e.r&&d>0.05f){
                        const int dir=steer_walk(p,cell_of(p.x,p.z,p.y),dx,dz,false);
                        if(dir>=0){hold_position();out=DIR_BUTTONS[dir];return true;}
                    }
                }
            }
            // Threats: monsters near the human (or on the companion), bosses, generators of the group's area.
        const Enemy *tgt=nullptr;float tgt_score=1e9f,tgt_d=1e9f;int crowd=0;
        bool clear=false,ready_shot=false,tgt_apart=false;
        const bool covering=second_rank||rear_guard||distress||team_strike||(team.searching&&!roving);
        const bool guarding=archetype==Knight&&hd<=leash&&!roving;
        // Keep the best clear shot in each direction. This lets a Wizard aim into
        // a pack and a Dwarf pick a crowded swing without pairing every monster.
        struct Pack { const Enemy* best; float score,distance; int count; };
        std::array<Pack,8> packs{};
        const bool seek_pack=!distress&&!by_plan&&(archetype==Wizard||archetype==Dwarf||bomber);
        const bool danger_to_heroes=by_plan&&plan.shoots&&shots_hurt_heroes();
        for(const auto &e:enemies) {
            if(!can_target(p,e))continue;
            const bool storey=std::fabs(e.y-p.y)>3.f;
            if(resting_target(p,e)||(storey&&(level_only||std::fabs(e.y-p.y)>8.f)))continue;
            const float radius=e.generator>=0?1.f:e.r;
            // Who carries a fuse is everybody's first target, from as far off as may be, and nobody goes to meet it.
            const float far_shot=e.fuse&&!level_only?fuse_range:fire;
            const float radius_limit=std::max({6.f,k.engage,reach,far_shot})+radius;
            // Nothing to gain at a locked door: whatever is behind it is out of reach.
            if(brain_on&&!shut.empty()&&behind_door(p.x,p.y,p.z,e.x,e.z))continue;
            const float dx=e.x-p.x,dz=e.z-p.z;
            if(dx*dx+dz*dz>radius_limit*radius_limit)continue;
            const float dc=std::hypot(dx,dz)-radius,dh=std::hypot(e.x-hx,e.z-hz);
            const bool visible=!use_nav||!nav.ready||!wall_between(p.x,p.y,p.z,e.x,e.y,e.z);
            if(visible&&dc<6&&!storey&&e.generator<0)++crowd;
            const bool shot=visible&&dc<=far_shot;
            if(dc>reach&&(riding||dc>k.engage||e.fuse)&&!shot)continue;
            // An archer, bomber or caster need not leave the leader for it: a clear shot from here will do.
            if(dh>k.guard&&dc>4.f&&!e.fuse&&!((by_plan?plan.shoots:!melee)&&shot&&
               !(plan.blast>0.f?lob_obstructed(p,index,e):shot_obstructed(p,e.x,e.z,false))))continue;
            // Not to be fought from the squad's floor (across a moat, behind a fence,
            // up on a balcony): no chase, however near it looks. Only a shot from here.
            const bool apart=storey||(brain_on&&(dc>reach||!visible)&&p.anchor>=0&&p.anchor<4&&squad_floor[p.anchor].live&&
               !reach_foe(squad_floor[p.anchor],e,melee,plan).ok);
            if(apart&&(!shot||level_only))continue;
            // Called home (LT): fight from the slot, chase only what goes for the leader.
            if(brain_on&&(minds[index].recalled||frames<minds[index].home_until)&&dc>reach&&e.victim!=anchor)continue;
            // A failed route delays pursuit, not a shot from where we stand.
            if(int(frames)<p.disengage_until&&dc>2.f&&(!visible||dc>reach))continue;
            if(danger_to_heroes&&e.generator<0&&hero_in_fire(p,index,plan,e,false))continue;
            // The leader is walking on: keep up. Only the leader's attacker and
            // one on us in reach are worth a stop.
            if(leaving_us&&!e.fuse&&!((e.victim==anchor&&dh<6.f)||(e.victim==int(index)&&dc<=reach)))continue;
            const bool danger=e.generator<0&&dh<3.f;
            const bool avenge=avenger_target&&e.id==avenger_target&&e.victim==anchor;
            float score=free_roam?0.55f*dh+dc:dh+(melee?0.8f:0.4f)*dc;
            if(danger)score-=distress?9.f:3.f;
            // EN_CR_PLAYER identifies the intended victim. Prioritize a
            // committed attacker over a passer-by, especially during rescues.
            if(e.victim==anchor&&dh<5.f)score-=distress?4.f:1.5f;
            if(e.generator>=0)score+=distress?5.f:dh<3.5f?5.f:-3.5f;
            if(avenge)score-=distress?10.f:5.f;
            if(e.fuse&&!level_only)score-=20.f;
            if(rear_guard&&e.victim==anchor)score-=3.f;
            if(!distress&&!avenge){
                // A class preference never overrides a blocked shot or a rescue.
                if(by_plan){
                    if(e.generator<0)score-=gdl::bestiary::taste(*form,plan,form_target(p,index,plan,e,dc,dh),p.hp<k.eat_health);
                }else switch(archetype){
                case Warrior:   // Hold the front against large bodies and anything in reach.
                    if(e.generator<0)score-=(big_foe(e)?2.f:0.f)+(dc<=reach?1.f:0.f);
                    break;
                case Valkyrie:  // Intercept an attacker before it reaches the leader.
                    if(e.victim==anchor&&dh<6.f)score-=3.f;
                    break;
                case Wizard:
                    if(e.generator>=0&&dh>=4.f&&dc<=reach)score-=3.f;
                    break;
                case Archer:    // Pick off threats outside the front rank.
                    if(dc>k.melee_reach&&dc<=reach&&e.generator<0)score-=1.5f;
                    break;
                case Dwarf:
                    if(dc<=reach&&e.generator<0)score-=1.5f;
                    break;
                case Knight:    // Guard the immediate area even against an uncommitted monster.
                    if(e.generator<0)score-=0.8f*std::max(0.f,5.f-dh);
                    break;
                case Sorceress:
                    if(e.generator<0){
                        const float life=target_life(e.id,0);
                        if(life>0.f&&life<100.f)score-=3.f*(1.f-life/100.f);
                    }
                    break;
                case Jester:    // Draw off an enemy that is already chasing us.
                    if(e.victim==int(index))score-=2.f;
                    break;
                }
            }
            // In a rescue, cover another flank if an ally is already
            // attacking this mob. Still pile onto a giant or a lone attacker.
            if(!avenge&&e.generator<0&&!big_foe(e)&&!e.fuse){
                for(unsigned j=0;j<4;++j){
                    if(j==index||!is_comp(j)||pl[j].focus!=e.id||player_state(j)!=PS_PLAY)continue;
                    if(distress&&danger){
                        if((pl[j].held&FIGHT)&&!getting_up(j)&&std::fabs(rider_pos[j].y-e.y)<2.f){
                            score+=3.5f;break;
                        }
                    }else if(free_roam||!danger)score+=8.f;
                }
            }
            // Finish a clear engagement rather than crossing another
            // hero's lane to chase a marginally closer target.
            if(last_focus==e.id)score-=2.f;
            if(roving&&e.id==minds[index].intent.target)score-=6.f;
            if(dc<=reach)score-=1.f;
            if(apart)score+=3.f;
            // Prefer a usable shot to a high-priority target behind cover
            // or a potion. Keep the latter as a fallback for pathing/sidesteps.
            const bool cover_shot=melee&&!close_only&&dc<=k.ranged_reach&&(covering||(guarding&&dh<=k.ranged_reach));
            const bool ready=visible&&(dc<=reach||cover_shot||(!close_only&&fighting&&dc<=k.engage)||(shot&&(apart||!melee||e.fuse)))&&
                !(by_plan&&plan.blast>0.f?lob_obstructed(p,index,e):shot_obstructed(p,e.x,e.z,melee&&dc<=reach));
            if(ready_shot&&!ready)continue;
            if(!visible)score+=12.f;
            if((!visible||dc>reach)&&e.id==p.blocked_focus&&frames<p.retry_focus)continue;
            if(seek_pack&&ready&&dc<=reach&&e.generator<0){
                // Eight world-space sectors, independent of camera and player order.
                const float x=std::fabs(dx),z=std::fabs(dz);
                const int sector=x<0.4142f*z?int(dz>0):z<0.4142f*x?2+int(dx>0):4+2*int(dx>0)+int(dz>0);
                auto &pack=packs[sector];
                if(++pack.count==1||score<pack.score){pack.best=&e;pack.score=score;pack.distance=dc;}
            }
            if(ready!=ready_shot||score<tgt_score){tgt_score=score;tgt=&e;tgt_d=dc;clear=visible;ready_shot=ready;tgt_apart=apart;}
        }
        if(seek_pack)for(const auto& pack:packs)if(pack.count>=2){
            const float score=pack.score-1.5f*std::min(2,pack.count-1);
            if(score<tgt_score){tgt=pack.best;tgt_d=pack.distance;tgt_score=score;tgt_apart=false;}
        }
        p.look={tgt?tgt_d:-1.f,crowd,clear,ready_shot};
        const bool hungry=p.hp<k.eat_health;
        // Emergency food can bypass the wait, but never a human's claim.
        if(!riding&&int(frames)>=p.disengage_until&&hungry&&(crowd==0||p.hp<k.retreat_health)) {
            const Item *best=nullptr;float bd=10;
            for(size_t slot:food_slots){
                const auto& i=items[slot];if(std::fabs(i.y-p.y)>=3)continue;
                const float d=std::hypot(i.x-p.x,i.z-p.z);
                if(d>=bd||!available(i)||std::hypot(i.x-hx,i.z-hz)>leash)continue;
                if(passed_over(i,p,d)){bd=d;best=&i;}
            }
            if(best){p.pickup=p.target=best->index;p.tx=best->x;p.tz=best->z;p.goal_y=best->y;return false;}
        }
        if(!riding&&!roving&&(firing_line||hd<=leash+0.4f)&&(!tgt||!clear||tgt_d>reach)&&!boss_aim.empty()){
            if(const auto* boss=companion_boss(p)){
                return fight_boss(*boss);
            }
        }
        // Only replenish an empty inventory in a lull, after the humans pass.
        if(!riding&&int(frames)>=p.disengage_until&&!tgt&&p.potions==0&&crowd==0) {
            const Item *best=nullptr;float bd=k.potion_range;
            for(size_t slot:potion_slots){
                const auto& i=items[slot];if(std::fabs(i.y-p.y)>=3)continue;
                const float d=std::hypot(i.x-p.x,i.z-p.z);
                if(d<bd&&available(i)&&std::hypot(i.x-hx,i.z-hz)<leash&&passed_over(i,p,d)){bd=d;best=&i;}
            }
            if(best){p.pickup=p.target=best->index;p.tx=best->x;p.tz=best->z;p.goal_y=best->y;return false;}
        }
        // Low and pressed: back to the human, and fight on from beside them.
        if(!riding&&!defending&&hurt&&crowd>0&&(p.motion.closing||gap>resume)){p.target=-3;p.tx=hx;p.tz=hz;p.goal_y=hy;return false;}
        // Abilities. Magic: a potion for a crowd, or thrown (Magic+Fight) at a boss or spawner out of reach.
        if(tgt)p.focus=tgt->id;
        if(can_cast(p,index)) {
            const bool rescue=!roving&&(distress||human_hp<k.eat_health)&&hd<3.f;
            const int magic_min=std::max(2,int(k.magic_crowd)+(rescue?-2:0));
            // The blast reaches 40 units: a swarm all round counts too, not only who is at hand.
            int swarm=0;
            for(const auto& e:enemies){
                if(e.critter||e.generator>=0)break;
                swarm+=std::fabs(e.y-p.y)<4.f&&std::min(std::hypot(e.x-p.x,e.z-p.z),std::hypot(e.x-hx,e.z-hz))<14.f;
            }
            if(crowd>=magic_min||swarm>=magic_min+(p.potions>1?2:4)){out=cast_magic(p,index);return true;}
            // Keep the last potion for protection when the player is wounded.
            if(clear&&(p.potions>1||human_hp>=k.eat_health)&&
               (big_foe(*tgt)||tgt->generator>=0)&&
               (tgt->x-p.x)*p.face_x+(tgt->z-p.z)*p.face_z>
                   0.9f*std::hypot(tgt->x-p.x,tgt->z-p.z)*std::hypot(p.face_x,p.face_z)&&tgt_d>k.melee_reach&&tgt_d<8&&!shot_obstructed(p,tgt->x,tgt->z)) {
                // Never queue Fight beyond the tick that validated the throw.
                out=cast_magic(p,index,true);return true;
            }
        }
        if(tgt) {
            const float ex=tgt->x-p.x,ez=tgt->z-p.z,el=std::hypot(ex,ez),fl=std::hypot(p.face_x,p.face_z);
            // Check the projected landing column, wall clearance and leash before
            // committing to a lateral step. Fall back to firing when cornered.
            auto evade=[&](float away,float side){
                if(el<0.01f)return false;
                // Validate the actual eight-way stick sector, including camera rotation.
                const int dir=stick_for(-away*ex-side*ez,-away*ez+side*ex);
                const auto step=heading(dir);
                const float x=p.x+step.x*1.5f,z=p.z+step.z*1.5f;
                if(std::hypot(x-hx,z-hz)>limit)return false;
                for(unsigned j=0;j<4;++j)if(group.peers&(1u<<j)){
                    const auto& q=rider_pos[j];
                    if(std::hypot(x-q.x,z-q.z)<std::min(std::hypot(p.x-q.x,p.z-q.z),contact_distance(index,j)+0.5f))
                        return false;
                }
                if(!corridor(p,cell_of(p.x,p.z,p.y),x,z,cell_of(x,z,p.y),true))return false;
                p.target=-5;p.tx=x;p.tz=z;p.path.clear();p.replan_in=0;
                // Break even a successful retreat into bursts. Otherwise a
                // closely pursuing monster can keep a ranged hero running forever.
                if((p.evade_steps+=elapsed)>=6u){
                    p.evade_steps=0;p.volley_until=frames+volley_ticks;
                }
                if(by_plan)gdl::bestiary::hurry_until[index]=game_time()+gdl::bestiary::hurry_time;    // nobody strolls out of a blow's way
                out=DIR_BUTTONS[dir];return true;
            };
            // A vulnerable player surrounded by two close enemies needs
            // help now, even when a third monster is outside the pack.
            const bool ally_ahead=combo_partner_ahead(p);
            const bool protect=(distress||team_strike)&&crowd>=2&&
                std::hypot(tgt->x-hx,tgt->z-hz)<3.f;
            // A blast that pays comes before any step back.
            int look=-1;
            if(!by_plan&&clear&&p.rage>=30.f&&can_team_turbo(index)&&!turbo_near_barrel(p))
                look=turbo_look(p,archetype,protect||hurt);
            if(by_plan&&clear&&p.rage>=30.f&&can_team_turbo(index)&&!turbo_near_barrel(p)){
                const bool open=plan.duty!=gdl::bestiary::Duty::Charger||tgt_d<=reach||(use_nav&&nav.ready&&   // room for a charge
                    corridor(p,cell_of(p.x,p.z,p.y),tgt->x,tgt->z,cell_of(tgt->x,tgt->z,tgt->y),true));
                look=form_turbo(p,*form,*tgt,{tgt_d,{},p.hp<k.eat_health,protect||hurt,open});
            }
            const bool blast=look==8;
            if(look>=0&&(look<8?safe_to_turn(p,heading(look)):form_rage(p)>=60.f)){
                p.path.clear();p.dir=-1;p.edge_frames=0;p.edge_total=0;p.px=p.x;p.pz=p.z;
                if(look<8){out=DIR_BUTTONS[look];return true;}
                if(p.turbo_until<int(frames)){p.turbo_until=int(frames)+30;++cstats[index].turbos;}
                // It strikes who stands before us, perhaps not the one we chose: the volley counts against that one.
                if(ex*p.face_x+ez*p.face_z<0.71f*el*fl){
                    float first=1e9f;
                    for(const auto& e:enemies){
                        if(e.critter||e.generator>=0)break;
                        const float x=e.x-p.x,z=e.z-p.z,d=std::hypot(x,z);
                        if(d<first&&std::fabs(e.y-p.y)<=3.f&&x*p.face_x+z*p.face_z>0.71f*d*fl){first=d;p.focus=e.id;}
                    }
                }
                out=FIGHT|TURBO;
                return true;
            }
            // Dodge incoming melee/charge lunges (actions 0x0C..0x1B) aimed at us.
            if(!blast&&!riding&&!distress&&clear&&tgt->generator<0&&tgt->victim==int(index)&&
               tgt->action>=0x0Cu&&tgt->action<=0x1Bu&&tgt_d<2.8f&&frames>=p.volley_until&&
               (!melee||p.hp<k.eat_health||plan.nimble)&&!plan.stubborn){
                const float side=((hx-p.x)*ez-(hz-p.z)*ex)>=0.f?-1.f:1.f;
                if(evade(0.45f,side)||evade(0.45f,-side))return true;
            }
            // Ranged classes keep their distance from monsters (not spawners), while staying near the human.
            if(!blast&&!riding&&!withdrawing&&!distress&&!team_strike&&clear&&!melee&&tgt->generator<0&&
               hd<leash+2&&frames>=p.volley_until&&!(by_plan&&tgt_apart)&&(!fighting||tgt_d<(by_plan?plan.least:1.5f))) {
                // Choose a deterministic flanking side away from the human's line of fire.
                const float cross=(hx-tgt->x)*(p.z-tgt->z)-(hz-tgt->z)*(p.x-tgt->x);
                const float side=std::fabs(cross)>0.25f?(cross>0.f?1.f:-1.f):((((shooter?0u:frames/45)+index)&1)?1.f:-1.f);
                // Archer backs into a diagonal firing lane. Jester circles in
                // short bursts, then holds for a volley like the other shooters.
                const float spacing=by_plan?plan.least:k.keep_away+(archetype==Archer?1.f:archetype==Jester?0.5f:0.f);
                if(tgt_d<std::min(reach*0.8f,spacing)){
                    // At contact distance clear the body before trying to flank.
                    if(tgt_d>=1.f){
                        if(archetype==Archer&&evade(1.f,side*0.75f))return true;
                        if(archetype==Jester){
                            // A bomber must leave room for the turn back into
                            // the throw. Pure strafing can carry it into contact.
                            const float back=bomber?.65f:0.f;
                            if(evade(back,side)||evade(back,-side))return true;
                        }
                    }
                    if(evade(1.f,0.f)||evade(0.7f,-side*0.7f))return true;
                }
            }
            // Don't all converge on the same monster. If another hero is
            // already in striking distance, support them from our own lane.
            // Holding ground for a fight that never comes in reach: go to it, and until then throw.
            if(brain_on&&fighting&&tgt_d>reach&&!tgt_apart&&frames-p.motion.last_step>=45&&frames>=p.motion.press_until)p.motion.press_until=frames+60;
            const bool pressing=!hurt&&(close_only||(brain_on&&frames<p.motion.press_until));
            const bool holding=tgt_apart||(fighting&&!roving&&!pressing)||(hurt&&!roving);
            const bool support_range=melee&&!close_only&&clear&&el>0.01f&&tgt_d>reach&&tgt_d<=(holding?fire:k.ranged_reach);
            // Stay beside the leader when guarding or covering a withdrawal.
            bool covered=covering||holding||(guarding&&std::hypot(tgt->x-hx,tgt->z-hz)<=k.ranged_reach);
            if(support_range&&!covered)
                for(unsigned j=0;j<4;++j)if(group.peers&(1u<<j)){
                    const auto& q=rider_pos[j];
                    // Also cover an ally approaching the target if closing
                    // another step would squeeze us into the same lane.
                    const float next=std::hypot(q.x-p.x-ex/el,q.z-p.z-ez/el);
                    if(std::hypot(q.x-tgt->x,q.z-tgt->z)<=reach+tgt->r+0.6f||
                       (next<contact_distance(index,j)+0.75f&&next<std::hypot(q.x-p.x,q.z-p.z))){
                        covered=true;break;
                    }
                }
            // Melee heroes close in to cleave rather than throwing slow shots from 8u away, unless
            // holding ground, covering a withdrawal, blocked by an ally, riding, or hitting a nearby spawner.
            const bool melee_throw=support_range&&(covered||hero_in_lane(p,index,ex,ez,el)||riding||withdrawing||
                (tgt->generator>=0&&tgt_d<=k.ranged_reach));
            const bool shoot_from_here=(!melee&&clear&&(tgt_d<=fire||(fighting&&tgt_d<=k.engage)))||melee_throw||(clear&&tgt->fuse&&!level_only);
            if(clear&&(tgt_d<=reach||shoot_from_here||blast)) {   // a blast or a charge starts from farther off
                // Not even a look at it: turning back each time would undo the way round.
                if(!riding&&barrel_draws_fire(p,tgt->x,tgt->z)&&round_barrel(p,index,*tgt,hx,hz,limit+reach)){
                    ++cstats[index].blocked_shots;return false;
                }
                const bool obstructed=by_plan&&plan.blast>0.f?lob_obstructed(p,index,*tgt):
                    shot_obstructed(p,tgt->x,tgt->z,melee&&tgt_d<=reach);
                if(obstructed&&!riding&&!defending&&!tgt_apart&&!withdrawing&&!leaving_us&&!hurt&&!distress&&
                   (!melee||melee_throw)&&line_up_shot(p,index,*tgt,plan,fire,by_plan?plan.least:k.keep_away,limit)){
                    ++cstats[index].blocked_shots;
                    if(by_plan)gdl::bestiary::hurry_until[index]=game_time()+gdl::bestiary::hurry_time;
                    return false;
                }
                if(p.evade_steps){p.evade_steps=0;p.volley_until=frames+volley_ticks;}
                p.path.clear();p.dir=-1;p.edge_frames=0;p.edge_total=0;p.px=p.x;p.pz=p.z;
                const float alignment=last_focus==tgt->id&&(p.held&FIGHT)?0.80f:0.86f;
                const bool facing=el<0.3f||(fl>=0.1f&&(ex*p.face_x+ez*p.face_z)/(el*fl)>alignment);
                if(!facing){
                    const int aim=stick_for(ex,ez);
                    if(!safe_to_turn(p,heading(aim)))return hold_position();
                    out=DIR_BUTTONS[aim];
                    return true;
                }
                if(obstructed) {   // No clear position on the map: try a short sidestep
                    ++cstats[index].blocked_shots;
                    if(riding)return hold_position();
                    const float side=(index&1)?1.f:-1.f;
                    if(evade(0.f,side)||evade(0.f,-side))return true;
                    // Boxed in: walk on home, or round to the target.
                    if(p.returning){follow();return false;}
                    p.target=-4;p.tx=tgt->x;p.tz=tgt->z;p.goal_y=tgt->y;
                    return false;
                }
                // Turbo (Fight+Turbo, src/game/player_action.c command 12): on the crowd round us (turbo_pays), 60 on a
                // giant, a full gauge on a spawner. Deliberately allow safe Team-Turbo combos when the human anchor is ready ahead.
                const bool big=(big_foe(*tgt)&&tgt_d<=k.engage)||tgt->generator>=0;
                const bool team_combo=ally_ahead&&team.turbo_ready&&!distress&&p.hp>=k.retreat_health&&human_hp>=k.eat_health&&
                    p.rage>=60.f&&(crowd>=3||big||!boss_aim.empty())&&gap<=4.5f&&std::fabs(hy-p.y)<2.5f&&
                    r32(self+0x610)==0&&r32(self+0x634)!=0&&!(r32(self+0xFC)&0x400u)&&
                    fl>=0.1f&&((hx-p.x)*p.face_x+(hz-p.z)*p.face_z)>=0.75f*std::max(0.1f,gap)*fl;
                if((ally_ahead&&!team_combo&&!blast)||last_focus!=tgt->id)p.turbo_until=-1;
                // Hurt and held: a full gauge is the way out, however few they are.
                const bool turbo=blast||((!ally_ahead||team_combo)&&!turbo_near_barrel(p)&&
                    ((p.rage>=100&&((hurt&&defending)||(!by_plan&&(protect||big))))||(p.rage>=60&&((!by_plan&&big&&big_foe(*tgt))||team_combo))));
                if(turbo&&p.turbo_until<int(frames)&&can_team_turbo(index)){
                    p.turbo_until=int(frames)+30;++cstats[index].turbos;
                }
                if(p.turbo_until>=int(frames)){out=FIGHT|TURBO;return true;}
                out=FIGHT; // The guest repeats attacks while held.
                return true;
            }
            // Allow ranged fire from formation, but do not pursue beyond striking distance.
            // Frontliners actively step between a pursuing monster and the human.
            if(!riding&&!roving&&!defending&&!hurt&&!tgt_apart&&!tgt->fuse&&(!second_rank||close_only)&&(!fighting||pressing)&&!withdrawing&&!team.searching&&!leaving_us&&tgt_d<=k.engage&&std::hypot(tgt->x-hx,tgt->z-hz)<=limit+reach) {
                p.target=-4;p.tx=tgt->x;p.tz=tgt->z;p.goal_y=tgt->y;
                if(by_plan)gdl::bestiary::hurry_until[index]=game_time()+gdl::bestiary::hurry_time;
                if(close_only && brain_on && p.anchor>=0 && p.anchor<4 && squad_floor[p.anchor].live) {
                    const auto& stand=reach_foe(squad_floor[p.anchor],*tgt,true,plan);
                    if(stand.ok) {
                        p.tx=stand.x;p.tz=stand.z;p.goal_y=stand.y;
                        return false;
                    }
                }
                if(melee&&tgt->generator<0&&tgt->victim==anchor){
                    const float ihx=hx-tgt->x,ihz=hz-tgt->z,ihd=std::hypot(ihx,ihz);
                    if(ihd>0.5f&&ihd<6.f){
                        const float bias=std::min(1.1f,0.35f*ihd);
                        p.tx+=ihx/ihd*bias;p.tz+=ihz/ihd*bias;
                    }
                }
                return false;
            }
        }
        if(roving){
            const auto& in=minds[index].intent;
            if(frames<minds[index].stand_until)return hold_position();
            if(const auto* prey=chases(in)?find_enemy(in.target):nullptr){
                if(prey->fuse)return hold_position(); // The shot closed. Never turn it into a chase.
                p.focus=prey->id;p.target=-4;p.tx=prey->x;p.tz=prey->z;
                if(by_plan)gdl::bestiary::hurry_until[index]=game_time()+gdl::bestiary::hurry_time;
                p.goal_y=ground_under(prey->x,prey->y,prey->z);
                // Off the squad's floor: shoot from the spot that has a clear line.
                if(p.anchor>=0&&p.anchor<4&&squad_floor[p.anchor].live){
                    const auto& v=reach_foe(squad_floor[p.anchor],*prey,melee,plan);
                    if(v.ok&&(std::fabs(v.x-prey->x)>0.5f||std::fabs(v.z-prey->z)>0.5f)){p.tx=v.x;p.tz=v.z;p.goal_y=v.y;}
                }
                return false;
            }
            p.focus=0;
            if(std::hypot(in.place.x-p.x,in.place.z-p.z)>1.2f||std::fabs(in.place.y-p.y)>2.f){
                p.target=-9;p.tx=in.place.x;p.tz=in.place.z;p.goal_y=in.place.y;
                return false;
            }
            return hold_position();
        }
        if(riding||second_rank||(fighting&&nearby&&gap<resume&&!leaving_us))return hold_position();
        if(p.motion.closing||p.returning){follow();return false;}
        // Give unchosen transporters room when the squad is idling.
        if(!transport_slots.empty()&&!p.deck&&!r32(self+P_TRANSPORT_WAIT))for(auto slot:transport_slots){
            const auto& pad=items[slot];
            if(std::fabs(pad.y-p.y)>1.5f)continue;
            const float dx=p.x-pad.x,dz=p.z-pad.z;
            if(dx*dx+dz*dz>3.5f*3.5f||dx*(hx-p.x)+dz*(hz-p.z)<0)continue;
            const int dir=steer_walk(p,cell_of(p.x,p.z,p.y),dx,dz,false);
            if(dir>=0){hold_position();out=DIR_BUTTONS[dir];return true;}
        }
        // A ranged boss can push a hero just outside the last hittable
        // surface. Close that gap on open ground while the player holds.
        if(!boss_aim.empty()&&nearby&&frames-route.last_step>=10&&
           (frames<p.motion.approach_until||frames-p.motion.last_step>=12)&&
           use_nav&&nav.ready&&!getting_up(index)&&!companion_boss(p)){
            if(const auto* point=companion_boss(p,5.f)){
                const float dx=point->x-p.x,dz=point->z-p.z;
                const Cell here=cell_of(p.x,p.z,p.y);
                const int dir=steer_walk(p,here,dx,dz,false);
                if(dir>=0){
                    const auto v=heading(dir);
                    const float x=p.x+1.5f*v.x,z=p.z+1.5f*v.z;
                    if(std::hypot(x-hx,z-hz)<formation_range&&
                       corridor(p,here,x,z,cell_of(x,z,p.y),true)){
                        if(frames>=p.motion.approach_until)p.motion.approach_until=frames+8;
                        hold_position();out=DIR_BUTTONS[dir];return true;
                    }
                }
            }
        }
        if(!free_roam&&group.peers&&nearby&&frames-route.last_step>=6&&use_nav&&nav.ready&&
           !r32(self+P_TRANSPORT_WAIT)&&!r32(self+P_TRANSPORT_FADE)){
            const int dir=make_room(p,index,group,hx,hy,hz,resume-0.08f);
            if(dir>=0){hold_position();out=DIR_BUTTONS[dir];return true;}
        }
        p.path.clear();p.dir=-1;p.edge_frames=0;p.edge_total=0;p.px=p.x;p.pz=p.z;
        out=0;return true;
    }
    uint32_t play(Player &p,unsigned index) {
        if(use_nav&&nav.ready) {
            const int cx=int(std::floor(p.x/cell)),cz=int(std::floor(p.z/cell)),col=column(cx,cz);
            if(col>=0) {
                // Ground the map does not know, but only where the hero stands: not in a fall or a leap (+0x840: the floor below).
                bool known=std::fabs(rf(G_PLAYERS+PLAYER_STRIDE*index+0x840)-p.y)>0.1f;
                for(const float f:nav.floors[size_t(col)])if(std::fabs(f-p.y)<climb)known=true;
                if(!known&&!p.deck&&!p.waiting_for){add_floor(col,p.y);nav.steps.clear();nav.mover_steps.clear();}
            }
        }
        const Cell here=cell_of(p.x,p.z,p.y);
        if(!is_comp(index)&&goal=="finish"&&!boss_level()){
            // A long detour is useful while it reveals new ground. Counting
            // waypoints on every replan also rewards running the same loop.
            if(++strikes[sector(here)]==1)p.no_progress=0;
        }
        visited.insert(here);blocked_cells.erase(here);
        if(pause_for&&!is_comp(index)&&state_frames%(pause_every+pause_for)>=pause_every)return 0;
        if(hold>>index&1u)return 0;   // "hold": this player stands still (split-screen separation runs)
        if(stop_at&&!is_comp(index)&&frames>=stop_at)return 0;   // "stop_at": the leader stops for good
        // Only the scripted explorer uses the visited-item set.
        if(!script.empty())for(const auto& i:items){
            const float dx=i.x-p.x,dz=i.z-p.z,r=solid(i)?2.5f:1.2f;
            if(dx*dx+dz*dz<r*r&&std::fabs(i.y-p.y)<4)items_visited.insert(i.index);
        }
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
        const Enemy *near=nullptr;float near_d=1e9f;
        bool winding_up=false;
        float catchup_gap=0;
        if(is_comp(index)){
            if(p.motion.forced&&frames<p.motion.escape_until)return DIR_BUTTONS[stick_for(p.motion.escape.x,p.motion.escape.z)];
            p.motion.forced=false;
            const int old=p.target;
            uint32_t out=0;
            if(companion_decide(p,index,out)){
                p.regroup_since=0;
                p.motion.escape_until=0;
                return out;
            }
            if(p.target==-3&&p.motion.crossing&&frames<p.motion.bridge_retry){
                p.regroup_since=p.motion.escape_until=0;
                return 0;
            }
            if(p.target==-3&&p.returning&&p.anchor>=0){
                const auto& leader=rider_pos[p.anchor];
                catchup_gap=std::hypot(leader.x-p.x,leader.z-p.z);
                // A power attack can immobilise a hero for longer than
                // the blocked-edge timeout. Keep aiming without learning a wall.
                const auto self=G_PLAYERS+PLAYER_STRIDE*index;
                winding_up=catchup_gap>=formation_range&&(getting_up(index)||
                    (r32(self+P_ACTION_CLASS)>=2&&rf(self+P_SPEED_FACTOR)<0.3f));
                if(winding_up)p.motion.escape_until=0;
            }
            // Waiting for a trap to go in is no obstacle either.
            if(p.motion.trap_wait&&frames-p.motion.trap_wait<=2){winding_up=true;p.motion.escape_until=0;}
            if(winding_up||p.target!=-3||!p.returning)p.regroup_since=0;
            else if(!p.regroup_since||std::hypot(p.x-p.regroup_x,p.z-p.regroup_z)>1.6f){
                p.regroup_since=frames;p.regroup_x=p.x;p.regroup_z=p.z;
            }else if(frames-p.regroup_since>=18&&p.edge_frames<4){
                // A sustained push against one edge is already being timed
                // below. Let it record the blockage so A* can take a detour.
                // Step off the failed line before trying the moving goal again.
                // Do not blacklist a passage for other heroes caught in a crowd.
                return escape_step(p,here,p.tx-p.x,p.tz-p.z,6);
            }
            if(frames<p.motion.escape_until){
                const int dir=stick_for(p.motion.escape.x,p.motion.escape.z);
                const auto step=heading(dir);
                if(p.target==old&&corridor(p,here,p.x+step.x*0.72f,p.z+step.z*0.72f,0,false))
                    return DIR_BUTTONS[dir];
                p.motion.escape_until=0;
            }
            if(old!=p.target||std::hypot(p.planned_x-p.tx,p.planned_z-p.tz)>2.f){
                p.path.clear();p.replan_in=0;p.edge_total=p.edge_frames=0;
            }
        }
        else {
        if(held_exit(index)>=0)return 0;
        if(goal=="finish"&&r32(G_PLAYERS+PLAYER_STRIDE*index+P_ACTION)==0x62)return 0;
        int exit_wait=-1,leader=-1;
        const uint32_t item_base=r32(G_ITEMS);
        for(unsigned j=0;j<4;++j) {
            const uint32_t Q=G_PLAYERS+PLAYER_STRIDE*j;
            if(int(r32(Q+P_STATE))==PS_ON_EXIT&&ptr(r32(Q+P_ON_ITEM))&&ptr(item_base))exit_wait=int((r32(Q+P_ON_ITEM)-item_base)/ITEM_STRIDE);
            if(leader<0&&drive[j]&&!is_comp(j)&&!(hold>>j&1u)&&pl[j].state==PS_PLAY)leader=int(j);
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
        if(follow){if(t){p.tx=t->x;p.tz=t->z;p.goal_y=t->y;}}
        else if(p.target<=-2||(p.target>=0&&!t)||(p.target>=0&&t&&!(t->cls==9)&&items_visited.count(p.target))||(t&&!is_exit(*t)&&p.target_frames>1200))choose_target(p);
        else if(t){p.tx=t->x;p.tz=t->z;p.goal_y=t->y;}
        const float dist=std::hypot(p.tx-p.x,p.tz-p.z)+(goal=="finish"&&!boss_level()?std::fabs(p.goal_y-p.y):0.f);
        if(!follow) {
            if(p.target==-1&&(dist<1.5f||p.target_frames>300))choose_target(p);
            ++p.target_frames;
            if(goal!="finish"&&visited.size()!=p.visited_mark){p.visited_mark=visited.size();p.no_progress=0;}
            if(dist<p.target_best-0.5f){p.target_best=dist;p.no_progress=0;}
            else if(++p.no_progress>(goal=="finish"&&p.guide.empty()?180:750)) {
                if(log)log<<seconds()<<" P"<<index+1<<" stuck on target "<<p.target<<" dist "<<dist<<'\n';
                if(p.target>=0)p.avoid[p.target]=int(frames)+(goal=="finish"?240:1800);
                choose_target(p);
            }
        }
        if(goal=="finish"&&!follow){
            if(const auto* boss=boss_target(p))return engage_boss(p,*boss);
            // Walk into the encounter instead of orbiting a dormant boss.
            if(boss_level()&&r32(0x8021D15Cu)){
                const uint32_t c=0x80236990u,type=r32(c);
                if(ptr(type)&&r32(c+4)==0&&rf(type+0xD4)>0){
                    p.tx=rf(c+0x30);p.tz=rf(c+0x38);p.goal_y=rf(c+0x34);
                }
            }
        }
        // Enemies: fight the nearest one when it is close, use magic in a crowd.
        int crowd=0;
        for(const auto &e:enemies) {
            if(std::fabs(e.y-p.y)>6)continue;
            float ed=std::hypot(e.x-p.x,e.z-p.z)-(e.generator>=0?0.0f:std::max(0.0f,e.r-0.5f));
            if(e.generator>=0) {
                auto av=generator_avoid.find(e.generator);
                if(av!=generator_avoid.end()&&int(frames)<av->second)continue;
                ed-=2.5f;                       // a generator is attacked from further away
            } else if(ed<8)++crowd;
            if(ed<near_d){near_d=ed;near=&e;}
        }
        if(crowd>=4&&int(frames)>p.magic_after){p.magic_after=int(frames)+300;tap(p,MAGIC,4,4);return MAGIC;}
        if(near&&near_d<3.0f&&p.fight_frames<(goal=="finish"?6:150)) {
            ++p.fight_frames;p.dir=-1;p.edge_frames=0;p.edge_total=0;p.px=p.x;p.pz=p.z;
            if(near->generator>=0&&++generator_frames[near->generator]>360) {
                generator_frames[near->generator]=0;generator_avoid[near->generator]=int(frames)+1800;
                if(log)log<<seconds()<<" P"<<index+1<<" gave up on generator "<<near->generator<<'\n';
            }
            return DIR_BUTTONS[stick_for(near->x-p.x,near->z-p.z)]|((frames%40)?FIGHT:0)|((frames%90)<6?TURBO:0); // Fight held: it repeats by itself
        }
        if(!near||near_d>5.0f)p.fight_frames=0;
        else if(p.fight_frames>=(goal=="finish"?6:150)&&++p.fight_frames>(goal=="finish"?85:210))p.fight_frames=0;
        }
        // Path following.
        const bool pilot=!is_comp(index)&&goal=="finish";
        const Cell goal_cell=cell_of(p.tx,p.tz,(is_comp(index)||pilot)?p.goal_y:p.y);
        Cell route_goal=goal_cell;
        if(pilot&&!p.guide.empty()){
            if(p.target<0||p.guide.back()!=goal_cell||frames-p.guide_progress>360){
                p.guide.clear();p.replan_in=0;
            }else{
                float closest=5.f;
                const size_t end=std::min(p.guide.size(),p.guide_at+24);
                for(size_t i=p.guide_at;i<end;++i){
                    const Cell c=p.guide[i];
                    const float x=(cell_x(c)+0.5f)*cell,z=(cell_z(c)+0.5f)*cell,y=height_of(cell_l(c));
                    const float d=std::hypot(x-p.x,z-p.z)+std::fabs(y-p.y);
                    if(d>=closest||wall_between(p.x,p.y,p.z,x,y,z,true))continue;
                    closest=d;
                    if(i>p.guide_at){p.guide_at=i;p.guide_progress=frames;p.no_progress=0;}
                }
                route_goal=p.guide[std::min(p.guide_at+24,p.guide.size()-1)];
            }
        }
        if(p.path.empty()||(p.replan_in-=int(elapsed))<=0||p.path_at>=p.path.size()) {
            const bool planned=plan(p,route_goal);
            if(!planned&&p.deferred&&!(p.roving&&p.deferrals>=45)){
                // Walk on along the old route, or stand for a tick or two.
                p.replan_in=1;
                if(p.path_at>=p.path.size()){p.path.clear();p.dir=-1;return 0;}
            }else if(!planned) {
                p.deferrals=0;
                if(is_comp(index)){
                    if(p.target==-3&&p.motion.crossing){
                        p.motion.bridge_retry=frames+30;
                        p.returning=p.motion.closing=false;
                        p.path.clear();p.dir=-1;
                        return 0;
                    }
                    if(const uint32_t step=leave_notch(p,here))return step;
                    if(p.pickup>=0)p.avoid[p.pickup]=int(frames)+90;
                    if(p.roving){
                        rove_failed(index,true);p.path.clear();p.dir=-1;
                        return 0;
                    }
                    const bool chasing=p.target==-4&&p.focus;
                    if(chasing){p.blocked_focus=p.focus;p.retry_focus=frames+45;}
                    p.pickup=-1;p.focus=0;p.path.clear();p.dir=-1;
                    p.disengage_until=int(frames)+45;
                    if(!chasing)p.queue.push_back({0,4});
                    return 0;
                }
                if(log)log<<seconds()<<" P"<<index+1<<" no path to target "<<p.target<<" from ("<<p.x<<' '<<p.y<<' '<<p.z<<"); forgetting blocked edges\n";
                blocked_edges.clear();blocked_cells.clear();strikes.clear();++enclosed;
                if(p.target>=0)p.avoid[p.target]=int(frames)+900;
                choose_target(p);
                return FIGHT;
            }
            // The search ran dry short of the goal: a ledge, a shut gate or
            // ground closed to rovers. A foe may still be in reach from there.
            if(planned&&p.roving&&p.unreachable&&!p.path.empty()){
                const Cell end=p.path.back();
                const float short_by=std::hypot((cell_x(end)+0.5f)*cell-p.tx,(cell_z(end)+0.5f)*cell-p.tz);
                const auto* rform=gdl::bestiary::active_form(index);
                const bool rranged=rform?(form_tactics?form_plan(index,*rform).shoots:rform->specialist()):
                    !melee_class(int(r32(G_PLAYERS+PLAYER_STRIDE*index+0x08)&7));
                const float short_limit=p.target==-4?(rranged?tactics.ranged_reach:tactics.melee_reach+1.f):1.5f;
                if(short_by>short_limit){
                    rove_failed(index,true);p.path.clear();p.dir=-1;
                    return 0;
                }
            }
            p.planned_x=p.tx;p.planned_z=p.tz;
            if(planned)p.replan_in=is_comp(index)?18+int(index)*2:pilot&&!boss_level()?150:45;
        }
        if(is_comp(index)||pilot){
            // A fast hero can cross a waypoint between polls. Never turn back to
            // collect it, and never skip a waypoint on a bridge above our head.
            const size_t end=std::min(p.path.size(),p.path_at+6);
            const size_t before=p.path_at;
            for(size_t i=p.path_at;i<end;++i)if(same_column(p.path[i],here)&&
                (!nav.ready||std::abs(cell_l(p.path[i])-cell_l(here))<=5))p.path_at=i+1;
            // A diagonal shortcut can pass alongside every cell centre.
            // Advance past a missed step only on its floor with a clear
            // connection, so a switchback across a railing can't be skipped.
            if(nav.ready&&p.path_at==before&&(pilot||p.returning)){
                for(size_t i=end;i>before+1;){
                    const Cell c=p.path[--i];
                    const float x=(cell_x(c)+0.5f)*cell,z=(cell_z(c)+0.5f)*cell;
                    if(std::abs(cell_l(c)-cell_l(here))>3||std::hypot(x-p.x,z-p.z)>1.15f*cell)continue;
                    if(!corridor(p,here,x,z,c,true))continue;
                    p.path_at=i;break;
                }
            }
        }else while(p.path_at<p.path.size()&&same_column(p.path[p.path_at],here))++p.path_at;
        float ax=p.tx,az=p.tz;Cell next=goal_cell;
        if(p.path_at<p.path.size()) {
            next=p.path[p.path_at];
            ax=(float(cell_x(next))+0.5f)*cell;az=(float(cell_z(next))+0.5f)*cell;
            const auto at_goal=[&](Cell c){
                return same_column(c,goal_cell)&&(!nav.ready||same_storey(c,goal_cell));
            };
            if(at_goal(next)){ax=p.tx;az=p.tz;}
            if(is_comp(index)||pilot){
                // Aim ahead along open runs. Keep next as the actual grid edge
                // for blocked-edge learning rather than blacklisting a distant cell.
                const size_t last=std::min(p.path.size()-1,p.path_at+(is_comp(index)?5:4));
                for(size_t i=last;i>p.path_at;--i){
                    const Cell c=p.path[i];
                    const bool final=at_goal(c);
                    const float x=final?p.tx:(cell_x(c)+0.5f)*cell;
                    const float z=final?p.tz:(cell_z(c)+0.5f)*cell;
                    if(is_comp(index)&&nav.ready&&use_nav&&(cuts_bend(p,i+1)||crosses_trap(p.x,p.z,x,z)))continue;
                    if(!corridor(p,here,x,z,c,true))continue;
                    ax=x;az=z;break;
                }
            }
        }
        // A moving lane can cross a grid boundary every few steps. When
        // the whole run is safe, skip the zigzag through old cell centres.
        if(is_comp(index)&&p.target==-3&&p.returning&&!p.deck&&!p.waiting_for&&
           !p.motion.tight&&use_nav&&nav.ready&&frames>=p.motion.detour_until&&
           corridor(p,here,p.tx,p.tz,goal_cell,true)&&!cuts_bend(p,p.path.size())&&!crosses_trap(p.x,p.z,p.tx,p.tz)){
            ax=p.tx;az=p.tz;
        }
        const float dx=ax-p.x,dz=az-p.z,d=std::hypot(dx,dz);
        // Oscillation across a cell boundary keeps resetting the edge timer.
        // Measure displacement independently of target changes. Clear nearby
        // breakables while stepping aside, then plan from the new position.
        if(pilot&&!boss_level()&&state_frames>90){
            if(!p.regroup_since||std::hypot(p.x-p.regroup_x,p.z-p.regroup_z)>2.f){
                p.regroup_since=frames;p.regroup_x=p.x;p.regroup_z=p.z;
            }else if(frames-p.regroup_since>=120){
                if(next!=here){blocked_edges[edge_key(here,next)]=frames+180;p.shut_at=frames;}
                p.guide.clear();
                const uint32_t step=escape_step(p,here,dx,dz,0);
                p.queue.push_back({step|FIGHT,9});
                return step|FIGHT;
            }
        }
        // Blocked-edge detection: the distance to the next cell must keep shrinking.
        if(winding_up||p.edge_from!=here||p.edge_to!=next){p.edge_from=here;p.edge_to=next;p.edge_frames=0;p.edge_total=0;p.edge_best=d;}
        else {
            p.edge_total+=int(elapsed);
            if(d<p.edge_best-0.05f&&p.edge_total<45){p.edge_best=d;p.edge_frames=0;}
            else if((p.edge_frames+=int(elapsed))>=stall_limit(catchup_gap)||p.edge_total>=45) {
                if(next!=here) {
                    if(log&&verbose)log<<seconds()<<" P"<<index+1<<" blocked at ("<<p.x<<' '<<p.y<<' '<<p.z<<") toward ("<<ax<<' '<<az<<") d "<<d<<" best "<<p.edge_best<<" frames "<<p.edge_frames<<'/'<<p.edge_total<<" stick "<<p.dir<<" enemies "<<enemies.size()<<'\n';
                    bool soft=false;
                    for(const auto &e:enemies)if(std::fabs(e.y-p.y)<6&&std::hypot(e.x-p.x,e.z-p.z)<4.0f)soft=true;
                    // Don't teach the shared map that a passing teammate is a wall.
                    if(!is_comp(index)||!hero_in_lane(p,index,dx,dz,d)){
                        const uint32_t expiry=is_comp(index)?frames+(soft?30:150):soft?frames+900:0xFFFFFFFFu;
                        blocked_edges[edge_key(here,next)]=expiry;p.shut_at=frames;
                        if(!visited.count(next))blocked_cells[next]=expiry;
                        // A leader's trail can pass through a recently closed
                        // crossing. Keep the full detour while this edge is
                        // blocked, even when it first takes us back along that trail.
                        if(!soft&&p.anchor>=0&&catchup_gap>far_gap&&use_nav&&nav.ready&&!p.deck&&!p.waiting_for&&
                           boss_aim.empty()&&!rally.left&&!trails[p.anchor].deck){
                            p.motion.detour_until=expiry;
                            p.motion.trail_since=0;
                        }
                    }
                }
                p.edge_frames=0;p.edge_total=0;p.replan_in=0;
                // A short sidestep so the next attempt starts from a different spot.
                if(is_comp(index)){
                    if(p.target==-4&&p.focus){
                        p.blocked_focus=p.focus;p.retry_focus=frames+45;
                    }
                    return escape_step(p,here,dx,dz,4);
                }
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
        p.dir=is_comp(index)?steer_walk(p,here,dx,dz,false):stick_for(dx,dz);
        if(p.dir<0){
            // A newly closed door invalidates the next step before a stall is visible.
            if(p.edge_frames==0)p.replan_in=0;
            return 0;
        }
        uint32_t buttons=DIR_BUTTONS[p.dir];
        // A stalled path alone isn't evidence of a destructible obstruction.
        if(is_comp(index)){
            if((p.target==-3||p.roving)&&!winding_up&&clear_follow_lane(p,index,catchup_gap))buttons|=FIGHT;
        }else if(p.target!=-7&&p.edge_frames>8&&((frames/3)&1))buttons|=FIGHT;
        if(near&&near_d<7.0f&&((frames/5)&1))buttons|=FIGHT;      // shoot while closing in
        if((frames+index*7)%300==299&&!is_comp(index))buttons|=TURBO;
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
    // ---- companion decisions (runtime/companions.h) -------------------------
    int player_state(unsigned j) const {return int(r32(G_PLAYERS+PLAYER_STRIDE*j+P_STATE));}
    bool human_in_game() const {
        const unsigned humans=joined_humans();
        for(unsigned j=0;j<4;++j)if(humans&(1u<<j)){const int st=player_state(j);if(st!=PS_NONE&&st!=PS_LEFT)return true;}
        return false;
    }
    int choose_class(unsigned index) const {
        if(want_class[index]>=0)return want_class[index];
        bool used[8]={};
        for(unsigned j=0;j<4;++j) {
            if(j==index||(departing&(1u<<j)))continue;
            if(is_comp(j)&&want_class[j]>=0&&player_state(j)!=PS_PLAY)used[want_class[j]&7]=true;
            else if(is_comp(j)&&pl[j].pick>=0&&player_state(j)==PS_CHOOSING)used[pl[j].pick&7]=true;
            else if(player_state(j)!=PS_NONE)used[r32(G_PLAYERS+PLAYER_STRIDE*j+0x08)&7]=true;   // record +0x08: class (twins +8)
        }
        // Fill the missing front or back line before doubling up on a role.
        int front=0,back=0;
        for(int c=0;c<8;++c)if(used[c])++(melee_class(c)?front:back);
        constexpr std::array<int,8> priority{0,3,1,2,4,6,5,7};
        for(int c:priority)if(!used[c]&&melee_class(c)==(front<=back))return c;
        for(int c:priority)if(!used[c])return c;
        return 0;
    }
    uint32_t decide_companion(Player &p,unsigned index,uint32_t gs) {
        const uint32_t P=G_PLAYERS+PLAYER_STRIDE*index;
        const bool joined=(r32(G_JOINED)>>index)&1u;
        switch(p.state) {
        case PS_NONE:
            // Join only beside humans, never to start a game of its own; the host presses the join sequence in.
            if(joined||!(gs==GS_PLAY||gs==GS_SELECT)||!human_in_game()){p.join_in=0;return 0;}
            if(p.join_in>0){--p.join_in;return 0;}
            if(p.state_frames>=15+int(index)*5) {
                p.join_in=149;
                if(self_join)coin_and_start(p);else join_wanted|=1u<<index;
                if(log)log<<seconds()<<" P"<<index+1<<" companion asks to join (game "<<std::hex<<gs<<std::dec<<")\n"<<std::flush;
            }
            return 0;
        case PS_PLAY:
            if(gs!=GS_PLAY) {   // screens between levels: leave them to the humans, nudge on only after 10 s
                if(gs!=GS_JOURNEY&&state_frames>300&&state_frames%60==30)tap(p,FIGHT);
                return 0;
            }
            return play(p,index);
        case PS_ON_EXIT:
            return 0;
        case PS_LEFT:
            if(gs!=GS_PLAY&&gs!=GS_JOURNEY&&state_frames>300&&state_frames%60==30)tap(p,FIGHT);
            return 0;
        case PS_CONTINUE:
            if(p.state_frames%150==60) {
                if(joined||self_join)coin_and_start(p);else join_wanted|=1u<<index;
            }
            return 0;
        case PS_CHOOSING:
            // The same player state is used on the opening screen and during a level.
            // Never send a generic confirm, even if the cursor takes time to update.
            if(p.pick<0)p.pick=choose_class(index);
            if(p.state_frames%12==0){
                const int cur=int(r32(P+0x08));
                if(cur==p.pick)tap(p,FIGHT);
                else if(!live_companions)tap(p,cur<p.pick?RIGHT:LEFT,4,6); // scripted runs have only buttons
            }
            return 0;
        default:
            if(gs==GS_JOURNEY)return 0;     // the humans choose the realm
            if(p.state_frames%45==30)tap(p,FIGHT);
            return 0;
        }
    }
    // ---- per-frame decision ------------------------------------------------
    uint32_t decide(Player &p,unsigned index,uint32_t gs) {
        const uint32_t P=G_PLAYERS+PLAYER_STRIDE*index;
        p.state=int(r32(P+P_STATE));
        if(p.state!=p.prev_state) {
            if(log)log<<seconds()<<" P"<<index+1<<" state "<<p.prev_state<<" -> "<<p.state<<" (game "<<std::hex<<gs<<std::dec<<")\n"<<std::flush;
            p.evade_steps=p.volley_until=0;p.dodge_ready=p.dodge_until=p.boss_focus=p.boss_until=0;p.focus=0;p.pickup=-1;p.join_in=0;p.anchor=-1;p.lane_since=p.lane_retry=p.regroup_since=p.deck=p.waiting_for=p.blocked_focus=0;p.returning=false;p.turbo_until=-1;
            p.volleys.clear();
            p.prev_state=p.state;p.state_frames=0;p.queue.clear();p.menu_taps=0;p.cursor_done=0;
            if(p.state==PS_CHOOSING)p.pick=-1;
            if(p.state==PS_PLAY){p.target=-2;p.path.clear();p.motion={};p.dir=-1;}
        }
        ++p.state_frames;
        p.x=rf(P+P_POS);p.y=rf(P+P_POS+4);p.z=rf(P+P_POS+8);p.hp=rf(P+P_HEALTH);
        if(companion_mask&&gs==GS_PLAY&&p.state==PS_PLAY&&p.deck){
            const auto& q=rider_pos[index];p.x=q.x;p.y=q.y;p.z=q.z;
        }
        // The gauge has paid for a Turbo: one is enough for one decision.
        if(is_comp(index)&&p.rage-rf(P+0x75C)>=25.f)p.turbo_until=-1;
        p.face_x=rf(P+0x28);p.face_z=rf(P+0x30);p.rage=rf(P+0x75C);p.potions=int(r32(P+0x778));
        // Entry, paired actions and the native victory pose own movement,
        // even when a potion was queued on the preceding tick.
        if(is_comp(index)&&gs==GS_PLAY&&p.state==PS_PLAY){
            if(r32(G_PAUSED)){p.queue.clear();return 0;}
            const auto action=r32(P+P_ACTION);
            if(action==0x61||action==0x62||(action>=0x6F&&action<=0x7B)||(action>=0x47&&action<=0x49)){
                p.queue.clear();p.path.clear();p.motion={};p.dir=-1;p.turbo_until=-1;
                p.regroup_since=p.lane_since=p.edge_frames=p.edge_total=0;
                if(action==0x61&&!celebrated&&r32(0x801570E8u))victory_cue|=uint8_t(1u<<index);
                return 0;
            }
        }
        // A queued continue must not buy the party back in after its last
        // human has given up. Fight advances even a held continue timer.
        if(live_companions&&p.state==PS_CONTINUE&&gs==GS_PLAY&&!joined_humans()){
            p.queue.clear();
            return p.state_frames%12<4?FIGHT:0;
        }
        // A coin/START sequence spans 55 frames. Revalidate its reason
        // before each pending press, including when the game ends mid-join.
        if(live_companions&&p.state==PS_NONE&&!p.queue.empty()&&
           ((gs!=GS_PLAY&&gs!=GS_SELECT)||!human_in_game()||(r32(G_JOINED)&(1u<<index)))){
            p.queue.clear();p.join_in=0;
            return 0;
        }
        if(!p.queue.empty()) {
            Step &s=p.queue.front();const uint32_t b=s.buttons;
            if(--s.frames<=0)p.queue.pop_front();
            return b;
        }
        if(mode=="observe")return 0;
        if(is_comp(index))return decide_companion(p,index,gs);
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
    // world_trace: every hit on a hero as it lands, and how the heroes stand,
    // the traps that are live and what flies about that can hurt them.
    std::array<float,4> traced_harm{NAN,NAN,NAN,NAN};
    void trace_fight(){
        for(unsigned i=0;i<4;++i){
            const auto a=G_PLAYERS+i*PLAYER_STRIDE;
            if(r32(a+P_STATE)!=PS_PLAY){traced_harm[i]=NAN;continue;}
            // slot amount flags(0x80 trap, 0x20000 arrow, 0x40000 fireball) action
            const float harm=rf(a+0x8BC);
            if(harm>traced_harm[i]+0.01f)
                log<<"HURT "<<frames<<' '<<i+1<<' '<<harm-traced_harm[i]<<' '<<(r32(a+0x860)|r32(a+0x864))<<' '<<r32(a+P_ACTION)<<'\n';
            traced_harm[i]=harm;
            // slot class facing-x facing-z action flags flags surface rage potions keys radius
            if(frames%6==0)log<<"HERO "<<frames<<' '<<i+1<<' '<<r32(a+8)<<' '<<rf(a+0x28)<<' '<<rf(a+0x30)<<' '<<r32(a+P_ACTION)
                <<' '<<r32(a+0xF8)<<' '<<r32(a+0xFC)<<' '<<r32(a+0x850)<<' '<<rf(a+0x75C)<<' '<<r32(a+0x778)<<' '<<r32(a+P_KEYS)<<' '<<rf(a+P_PROBE_R)<<'\n';
            // slot goal roving returning closing fighting target focus, then its target: distance (-1 none, -2 not looked), crowd, line clear, shot ready
            if(const auto& p=pl[i];frames%6==0&&is_comp(i))log<<"MIND "<<frames<<' '<<i+1<<' '<<gdl::companion::goal_name(minds[i].intent.goal)<<' '<<p.roving
                <<' '<<p.returning<<' '<<p.motion.closing<<' '<<(frames<p.motion.fighting_until)<<' '<<p.target<<' '<<p.focus
                <<' '<<p.look.far<<' '<<p.look.crowd<<' '<<p.look.clear<<' '<<p.look.ready<<'\n';
        }
        if(frames%6)return;
        for(const auto& t:traps)if(trap_state(t)==2)   // slot kind x y z radius height box axis-x axis-z half-length half-width
            log<<"TRAP "<<frames<<' '<<(t.record-r32(G_ITEMS))/ITEM_STRIDE<<' '<<r32(t.definition+4)<<' '<<t.x<<' '<<t.y<<' '<<t.z
               <<' '<<t.reach<<' '<<t.high<<' '<<t.box<<' '<<t.along.x<<' '<<t.along.z<<' '<<t.a<<' '<<t.b<<'\n';
        // The effect slots (src/game/effects.h): flag 1 = hurts players.
        for(uint32_t i=0,n=std::min(r32(0x8021CF88u),48u);i<n;++i){
            const uint32_t e=0x8022D610u+0xD8u*i;
            float x,y,z;
            if(!(rf(e+0x54)>0.f)||!(r32(e+0x50)&1u)||!(rf(e+0x98)>2.f)||!node_position(r32(e),x,y,z))continue;
            log<<"SHOT "<<frames<<' '<<i<<' '<<r32(e+0x4C)<<' '<<r32(e+0x50)<<' '<<r32(e+0xA0)<<' '<<x<<' '<<y<<' '<<z
               <<' '<<rf(e+0x6C)<<' '<<rf(e+0x70)<<' '<<rf(e+0x74)<<' '<<rf(e+0x98)<<' '<<rf(e+0x84)<<' '<<rf(e+0xA4)
               <<' '<<rf(e+0x54)-rf(0x8021CF4Cu)<<' '<<r16(e+0xA8)<<'\n';
        }
    }
    void frame() {
        ++samples;
        const uint32_t state=r32(G_STATE);
        const uint32_t fields=live_companions&&state==GS_PLAY?r32(0x8021CC28u):0;
        const bool entering=state==GS_PLAY&&(state!=last_state||last_level!=r32(G_LEVEL)||fields<level_fields);
        elapsed=1;
        if(entering||state!=GS_PLAY){
            field_carry=0;fields_running=false;
            if(rally.left&&(!rally.pending||rally.level!=r32(G_LEVEL)))end_rally();
        }else if(live_companions){
            // Until the first counter change, keep the arcade cadence used
            // by static diagnostics. Never replay missed pad decisions.
            const unsigned delta=fields-level_fields;
            if(delta)fields_running=true;
            if(fields_running&&delta<=120){
                elapsed=(field_carry+delta)/2;
                field_carry=(field_carry+delta)%2;
            }else field_carry=0;
            if(r32(G_PAUSED))elapsed=0;
        }
        level_fields=fields;
        frames+=elapsed;
        if(state!=last_state||entering) {
            // Player state can stay unchanged between the tally, realm
            // choice and next level. Never carry a menu tap across screens.
            if(live_companions)for(auto& p:pl)if(p.state==PS_PLAY||p.state==PS_LEFT)p.queue.clear();
            if(log)log<<seconds()<<" game state "<<std::hex<<last_state<<" -> "<<state<<std::dec<<" level "<<std::hex<<r32(G_LEVEL)<<std::dec<<'\n'<<std::flush;
            if(dumped_states.insert(state).second) {std::ostringstream n;n<<"state_"<<std::hex<<state<<".bin";dump(n.str());}
            if(assist&&state!=last_state)assist_state_change(last_state,state);
            last_state=state;state_frames=0;
        }
        if(entering){
            celebrated=false;
            last_level=r32(G_LEVEL);
            magic_ready=0;turbo_ready=0;support={};trails={};items.clear();nav_fail.clear();visited.clear();
            blocked_cells.clear();blocked_edges.clear();strikes.clear();items_visited.clear();
            generator_frames.clear();generator_avoid.clear();
            for(auto& p:pl){
                p.motion={};p.focus=0;p.pickup=-1;p.anchor=-1;
                p.magic_after=0;p.evade_steps=p.volley_until=p.dodge_ready=p.dodge_until=p.dodging=0;
                p.boss_focus=p.boss_until=p.transport_attempt=p.retry_focus=p.shot_zone=0;
                p.turbo_until=p.dir=-1;p.edge_frames=p.edge_total=p.replan_in=0;
                p.lane_since=p.lane_retry=p.regroup_since=p.deck=p.waiting_for=p.blocked_focus=0;
                p.deferrals=p.shut_at=p.stuck_since=p.wedged=0;
                p.deferred=p.unreachable=p.returning=false;
                p.disengage_until=0;p.target=-2;p.avoid.clear();p.path.clear();
                p.volleys.clear();p.guide.clear();
            }
            for(auto& rt:rescue_track)rt.reset(false);
            landing_retry.fill(0);recall_arrived.fill(false);rescue_was_active.fill(false);
            rescue_last_any=0;rescue_any_prior=false;rescue_requests.clear();
            forget_level();
        }
        ++state_frames;
        while(dump_next<dump_at.size()&&seconds()>=dump_at[dump_next]) {
            std::ostringstream n;n<<"t_"<<dump_at[dump_next]<<".bin";dump(n.str());++dump_next;
        }
        if(state==GS_PLAY&&(samples%15==0||items.empty()))read_items();
        // Levels can reuse the same collision buffer and triangle count.
        // Learned floors, platform nodes and blocked steps belong to one visit.
        if(state==GS_PLAY&&use_nav&&(entering||r32(0x8022BFF0u+4)!=nav.base||r32(0x8022BFF0u+0x60)!=nav.count||(!nav.ready&&++nav.retry%300==0)))build_nav();
        else if(state==GS_PLAY&&nav.ready&&samples%(companion_mask?3:30)==0)refresh_movers();
        if(state==GS_PLAY) {
            enemies.clear();boss_zones.clear();boss_aim.clear();
            for(uint32_t i=0;i<ENEMY_COUNT;++i) {
                const uint32_t e=G_ENEMIES+ENEMY_STRIDE*i;
                const auto type=r32(e),action=r32(e+0x9C);
                // CreatureInCone only accepts active states 1 and 8. Forget
                // old volleys before a new creature reuses this pool slot.
                // The state tells a free slot, not the kind: 0 is the scorpion.
                if(companion_mask&&((action!=1&&action!=8)||type==0x1C||rf(e+0x1E4)<=0)){
                    for(auto& p:pl)if(!p.volleys.empty())p.volleys.erase(e);
                    // Dead or gone, not merely stunned: what comes next in this slot starts with a clean record.
                    if(!action||rf(e+0x1E4)<=0)forget_foe(e);
                    continue;
                }
                if((type||action)&&r16(e+0x2BA)!=0) {
                    const float r=rf(e+0x21C);   // EN_CR_RADIUS
                    enemies.push_back({rf(e+0x2C),rf(e+0x30),rf(e+0x34),-1,(r>0.05f&&r<20.0f)?r:0.5f,e,r16(e+0x250),false,type,r32(e+0xB4),(r32(e+0x2EC)&0xffffu)==0x12u});
                    if(companion_mask)tracks.see(i,r32(e+4),rf(e+0x2C),rf(e+0x34),game_time());
                }
            }
            if(companion_mask) {
                // G_CRITTERS (src/game/critter.h). The scripted leader uses main
                // records. Companions also track the targetable child parts.
                const int on=int(r32(0x8021D15Cu));
                for(int i=0;i<std::min(on,64);++i) {
                    const uint32_t c=0x80236990u+0x288u*uint32_t(i),type=r32(c);
                    if(!ptr(type)||r32(c+4)<=1||!(rf(c+0x23C)>0))continue;
                    const bool part=r32(c+0x228)!=0,segmented=(r32(type+0x88)&2u)!=0;
                    const uint32_t zones=r32(c+0x270);
                    const size_t before=boss_zones.size();
                    if(ptr(zones))for(int j=0;j<std::min(32,int(r16(type+0xF4)));++j){
                        const auto z=zones+0x4Cu*j,def=r32(z);
                        if(!ptr(def)||!ptr(r32(z+4))||rf(z+0x44)<=rf(z+0x48))continue;
                        const Enemy point{rf(z+0x30),rf(z+0x34),rf(z+0x38),-1,std::clamp(rf(def+0x20),0.1f,12.f),c};
                        if(!part)boss_zones.push_back(point);
                        const float weight=rf(def+0x28);
                        if(segmented&&weight>0.f)boss_aim.push_back({point,z,rf(def+0x24),weight});
                    }
                    if(!segmented){
                        const Enemy centre{rf(c+0x4C),rf(c+0x50),rf(c+0x54),-1,std::clamp(rf(type+0x90),0.1f,12.f),c};
                        boss_aim.push_back({centre,c,0.f,1.f});
                    }
                    if(part)continue;
                    if(verbose&&log&&frames%150==0)log<<"BOSS "<<frames<<' '<<i<<' '<<rf(c+0x23C)<<' '<<boss_zones.size()-before<<' '<<rf(c+0x30)<<' '<<rf(c+0x34)<<' '<<rf(c+0x38)<<'\n';
                    const float r=rf(type+0x90);
                    enemies.push_back({rf(c+0x30),rf(c+0x34),rf(c+0x38),-1,(r>0.05f&&r<40.0f)?r:1.0f,c,-1,true});
                    if(before==boss_zones.size()&&!r16(type+0xF4))boss_zones.push_back(enemies.back());
                }
                // Generators (class 3 items) are fair game for a companion: it only goes for those next to its humans.
                for(size_t slot:generator_slots){
                    const auto& it=items[slot];
                    if(!hittable_item(it))continue;
                    enemies.push_back({it.x,it.y,it.z,it.index,1.0f,1u+unsigned(it.index)});
                }
            }
            // Class 3 items (generators / spawn points) are not attacked on purpose: most are
            // out of sight or out of reach, and standing to shoot at them stalls the run.
            if(frames/60!=(frames-elapsed)/60) {      // `frames` can jump by two, past the multiple
                for(auto it=blocked_edges.begin();it!=blocked_edges.end();)it=frames>it->second?blocked_edges.erase(it):std::next(it);
                for(auto it=blocked_cells.begin();it!=blocked_cells.end();)it=frames>it->second?blocked_cells.erase(it):std::next(it);
                // Doors open and bridges appear: start the map again every five minutes.
            }
            if(state_frames%9000==8999){blocked_edges.clear();blocked_cells.clear();}
        }
        if(rally_interval&&state==GS_PLAY&&drive[0]&&!is_comp(0)&&state_frames%rally_interval==0){
            gdl::CompanionOrders orders;orders.by_seat[0]=gdl::CompanionOrders::regroup;
            issue_orders(orders);
        }
        if(rally.left&&(state!=GS_PLAY||!is_human(rally.caller)||player_state(rally.caller)!=PS_PLAY))end_rally();
        if(companion_mask&&state==GS_PLAY){
            remember_routes();read_support();read_shots();
            if(rally.directed)resolve_order();
            if(brain_on)light_foes();
            if(brain_on&&use_nav&&nav.ready)survey();
            search_end=wall_tests+search_share;slice_spent=0;
            if(brain_on&&use_nav&&nav.ready){
                unsigned seats=0;
                for(unsigned i=0;i<4;++i)if(is_comp(i)&&player_state(i)==PS_PLAY&&pl[i].anchor>=0&&pl[i].anchor<4)seats|=1u<<pl[i].anchor;
                // Only while monsters are about: the floor answers whether they can be fought.
                for(unsigned i=0;i<4;++i)if(seats>>i&1u&&is_human(i)&&player_state(i)==PS_PLAY&&foes_near(i))grow_reach(i);
            }
        }
        if(assist)assist_frame(state);
        if(party_trace&&log&&state==GS_PLAY&&frames%6==0){
            // Snapshot before deciding: the pad and goal explain the move
            // that produced this position, including a failed step.
            log<<"SAMPLE "<<frames<<' '<<seconds()<<' '<<int(r32(G_EXIT_MODE));
            for(unsigned i=0;i<4;++i){
                const auto a=G_PLAYERS+i*PLAYER_STRIDE;
                const auto& p=pl[i];
                log<<' '<<player_state(i)<<' '<<rf(a+P_POS)<<' '<<rf(a+P_POS+4)<<' '<<rf(a+P_POS+8)
                   <<' '<<p.held<<' '<<p.target<<' '<<p.tx<<' '<<p.tz<<' '<<rf(a+P_HEALTH)
                   <<' '<<int(r32(a+P_VIEW_LIMIT))<<' '<<p.recoveries<<' '<<p.path.size();
            }
            log<<' '<<visited.size()<<' '<<boss_zones.size()<<' '<<boss_aim.size()
               <<' '<<hp_writes<<' '<<teleports<<'\n';
            // The game's own tallies (P_KILLS, P_GENERATORS): who really struck what down.
            if(frames%30==0){
                log<<"TALLY "<<frames;
                for(unsigned i=0;i<4;++i)log<<' '<<r32(G_PLAYERS+i*PLAYER_STRIDE+0x1CC)<<' '<<r32(G_PLAYERS+i*PLAYER_STRIDE+0x1D0);
                log<<'\n';
            }
        }
        if(world_trace&&log&&state==GS_PLAY)trace_fight();
        if(world_trace&&log&&state==GS_PLAY&&frames%6==0){
            const uint32_t cam=G_CAMERAS+CAMERA_STRIDE*(r32(G_CUR_CAMERA)%6);
            log<<"VIEW "<<frames<<' '<<rf(cam+0x80)<<' '<<rf(cam+0x28)<<' '<<rf(cam+0x2C)<<' '<<rf(cam+0x30)
               <<' '<<rf(cam+0xF8)<<' '<<rf(cam+0xFC)<<' '<<rf(cam+0x100)<<'\n';
            for(uint32_t i=0;i<ENEMY_COUNT;++i){
                const uint32_t e=G_ENEMIES+ENEMY_STRIDE*i;
                if(!r32(e+0x9C))continue;
                // slot kind state action ai x y z life target distance near far age sight victim-contact
                log<<"FOE "<<frames<<' '<<i<<' '<<r32(e)<<' '<<r32(e+0x9C)<<' '<<r32(e+0xB4)<<' '<<r16(e+0x2EC)
                   <<' '<<rf(e+0x2C)<<' '<<rf(e+0x30)<<' '<<rf(e+0x34)<<' '<<rf(e+0x1E4)<<' '<<r16(e+0x250)
                   <<' '<<rf(e+0x258)<<' '<<r16(e+0x2B6)<<' '<<r16(e+0x2B8)<<' '<<r32(e+0x26C)<<' '<<rf(e+0x2DC)
                   <<' '<<r16(e+0x2B4)<<' '<<rf(e+0x21C)<<'\n';
            }
            const uint32_t base=r32(G_ITEMS);
            if(ptr(base))for(int i=0,n=int(std::min(r32(G_ITEM_COUNT),4096u));i<n;++i){
                const uint32_t it=base+ITEM_STRIDE*uint32_t(i),def=r32(it);
                if(r16(it+0xAC)==-1||!ptr(def))continue;
                const uint32_t cls=r32(def);
                if(cls==3)log<<"GEN "<<frames<<' '<<i<<' '<<rf(it+0x2C)<<' '<<rf(it+0x30)<<' '<<rf(it+0x34)
                   <<' '<<(uint16_t(r16(it+0xAC))&0xFFFF)<<' '<<r16(it+0xB8)<<' '<<int(int8_t(r16(it+0xC6)&0xFF))
                   <<' '<<int(int8_t(r16(it+0xCA)&0xFF))<<' '<<int(int8_t(uint16_t(r16(it+0xCA))>>8))<<' '<<r16(it+0xCC)<<'\n';
                else if(cls==4&&frames%30==0)log<<"PLACED "<<frames<<' '<<i<<' '<<rf(it+0x2C)<<' '<<rf(it+0x30)<<' '<<rf(it+0x34)
                   <<' '<<(uint16_t(r16(it+0xAC))&0xFFFF)<<' '<<r16(it+0xC4)<<'\n';
                else if(cls!=3&&frames%30==0)log<<"ITEM "<<frames<<' '<<i<<' '<<cls<<' '<<rf(it+0x2C)<<' '<<rf(it+0x30)<<' '<<rf(it+0x34)
                   <<' '<<(uint16_t(r16(it+0xAC))&0xFFFF)<<'\n';
            }
        }
        if(tassist)test_assist(state);
        for(unsigned i=0;i<4;++i)if(drive[i]) {
            Player &p=pl[i];
            steer_player=int(i);
            p.stick_x=p.stick_y=0;
            p.motion.has_want=false;
            const auto previous=p.held;
            const bool tp_now=is_comp(i)&&state==GS_PLAY&&
                (gdl::companion_teleport::slot_active(i)||r32(G_PLAYERS+PLAYER_STRIDE*i+P_TRANSPORT_FADE)!=0u);
            if(tp_now&&!recall_arrived[i]&&gdl::companion_teleport::slot_active(i))
                recall_arrived[i]=gdl::companion_teleport::read_visual().slots[i].stage==gdl::companion_teleport::VisualStage::Arrive;
            if(rescue_was_active[i]&&!tp_now){
                // Teleport just finished: drop stale route/stuck memory so the companion resumes cleanly beside the leader.
                p.path.clear();p.queue.clear();p.motion={};p.dir=-1;
                p.edge_frames=p.edge_total=p.replan_in=p.stuck_since=p.regroup_since=0;
                p.lane_since=p.lane_retry=p.waiting_for=p.deck=0;
                p.returning=false;p.stuck_since=p.shut_at=p.deferrals=0;
                p.focus=p.blocked_focus=0;p.pickup=-1;p.target=-2;p.kept_policy=-1;
                p.kept_columns.clear();resumes[i].live=false;
                auto& m=minds[i];m.lost.clear();m.places.clear();m.intent={};m.brain.reset();
                m.next=m.walk_at=0;m.walk=0;m.homing=p.roving=false;
                // On a rescue, guard the landing for a moment instead of
                // immediately running back to the abandoned hunt. If the recall was cancelled
                // before arriving, release the 30s cooldown so the hero is not stranded.
                if(recall_arrived[i])m.home_until=std::max(m.home_until,frames+60);
                else { rescue_track[i].cooldown_until=0; landing_retry[i]=std::max(landing_retry[i],frames+30); }
                recall_arrived[i]=false;
            }
            rescue_was_active[i]=tp_now;
            if(brain_on&&is_comp(i)&&state==GS_PLAY&&p.state==PS_PLAY&&!tp_now)unstick(p,i);
            p.held=decide(p,i,state);
            if(is_comp(i)&&state==GS_PLAY&&p.state==PS_PLAY){
                const bool on_exit_hold=!p.held&&held_exit(i)>=0;
                if(!tp_now&&!on_exit_hold&&brain_on&&use_nav&&nav.ready)p.held=keep_off_humans(p,i,p.held);
                if(!tp_now&&!on_exit_hold)p.held=wield(p,i,p.held);
                if(!tp_now&&strikes_barrel(p,p.held))p.held&=~FIGHT;
                if(!tp_now)p.held=commit_step(p,p.held);
                if(tp_now){p.held=0;p.stick_x=p.stick_y=0;p.motion.vel={};}
                if(getting_up(i)){p.held&=~(FIGHT|TURBO|MAGIC);p.stick_x=p.stick_y=0;p.motion.vel={};}
                if((p.held&TURBO)&&(p.held&FIGHT)&&(previous&(FIGHT|TURBO))!=(FIGHT|TURBO))turbo_ready=frames+8;
                if((p.held&FIGHT)&&p.focus&&!p.motion.on_the_run)record_attack(p,i);
                if(!(p.held&FIGHT))p.turbo_until=-1;
                update_failsafe_teleport(p,i);
            }else if(is_comp(i)){
                p.motion.vel={};
                rescue_track[i].reset(true);
            }
        }
        if(victory_cue)celebrated=true;
        if(rally.left){
            rally.pending=false;
            if(elapsed>=rally.left)end_rally();
            else rally.left-=elapsed;
        }
        // A queued spell skips a decision or two. Longer than that, a lift,
        // an exit or a screen has taken over.
        if(brain_on)for(unsigned i=0;i<4;++i)if(is_comp(i)&&(state!=GS_PLAY||pl[i].state!=PS_PLAY||samples-minds[i].seen>10))
            rest_mind(i,0.f,"interrupted");
        if(companion_mask&&state==GS_PLAY)companion_stats();
        // Matched to SAMPLE by frame. Decisions here explain the *next* move.
        // Include the pilot so a stalled route can be distinguished from a lost escort.
        if(party_trace&&log&&state==GS_PLAY&&frames%6==0){
            for(unsigned i=0;i<4;++i)if(drive[i]){
                const auto &p=pl[i];
                log<<"DECISION "<<frames<<' '<<i+1<<' '<<p.held<<' '<<p.anchor<<' '<<p.returning
                   <<' '<<p.focus<<' '<<p.edge_frames<<' '<<p.edge_total<<' '<<p.motion.tight
                   <<' '<<p.deck<<' '<<p.waiting_for<<' '<<p.guide_at<<' '<<p.guide.size()
                   <<' '<<p.goal_y<<' '<<p.potions<<' '<<p.rage<<' '<<p.path_at<<' '<<p.hp<<'\n';
            }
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
    struct CompanionTag {};
    Bot(CompanionTag,const uint8_t *guest_ram,size_t bytes) {
        ram=guest_ram;ram_bytes=bytes;coin_health=0;live_companions=true;
        if(const char *p=std::getenv("GDL_COMPANION_LOG");p&&*p){
            log.open(p);
            party_trace=log.is_open();
        }
    }
    // Companion driver access (runtime/companions.h).
    std::array<uint32_t,4> human_stick{};    // live humans' stick directions (pads the bot does not drive)
    std::array<unsigned,4> human_fire{};     // their Attack counts as held until this frame: hold to attack taps it
    void human_input(unsigned slot,uint32_t buttons){
        human_stick[slot]=buttons&(UP|DOWN|LEFT|RIGHT);
        if(buttons&FIGHT)human_fire[slot]=frames+15;
    }
    bool firing(unsigned slot) const {return drive[slot]?(pl[slot].held&FIGHT)!=0:frames<human_fire[slot];}
    void set_driven(unsigned slot,bool on,int cls) {
        // No frames are observed while the whole squad is disabled. The
        // next recruitment may be on a different visit to the same level.
        if(on&&!companion_mask){last_state=~0u;last_frame=~0u;}
        if(on!=drive[slot]){trails[slot]={};resumes[slot]=RouteResume{};}
        if(on&&!drive[slot]){pl[slot]=Player{};cstats[slot]=CStats{};minds[slot]=Mind{};rescue_track[slot].reset(false);rescue_was_active[slot]=recall_arrived[slot]=false;landing_retry[slot]=0;}
        if(!on){pl[slot].held=0;join_wanted&=~(1u<<slot);rescue_track[slot].reset(false);rescue_was_active[slot]=false;}
        if(want_class[slot]!=cls){
            pl[slot].pick=-1;
            if(pl[slot].state==PS_CHOOSING){pl[slot].queue.clear();pl[slot].held=0;}
        }
        drive[slot]=on;want_class[slot]=cls;
        companion_mask=uint8_t(on?(companion_mask|(1u<<slot)):(companion_mask&~(1u<<slot)));
    }
    unsigned issue_orders(const gdl::CompanionOrders& orders,unsigned leaving=0){
        using Orders=gdl::CompanionOrders;
        departing=leaving;
        if(rally.left&&(!companion_mask||!is_human(rally.caller)))end_rally();
        const unsigned team=companion_mask;
        if(!team)return 0;
        // Latest tap wins. For simultaneous taps prefer a request for help,
        // then game seat order, independent of controller and host ownership.
        int caller=-1;
        for(unsigned i=0;i<4;++i){
            const auto code=orders.by_seat[i];
            if(!code||code>=Orders::aim+Orders::sectors||!is_human(i)||player_state(i)!=PS_PLAY)continue;
            if(caller<0)caller=int(i);
            if(code==Orders::regroup){caller=int(i);break;}
        }
        if(caller<0||r32(G_STATE)!=GS_PLAY||r32(G_PAUSED))return 0;
        unsigned responders=0;
        for(unsigned i=0;i<4;++i)if((team&(1u<<i))&&player_state(i)==PS_PLAY)responders|=1u<<i;
        if(!responders)return 0;
        end_rally();
        const auto code=orders.by_seat[caller];
        rally.caller=caller;rally.directed=code!=Orders::regroup;
        rally.left=rally.directed?135:90;
        rally.pending=true;rally.level=r32(G_LEVEL);
        rally.responders=responders;
        if(rally.directed){
            const auto aim=gdl::companion_aim(ram,ram_bytes,caller,code);
            rally.x=aim.x;rally.y=aim.y;rally.z=aim.z;
            rally.ux=aim.ux;rally.uz=aim.uz;
        }
        for(unsigned i=0;i<4;++i)if(is_comp(i)&&(responders&(1u<<i))){
            auto& p=pl[i];p.queue.clear();p.path.clear();p.motion={};p.turbo_until=-1;p.disengage_until=0;
            p.held=p.lane_since=p.lane_retry=0;p.replan_in=0;
            // Come home and stay a moment, however far away the order ends.
            minds[i].recalled=!rally.directed;minds[i].home_until=0;
        }
        if(log&&verbose)log<<(rally.directed?"DIRECT ":"RALLY ")<<frames<<' '<<caller+1<<'\n';
        return responders;
    }
    bool directed()const{return rally.directed;}
    uint8_t take_victory(){const auto v=victory_cue;victory_cue=0;return v;}
    std::vector<gdl::companion_teleport::Request> take_teleports(){auto r=std::move(rescue_requests);rescue_requests.clear();return r;}
    void step(uint64_t now) {
        cycle=now;
        const uint32_t f=r32(G_FRAME);
        if(f==last_frame)return;
        last_frame=f;
        frame();
    }
    int auto_pick(unsigned slot) const {return pl[slot].state==PS_CHOOSING?pl[slot].pick:-1;}
    uint32_t held(unsigned slot) const {return pl[slot].held;}
    int16_t stick_x(unsigned slot) const {return pl[slot].stick_x;}
    int16_t stick_y(unsigned slot) const {return pl[slot].stick_y;}
    // tools/companion/nav_probe.cpp: build the collision map from a RAM image and plan one route, without the game.
    // Returns the number of cells on the route, -1 when there is none, -2 when the map could not be built.
    int probe_route(float x,float y,float z,float tx,float ty,float tz,std::string *info=nullptr) {
        build_nav();
        if(!nav.ready)return -2;
        Player &p=pl[0];p=Player{};p.x=x;p.y=y;p.z=z;
        if(std::isnan(tx)) {   // NaN target: the nearest level exit
            read_items();float best=1e30f;
            for(const auto &i:items)if(is_exit(i)){const float d=std::hypot(i.x-x,i.z-z);if(d<best){best=d;tx=i.x;ty=i.y;tz=i.z;}}
            if(std::isnan(tx))return -3;
            if(info)*info="exit at "+std::to_string(tx)+' '+std::to_string(ty)+' '+std::to_string(tz)+"; ";
        }
        const int r=plan_nav(p,cell_of(tx,tz,ty))?int(p.path.size()):-1;
        if(info) {
            size_t cols=0;for(const auto &f:nav.floors)if(!f.empty())++cols;
            std::ostringstream o;o<<*info<<nav.count<<" triangles, "<<nav.w<<'x'<<nav.h<<" columns ("<<cols<<" with floor), "<<nav.walls.size()<<" walls";
            for(const Cell c:p.path)o<<"\n  "<<cell_x(c)<<' '<<cell_z(c)<<" y "<<height_of(cell_l(c));
            if(r<0) {   // what is reachable, and the reachable cell nearest the target
                std::deque<Cell> q{cell_of(x,z,y)};std::unordered_set<Cell> seen{q.front()};Cell best=q.front();float bd=1e30f;
                while(!q.empty()&&seen.size()<500000){const Cell c=q.front();q.pop_front();
                    const float d=std::hypot((float(cell_x(c))+0.5f)*cell-tx,(float(cell_z(c))+0.5f)*cell-tz);if(d<bd){bd=d;best=c;}
                    for(int k=0;k<4;++k){const int cx=cell_x(c)+DIR_DX[k*2],cz=cell_z(c)+DIR_DZ[k*2];const float yy=nav_step(c,cx,cz);
                        if(std::isnan(yy))continue;const Cell n=cell_key(cx,cz,layer_of(yy));if(seen.insert(n).second)q.push_back(n);}}
                if(const char *img=std::getenv("GDL_NAV_PPM")) {   // map picture: grey floors by height, red walls, green reachable, blue target
                    const int S=3;std::vector<uint8_t> px(size_t(nav.w*S)*size_t(nav.h*S)*3,0);
                    auto put=[&](int cx,int cz,uint8_t r,uint8_t g,uint8_t b){const int x=cx-nav.x0,zz=cz-nav.z0;if(x<0||zz<0||x>=nav.w||zz>=nav.h)return;for(int i=0;i<S;++i)for(int j=0;j<S;++j){uint8_t *q=&px[(size_t(zz*S+i)*size_t(nav.w*S)+size_t(x*S+j))*3];q[0]=r;q[1]=g;q[2]=b;}};
                    for(int zz=0;zz<nav.h;++zz)for(int x=0;x<nav.w;++x){const auto &f=nav.floors[size_t(zz*nav.w+x)];if(!f.empty()){const uint8_t v=uint8_t(std::clamp(60.0f+(f.back()+20.0f)*3.0f,40.0f,250.0f));put(x+nav.x0,zz+nav.z0,v,v,v);}}
                    for(const auto &w:nav.walls)for(float a=0;a<=1.0f;a+=0.1f)for(float b=0;a+b<=1.0f;b+=0.1f)put(int(std::floor((w.o[0]+a*w.e1[0]+b*w.e2[0])/cell)),int(std::floor((w.o[2]+a*w.e1[2]+b*w.e2[2])/cell)),200,30,30);
                    for(const Cell c:seen)put(cell_x(c),cell_z(c),40,200,40);
                    put(int(std::floor(tx/cell)),int(std::floor(tz/cell)),40,80,255);
                    std::ofstream f(img,std::ios::binary);f<<"P6 "<<nav.w*S<<' '<<nav.h*S<<" 255\n";f.write(reinterpret_cast<const char*>(px.data()),std::streamsize(px.size()));
                }
                o<<"\n  reachable cells "<<seen.size()<<", nearest to the target "<<cell_x(best)<<' '<<cell_z(best)<<" y "<<height_of(cell_l(best))<<" at "<<bd;
            }
            *info=o.str();
        }
        return r;
    }
    uint32_t take_joins(){const uint32_t j=join_wanted;join_wanted=0;return j;}
    void set_tactic(const std::string &k,double v){tactics.set(k,v);}
    // PlayerLeave temporarily writes state zero while unloading the model,
    // then sets state 11. Only PlayerGameOver actually releases the slot.
    bool out_of_game(unsigned s) const {return !((r32(G_JOINED)>>s)&1u);}
    bool in_play(unsigned s) const {return r32(G_STATE)==GS_PLAY&&player_state(s)==PS_PLAY;}
    bool in_attract() const {const uint32_t gs=r32(G_STATE);return (gs&0x8000u)!=0;}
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
        party_trace=num("party_trace",0)!=0;
        players=unsigned(std::clamp(num("players",1),0.0,4.0));hold=unsigned(num("hold",0));pause_every=unsigned(30*std::max(0.,num("pause_every",0)));
        stop_at=unsigned(30*std::max(0.,num("stop_at",0)));
        pause_for=unsigned(30*std::max(0.,num("pause_for",0)));world_trace=num("world_trace",0)!=0;analog=num("analog",0)!=0;
        form_tactics=num("form_tactics",1)!=0;
        realm=int(num("realm",-1));char_steps=int(num("char_steps",0));char_down=int(num("char_down",0));
        coin_health=float(num("coin_health",400));continues=long(num("continues",1000000));join_after=num("join_after",0);
        cell=float(std::clamp(num("cell",1.0),0.25,8.0));use_nav=num("nav",1)!=0;rng=uint32_t(int64_t(std::clamp(num("seed",1),-4e9,4e9)));
        rally_interval=unsigned(std::clamp(num("rally_interval",0),0.,1000000.));
#ifdef GDL_COMPANION_CAMERA
        gdl::splitscreen::set_ai_players(unsigned(num("companion_camera",0))&0xFu);
#endif
        companion_mask=uint8_t(unsigned(num("companions",0))&0xFu);   // tuning runs: these slots play as companions
        if(script.count("classes")){   // "-1/5/6/7": the class each companion slot picks (-1 any free one)
            std::stringstream list(script["classes"]);std::string t;
            for(unsigned s=0;s<4&&std::getline(list,t,'/');++s)want_class[s]=int(std::clamp(std::strtol(t.c_str(),nullptr,10),-1l,7l));
        }
        if(script.count("forms")){   // "off/TRO3/IMPB/SKEA": the Bestiary body a companion slot wears (tools/companion/form_lab.py)
            std::stringstream list(script["forms"]);std::string t;
            for(unsigned s=0;s<4&&std::getline(list,t,'/');++s)if((companion_mask>>s)&1u){
                const int id=gdl::bestiary::lookup(t);
                if(const auto* form=gdl::bestiary::form(id))want_class[s]=form->turbo_hero();
                gdl::bestiary::scripted.wear(s,id);
            }
        }
        for(unsigned p=0;p<4;++p)drive[p]=p<players||((companion_mask>>p)&1u);
        for(auto &[key,value]:script)if(key.rfind("t_",0)==0)tactics.set(key.substr(2),std::strtod(value.c_str(),nullptr));
        if(companion_mask){coin_health=0;self_join=true;}   // no host to press the join in: the companion presses its own coin/START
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
            hp_floor=float(num("hp_floor",600));hp_top=float(num("hp_top",900));xp_step=uint32_t(num("xp",0));die_at=float(num("die_at",0));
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
        if(analog&&gdl::set_analog_movement){
            // What the live game does with an AI seat's stick (LiveInput::shape_inputs in main.cpp).
            std::array<gdl::AnalogMovement,4> sticks{};
            for(unsigned p=0;p<4;++p)if(is_comp(p)){
                PadState pad;pad.connected=true;pad.x=pl[p].stick_x;pad.y=pl[p].stick_y;
                pad.buttons=pad.digital_buttons=pl[p].held;
                if(pad.x||pad.y)pad.digital_buttons&=~uint32_t(UP|DOWN|LEFT|RIGHT);
                sticks[p]=gdl::analog_movement(pad,true,0);
            }
            gdl::set_analog_movement(sticks);
        }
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

class CompanionDriver final : public gdl::Companions {
    Bot bot;
    std::array<std::string,4> last_setting;
    std::array<bool,4> taken{};       // a human took this pad's hero over; until the setting changes
    std::array<bool,4> played{};      // this slot's AI hero joined or was told to
    std::array<bool,4> claiming{};    // the START that took the hero over is still down
    uint8_t leaving_=0;
public:
    CompanionDriver(const uint8_t *ram,size_t bytes):bot(Bot::CompanionTag{},ram,bytes) {
        if(const char *t=std::getenv("GDL_COMPANION_TACTICS");t&&*t) {   // "leash=5,guard=8": tuning results to try
            std::stringstream list(t);std::string one;
            while(std::getline(list,one,',')){const size_t eq=one.find('=');if(eq!=std::string::npos)bot.set_tactic(one.substr(0,eq),std::strtod(one.c_str()+eq+1,nullptr));}
        }
    }
    // Offline play only (single player, couch co-op, split screen): slot c is game seat c and pad c.
    void update(uint64_t cycle,const std::array<std::string,4> &slots,std::array<PadState,4> &pads,gdl::CompanionActions &act,
                unsigned reserved,const gdl::CompanionOrders &received={}) override {
        // Returning to attract / title resets per-game human takeovers so companions join cleanly next game.
        if(bot.in_attract()){taken.fill(false);played.fill(false);leaving_=0;}
        std::array<int,4> choice_of_seat{-2,-2,-2,-2};
        std::array<bool,4> driven{};
        for(unsigned c=0;c<4;++c) {
            // The game buys health with START. It must not see any of the
            // press that took a hero over: the pad is read many times during it.
            if(claiming[c]&&((pads[c].buttons|pads[c].digital_buttons)&START)){
                pads[c].buttons&=~START;pads[c].digital_buttons&=~START;
            }else claiming[c]=false;
            const auto* form=gdl::bestiary::form(gdl::bestiary::lookup(slots[c]));
            const int cls=form?form->turbo_hero():gdl::companion_choice(slots[c]);
            // A couch start or named hero owns this seat even before the guest sees START.
            if(reserved&(1u<<c)){
                taken[c]=true;
                played[c]=false;
                last_setting[c]=slots[c];
                leaving_&=uint8_t(~(1u<<c));
                continue;
            }
            if(slots[c]!=last_setting[c]) {
                // Switched off while its hero is in the game: the hero leaves.
                if(cls<-1&&played[c]&&!taken[c])leaving_|=uint8_t(1u<<c);
                last_setting[c]=slots[c];taken[c]=false;
            }
            const auto &pad=pads[c];
            // Stick directions are mixed into buttons after digital_buttons
            // is sampled. Even a stuck stick must not claim a companion.
            const bool human=((pad.buttons|pad.digital_buttons)&(START|FIGHT|MAGIC|TURBO))||
                             (pad.digital_buttons&(UP|DOWN|LEFT|RIGHT));
            if(cls>=-1&&human&&!taken[c]){
                taken[c]=true;
                leaving_&=uint8_t(~(1u<<c));
                // A Start-only takeover on an active hero claims the seat without buying health.
                if((pads[c].buttons&~(UP|DOWN|LEFT|RIGHT))==START&&bot.in_play(c)){
                    claiming[c]=true;
                    pads[c].buttons&=~START;pads[c].digital_buttons&=~START;
                }
            }
            // Enabling a preset mid-game must never commandeer an occupied human slot.
            if(cls>=-1&&!played[c]&&!(leaving_&(1u<<c))&&!bot.out_of_game(c))taken[c]=true;
            if(cls<-1||taken[c]){played[c]=false;continue;}
            driven[c]=played[c]=true;choice_of_seat[c]=cls;
            leaving_&=uint8_t(~(1u<<c));   // back on before it was out: it stays
        }
        uint8_t seats=0;
        for(unsigned s=0;s<4;++s) {
            const int choice=choice_of_seat[s];
            bot.human_input(s,driven[s]?0u:pads[s].buttons);
            bot.set_driven(s,driven[s],choice<0?choice:gdl::character_choices[choice].character);
            if(driven[s])seats|=uint8_t(1u<<s);
            if((leaving_>>s&1u)&&bot.out_of_game(s))leaving_&=uint8_t(~(1u<<s));
        }
        act.seats=seats;act.leaving=leaving_;
        auto orders=received;
        for(unsigned c=0;c<4;++c){
            if(!orders.by_seat[c])orders.by_seat[c]=gdl::CompanionOrders::sample(pads[c]);
            pads[c].call_companions=pads[c].direct_companions=false;
        }
        act.rally=uint8_t(bot.issue_orders(orders,leaving_));
        act.directed=act.rally&&bot.directed();
        act.victory=0;
        if(!seats)return;
        bot.step(cycle);
        act.victory=bot.take_victory();
        act.teleports=bot.take_teleports();
        for(unsigned s=0;s<4;++s)if(driven[s]) {
            const uint32_t b=bot.held(s);
            auto &pad=pads[s];
            const int pick=choice_of_seat[s]<0?bot.auto_pick(s):choice_of_seat[s];
            pad.flags=uint8_t((pick+1)<<gdl::kCompanionShift);
            pad.buttons=b;pad.digital_buttons=b;pad.x=bot.stick_x(s);pad.y=bot.stick_y(s);pad.connected=true;
        }
        const uint32_t j=bot.take_joins();
        for(unsigned s=0;s<4;++s)if((j&seats)>>s&1u)act.join.push_back(int(s));
    }
};
}

namespace gdl {
CompanionOrders::Aim companion_aim(const uint8_t* ram,size_t bytes,unsigned seat,uint8_t code) {
    if(!ram||seat>=4)return {};
    const GuestView view{ram,bytes};
    const auto a=G_PLAYERS+PLAYER_STRIDE*seat;
    // Explicit stick / D-pad aim takes precedence over the game's last
    // attack angle. With a neutral stick use native auto-aim (or first-person look yaw).
    const bool fp_on=(((gdl::fp::active.load(std::memory_order_acquire)&
                        gdl::fp::requested.load(std::memory_order_relaxed))>>seat)&1u)!=0u;
    const float base_yaw=fp_on?gdl::fp::views[seat].yaw.load(std::memory_order_relaxed):view.yaw(int(seat));
    const float angle=code<CompanionOrders::aim?
        (fp_on?base_yaw+3.14159265f:std::atan2(view.rf(a+0x28),view.rf(a+0x30))+view.rf(a+0x890)):
        base_yaw+(code-CompanionOrders::aim)*CompanionOrders::step;
    return {view.rf(a+P_POS),view.rf(a+P_POS+4),view.rf(a+P_POS+8),
            std::sin(angle),std::cos(angle),view.r32(G_LEVEL),true};
}
std::unique_ptr<Companions> make_companions(const uint8_t *ram,size_t bytes) {
    if(!ram||!bytes)return nullptr;
    return std::make_unique<CompanionDriver>(ram,bytes);
}
}
