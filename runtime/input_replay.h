#pragma once
#include "input_adapter.h"
#include <istream>
#include <memory>
#include <vector>

namespace gdl {
struct ReplayEvent {
    uint64_t cycle=0;
    unsigned player=0;
    uint32_t buttons=0;
    int16_t x=0,y=0;
};
struct ReplayApplied { size_t index=0; uint64_t sampled_cycle=0; };
// Optional game-aware input source (runtime/autoplay.cpp, GDL_AUTOPLAY=script).
// Consulted at every real input read after the timeline rows; it may replace
// the pad state of the players it drives. Returns true when a pad changed.
struct ReplayBot {
    virtual ~ReplayBot()=default;
    virtual bool sample(uint64_t cycle,std::array<PadState,4> &pads)=0;
};
using ReplayBotFactory=std::unique_ptr<ReplayBot>(*)(); // null result: bot not requested
void register_replay_bot_factory(ReplayBotFactory factory);
// Diagnostic input only: each event replaces one player's complete state.
// Cycles are relative to the imported CPU entry state. Events become visible
// at the first actual IOASIC/SIO input read at or after their cycle.
class InputReplay {
public:
    static InputReplay parse(std::istream &source,bool use_49way);
    static InputReplay load(const std::string &path,bool use_49way);
    const GauntdlInputs &sample(uint64_t cycle);
    const std::vector<ReplayEvent> &events() const { return events_; }
    const std::vector<ReplayApplied> &applied() const { return applied_; }
    uint64_t last_sample_cycle() const { return last_sample_; }
    bool sampled() const { return sampled_; }
private:
    explicit InputReplay(bool axes):axes_(axes),input_(map_pad_inputs(pads_,axes)){}
    bool axes_=false,sampled_=false;
    uint64_t last_sample_=0;
    size_t next_=0;
    std::array<PadState,4> pads_{};
    GauntdlInputs input_;
    std::vector<ReplayEvent> events_;
    std::vector<ReplayApplied> applied_;
    std::unique_ptr<ReplayBot> bot_; // only set by load(); absent unless GDL_AUTOPLAY is set
};
}
