#pragma once
// Recorded attract demo runs (docs/pc_front_end.md "Attract demo runs").
//
// A demo is one of our own input timelines (attract_demos/NAME.inputs, GDL_INPUT_REPLAY_V1 from a native boot,
// recorded from the game-aware auto-player) with NAME.demo: the game-time window to show and the state trace the
// window must follow. No game data ships: on a player's machine a background run of this program replays the
// timeline unseen and stores the machine checkpoint at the start of the window in its cache
// (cache/attract_demos/NAME.cache, keyed to this program, the game files and the timeline). Behind the title the
// attract director then alternates random demos with random fly-overs: the attract state is kept, the demo
// checkpoint is loaded and fed the recorded inputs, and the attract state comes back in black afterwards.
// A demo whose trace leaves the recorded one (another build, a setting that changes the game) fades out early,
// and the preparer drops a demo that no longer reproduces at all.
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

namespace gdl {

struct AttractDemoSample {
    int32_t game=0,in_game=0,realm=0;
    int32_t state[4]{},x[4]{},z[4]{};
};

struct AttractDemoSpec {
    std::string name,title;
    std::filesystem::path inputs,file;
    uint64_t show_from=0,show_to=0;
    bool axes=false;
    std::vector<AttractDemoSample> trace;
};

constexpr uint64_t kAttractDemoTraceStep=250000000ull;   // one sample per game second

inline AttractDemoSample attract_demo_sample(const std::function<uint32_t(uint32_t)> &read) {
    AttractDemoSample s;
    s.game=int32_t(read(0x8021CC00u));s.in_game=int32_t(read(0x8021CC44u)&0xFu);s.realm=int32_t(read(0x80191DF8u));
    for(unsigned p=0;p<4;++p) {
        const uint32_t base=0x8021E3F0u+p*0x964u;
        s.state[p]=((s.in_game>>p)&1)?int32_t(read(base+0xC8u)):-1;
        float x,z;const uint32_t bx=read(base+0x34u),bz=read(base+0x3Cu);std::memcpy(&x,&bx,4);std::memcpy(&z,&bz,4);
        s.x[p]=std::isfinite(x)?int32_t(std::lround(x)):0;s.z[p]=std::isfinite(z)?int32_t(std::lround(z)):0;
    }
    return s;
}
// Host polls land a little apart in two runs, so positions get a tolerance; states must agree.
inline bool attract_demo_matches(const AttractDemoSample &a,const AttractDemoSample &b) {
    if(a.game!=b.game||a.in_game!=b.in_game||a.realm!=b.realm)return false;
    for(unsigned p=0;p<4;++p) {
        if(a.state[p]!=b.state[p])return false;
        if(a.state[p]>=0&&(std::abs(a.x[p]-b.x[p])>6||std::abs(a.z[p]-b.z[p])>6))return false;
    }
    return true;
}
inline std::string attract_demo_sample_text(const AttractDemoSample &s) {
    std::ostringstream out;out<<s.game<<' '<<s.in_game<<' '<<s.realm;
    for(unsigned p=0;p<4;++p)out<<' '<<s.state[p]<<' '<<s.x[p]<<' '<<s.z[p];
    return out.str();
}

// NAME.demo: "GDL_ATTRACT_DEMO_V1", then "title TEXT", "show_from CYCLE", "show_to CYCLE", "axes 0|1",
// and one "sample ..." line per game second of the window (attract_demo_sample_text).
inline bool attract_demo_spec_read(const std::filesystem::path &file,AttractDemoSpec &spec) {
    std::ifstream in(file);std::string line;
    if(!std::getline(in,line)||line.rfind("GDL_ATTRACT_DEMO_V1",0)!=0)return false;
    spec=AttractDemoSpec{};spec.file=file;spec.name=file.stem().string();
    spec.inputs=file;spec.inputs.replace_extension(".inputs");
    while(std::getline(in,line)) {
        std::istringstream f(line);std::string key;f>>key;
        if(key=="title"){std::getline(f>>std::ws,spec.title);}
        else if(key=="show_from")f>>spec.show_from;
        else if(key=="show_to")f>>spec.show_to;
        else if(key=="axes"){int a=0;f>>a;spec.axes=a!=0;}
        else if(key=="sample") {
            AttractDemoSample s;f>>s.game>>s.in_game>>s.realm;
            for(unsigned p=0;p<4;++p)f>>s.state[p]>>s.x[p]>>s.z[p];
            if(f)spec.trace.push_back(s);
        }
    }
    std::error_code ec;
    return spec.show_to>spec.show_from&&std::filesystem::is_regular_file(spec.inputs,ec);
}
inline void attract_demo_spec_write(const AttractDemoSpec &spec,const std::filesystem::path &file) {
    std::ofstream out(file,std::ios::binary);
    out<<"GDL_ATTRACT_DEMO_V1\n";
    if(!spec.title.empty())out<<"title "<<spec.title<<"\n";
    out<<"show_from "<<spec.show_from<<"\nshow_to "<<spec.show_to<<"\naxes "<<(spec.axes?1:0)<<"\n";
    for(const auto &s:spec.trace)out<<"sample "<<attract_demo_sample_text(s)<<"\n";
    if(!out)throw std::runtime_error("cannot write attract demo "+file.string());
}
// attract_demos/ next to the program, or the source tree's when running a build from build/<name>/.
inline std::filesystem::path attract_demo_folder(const std::filesystem::path &exe_dir) {
    if(const char *v=std::getenv("GDL_ATTRACT_DEMOS");v&&*v)return std::filesystem::u8path(v);
    std::error_code ec;
    for(const auto &candidate:{exe_dir/"attract_demos",exe_dir/".."/"attract_demos",exe_dir/".."/".."/"attract_demos"})
        if(std::filesystem::is_directory(candidate,ec))return candidate;
    return {};
}
inline std::vector<AttractDemoSpec> attract_demo_specs(const std::filesystem::path &folder) {
    std::vector<AttractDemoSpec> specs;
    std::error_code ec;
    if(folder.empty()||!std::filesystem::is_directory(folder,ec))return specs;
    for(const auto &entry:std::filesystem::directory_iterator(folder,ec)) {
        if(entry.path().extension()!=".demo")continue;
        AttractDemoSpec spec;
        if(attract_demo_spec_read(entry.path(),spec)&&!spec.trace.empty())specs.push_back(std::move(spec));
    }
    std::sort(specs.begin(),specs.end(),[](const auto &a,const auto &b){return a.name<b.name;});
    return specs;
}

// Live playback bookkeeping (simulation thread).
struct AttractDemoPlay {
    static constexpr double kFadeIn=1.4,kFadeOut=1.1;
    static constexpr uint64_t kOutLead=uint64_t(1.6*250000000.0);
    const AttractDemoSpec *spec=nullptr;
    uint64_t next_sample=0;size_t sample=0;
    int misses=0;uint32_t first_field=0;
    bool revealed=false,leaving=false;
    void start(const AttractDemoSpec &s,uint64_t cycles,uint32_t field) {
        spec=&s;sample=0;misses=0;revealed=leaving=false;first_field=field;
        next_sample=s.show_from;
        while(next_sample<cycles&&sample<s.trace.size()){next_sample+=kAttractDemoTraceStep;++sample;}
    }
    // True when the demo should end now (it is black, or it must stop at once).
    template<class Curtain>
    bool poll(Curtain &curtain,uint64_t cycles,uint32_t field,const std::function<uint32_t(uint32_t)> &read) {
        if(!revealed&&!leaving&&uint32_t(field-first_field)>=20){revealed=true;curtain.fade_to(0.0f,kFadeIn);}
        if(cycles>=next_sample&&sample<spec->trace.size()) {
            const bool ok=attract_demo_matches(attract_demo_sample(read),spec->trace[sample]);
            misses=ok?0:misses+1;
            ++sample;next_sample+=kAttractDemoTraceStep;
            if(misses>=2&&!leaving) {
                leaving=true;curtain.fade_to(1.0f,revealed?kFadeOut:0.2);
                std::cout<<"Attract: demo "<<spec->name<<" left its recorded run at sample "<<sample-1<<"; ending it"<<std::endl;
            }
        }
        if(!leaving&&cycles+kOutLead>=spec->show_to){leaving=true;curtain.fade_to(1.0f,kFadeOut);}
        return leaving&&curtain.value()>=0.999f;
    }
};

}
