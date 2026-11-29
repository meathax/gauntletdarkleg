#include "input_replay.h"
#include <filesystem>
#include <fstream>
#include <sstream>
#include <stdexcept>
#include <limits>
namespace gdl {
namespace {
constexpr size_t max_events=100000,max_file_bytes=16*1024*1024,max_line_bytes=512;
uint64_t unsigned_value(const std::string& text) {
    if(text.empty()||text.front()=='-'||text.front()=='+')throw std::runtime_error("expected unsigned number");
    size_t used=0;auto value=std::stoull(text,&used,0);
    if(used!=text.size())throw std::runtime_error("trailing characters in number");
    return value;
}
int16_t axis_value(const std::string& text) {
    size_t used=0;auto value=std::stoll(text,&used,0);
    if(used!=text.size()||value<-32768||value>32767)throw std::runtime_error("axis must be -32768..32767");
    return static_cast<int16_t>(value);
}
}
namespace { ReplayBotFactory &bot_factory(){static ReplayBotFactory factory=nullptr;return factory;} }
void register_replay_bot_factory(ReplayBotFactory factory){bot_factory()=factory;}
InputReplay InputReplay::load(const std::string &path,bool axes) {
    if(std::filesystem::file_size(path)>max_file_bytes)throw std::runtime_error("input replay exceeds 16 MiB");
    std::ifstream in(path);
    if(!in)throw std::runtime_error("cannot open input replay: "+path);
    InputReplay replay=parse(in,axes);
    if(bot_factory())replay.bot_=bot_factory()();
    return replay;
}
InputReplay InputReplay::parse(std::istream &source,bool axes) {
    InputReplay replay(axes);
    std::string line;size_t line_number=0,total_bytes=0;bool header=false;
    uint64_t group_cycle=0;unsigned group_players=0;
    while(std::getline(source,line)) {
        ++line_number;total_bytes+=line.size()+1;
        if(line.size()>max_line_bytes||total_bytes>max_file_bytes)throw std::runtime_error("input replay size limit exceeded");
        if(auto comment=line.find('#');comment!=std::string::npos)line.resize(comment);
        std::istringstream row(line);std::string first;
        if(!(row>>first))continue;
        try {
            if(!header) {
                std::string extra;
                if(first!="GDL_INPUT_REPLAY_V1"||(row>>extra))throw std::runtime_error("missing GDL_INPUT_REPLAY_V1 header");
                header=true;continue;
            }
            std::string player,buttons,x,y,extra;
            if(!(row>>player>>buttons>>x>>y)||(row>>extra))throw std::runtime_error("expected cycle player buttons x y");
            ReplayEvent event;
            event.cycle=unsigned_value(first);
            auto p=unsigned_value(player),b=unsigned_value(buttons);
            if(p<1||p>4||b>511)throw std::runtime_error("player must be 1..4 and button mask 0..511");
            event.player=static_cast<unsigned>(p-1);event.buttons=static_cast<uint32_t>(b);
            event.x=axis_value(x);event.y=axis_value(y);
            if(!replay.events_.empty()&&event.cycle<replay.events_.back().cycle)throw std::runtime_error("cycles must be nondecreasing");
            if(replay.events_.empty()||event.cycle!=group_cycle){group_cycle=event.cycle;group_players=0;}
            if(group_players&(1u<<event.player))throw std::runtime_error("duplicate player at same cycle");
            group_players|=1u<<event.player;
            if(replay.events_.size()==max_events)throw std::runtime_error("input replay exceeds 100000 events");
            replay.events_.push_back(event);
        }catch(const std::exception &e){throw std::runtime_error("input replay line "+std::to_string(line_number)+": "+e.what());}
    }
    if(source.bad())throw std::runtime_error("cannot read input replay");
    if(!header)throw std::runtime_error("missing input replay header");
    replay.applied_.reserve(replay.events_.size());
    return replay;
}
const GauntdlInputs &InputReplay::sample(uint64_t cycle) {
    if(sampled_&&cycle<last_sample_)throw std::runtime_error("input replay clock moved backwards");
    sampled_=true;last_sample_=cycle;bool changed=false;
    while(next_<events_.size()&&events_[next_].cycle<=cycle) {
        const auto &event=events_[next_];auto &pad=pads_[event.player];
        pad.buttons=event.buttons;pad.digital_buttons=event.buttons;pad.x=event.x;pad.y=event.y;pad.connected=true;
        applied_.push_back({next_,cycle});++next_;changed=true;
    }
    if(bot_&&bot_->sample(cycle,pads_))changed=true;
    if(changed)input_=map_pad_inputs(pads_,axes_);
    return input_;
}
}
