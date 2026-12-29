#pragma once
#include "enemy_roster.h"
#include <sstream>
#include <string>

namespace gdl::bestiary {
// Sidecar data shared by local players. UI changes pins, simulation records
// combat, and only the main loop submits snapshots to the save writer.
class Journal {
    struct Entry {
        std::atomic<bool> pinned{false};
        std::atomic<unsigned> kills{0},turbos{0};
    };
    std::array<Entry,count> rows_{};
    std::atomic<bool> dirty_{false};
public:
    bool pinned(int id) const {return form(id) && rows_[id].pinned.load();}
    unsigned kills(int id) const {return form(id)?rows_[id].kills.load():0;}
    unsigned turbos(int id) const {return form(id)?rows_[id].turbos.load():0;}
    void toggle(int id) {
        if(!form(id))return;
        rows_[id].pinned=!pinned(id);
        dirty_=true;
    }
    void record(int id,unsigned enemies,bool turbo) {
        if(!form(id) || (!enemies && !turbo))return;
        if(enemies)rows_[id].kills+=enemies;
        if(turbo)++rows_[id].turbos;
        dirty_=true;
    }
    bool take_changes() {return dirty_.exchange(false);}
    void retry() {dirty_=true;}
    std::string snapshot() const {
        std::ostringstream out;
        out<<"GDL_BESTIARY 1\n";
        for(int i=0;i<count;++i)if(pinned(i)||kills(i)||turbos(i))
            out<<roster[i].key<<' '<<pinned(i)<<' '<<kills(i)<<' '<<turbos(i)<<'\n';
        return out.str();
    }
    // Called once at boot. Reject unknown formats without overwriting them.
    bool load(std::istream& input) {
        std::string header,key;
        if(!std::getline(input,header))return false;
        if(!header.empty()&&header.back()=='\r')header.pop_back();
        if(header!="GDL_BESTIARY 1")return false;
        struct Values {bool pin=false;unsigned kills=0,turbos=0;};
        std::array<Values,count> loaded{};
        std::array<bool,count> seen{};
        while(input>>key) {
            int i=lookup(key);
            long long k,t;
            bool pin;
            if(i<0 || seen[i] || !(input>>pin>>k>>t) || k<0 || k>UINT32_MAX || t<0 || t>UINT32_MAX)return false;
            loaded[i]={pin,unsigned(k),unsigned(t)};
            seen[i]=true;
        }
        if(input.bad() || !input.eof())return false;
        for(int i=0;i<count;++i) {
            rows_[i].pinned=loaded[i].pin;
            rows_[i].kills=loaded[i].kills;
            rows_[i].turbos=loaded[i].turbos;
        }
        dirty_=false;
        return true;
    }
};
inline Journal journal;
}
