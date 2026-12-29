#pragma once
#include "enemy_forms.h"
#include "../scene/scene_fsys_adapter.h"
#include <future>
#include <chrono>
#include <cstdio>

namespace gdl::bestiary {
// UI thread. Only one disk decoder in flight. New choices invalidate stale
// results. An unavailable disk or tree leaves the native AI hero playable.
class CompanionForms {
    std::array<int,4> prepared_{{-1,-1,-1,-1}};
    std::array<Body,4> bodies_{};
    std::future<Body> job_;
    int loading_=-1;
public:
    // A dismissed companion takes a few seconds to fall. It keeps its form
    // until the game retires the seat.
    void refresh(const std::array<std::string,4>& slots,unsigned seats,const std::filesystem::path& path,unsigned leaving=0) {
        std::array<int,4> wanted{};
        for(unsigned i=0;i<4;++i) {
            wanted[i]=(leaving&(1u<<i))?prepared_[i]:(seats&(1u<<i))?lookup(slots[i]):-1;
            if(wanted[i]<0 && prepared_[i]>=0) {
                party.prepare(i,{});
                prepared_[i]=-1;
                bodies_[i].reset();
            }
        }
        if(job_.valid()) {
            if(job_.wait_for(std::chrono::seconds(0))!=std::future_status::ready)return;
            auto body=job_.get();
            for(unsigned i=0;i<4;++i)if(wanted[i]==loading_) {
                prepared_[i]=loading_;
                bodies_[i]=body;
                party.prepare(i,body);
            }
        }
        // Share an already-decoded immutable model across seats choosing the same enemy form.
        for(unsigned i=0;i<4;++i)if(wanted[i]>=0 && prepared_[i]!=wanted[i]) {
            for(unsigned j=0;j<4;++j)if(prepared_[j]==wanted[i] && bodies_[j]) {
                prepared_[i]=wanted[i];
                bodies_[i]=bodies_[j];
                party.prepare(i,bodies_[j]);
                break;
            }
        }
        for(unsigned i=0;i<4;++i)if(wanted[i]>=0 && prepared_[i]!=wanted[i]) {
            loading_=wanted[i];
            job_=std::async(std::launch::async,[path,id=loading_]()->Body{
                std::string reason;
                try {
                    FsysDisk disk(path);
                    scene::FsysFileSource files(disk);
                    if(auto model=load_playable(files,id,reason))return model;
                } catch(const std::exception& e){reason=e.what();}
                std::fprintf(stderr,"Companion %s unavailable, keeping hero (%s)\n",roster[id].name,reason.c_str());
                return {};
            });
            break;
        }
    }
};
}
