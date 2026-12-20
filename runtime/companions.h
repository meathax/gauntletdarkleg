#pragma once
// AI team-mates (settings companion_p1..companion_p4, "Play style" page): an AI hero fills an empty player slot,
// joins a running game beside the human players, picks a class, follows the nearest human and fights with the
// shared balanced tactics (runtime/autoplay.cpp, Bot::companion_decide). Its character choice travels with that slot's buttons.
//
// Offline play only: single player, couch co-op and split screen. Setting n is game slot n. The AI joins through the
// couch-join coin/START path (LiveInput::queue_start). Setting a slot back to Off makes its hero leave: it falls the
// way an online drop-out does (health to 1, the game's own drain, the continue count-down expired;
// retire_unseated_heroes in main.cpp), on the simulation thread.
// Online and LAN parties have no AI companions. Nothing here runs in a party; the host's companions leave its game
// before the party's first checkpoint (companion_exit.h) and come back when it plays offline again.
// All human seats share orders.
// Press an action or a digital direction to take over. Stick movement alone never claims the seat.
// Gameplay cameras ignore AI heroes. Humans share the usual screen limits with one another,
// or have independent views in split screen. Bots can walk off screen in either mode.
#include "companion_orders.h"
#include "companion_teleport.h"
#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace gdl {
CompanionOrders::Aim companion_aim(const std::uint8_t* ram,std::size_t bytes,unsigned seat,std::uint8_t code);
struct CompanionActions {
    std::vector<int> join;            // slots whose join sequence the host should press in
    std::uint8_t leaving=0;           // slots whose hero should leave the game (until it is out)
    std::uint8_t seats=0;             // game slots an AI plays now
    std::uint8_t rally=0,victory=0;   // one-shot acknowledgements, by game slot
    bool directed=false;              // RT sent the squad ahead, LT called them back
    std::vector<companion_teleport::Request> teleports; // rare stuck-companion rescue warps (offline only)
};
class Companions {
public:
    virtual ~Companions()=default;
    // UI thread, after the player's pad shaping and before the couch-join filter.
    //   slots: the four settings values, by game slot (which is also the pad index)
    // reserved: human pads claimed before their player records become active.
    // Replaces the pads the AI plays. Never called in an online or LAN party.
    virtual void update(std::uint64_t guest_cycle,const std::array<std::string,4> &slots,std::array<PadState,4> &pads,
                        CompanionActions &actions,unsigned reserved=0,const CompanionOrders &orders={})=0;
};
// ram: guest RAM (read only). GDL_COMPANION_LOG=FILE logs decisions; GDL_COMPANION_TACTICS="leash=5,guard=8" overrides tactics.
std::unique_ptr<Companions> make_companions(const std::uint8_t *ram,std::size_t bytes);
}
