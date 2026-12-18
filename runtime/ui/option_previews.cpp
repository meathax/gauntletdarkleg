// Option preview thumbnails: recipes, cache, manifest and the background job (option_previews.h).
#include "option_previews.h"
#include "../gpu/scene_preview_capture.h"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <mutex>
#include <set>
#include <sstream>
#include <thread>
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <csignal>
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>
extern char **environ;
#endif

namespace gdl::previews {

// ---------------------------------------------------------------- recipes
const std::vector<SceneDef> &scenes() {
    // Auto-player scripts (runtime/autoplay.cpp): buttons only, no RAM-writing assists. play_fields: captures of play
    // in the level before the freeze (60 per second).
    static const std::vector<SceneDef> list={
        {"ice","Ice realm, ship deck (four heroes in combat)","{\"players\":4,\"realm\":9}",1500,900},
        {"castle","Castle realm, first level","{\"players\":1,\"realm\":1}",900,900},
        {"forest","Forest realm, river","{\"players\":1,\"realm\":4}",900,900},
    };
    return list;
}
const SceneDef *scene(const std::string &id) {
    for(const auto &s:scenes())if(id==s.id)return &s;
    return nullptr;
}
const std::vector<Recipe> &recipes() {
    static const std::vector<Recipe> list={
        {"motion_blur","",Kind::None,"Seen only in motion"},
        {"title_cinematic_camera","",Kind::None,"Seen only behind the title screen, in motion"},
        {"camera_smoothing","",Kind::None,"Seen only in motion"},
        {"camera_stick","",Kind::None,"Seen only in play"},
        {"ray_traced_lighting","castle",Kind::Still,""},
        {"ray_traced_gi","castle",Kind::Still,""},
        {"path_tracing","castle",Kind::Still,""},
        {"volumetric_lighting","castle",Kind::Still,""},
        {"contact_shadows","ice",Kind::Still,"",0.55},
        {"environment_lighting","castle",Kind::Still,""},
        {"scene_depth_of_field","",Kind::None,"Seen only in menus and cut-scenes"},
        {"material_model","castle",Kind::Still,""},
        {"parallax_relief","castle",Kind::Still,""},
        {"geometry_detail","ice",Kind::Still,"",0.4},
        {"character_models","ice",Kind::Still,"",0.4},
        {"hero_physics","ice",Kind::Still,"",0.4},
        {"character_shading","ice",Kind::Still,"",0.4},
        {"pickup_models","castle",Kind::Still,""},
        {"hd_world_textures","castle",Kind::Still,""},
        {"hd_hud_textures","ice",Kind::Still,""},
        {"hd_movies","",Kind::None,"Seen only in the cinematics"},
        {"water_quality","forest",Kind::Still,""},
        {"sky_quality","ice",Kind::Still,""},
        {"draw_distance","forest",Kind::Still,""},
        {"particle_quality","castle",Kind::Still,""},
        {"gpu_fx","",Kind::None,"Seen only in motion"},
        {"damage_reactions","",Kind::None,"Seen in combat, at the moment of a hit"},
        {"death_spectacle","",Kind::None,"Seen in combat, at the moment an enemy dies"},
        {"dismemberment","",Kind::None,"Seen in combat, at the moment an enemy dies"},
        {"special_fx","",Kind::None,"Seen in motion, during special attacks"},
        {"special_fx_flash","",Kind::None,"Seen in motion, on the heaviest special attacks"},
        {"special_fx_distortion","",Kind::None,"Seen in motion, around special attacks"},
        {"reduced_motion","",Kind::None,"Seen in motion, during special attacks"},
        {"summoning_effects","",Kind::None,"Seen while enemy generators spawn"},
        {"keep_hero_weapon","",Kind::None,"Seen only with a weapon power-up"},
        {"decals","",Kind::None,"Builds up during play"},
        {"gore","ice",Kind::Live,"",0.55},
        // ray-traced bounce and shadow controls, and the dark-world options (docs/DARK_WORLD_PLAN.md); capture_settings
        // switches on what each one needs in both pictures
        {"bounce_quality","castle",Kind::Still,""},
        {"bounce_depth","castle",Kind::Still,""},
        {"translucent_shadows","castle",Kind::Still,""},
        {"lighting_mood","castle",Kind::Still,""},
        {"rt_specular","castle",Kind::Still,""},
        {"baked_light_sources","castle",Kind::Still,""},
        {"hero_light","castle",Kind::Still,"",0.55},
        {"character_lighting","castle",Kind::Still,"",0.55},
        {"living_flames","",Kind::None,"Seen only in motion: the flames flicker and their shadows move"},
        {"surface_weathering","castle",Kind::Still,""},
        {"living_fog","forest",Kind::Still,""},
        {"living_slimes","",Kind::None,"Seen in levels with floor slimes and acid pools"},
        {"slime_generators","",Kind::None,"Seen in levels with slime generators"},
        // reflections, god rays and the 3D props are still pictures; weather and water ripples only show in motion
        {"rt_reflections","ice",Kind::Still,""},
        {"god_rays","forest",Kind::Still,""},   // the castle sample's air is too thin for shafts (mean difference 0.5)
        {"dynamic_weather","",Kind::None,"Seen only in motion: rain, blizzards, embers and lightning"},
        {"interactive_surfaces","",Kind::None,"Seen only in motion: ripples and boot trails form as heroes move"},
    };
    return list;
}
const Recipe *recipe(const std::string &option) {
    for(const auto &r:recipes())if(option==r.option)return &r;
    return nullptr;
}

std::string skip_reason(const GraphicsOption &option,const Hardware &hardware) {
    const Recipe *r=recipe(option.key);
    if(!r)return "No sample level";
    if(r->kind==Kind::None)return r->reason;
    if(option.needs==OptionNeeds::RayTracing&&hardware.ray_tracing==0)
        return "Needs ray tracing hardware"+(hardware.ray_tracing_reason.empty()?std::string():" ("+hardware.ray_tracing_reason+")");
    return {};
}

const char *off_value(const GraphicsOption &option){return option.choices.front().value;}
const char *on_value(const GraphicsOption &option){return option.choices.back().value;}

std::string cache_version(const std::string &build) {
    uint32_t h=2166136261u;
    const std::string text=build+"|recipes "+std::to_string(kRecipeVersion);
    for(unsigned char c:text){h^=c;h*=16777619u;}
    char out[16];std::snprintf(out,sizeof out,"%08x",h);
    return out;
}
std::string thumb_name(const std::string &option,const std::string &value,const std::string &version) {
    return option+"."+value+"."+version+".png";
}
std::filesystem::path cache_folder(const std::string &settings_file) {
    const auto settings=std::filesystem::u8path(settings_file.empty()?std::string("gdl_settings.ini"):settings_file);
    return std::filesystem::absolute(settings).parent_path()/"option_previews";
}

void set_with_companions(PcSettings &s,const std::string &option,const std::string &value) {
    const GraphicsOption *o=graphics_option(option.c_str());
    if(!o)return;
    s.*o->member=value;
    // The companions the menu's choice sets (pc_menu.cpp sync_companions and option_row).
    if(option=="material_model"){
        const bool pbr=value=="pbr";
        s.material_remaster=pbr;s.pbr_texture_detail=pbr?"derived":"original";
        s.material_maps=pbr?"high":"standard";s.transparent_surfaces=pbr?"enhanced":"original";
    }else if(option=="sky_quality"){
        s.realm_atmosphere=value!="off"?"on":"off";s.ground_mist=value=="ultra"?"on":"off";
    }else if(option=="damage_reactions")s.projectile_feedback=value;
    else if(option=="decals")s.battle_marks=value!="off"?"on":"off";
}

PcSettings capture_settings(const std::string &scene_id,const std::string &option,const std::string &value) {
    PcSettings s;
    for(const auto &o:graphics_options())set_with_companions(s,o.key,off_value(o));
    for(const auto &r:recipes())
        if(r.kind==Kind::Live&&scene_id==r.scene)
            if(const GraphicsOption *o=graphics_option(r.option))set_with_companions(s,r.option,on_value(*o));
    s.scene_source=true;s.renderer="gpu_fast";
    s.widescreen=true;s.aspect_ratio="auto";
    s.aa_mode="off";s.frame_generation="off";s.interpolation=false;
    s.crt_preset="off";s.show_performance=false;s.volume=0;
    if(!option.empty()) {
        // Comparisons isolate the option: what it needs is on in both pictures.
        if(option=="parallax_relief")set_with_companions(s,"material_model","pbr");
        if(option=="volumetric_lighting")s.ray_traced_lighting="low";
        // reflections ride on the traced lighting and need glossy (PBR) surfaces: no change at all on the arcade materials
        if(option=="rt_reflections"){s.ray_traced_lighting="high";set_with_companions(s,"material_model","pbr");}
        // god rays are scattered in the volumetric fog grid of the traced lighting: inert without both
        if(option=="god_rays"){s.ray_traced_lighting="high";s.volumetric_lighting="high";}
        if(option=="water_quality")set_with_companions(s,"material_model","pbr");   // the material pack names the water surfaces
        // the traced-light options act on ray-traced lighting; bounce on the traced bounce (GI), bounce depth on path tracing
        if(option=="rt_specular"||option=="baked_light_sources"||option=="hero_light"||option=="translucent_shadows")s.ray_traced_lighting="high";
        if(option=="bounce_quality")s.ray_traced_gi="high";
        if(option=="bounce_depth")s.path_tracing="high";
        // the lighting mood is made for ray-traced light and an adapting exposure (docs/NEXTGEN_OPTIONS_exposure.md section 1)
        if(option=="lighting_mood")s.ray_traced_lighting="high";
        if(option=="surface_weathering")set_with_companions(s,"material_model","pbr");   // a layer of the PBR material path
        if(!value.empty())set_with_companions(s,option,value);
    }
    return s;
}

// ---------------------------------------------------------------- plan
Plan make_plan(const std::filesystem::path &folder,const std::string &version,const Hardware &hardware) {
    Plan plan;
    for(const auto &sc:scenes()) {
        std::vector<Shot> live,still;
        for(const auto &o:graphics_options()) {
            const Recipe *r=recipe(o.key);
            if(!r||r->kind==Kind::None||sc.id!=std::string(r->scene))continue;
            if(auto why=skip_reason(o,hardware);!why.empty()){plan.skipped[o.key]=why;continue;}
            auto &list=r->kind==Kind::Live?live:still;
            for(const char *value:{on_value(o),off_value(o)}) {
                // Live: the strongest value is what the level was played with; "off" is taken right after it.
                Shot shot{o.key,value,sc.id,folder/thumb_name(o.key,value,version),
                          scene_option_environment(capture_settings(sc.id,o.key,value),true),o.needs==OptionNeeds::RayTracing,r->zoom};
                list.push_back(std::move(shot));
            }
        }
        // Live pairs first, while what built up during play is still there (an "off" picture is taken right after its
        // "on" picture, and the next pair starts from all-on again); then the still options from their own baseline.
        for(auto &s:live)plan.shots.push_back(std::move(s));
        for(auto &s:still)plan.shots.push_back(std::move(s));
    }
    for(const auto &o:graphics_options())
        if(const Recipe *r=recipe(o.key);!r||r->kind==Kind::None)plan.skipped[o.key]=r?r->reason:"No sample level";
    return plan;
}
std::vector<Shot> pending(const Plan &plan) {
    std::vector<Shot> out;
    for(const auto &s:plan.shots){std::error_code ec;if(!std::filesystem::is_regular_file(s.file,ec))out.push_back(s);}
    return out;
}
std::vector<std::string> pending_scenes(const Plan &plan) {
    std::vector<std::string> out;
    for(const auto &s:pending(plan))if(std::find(out.begin(),out.end(),s.scene)==out.end())out.push_back(s.scene);
    return out;
}

// ---------------------------------------------------------------- manifest
bool save_manifest(const std::filesystem::path &folder,const Manifest &m) {
    std::error_code ec;std::filesystem::create_directories(folder,ec);
    std::ostringstream o;
    o<<"# Option preview thumbnails made on this PC from the player's own game (docs/option_previews.md). Safe to delete.\n";
    o<<"version="<<m.version<<"\ncomplete="<<(m.complete?1:0)<<"\n";
    for(const auto &[k,v]:m.skipped)o<<"skipped\t"<<k<<"\t"<<v<<"\n";
    for(const auto &[k,v]:m.no_change)o<<"no_change\t"<<k<<"\t"<<v<<"\n";
    for(const auto &[k,v]:m.failed)o<<"failed\t"<<k<<"\t"<<v<<"\n";
    const auto path=folder/"manifest.txt";auto tmp=path;tmp+=".tmp";
    {std::ofstream out(tmp,std::ios::binary|std::ios::trunc);out<<o.str();if(!out)return false;}
    std::filesystem::rename(tmp,path,ec);
    return !ec;
}
bool load_manifest(const std::filesystem::path &folder,Manifest &m) {
    m=Manifest{};
    std::ifstream in(folder/"manifest.txt",std::ios::binary);
    if(!in)return false;
    std::string line;
    while(std::getline(in,line)){
        if(!line.empty()&&line.back()=='\r')line.pop_back();
        if(line.empty()||line[0]=='#')continue;
        if(line.rfind("version=",0)==0){m.version=line.substr(8);continue;}
        if(line.rfind("complete=",0)==0){m.complete=line.substr(9)=="1";continue;}
        const size_t a=line.find('\t'),b=a==std::string::npos?a:line.find('\t',a+1);
        if(b==std::string::npos)continue;
        const std::string kind=line.substr(0,a),key=line.substr(a+1,b-a-1),value=line.substr(b+1);
        if(kind=="skipped")m.skipped[key]=value;else if(kind=="no_change")m.no_change[key]=value;else if(kind=="failed")m.failed[key]=value;
    }
    return !m.version.empty();
}
int remove_stale(const std::filesystem::path &folder,const std::string &version) {
    int removed=0;std::error_code ec;
    if(!std::filesystem::is_directory(folder,ec))return 0;
    for(const auto &entry:std::filesystem::directory_iterator(folder,ec)) {
        const std::string name=utf8(entry.path().filename());
        const bool png=name.size()>4&&name.compare(name.size()-4,4,".png")==0;
        const bool tmp=name.size()>4&&name.compare(name.size()-4,4,".tmp")==0;
        if((png&&name.find("."+version+".png")==std::string::npos)||tmp){std::error_code e2;if(std::filesystem::remove(entry.path(),e2))++removed;}
    }
    return removed;
}

bool FolderIndex::has(const std::string &filename) const {
    return std::binary_search(files.begin(),files.end(),filename);
}
FolderIndex scan_folder(const std::filesystem::path &folder,const std::string &version) {
    FolderIndex idx;
    std::error_code ec;
    if(!std::filesystem::is_directory(folder,ec))return idx;
    const std::string suffix="."+version+".png";
    for(const auto &entry:std::filesystem::directory_iterator(folder,ec)) {
        std::error_code e2;
        if(!entry.is_regular_file(e2))continue;
        const std::string name=utf8(entry.path().filename());
        if(name.size()>suffix.size()&&name.compare(name.size()-suffix.size(),suffix.size(),suffix)==0)
            idx.files.push_back(name);
    }
    std::sort(idx.files.begin(),idx.files.end());
    return idx;
}

OptionPreview preview_for(const std::string &option,const std::filesystem::path &folder,const std::string &version,const Manifest &m,bool running,const FolderIndex *index) {
    OptionPreview p;
    const GraphicsOption *o=graphics_option(option.c_str());
    if(!o)return p;
    p.off_label=o->choices.front().label;p.on_label=o->choices.back().label;
    const bool current=m.version==version;
    if(current){
        if(auto it=m.skipped.find(option);it!=m.skipped.end()){p.status=OptionPreview::Status::Skipped;p.note="No preview: "+it->second;return p;}
        if(auto it=m.no_change.find(option);it!=m.no_change.end()){p.status=OptionPreview::Status::NoChange;p.note="No visible change in the sample level";return p;}
    }
    const std::string off_name=thumb_name(option,off_value(*o),version),on_name=thumb_name(option,on_value(*o),version);
    p.off=folder/off_name;p.on=folder/on_name;
    bool ready=false;
    if(index){ready=index->has(off_name)&&index->has(on_name);}
    else{std::error_code ec;ready=std::filesystem::is_regular_file(p.off,ec)&&std::filesystem::is_regular_file(p.on,ec);}
    if(ready){p.status=OptionPreview::Status::Ready;return p;}
    if(running){p.status=OptionPreview::Status::Pending;p.note="Preview images are being prepared";}
    return p;
}

// ---------------------------------------------------------------- child process
std::vector<std::string> child_arguments(const JobConfig &c,const std::filesystem::path &work,const std::string &scene_id) {
    std::vector<std::string> a={c.executable,"--play","--headless","--no-saves",
        "--data",utf8(work/"root"),
        "--settings",utf8(work/("settings_"+scene_id+".ini")),
        "--input-replay",utf8(work/"none.inputs"),
        "--rtc","2000-01-01T00:00:00","--volume","0"};
    if(!c.disk_image.empty()&&!c.rom_archive.empty()){a.insert(a.end(),{"--disk",c.disk_image,"--rom-zip",c.rom_archive});}
    else if(!c.data_root.empty()){a.push_back("--data-dir");a.push_back(utf8(std::filesystem::u8path(c.data_root)/"game"));}
    return a;
}
std::vector<std::pair<std::string,std::string>> child_environment(const std::filesystem::path &work,const std::string &scene_id) {
    std::vector<std::pair<std::string,std::string>> v=renderer_environment(capture_settings(scene_id));
    v.emplace_back("GDL_RENDERER","gpu");
    v.emplace_back("GDL_SCENE_OFFSCREEN","1280x720");
    v.emplace_back("GDL_SCENE_ASPECT","window");
    v.emplace_back("GDL_SCENE_OFFSCREEN_HZ","60");
    v.emplace_back("GDL_PREVIEW_JOB",utf8(work/("tasks_"+scene_id+".txt")));
    v.emplace_back("GDL_AUTOPLAY",utf8(work/("bot_"+scene_id+".json")));
    v.emplace_back("GDL_NO_MESSAGE_BOX","1");
    // last value wins in the child's environment block; drop duplicates of the forced ones
    std::vector<std::pair<std::string,std::string>> out;
    for(auto it=v.rbegin();it!=v.rend();++it)
        if(std::none_of(out.begin(),out.end(),[&](const auto &e){return e.first==it->first;}))out.push_back(*it);
    std::reverse(out.begin(),out.end());
    return out;
}

namespace {
struct JobShared {
    std::mutex mutex;
    JobStatus status;
    std::thread thread;
    std::atomic<bool> cancel{false};
    std::atomic<unsigned> generation{1};
    // Leaving the game stops a running job (the child is asked to stop, then ended); the cache keeps what is done.
    ~JobShared(){cancel.store(true);if(thread.joinable())thread.join();}
#ifdef _WIN32
    HANDLE process=nullptr;
#else
    pid_t process=0;
#endif
};
JobShared &shared(){
    // Built before the job state, so destroyed after it: at exit the worker still reads these lists until ~JobShared has joined it.
    (void)scenes();(void)recipes();(void)graphics_options();
    static JobShared s;return s;
}
void set_status(JobState state,const std::string &message,const std::string &scene_id={}) {
    auto &j=shared();std::lock_guard lock(j.mutex);
    // A stop asked for while the worker moves to the next level stays "Stopping" until the worker ends.
    if(state==JobState::Running&&j.status.state==JobState::Cancelling)return;
    j.status.state=state;j.status.message=message;if(!scene_id.empty()||state!=JobState::Running)j.status.scene=scene_id;
}
bool write_text(const std::filesystem::path &p,const std::string &text) {
    std::ofstream out(p,std::ios::binary|std::ios::trunc);out<<text;return bool(out);
}
std::string read_text(const std::filesystem::path &p) {
    std::ifstream in(p,std::ios::binary);
    return std::string((std::istreambuf_iterator<char>(in)),std::istreambuf_iterator<char>());
}

#ifdef _WIN32
std::wstring wide(const std::string &s){
    if(s.empty())return {};
    const int n=MultiByteToWideChar(CP_UTF8,0,s.data(),int(s.size()),nullptr,0);
    std::wstring w(size_t(n),L'\0');MultiByteToWideChar(CP_UTF8,0,s.data(),int(s.size()),w.data(),n);return w;
}
std::wstring quote(const std::wstring &a){
    if(!a.empty()&&a.find_first_of(L" \t\"")==std::wstring::npos)return a;
    std::wstring o=L"\"";size_t bs=0;
    for(wchar_t c:a){if(c==L'\\'){++bs;continue;}if(c==L'"'){o.append(bs*2+1,L'\\');bs=0;o+=c;continue;}o.append(bs,L'\\');bs=0;o+=c;}
    o.append(bs*2,L'\\');o+=L'"';return o;
}
#endif

// Runs one capture child; returns its exit code (-1 when it could not start, -2 when cancelled).
int run_child(const std::vector<std::string> &args,const std::vector<std::pair<std::string,std::string>> &env,const std::filesystem::path &cancel_file,const std::filesystem::path &log) {
    auto &j=shared();
#ifdef _WIN32
    // The child's environment: this process's, without any GDL_ / RECOMPLAUNCHER variable (the session's own renderer
    // options and launcher mode must not leak into the capture), plus the capture's.
    std::wstring block;
    if(wchar_t *base=GetEnvironmentStringsW()) {
        for(const wchar_t *p=base;*p;p+=std::wcslen(p)+1) {
            std::wstring entry(p);
            std::wstring upper=entry;for(auto &c:upper)c=towupper(c);
            if(upper.rfind(L"GDL_",0)==0||upper.rfind(L"RECOMPLAUNCHER",0)==0)continue;
            block+=entry;block.push_back(L'\0');
        }
        FreeEnvironmentStringsW(base);
    }
    for(const auto &[k,v]:env){block+=wide(k)+L"="+wide(v);block.push_back(L'\0');}
    block.push_back(L'\0');
    std::wstring command;
    for(const auto &a:args){if(!command.empty())command+=L' ';command+=quote(wide(a));}
    // The child's console output goes to a log beside the tasks (diagnosis only).
    SECURITY_ATTRIBUTES sa{sizeof sa,nullptr,TRUE};
    HANDLE out=CreateFileW(log.wstring().c_str(),GENERIC_WRITE,FILE_SHARE_READ,&sa,CREATE_ALWAYS,FILE_ATTRIBUTE_NORMAL,nullptr);
    STARTUPINFOW si{};si.cb=sizeof si;si.dwFlags=STARTF_USESHOWWINDOW;si.wShowWindow=SW_HIDE;
    if(out!=INVALID_HANDLE_VALUE){si.dwFlags|=STARTF_USESTDHANDLES;si.hStdOutput=out;si.hStdError=out;si.hStdInput=nullptr;}
    PROCESS_INFORMATION pi{};
    const std::wstring exe=wide(args.front());
    const BOOL started=CreateProcessW(exe.c_str(),command.data(),nullptr,nullptr,out!=INVALID_HANDLE_VALUE,CREATE_NO_WINDOW|CREATE_UNICODE_ENVIRONMENT|BELOW_NORMAL_PRIORITY_CLASS,
                       block.data(),nullptr,&si,&pi);
    if(out!=INVALID_HANDLE_VALUE)CloseHandle(out);
    if(!started)return -1;
    CloseHandle(pi.hThread);
    {std::lock_guard lock(j.mutex);j.process=pi.hProcess;}
    bool asked=false;auto asked_at=std::chrono::steady_clock::now();
    for(;;){
        if(WaitForSingleObject(pi.hProcess,200)==WAIT_OBJECT_0)break;
        if(j.cancel.load()&&!asked){asked=true;asked_at=std::chrono::steady_clock::now();write_text(cancel_file,"cancel\n");}
        if(asked&&std::chrono::steady_clock::now()-asked_at>std::chrono::seconds(4)){TerminateProcess(pi.hProcess,3);WaitForSingleObject(pi.hProcess,5000);break;}
    }
    DWORD code=0;GetExitCodeProcess(pi.hProcess,&code);
    {std::lock_guard lock(j.mutex);j.process=nullptr;}
    CloseHandle(pi.hProcess);
    return asked?-2:int(code);
#else
    std::vector<std::string> envs;
    for(char **e=environ;e&&*e;++e){std::string s(*e);if(s.rfind("GDL_",0)==0||s.rfind("RECOMPLAUNCHER",0)==0)continue;envs.push_back(s);}
    for(const auto &[k,v]:env)envs.push_back(k+"="+v);
    std::vector<char*> argv,envp;
    for(const auto &a:args)argv.push_back(const_cast<char*>(a.c_str()));argv.push_back(nullptr);
    for(const auto &e:envs)envp.push_back(const_cast<char*>(e.c_str()));envp.push_back(nullptr);
    (void)log;
    pid_t pid=0;
    if(posix_spawn(&pid,args.front().c_str(),nullptr,nullptr,argv.data(),envp.data())!=0)return -1;
    {std::lock_guard lock(j.mutex);j.process=pid;}
    bool asked=false;auto asked_at=std::chrono::steady_clock::now();int status=0;
    for(;;){
        const pid_t r=waitpid(pid,&status,WNOHANG);
        if(r==pid)break;
        if(j.cancel.load()&&!asked){asked=true;asked_at=std::chrono::steady_clock::now();write_text(cancel_file,"cancel\n");}
        if(asked&&std::chrono::steady_clock::now()-asked_at>std::chrono::seconds(4)){kill(pid,SIGKILL);waitpid(pid,&status,0);break;}
        std::this_thread::sleep_for(std::chrono::milliseconds(200));
    }
    {std::lock_guard lock(j.mutex);j.process=0;}
    return asked?-2:(WIFEXITED(status)?WEXITSTATUS(status):-1);
#endif
}

void job_main(JobConfig c) {
    auto &j=shared();
    const auto folder=cache_folder(c.settings_file);
    const std::string version=cache_version(c.build);
    const auto work=folder/"work";
    std::error_code ec;
    std::filesystem::create_directories(work/"root",ec);
    remove_stale(folder,version);
    Manifest m;load_manifest(folder,m);
    if(m.version!=version){m=Manifest{};m.version=version;}
    m.complete=false;
    const Plan plan=make_plan(folder,version,c.hardware);
    m.skipped=plan.skipped;
    save_manifest(folder,m);
    {std::lock_guard lock(j.mutex);j.status.total=int(plan.shots.size());j.status.done=int(plan.shots.size()-pending(plan).size());}
    write_text(work/"none.inputs","GDL_INPUT_REPLAY_V1\n# option preview capture: the auto-player presses the buttons\n");
    bool failed=false;
    for(const std::string &id:pending_scenes(plan)) {
        if(j.cancel.load())break;
        const SceneDef *sc=scene(id);
        set_status(JobState::Running,std::string("Rendering ")+sc->label,id);
        gpu::preview_capture::Tasks t;
        t.scene=id;t.play_fields=sc->play_fields;t.timeout_seconds=sc->timeout_seconds;
        t.crop_x=sc->crop_x;t.crop_y=sc->crop_y;t.crop_w=sc->crop_w;
        t.cancel_file=utf8(work/"cancel");t.progress_file=utf8(work/("progress_"+id+".txt"));
        // Every shot of the level, also those already made: the live pairs depend on order (and on the play before).
        for(const auto &s:plan.shots)if(s.scene==id){
            gpu::preview_capture::Shot shot{utf8(s.file),s.variables,s.ray_tracing};
            if(s.zoom>0){shot.crop_w=s.zoom;shot.crop_x=(1-s.zoom)*0.5;shot.crop_y=std::max(0.0,(1-s.zoom)*0.5-0.1);}
            t.shots.push_back(std::move(shot));
        }
        std::filesystem::remove(work/"cancel",ec);std::filesystem::remove(t.progress_file,ec);
        write_text(work/("tasks_"+id+".txt"),gpu::preview_capture::format_tasks(t));
        write_text(work/("bot_"+id+".json"),sc->autoplay);
        capture_settings(id).save(utf8(work/("settings_"+id+".ini")));
        const int code=run_child(child_arguments(c,work,id),child_environment(work,id),work/"cancel",work/("child_"+id+".log"));
        const std::string progress=read_text(t.progress_file);
        // The child found that this card cannot trace rays: those options get no pictures, with the reason.
        if(const size_t at=progress.find("ray_tracing\t0\t");at!=std::string::npos) {
            const size_t from=at+14,end=progress.find('\n',from);
            const std::string why=progress.substr(from,end==std::string::npos?std::string::npos:end-from);
            Hardware none;none.ray_tracing=0;none.ray_tracing_reason=why;
            for(const auto &o:graphics_options())if(o.needs==OptionNeeds::RayTracing){m.skipped[o.key]=skip_reason(o,none);m.no_change.erase(o.key);}
        }
        // No visible change: both thumbnails exist but hardly differ.
        for(const auto &o:graphics_options()) {
            const Recipe *r=recipe(o.key);
            if(!r||r->kind==Kind::None||id!=r->scene||m.skipped.count(o.key))continue;
            Image a,b;
            const auto fa=folder/thumb_name(o.key,off_value(o),version),fb=folder/thumb_name(o.key,on_value(o),version);
            if(read_png(fa,a)&&read_png(fb,b)) {
                const double share=changed_share(a,b),mean=mean_difference(a,b);
                if(share<kNoChangeShare&&mean<kNoChangeMean){char text[64];std::snprintf(text,sizeof text,"%.4f%% of pixels changed",share*100);m.no_change[o.key]=text;}
                else m.no_change.erase(o.key);
                m.failed.erase(o.key);
            }else if(code==0)m.failed[o.key]="not captured";
        }
        if(code==-2)break;
        if(code!=0){failed=true;m.failed["scene:"+id]=code==-1?"could not start the game":code==4?"the sample level was not reached":"capture stopped (exit "+std::to_string(code)+")";}
        if(code==0&&progress.find("done")==std::string::npos)failed=true;
        for(const auto &s:pending(plan))if(s.scene==id&&!m.skipped.count(s.option))failed=true;
        save_manifest(folder,m);
        j.generation.fetch_add(1);
        {std::lock_guard lock(j.mutex);j.status.done=int(plan.shots.size()-pending(plan).size());}
    }
    const bool cancelled=j.cancel.load();
    m.complete=!cancelled&&!failed&&pending(plan).empty();
    save_manifest(folder,m);
    j.generation.fetch_add(1);
    for(const char *name:{"cancel","preview_tmp.ppm"})std::filesystem::remove(work/name,ec);
    set_status(cancelled?JobState::Cancelled:failed?JobState::Failed:JobState::Finished,
               cancelled?"Preview generation paused; Generate resumes it":failed?"Some preview images could not be made":"Preview images ready");
}
}

bool start_job(const JobConfig &config,std::string *error) {
    auto &j=shared();
    {
        std::lock_guard lock(j.mutex);
        if(j.status.state==JobState::Running||j.status.state==JobState::Cancelling){if(error)*error="already running";return false;}
    }
    if(config.executable.empty()){if(error)*error="the game executable is not known";return false;}
    if(j.thread.joinable())j.thread.join();
    j.cancel.store(false);
    {std::lock_guard lock(j.mutex);j.status=JobStatus{};j.status.state=JobState::Running;j.status.message="Starting";}
    // An exception out of the worker (an unwritable folder, a failed settings save) would end the whole game: report it as a failed job.
    j.thread=std::thread([config]{
        try{job_main(config);}
        catch(const std::exception &e){
            set_status(JobState::Failed,std::string("Preview generation stopped: ")+e.what());
            shared().generation.fetch_add(1);
        }
    });
    return true;
}
void cancel_job() {
    auto &j=shared();
    std::lock_guard lock(j.mutex);
    if(j.status.state==JobState::Running){j.cancel.store(true);j.status.state=JobState::Cancelling;j.status.message="Stopping";}
}
JobStatus job_status() {
    auto &j=shared();std::lock_guard lock(j.mutex);return j.status;
}
unsigned job_generation(){return shared().generation.load();}

}
