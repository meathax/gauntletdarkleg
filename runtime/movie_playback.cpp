// Enhanced movies at playback (movie_playback.h).
#include "movie_playback.h"
#include "movie_pack.h"
#include "import/movie_frames.h"
#include "imgui.h"
#include "imgui_internal.h"
#include "perf_hub.h"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <sstream>
#ifdef _WIN32
extern "C" {
__declspec(dllimport) void *__stdcall GetCurrentThread(void);
__declspec(dllimport) int __stdcall SetThreadPriority(void *thread,int priority);
}
#endif
namespace gdl {
namespace {
// The idle first-frame decodes (worker): below normal, so they give way to the start-up work they run beside.
void background_priority(bool on) {
#ifdef _WIN32
    SetThreadPriority(GetCurrentThread(),on?-1/*THREAD_PRIORITY_BELOW_NORMAL*/:0/*THREAD_PRIORITY_NORMAL*/);
#else
    (void)on;   // a raised nice value cannot be lowered again there
#endif
}
// A report older than this (game time) no longer counts: MoviePlayFrame advances `elapsed` every logic
// frame (2 or 3 fields), so a movie that stopped playing is dropped within about 5 fields.
constexpr uint64_t kStaleCycles=5ull*250000000ull/57ull;
// ...or within twice the movie's own update interval when that is longer: the stage intros (movieA1..K1) play at
// 10 frames per second, and `elapsed`, frame and fade then change only every 5.7 fields,
// past the 5-field limit, so the overlay dropped to the arcade frame for the last moments of every movie frame
// (the flicker of the stage intros on the SDL/Linux path). The interval counted is capped at half a second.
constexpr uint64_t kMaxInterval=250000000ull/2;
// Decode-ahead ring (2026-11-18, perf_pacing): the worker keeps up to kAhead frames from the one the game shows
// decoded in advance, so a busy moment (level load, other processes) is absorbed instead of making playback skip
// frames to catch up (the skip left a seam at the CREDITS text boxes). Frames decode independently.
// GDL_MOVIE_AHEAD=N overrides the depth (3 = the behaviour before; diagnostic).
const int32_t kAhead=[]{const char *v=std::getenv("GDL_MOVIE_AHEAD");const int n=v?std::atoi(v):0;return n>0?std::min(n,32):8;}();
const unsigned kKeep=unsigned(kAhead)+6; // decoded frames kept (requested + prefetched + the few just behind)
constexpr int32_t kBehind=3;              // frames behind the newest request kept (the renderer can ask a frame or two late)
// The scene renderer drew a frame this recently: it shows the HD movie frames itself (import/movie_frames.h).
bool renderer_draws(){return movies::now_ms()-movies::renderer_heartbeat_ms.load(std::memory_order_relaxed)<300;}
std::atomic<MovieOverlay*> g_overlay{nullptr};
std::atomic<int> g_hd_calls_in_flight{0}; // renderer-thread calls inside the trampoline: ~MovieOverlay waits for them
bool hd_frame_trampoline(const char *name,int32_t frame,movies::HdFrame &out){
    // seq_cst on the counter and on g_overlay: a call that loads the overlay is counted before the destructor's wait sees zero.
    g_hd_calls_in_flight.fetch_add(1);
    MovieOverlay *o=g_overlay.load();
    const bool served=o&&o->hd_frame(name,frame,out);
    g_hd_calls_in_flight.fetch_sub(1);
    return served;
}
}
MovieOverlay::MovieOverlay(){
    if(const char *dir=std::getenv("GDL_MOVIE_TEST_CAPTURE"))if(*dir){
        captures_dir_=dir;
        std::stringstream s(std::getenv("GDL_MOVIE_TEST_FRAMES")?std::getenv("GDL_MOVIE_TEST_FRAMES"):"45");std::string item;
        while(std::getline(s,item,','))if(!item.empty())capture_frames_.push_back(std::atoi(item.c_str()));
    }
    thread_=std::thread([this]{worker();});
    g_overlay.store(this,std::memory_order_release);
    movies::hd_frame_hook.store(&hd_frame_trampoline,std::memory_order_release);
}
MovieOverlay::~MovieOverlay(){
    movies::hd_frame_hook.store(nullptr,std::memory_order_release);
    g_overlay.store(nullptr);
    while(g_hd_calls_in_flight.load()>0)std::this_thread::yield(); // a render-thread hd_frame() may still be running on this object
    {std::lock_guard l(mutex_);stop_=true;}
    cv_.notify_all();
    if(thread_.joinable())thread_.join();
    if(draws_)std::fprintf(stderr,"MOVIE PLAYBACK: %llu Enhanced draws, %llu showed an older frame than the game (decoder behind), at most %d frames behind\n",
                           (unsigned long long)draws_,(unsigned long long)behind_draws_,max_behind_);
    if(hd_served_||hd_refused_)std::fprintf(stderr,"HD MOVIE RENDERER: %llu frames served, %llu showed an older frame (at most %d behind), %llu first frames decoded on the spot, %llu requests refused\n",
                           (unsigned long long)hd_served_,(unsigned long long)hd_behind_,hd_max_behind_,(unsigned long long)hd_sync_,(unsigned long long)hd_refused_);
    if(texture_&&!registered_)texture_.reset();
    else (void)texture_.release(); // still registered with a destroyed context: leave it (process exit)
    for(auto &old:retired_)(void)old.release(); // same: shutdown_imgui() was not called, they are still registered
}
void MovieOverlay::load_pack(const std::filesystem::path &folder){
    movies::EnhancedSet set;std::string why;
    const bool ok=!folder.empty()&&movies::load_enhanced(folder,set,&why);
    std::lock_guard l(mutex_);
    frames_.clear();ready_.clear();first_.clear();request_name_.clear();request_frame_=-1;
    folder_=ok?set.folder:std::filesystem::path();
    if(ok)frames_=set.frames;
    cv_.notify_all();
    if(std::getenv("GDL_MOVIE_LOG"))std::cout<<"HD movies: "<<(ok?std::to_string(frames_.size())+" movies in "+folder_.u8string():why)<<std::endl;
}
bool MovieOverlay::stale() const {
    // The first report has no measured interval. Short polls during a fade can also
    // underestimate it. Allow a full update at the movie's own rate in either case.
    const uint64_t nominal=shown_.rate?std::min<uint64_t>(250000000ull/shown_.rate,kMaxInterval):0;
    return shown_.cycles-last_change_>std::max(kStaleCycles,2*std::max(nominal,change_interval_));
}
bool MovieOverlay::available() const {std::lock_guard l(mutex_);return !frames_.empty();}
void MovieOverlay::set_enabled(bool enhanced){std::lock_guard l(mutex_);enabled_=enhanced;cv_.notify_all();}
std::string bands_text(const MovieShown &s){
    std::string t;for(int b=0;b<s.boxes;++b)t+=(b?",":"")+std::to_string(s.box[b].x0)+":"+std::to_string(s.box[b].y0)+"-"+std::to_string(s.box[b].x1)+":"+std::to_string(s.box[b].y1);
    return t.empty()?"none":t;
}
bool MovieOverlay::want(MovieShown &out,bool decode) const {
    if(!enabled_||frames_.empty()||!shown_.valid)return false;
    if(!decode&&(shown_.fade>=255||renderer_draws()))return false;
    if(stale())return false;
    const auto f=frames_.find(shown_.name);
    if(f==frames_.end()||shown_.frame<0||unsigned(shown_.frame)>=f->second)return false;
    out=shown_;return true;
}
void MovieOverlay::submit(const MovieShown &s){
    // GDL_MOVIE_LOG (launch switch, read once instead of per submitted frame): set = log, "2..." = also probes.
    static const int movie_log=[]{const char *v=std::getenv("GDL_MOVIE_LOG");return !v?0:v[0]=='2'?2:1;}();
    // No movie before and none now: nothing to update (this is called at every host poll of the game thread).
    if(!s.valid&&!shown_valid_.load(std::memory_order_relaxed)&&movie_log!=2)return;
    std::lock_guard l(mutex_);
    const bool continuing=shown_.valid&&s.name==shown_.name&&s.cycles>=shown_.cycles;
    if(s.valid&&(!continuing||s.elapsed!=last_elapsed_||s.frame!=shown_.frame||s.fade!=shown_.fade)){
        change_interval_=continuing?std::min(s.cycles-last_change_,kMaxInterval):0;
        last_change_=s.cycles;last_elapsed_=s.elapsed;
    }
    if(s.valid&&s.name!=last_name_){
        last_name_=s.name;
        if(movie_log)std::cout<<"Movie shown: "<<s.name<<" frame "<<s.frame<<" at game time "<<double(s.cycles)/250000000.0<<" s"<<(s.text?" (with text: "+std::to_string(s.text_count)+" entries, boxes kept "+bands_text(s)+")":"")<<std::endl;
    }
    if(!s.valid)last_name_.clear();
    if(movie_log==2&&(s.reject!=last_reject_||s.raw[1]!=last_raw_blit_)){
        last_reject_=s.reject;last_raw_blit_=s.raw[1];
        std::cout<<"Movie probe: reject "<<s.reject<<" model "<<s.raw[0]<<" blit 0x"<<std::hex<<s.raw[1]<<std::dec<<" frame "<<int32_t(s.raw[2])<<" movie "<<int32_t(s.raw[3])<<" at "<<double(s.cycles)/250000000.0<<" s"<<std::endl;
    }
    shown_=s;shown_valid_.store(s.valid,std::memory_order_relaxed);
    MovieShown w;
    if(want(w,true))request(w.name,w.frame);
}
void MovieOverlay::request(const std::string &name,int32_t frame){
    if(name!=request_name_||frame!=request_frame_){request_name_=name;request_frame_=frame;cv_.notify_all();}
}
const MovieOverlay::Decoded *MovieOverlay::decoded(const std::string &name,int32_t frame) const {
    const Decoded *best=nullptr;
    for(const auto &d:ready_)if(d.name==name&&d.frame<=frame&&(!best||d.frame>best->frame))best=&d;
    // The worker counts a preloaded frame as ready and skips it in the ring.
    if(!best&&frame>=0){
        const auto fi=first_.find(name);
        if(fi!=first_.end())best=&fi->second;
    }
    return best;
}
bool MovieOverlay::hd_frame(const char *name,int32_t frame,movies::HdFrame &out){
    std::unique_lock l(mutex_);
    if(!enabled_)return false;
    const auto f=frames_.find(name);
    if(f==frames_.end()||frame<0||unsigned(frame)>=f->second)return false;
    request(name,frame);
    // The frame asked for, else the newest earlier one of this movie (the decoder can fall a frame behind).
    const Decoded *best=decoded(f->first,frame);
    if(!best){
        // Nothing of this movie decoded yet (its first frame): decode this one here, once, rather than show the arcade frame.
        const std::filesystem::path folder=folder_,pack=folder/(std::string(name)+".gdlmv");
        l.unlock();
        movies::PackReader reader;Decoded d;d.name=name;d.frame=frame;bool ok=reader.open(pack);
        if(ok){d.width=int(reader.width());d.height=int(reader.height());
            auto px=std::make_shared<std::vector<uint8_t>>(size_t(d.width)*size_t(d.height)*4);
            ok=reader.decode_rgba(unsigned(frame),px->data(),size_t(d.width)*4);d.rgba=std::move(px);}
        l.lock();
        if(!ok){++hd_refused_;return false;}
        if(folder!=folder_||!frames_.count(name)){++hd_refused_;return false;} // a pack was loaded meanwhile: this frame is from the old one
        ready_.push_back(std::move(d));best=&ready_.back();++hd_sync_;
    }
    ++hd_served_;
    if(best->frame<frame){++hd_behind_;hd_max_behind_=std::max(hd_max_behind_,frame-best->frame);
        if(std::getenv("GDL_MOVIE_LOG")&&hd_behind_<=12)std::fprintf(stderr,"HD MOVIE late: %s frame %d shown %d\n",name,frame,best->frame);}
    out.rgba=best->rgba;out.width=uint32_t(best->width);out.height=uint32_t(best->height);out.frame=best->frame;
    showing_=best->name+" "+std::to_string(best->frame);
    return true;
}
bool MovieOverlay::active(){
    std::lock_guard l(mutex_);MovieShown s;
    if(!want(s))return false;
    return (tex_name_==s.name&&tex_frame_<=s.frame)||decoded(s.name,s.frame);
}
void MovieOverlay::worker(){
    gdl::perf::name_thread("movies");
    // The requested frame, then the next ones ahead of it (prefetch), so a playing movie never waits.
    // The playing movie keeps its reader (an AV1 decoder decodes in order; reopening it means a new start at a key frame);
    // the first frames of the other movies use their own.
    std::unique_ptr<movies::PackReader> play_reader,first_reader;std::string play_name,first_name;std::filesystem::path play_folder,first_folder;
    bool lowered=false;   // this thread runs below normal priority (a first-frame job)
    std::unique_lock l(mutex_);
    for(;;){
        std::string name;int32_t frame=-1;bool first_job=false;
        auto have=[&](const std::string &n,int32_t f){
            if(const auto fi=first_.find(n);fi!=first_.end()&&fi->second.frame==f)return true;   // the pre-decoded first frame
            for(const auto &d:ready_)if(d.name==n&&d.frame==f)return true;return false;};
        cv_.wait(l,[&]{
            if(stop_)return true;
            if(frames_.empty()&&(play_reader||first_reader))return true;
            if(!request_name_.empty()&&frames_.count(request_name_)){
                const int32_t n=int32_t(frames_.at(request_name_));
                for(int32_t k=request_frame_;k<request_frame_+kAhead&&k<n;++k)if(!have(request_name_,k)){name=request_name_;frame=k;return true;}
            }
            // Idle: the first frame of each movie, so a movie never starts on a frame still to be decoded.
            for(const auto &m:frames_)if(!first_.count(m.first)){name=m.first;frame=0;first_job=true;return true;}
            return false;
        });
        if(stop_)return;
        if(frames_.empty()){l.unlock();play_reader.reset();first_reader.reset();play_name.clear();first_name.clear();l.lock();continue;}
        const std::filesystem::path folder=folder_;
        l.unlock();
        if(first_job!=lowered){background_priority(first_job);lowered=first_job;}
        Decoded d;d.name=name;d.frame=frame;
        bool ok=true;std::string why;const auto t_decode=std::chrono::steady_clock::now();
        try{
            auto &reader=first_job?first_reader:play_reader;auto &reader_name=first_job?first_name:play_name;
            auto &reader_folder=first_job?first_folder:play_folder; // a reader of the previous pack folder must not serve the new pack
            if(!reader||reader_name!=name||reader_folder!=folder){
                reader=std::make_unique<movies::PackReader>();reader_name=name;reader_folder=folder;
                if(first_job)reader->single_frame();
                ok=reader->open(folder/(name+".gdlmv"),&why);
            }
            if(ok){
                d.width=int(reader->width());d.height=int(reader->height());
                auto px=std::make_shared<std::vector<uint8_t>>(size_t(d.width)*size_t(d.height)*4);
                ok=reader->decode_rgba(unsigned(frame),px->data(),size_t(d.width)*4);
                d.rgba=std::move(px);
                if(!ok)why="frame does not decode";
            }
        }catch(const std::exception &e){ok=false;why=e.what();}
        l.lock();
        if(!ok){
            std::cerr<<"HD movies: cannot show "<<name<<" frame "<<frame<<" ("<<why<<"); showing the original"<<std::endl;
            if(folder==folder_)frames_.erase(name); // not the entry of a pack loaded meanwhile (load_pack)
            play_reader.reset();first_reader.reset();play_name.clear();first_name.clear();continue;
        }
        if(std::getenv("GDL_MOVIE_LOG")&&std::getenv("GDL_MOVIE_LOG")[0]=='3')
            std::fprintf(stderr,"HD MOVIE decode %s %d %.1f ms%s (request %s %d)%c",name.c_str(),frame,
                         std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-t_decode).count(),first_job?" first":"",request_name_.c_str(),request_frame_,10);
        if(first_job){first_[name]=std::move(d);continue;}
        ready_.push_back(std::move(d));
        while(ready_.size()>kKeep){
            auto victim=std::min_element(ready_.begin(),ready_.end(),[&](const Decoded &a,const Decoded &b){
                // other movies first, then frames more than kBehind behind the request, then the farthest ahead
                auto score=[&](const Decoded &x){return x.name!=request_name_?-1000000:(x.frame<request_frame_-kBehind?x.frame-request_frame_-1000:-std::abs(x.frame-request_frame_));};
                return score(a)<score(b);
            });
            ready_.erase(victim);
        }
    }
}
void MovieOverlay::draw(bool integer_scaling){
    for(auto it=retired_.begin();it!=retired_.end();){
        if((*it)->Status==ImTextureStatus_Destroyed){ImGui::UnregisterUserTexture(it->get());it=retired_.erase(it);}
        else ++it;
    }
    MovieShown s;
    std::unique_lock l(mutex_);
    if(!want(s)){showing_.clear();return;}
    // The frame the game shows, else the newest earlier one ready (the decoder can fall a frame behind on a
    // busy PC; it then catches up by skipping, never by showing the original frame in between).
    const Decoded *found=decoded(s.name,s.frame);
    const bool usable=tex_name_==s.name&&tex_frame_<=s.frame;
    if(found&&(!usable||found->frame>tex_frame_)){
        const int w=found->width,h=found->height;
        if(!texture_||texture_->Width!=w||texture_->Height!=h){
            if(texture_&&registered_&&texture_->TexID!=ImTextureID_Invalid){
                // The backend holds a copy: it only sees the destroy request while the texture is still registered
                // (ImGui turns WantDestroyNextFrame into WantDestroy at the next frame). Reaped at the top of draw().
                texture_->WantDestroyNextFrame=true;retired_.push_back(std::move(texture_));registered_=false;
            }
            if(texture_&&registered_){ImGui::UnregisterUserTexture(texture_.get());registered_=false;}
            texture_=std::make_unique<ImTextureData>();
            texture_->Create(ImTextureFormat_RGBA32,w,h);
            ImGui::RegisterUserTexture(texture_.get());registered_=true;
        }
        std::memcpy(texture_->Pixels,found->rgba->data(),found->rgba->size());
        if(texture_->Status==ImTextureStatus_OK||texture_->Status==ImTextureStatus_WantUpdates){
            ImTextureRect r{0,0,(unsigned short)w,(unsigned short)h};
            texture_->Updates.resize(0);texture_->Updates.push_back(r);texture_->UpdateRect=r;texture_->UsedRect=r;
            texture_->SetStatus(ImTextureStatus_WantUpdates);
        }
        tex_name_=s.name;tex_frame_=found->frame;
    }
    l.unlock();
    if(!texture_||tex_name_!=s.name||tex_frame_>s.frame){l.lock();showing_.clear();return;}
    // The picture's 4:3 rectangle in display pixels (integer multiples of 512 x 384 when integer scaling is on).
    const ImGuiViewport *vp=ImGui::GetMainViewport();
    const ImVec2 scale=ImGui::GetIO().DisplayFramebufferScale;
    const float sx=scale.x>0?scale.x:1.0f,sy=scale.y>0?scale.y:1.0f;
    const float ow=vp->Size.x*sx,oh=vp->Size.y*sy;
    float w,h;
    const int multiple=std::min(int(ow)/512,int(oh)/384);
    if(integer_scaling&&multiple>=1){w=512.0f*multiple;h=384.0f*multiple;}
    else{const float k=std::min(ow/4.0f,oh/3.0f);w=4*k;h=3*k;}
    const float x0=std::floor((ow-w)*.5f),y0=std::floor((oh-h)*.5f);
    const ImVec2 p0(vp->Pos.x+x0/sx,vp->Pos.y+y0/sy),p1(vp->Pos.x+(x0+w)/sx,vp->Pos.y+(y0+h)/sy);
    ImDrawList *dl=ImGui::GetBackgroundDrawList();
    // Black outside the 4:3 picture (never stretched), then the frame in horizontal strips that skip the
    // rows of the game's text (its own picture shows there).
    const ImVec2 v0=vp->Pos,v1(vp->Pos.x+vp->Size.x,vp->Pos.y+vp->Size.y);const ImU32 black=IM_COL32(0,0,0,255);
    if(p0.y>v0.y)dl->AddRectFilled(v0,ImVec2(v1.x,p0.y),black);
    if(p1.y<v1.y)dl->AddRectFilled(ImVec2(v0.x,p1.y),v1,black);
    if(p0.x>v0.x)dl->AddRectFilled(ImVec2(v0.x,p0.y),ImVec2(p0.x,p1.y),black);
    if(p1.x<v1.x)dl->AddRectFilled(ImVec2(p1.x,p0.y),ImVec2(v1.x,p1.y),black);
    const int v=255-std::clamp(s.fade,0,255);
    // Strips between the boxes' top and bottom rows; in each strip, the spans between the boxes it crosses.
    std::vector<int> ys={0,384};
    for(int b=0;b<s.boxes;++b){ys.push_back(s.box[b].y0);ys.push_back(s.box[b].y1);}
    std::sort(ys.begin(),ys.end());ys.erase(std::unique(ys.begin(),ys.end()),ys.end());
    const ImU32 tint=IM_COL32(v,v,v,255);
    for(size_t r=0;r+1<ys.size();++r){
        const int a=ys[r],b=ys[r+1];if(b<=a||a<0||b>384)continue;
        std::vector<std::pair<int,int>> cut;
        for(int q=0;q<s.boxes;++q)if(s.box[q].y0<=a&&s.box[q].y1>=b)cut.emplace_back(s.box[q].x0,s.box[q].x1);
        std::sort(cut.begin(),cut.end());
        const float ya=p0.y+(p1.y-p0.y)*float(a)/384.0f,yb=p0.y+(p1.y-p0.y)*float(b)/384.0f;
        auto span=[&](int x0,int x1){
            if(x1<=x0)return;
            const float xa=p0.x+(p1.x-p0.x)*float(x0)/512.0f,xb=p0.x+(p1.x-p0.x)*float(x1)/512.0f;
            dl->AddImage(texture_->GetTexRef(),ImVec2(xa,ya),ImVec2(xb,yb),ImVec2(float(x0)/512.0f,float(a)/384.0f),ImVec2(float(x1)/512.0f,float(b)/384.0f),tint);
        };
        int x=0;
        for(const auto &c:cut){span(x,c.first);x=std::max(x,int(c.second));}
        span(x,512);
    }
    {std::lock_guard g(mutex_);showing_=tex_name_+" "+std::to_string(tex_frame_);} // hd_frame (render thread) writes it too
    ++draws_;
    if(tex_frame_<s.frame){++behind_draws_;max_behind_=std::max(max_behind_,s.frame-tex_frame_);}
}
void MovieOverlay::shutdown_imgui(){
    if(texture_&&registered_){ImGui::UnregisterUserTexture(texture_.get());registered_=false;}
    for(auto &old:retired_)ImGui::UnregisterUserTexture(old.get());
    retired_.clear();
}
std::string MovieOverlay::showing() const {std::lock_guard l(mutex_);return showing_;}
std::string MovieOverlay::capture_due(){
    if(captures_dir_.empty())return {};
    std::lock_guard l(mutex_);
    if(!shown_.valid||stale()||shown_.fade>=255)return {};
    MovieShown w;const bool overlay=want(w),renderer=renderer_draws()&&enabled_&&frames_.count(shown_.name);
    const bool enhanced=overlay||renderer;
    if(overlay&&tex_name_!=shown_.name)return {}; // wait until an Enhanced frame is up
    const int32_t frame=overlay?tex_frame_:shown_.frame; // the frame in the picture
    for(const int f:capture_frames_){
        if(frame<f||frame>f+15)continue;
        const std::string key=shown_.name+"@"+std::to_string(f);
        if(captured_.count(key))continue;
        captured_[key]=frame;
        return (std::filesystem::u8path(captures_dir_)/("movie_"+shown_.name+"_"+std::to_string(frame)+(enhanced?"_enhanced":"_original")+".ppm")).u8string();
    }
    return {};
}
}
