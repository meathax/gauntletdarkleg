#include "import_screen.h"
#include "layout.h"
#include "menu_theme.h"
#include "pc_menu.h"
#include "players_screen.h"
#include "ui.h"
#include "../user_data_path.h"
#include <SDL3/SDL.h>
#include <imgui.h>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <iostream>
#include <iterator>
namespace gdl {
namespace theme=menu_theme;
namespace L=ui_layout;
namespace {
std::string u8(const std::filesystem::path &p){return import::path_text(p);}
std::filesystem::path from_u8(const std::string &s){return import::text_path(s);}
// File dialog results arrive on any thread, possibly after the screen is gone.
struct Mailbox {std::mutex mutex;std::string zip,disk;bool zip_new=false,disk_new=false;};
std::shared_ptr<Mailbox> &mailbox(){static auto box=std::make_shared<Mailbox>();return box;}
struct DialogRequest {std::shared_ptr<Mailbox> box;bool roms;};
void SDLCALL dialog_done(void *user,const char *const *files,int){
    std::unique_ptr<DialogRequest> request(static_cast<DialogRequest*>(user));
    if(!files||!files[0])return; // error or cancelled
    std::lock_guard lock(request->box->mutex);
    if(request->roms){request->box->zip=files[0];request->box->zip_new=true;}
    else{request->box->disk=files[0];request->box->disk_new=true;}
}
std::string lower(std::string v){std::transform(v.begin(),v.end(),v.begin(),[](unsigned char c){return char(std::tolower(c));});return v;}
// The steps shown while installing, and which import stage belongs to each.
int stage_rank(import::Stage s){
    switch(s){
    case import::Stage::CheckingRoms:return 0;case import::Stage::CheckingDisk:case import::Stage::Hashing:return 1;
    case import::Stage::Decompressing:case import::Stage::Copying:return 2;case import::Stage::Extracting:return 3;
    case import::Stage::Writing:return 4;case import::Stage::Done:return 5;default:return -1;
    }
}
const char *const step_titles[]={"Welcome","Game files","Installing","Ready"};
}

ImportScreen::ImportScreen(Mode mode,std::filesystem::path data_folder,void *window):mode_(mode),folder_(std::move(data_folder)),window_(window){
    step_=Step::Files;
    // Diagnostics: GDL_IMPORT_TEST_PICK="ZIP|DISK" fills both choices; GDL_IMPORT_TEST_START=1 starts at once.
    if(const char *pick=std::getenv("GDL_IMPORT_TEST_PICK")){
        const std::string v=pick;const auto bar=v.find('|');
        if(bar!=std::string::npos)choose(v.substr(0,bar),v.substr(bar+1));
        if(const char *s=std::getenv("GDL_IMPORT_TEST_COPY"))copy_raw_=std::string(s)=="1";
        if(const char *s=std::getenv("GDL_IMPORT_TEST_START"))if(std::string(s)=="1")start();
    }else if(!std::getenv("GDL_IMPORT_NO_AUTODETECT"))auto_detect();
}
ImportScreen::~ImportScreen(){progress_.cancel=true;if(worker_.joinable())worker_.join();}
void ImportScreen::choose(const std::string &rom_zip,const std::string &disk){if(!rom_zip.empty())set_zip(rom_zip);if(!disk.empty())set_disk(disk);}
void ImportScreen::set_zip(const std::string &path){
    zip_=path;zip_ok_=false;zip_note_="Checking...";
    // The ROM set is small: check it at once on a worker (the result arrives while the screen draws).
    auto state=std::make_shared<std::atomic<int>>(0);auto text=std::make_shared<std::string>();auto mutex=std::make_shared<std::mutex>();
    zip_check_=state;zip_check_text_=text;zip_check_mutex_=mutex;
    std::thread([state,text,mutex,file=from_u8(path)]{
        try{import::verify_rom_set(file);std::lock_guard l(*mutex);*text="ROM set checked";state->store(1);}
        catch(const std::exception &e){std::lock_guard l(*mutex);*text=e.what();state->store(2);}
    }).detach();
}
void ImportScreen::set_disk(const std::string &path){
    disk_=path;
    const std::string kind=import::disk_kind(from_u8(path));
    disk_ok_=kind=="CHD"||kind=="raw";
    disk_note_=kind=="CHD"?"CHD image: unpacked into the data folder once (3.2 GB free space)":
               kind=="raw"?(copy_raw_?"Raw image: copied into the data folder (3.2 GB)":"Raw image: used where it is (keep the file there)"):
               "Not a CHD or raw hard disk image";
}
void ImportScreen::auto_detect(){
    // Common places for a MAME set: this folder, roms/ beside it, the user's Downloads, Documents and
    // Desktop, and the usual MAME folders. The first gauntdl.zip and gauntdl.chd (or a raw image) win.
    std::vector<std::filesystem::path> dirs;std::error_code ec;
    const auto cwd=std::filesystem::current_path(ec);
    if(!ec){dirs.push_back(cwd);dirs.push_back(cwd/"roms");}
    if(const char *base=SDL_GetBasePath()){const auto b=from_u8(base);dirs.push_back(b);dirs.push_back(b/"roms");}
    if(const auto h=gdl::env_path("USERPROFILE");!h.empty()){   // wide environment: a non-ASCII profile path must resolve
        for(const char *sub:{"Downloads","Documents","Desktop","mame/roms","MAME/roms","Documents/mame/roms"})dirs.push_back(h/sub);
    }
    for(const char *root:{"C:/MAME/roms","D:/MAME/roms","C:/Emulators/MAME/roms","D:/Emulators/MAME/roms"})dirs.push_back(root);
    std::string zip,disk;
    for(const auto &d:dirs){
        if(zip.empty()&&std::filesystem::is_regular_file(d/"gauntdl.zip",ec))zip=u8(d/"gauntdl.zip");
        if(disk.empty())for(const auto &name:{d/"gauntdl"/"gauntdl.chd",d/"gauntdl.chd",d/"gauntdl.img",d/"gauntdl"/"gauntdl.img"})
            if(std::filesystem::is_regular_file(name,ec)){disk=u8(name);break;}
    }
    if(!zip.empty())set_zip(zip);
    if(!disk.empty())set_disk(disk);
    if(!zip.empty()||!disk.empty())std::cout<<"Setup: found "<<(zip.empty()?"":zip)<<(zip.empty()||disk.empty()?"":" and ")<<(disk.empty()?"":disk)<<std::endl;
}
void ImportScreen::start(){
    if(running_||zip_.empty()||disk_.empty())return;
    if(worker_.joinable())worker_.join();
    progress_.cancel=false;progress_.finished=false;progress_.set_error("");progress_.stage=int(import::Stage::CheckingRoms);
    running_=true;step_=Step::Installing;
    max_rank_=-1;   // a second try: the step that fails now is marked, not the furthest one an earlier try reached
    std::cout<<"Import: started (ROM set "<<zip_<<", disk "<<disk_<<")"<<std::endl;
    worker_=std::thread([this,zip=zip_,disk=disk_,copy=copy_raw_]{
        try{
            import::Options o;o.copy_raw=copy;result_=import::import_game_data(folder_,from_u8(zip),from_u8(disk),progress_,o);
        }
        catch(const std::exception& e){if(!progress_.finished.load()){progress_.set_error(e.what());progress_.stage=int(import::Stage::Failed);progress_.finished=true;}}
    });
}
void ImportScreen::finish_worker(){
    if(!running_||!progress_.finished.load())return;
    worker_.join();running_=false;
    const auto s=stage();
    if(s==import::Stage::Done){succeeded_=true;finished_at_=ImGui::GetTime();step_=Step::Ready;focus_frames_=0;std::cout<<"Import: done ("<<u8(result_.disk_image)<<")"<<std::endl;}
    else std::cout<<"Import: "<<(s==import::Stage::Cancelled?"cancelled":"failed")<<": "<<progress_.error()<<std::endl;
}
void ImportScreen::open_dialog(bool roms){
    static const SDL_DialogFileFilter rom_filters[]={{"MAME ROM set (gauntdl.zip)","zip"},{"All files","*"}};
    static const SDL_DialogFileFilter disk_filters[]={{"Hard disk (CHD or raw image)","chd;img;raw;bin;hdd"},{"All files","*"}};
    auto *request=new DialogRequest{mailbox(),roms};
    SDL_ShowOpenFileDialog(dialog_done,request,static_cast<SDL_Window*>(window_),roms?rom_filters:disk_filters,2,nullptr,false);
}
void ImportScreen::go(Step step){step_=step;focus_frames_=0;}
void ImportScreen::back(){
    switch(step_){
    case Step::Welcome:exit_=true;done_=true;break;
    case Step::Files:exit_=mode_==Mode::FirstRun;done_=true;break;
    case Step::Installing:if(running_)progress_.cancel=true;else{if(mode_==Mode::FirstRun)exit_=true;done_=true;}break;
    case Step::Ready:break;
    }
}
bool ImportScreen::process_event(const SDL_Event &event){
    if(event.type==SDL_EVENT_DROP_FILE&&event.drop.data&&!running_){
        // Drag and drop: a .zip is the ROM set, anything else the disk.
        const std::string path=event.drop.data,low=lower(path);
        if(low.size()>4&&low.compare(low.size()-4,4,".zip")==0)set_zip(path);else set_disk(path);
        if(step_==Step::Welcome)go(Step::Files);
        return true;
    }
    if((event.type==SDL_EVENT_KEY_DOWN&&event.key.scancode==SDL_SCANCODE_ESCAPE&&!event.key.repeat)||
       (event.type==SDL_EVENT_GAMEPAD_BUTTON_DOWN&&event.gbutton.button==SDL_GAMEPAD_BUTTON_EAST)){
        back();return true;
    }
    return false;
}
void ImportScreen::show_for_test(const std::string &name){
    test_view_=true;
    zip_="C:/Users/Player/Downloads/gauntdl.zip";zip_ok_=true;zip_note_="ROM set checked";
    disk_="C:/Users/Player/Downloads/gauntdl/gauntdl.chd";disk_ok_=true;disk_note_="CHD image: unpacked into the data folder once (3.2 GB free space)";
    if(name=="welcome")step_=Step::Welcome;
    else if(name=="files")step_=Step::Files;
    else if(name=="files_empty"){step_=Step::Files;zip_.clear();disk_.clear();zip_note_.clear();disk_note_.clear();zip_ok_=disk_ok_=false;}
    else if(name=="installing"){step_=Step::Installing;running_=true;progress_.stage=int(import::Stage::Decompressing);progress_.total=3221225472ull;progress_.done=1395864371ull;progress_.set_message("gauntdl.chd");}
    else if(name=="error"){step_=Step::Installing;progress_.stage=int(import::Stage::Failed);max_rank_=1;progress_.set_error("gauntdl.chd is not the Gauntlet Dark Legacy 2.52 disk: its SHA-1 is 0123... (expected ba3af481...). Choose the right file.");}
    else if(name=="ready"){step_=Step::Ready;succeeded_=true;}
}
void ImportScreen::draw(float ui_scale){
    if(!running_){std::lock_guard lock(mailbox()->mutex);auto &b=*mailbox();if(b.zip_new){set_zip(b.zip);b.zip_new=false;}if(b.disk_new){set_disk(b.disk);b.disk_new=false;}}
    if(zip_check_&&zip_check_->load()!=0){std::lock_guard l(*zip_check_mutex_);zip_ok_=zip_check_->load()==1;zip_note_=*zip_check_text_;zip_check_.reset();}
    if(!test_view_)finish_worker();
    // Success proceeds into the game automatically; re-import closes back to its menu.
    if(succeeded_&&!test_view_&&ImGui::GetTime()-finished_at_>1.0)done_=true;
    const ImVec2 display=ImGui::GetIO().DisplaySize;
    if(display.x<=0||display.y<=0)return;
    theme::ensure_loaded(mode_==Mode::Reimport?pc_menu_host_info().disk_image:std::string());
    theme::apply();ui::set_dark(true);
    const float s=L::scale_for(display,ui_scale);
    ui::apply_style(s);ui::begin_frame(ImGui::GetIO().DeltaTime);
    const auto &c=ui::palette();
    L::begin((std::string("setup:")+step_titles[int(step_)]).c_str(),display);
    L::backdrop(ImGui::GetBackgroundDrawList(),display,mode_==Mode::FirstRun?255:235);
    const L::Frame f=L::make_frame(display,s,64,56);
    const ImRect head=L::column(f.header,860,s),body=L::column(f.body,860,s),foot=L::column(f.footer,860,s);
    L::region("header",head);L::region("body",body);L::region("footer",foot);
    ImGui::SetNextWindowPos(ImVec2(0,0));ImGui::SetNextWindowSize(display);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding,ImVec2(0,0));
    ImGui::Begin("##gdl_setup",nullptr,ImGuiWindowFlags_NoDecoration|ImGuiWindowFlags_NoBackground|ImGuiWindowFlags_NoSavedSettings|ImGuiWindowFlags_NoMove|ImGuiWindowFlags_NoScrollbar|ImGuiWindowFlags_NoScrollWithMouse);
    ImDrawList *list=ImGui::GetWindowDrawList();
    // ---- Header: the steps, the current one in gold.
    {
        const Step visible_steps[]={Step::Files,Step::Installing,Step::Ready};
        const float px=std::round(30*s);
        const char *heading=mode_==Mode::FirstRun?"Set up your game":"Set up game files";
        L::title(list,"header","title",head.Min,heading,px,c.text,head.GetWidth()*0.45f);
        float total=0;std::vector<float> widths;
        for(size_t i=0;i<std::size(visible_steps);++i){const std::string t=std::to_string(i+1)+"  "+step_titles[int(visible_steps[i])];widths.push_back(ui::text_size(t.c_str(),ui::Font::Semibold,ui::size::kDetail+0.5f).x);total+=widths.back();}
        const float gap=std::round(22*s);total+=gap*float(widths.size()-1);
        float x=head.Max.x-total;
        const float y=head.Min.y+std::round(px*0.35f);
        const float title_w=theme::title_font()->CalcTextSizeA(px,FLT_MAX,0,heading).x+std::round(24*s);
        auto visible_index=[&]{
            for(size_t i=0;i<std::size(visible_steps);++i)if(visible_steps[i]==step_)return int(i);
            return 1;
        }();
        if(total>head.GetWidth()-title_w){
            const std::string t="Step "+std::to_string(visible_index+1)+" of "+std::to_string(std::size(visible_steps))+":  "+step_titles[int(step_)];
            const ImVec2 e=ui::text_size(t.c_str(),ui::Font::Semibold,ui::size::kDetail+0.5f);
            L::text(list,"header","step",ImVec2(head.Max.x-std::min(e.x,head.GetWidth()-title_w),y),t,ui::Font::Semibold,ui::size::kDetail+0.5f,c.accent,head.GetWidth()-title_w);
        }else for(size_t i=0;i<std::size(visible_steps);++i){
            const auto shown=visible_steps[i];
            const std::string t=std::to_string(i+1)+"  "+step_titles[int(shown)];
            const bool now=step_==shown,past=visible_index>int(i);
            const ImVec2 e=L::text(list,"header","step:"+std::string(step_titles[int(shown)]),ImVec2(x,y),t,ui::Font::Semibold,ui::size::kDetail+0.5f,now?c.accent:past?c.secondary:c.tertiary);
            if(now)list->AddRectFilled(ImVec2(x,y+e.y+std::round(4*s)),ImVec2(x+e.x,y+e.y+std::round(6*s)),c.accent);
            x+=e.x+gap;
        }
        L::rule(list,head.Min.x,head.Max.x,head.Max.y-1,0.35f);
    }
    // ---- Body.
    const float w=body.GetWidth();
    float y=body.Min.y+std::round(24*s);
    auto para=[&](const std::string &id,const std::string &text,ImU32 color,float size=ui::size::kBody,ui::Font font=ui::Font::Regular){
        const ImVec2 e=ui::text_size(text.c_str(),font,size,w);
        ImGui::SetCursorScreenPos(ImVec2(body.Min.x,y));
        ui::text(text.c_str(),font,size,color,w);
        L::item("body",id,ImRect(ImVec2(body.Min.x,y),ImVec2(body.Min.x+std::min(e.x,w),y+e.y)),std::min(e.x,w),w);
        y+=e.y+std::round(14*s);
    };
    auto heading=[&](const std::string &id,const char *text){
        const float px=std::round(28*s);
        const ImVec2 e=L::title(list,"body",id,ImVec2(body.Min.x,y),text,px,c.accent,w);
        y+=e.y+std::round(14*s);
    };
    // A file row: label and its check at the left, the path under it, Choose at the right.
    auto file_row=[&](const char *label,const std::string &path,const std::string &note,bool ok,bool roms,float left,float row_w){
        const float bw=112.0f;
        ImGui::SetCursorScreenPos(ImVec2(left+row_w-ui::px(bw),y+std::round(4*s)));
        if(ui::button(roms?"Choose...##roms":"Choose...##disk",ui::Kind::Secondary,bw,!running_))open_dialog(roms);
        L::last_item("body",std::string("choose:")+label);
        const float room=std::max(1.0f,row_w-ui::px(bw)-std::round(14*s)); // never 0 or less: that would mean no limit
        const ImVec2 e=L::text(list,"body",std::string("file:")+label,ImVec2(left,y),label,ui::Font::Semibold,ui::size::kBody,c.text,room);
        float ly=y+e.y+std::round(6*s);
        const std::string shown=path.empty()?std::string("Not chosen: use Choose, or drop the file on this window"):ui::fit_start(path,ui::Font::Regular,ui::size::kDetail+0.5f,room);
        const ImVec2 pe=L::text(list,"body",std::string("path:")+label,ImVec2(left,ly),shown,ui::Font::Regular,ui::size::kDetail+0.5f,path.empty()?c.tertiary:c.secondary,room);
        ly+=pe.y+std::round(4*s);
        if(!note.empty()){
            const ImU32 col=ok?c.success:(note=="Checking..."?c.secondary:c.danger);
            const float mark=std::round(ui::px(ui::size::kDetail)*0.9f);
            if(ok)ui::check_mark(ImVec2(left+mark*0.5f,ly+mark*0.6f),mark,col);
            else if(note!="Checking...")ui::cross_mark(ImVec2(left+mark*0.5f,ly+mark*0.6f),mark,col);
            const ImVec2 ne=L::text(list,"body",std::string("note:")+label,ImVec2(left+mark+std::round(8*s),ly),note,ui::Font::Regular,ui::size::kDetail+0.5f,col,std::max(1.0f,room-mark-8*s));
            ly+=ne.y;
        }
        y=std::max(ly,y+ui::px(36))+std::round(22*s);
    };
    // Footer buttons, right-aligned: [secondary] [primary]. Returns which was pressed (0 none, 1 secondary, 2 primary).
    int pressed=0;
    auto buttons=[&](const char *secondary,const char *primary,bool primary_enabled){
        const float bw=170.0f,bh=38.0f,gap=std::round(10*s);
        float x=foot.Max.x-ui::px(bw);
        const float by=foot.Min.y+std::round((foot.GetHeight()-ui::px(bh))*0.5f);
        if(primary){
            ImGui::SetCursorScreenPos(ImVec2(x,by));
            if(focus_frames_<2)ImGui::SetKeyboardFocusHere();
            if(ui::button(primary,ui::Kind::Primary,bw,primary_enabled,bh))pressed=2;
            L::last_item("footer",std::string("button:")+primary);
            x-=ui::px(bw)+gap;
        }
        if(secondary){
            ImGui::SetCursorScreenPos(ImVec2(x,by));
            if(ui::button(secondary,ui::Kind::Secondary,bw,true,bh))pressed=1;
            L::last_item("footer",std::string("button:")+secondary);
            x-=gap;
        }
        return x;
    };
    float prompts_room=foot.GetWidth();
    switch(step_){
    case Step::Welcome:{
        y+=std::round(10*s);
        const theme::Image logo=theme::image(theme::Art::Logo);
        if(logo.valid){
            const float h=std::min(body.GetHeight()*0.30f,std::round(200*s)),lw=h*logo.width/logo.height;
            theme::draw_image(list,logo,ImVec2(body.Min.x,y),ImVec2(body.Min.x+lw,y+h));
            L::item("body","logo",ImRect(ImVec2(body.Min.x,y),ImVec2(body.Min.x+lw,y+h)));
            y+=h+std::round(18*s);
        }
        heading("welcome","Welcome to Gauntlet Dark Legacy");
        para("intro","This PC version runs the arcade game from your own copy of its files. Setup takes a few steps: choose your MAME ROM set and hard disk image, and wait while everything is checked and installed.",c.text);
        para("note","Nothing is downloaded and no game files come with this program. You only do this once.",c.secondary,ui::size::kDetail+0.5f);
        prompts_room=buttons(nullptr,"Start setup",true)-foot.Min.x;
        if(pressed==2)go(Step::Files);
        break;
    }
    case Step::Files:{
        heading("files","Choose two files");
        para("filesintro","Select your MAME ROM set and Gauntlet Dark Legacy CHD. Common MAME and user folders are checked automatically.",c.secondary,ui::size::kDetail+0.5f);
        y+=std::round(6*s);
        const float file_gap=std::round(16*s),file_w=(w-file_gap)*0.5f,file_y=y;
        file_row("ROM set (gauntdl.zip)",zip_,zip_note_,zip_ok_,true,body.Min.x,file_w);
        const float rom_bottom=y;
        y=file_y;
        file_row("Hard disk (gauntdl.chd)",disk_,disk_note_,disk_ok_,false,body.Min.x+file_w+file_gap,file_w);
        y=std::max(y,rom_bottom);
        if(disk_ok_&&import::disk_kind(from_u8(disk_))=="raw"){
            ImGui::SetCursorScreenPos(ImVec2(body.Min.x,y));
            if(ui::toggle("##copyraw",copy_raw_)){copy_raw_=!copy_raw_;set_disk(disk_);}
            ImGui::SameLine(0,std::round(10*s));
            ui::text("Copy the raw image into the data folder (then the original can be moved)",ui::Font::Regular,ui::size::kDetail+0.5f,c.secondary,w*0.8f);
            y+=ui::px(34);
        }
        const bool ready=!zip_.empty()&&!disk_.empty()&&disk_ok_&&(zip_ok_||zip_note_=="Checking...");
        prompts_room=buttons(nullptr,"Accept & install",ready)-foot.Min.x;
        if(pressed==2)start();
        break;
    }
    case Step::Installing:{
        const auto st=stage();
        const bool failed=!running_&&(st==import::Stage::Failed||st==import::Stage::Cancelled);
        heading("installing",failed?(st==import::Stage::Cancelled?"Cancelled":"These files cannot be used"):"Installing");
        const bool chd=test_view_?disk_note_.rfind("CHD",0)==0:import::disk_kind(from_u8(disk_))=="CHD";
        struct Item{const char *text;bool shown;};
        const Item steps[]={{"Check the ROM set",true},{"Check the disk image",true},{chd?"Unpack the disk image":"Copy the disk image",chd||copy_raw_},
                            {"Read the game program",true},{"Save",true}};
        const int rank=stage_rank(st);
        int failed_rank=-1;
        if(running_)max_rank_=std::max(max_rank_,rank);
        if(failed){failed_rank=0;for(int i=0;i<5;++i)if(steps[i].shown&&i<=std::max(0,max_rank_))failed_rank=i;}
        const float mark=std::round(ui::px(ui::size::kBody)*0.85f);
        for(int i=0;i<5;++i){
            if(!steps[i].shown)continue;
            const bool past=rank>i||st==import::Stage::Done,now=rank==i&&running_;
            const bool bad=failed&&i==failed_rank;
            const ImU32 col=bad?c.danger:past?c.success:now?c.accent:c.tertiary;
            const ImVec2 m(body.Min.x+mark*0.5f,y+mark*0.6f);
            if(past)ui::check_mark(m,mark,col);else if(bad)ui::cross_mark(m,mark,col);else if(now)ui::spinner(m,mark*0.45f,col);
            else list->AddCircle(m,mark*0.3f,col,12,std::max(1.0f,s));
            const ImVec2 e=L::text(list,"body",std::string("stage:")+steps[i].text,ImVec2(body.Min.x+mark+std::round(12*s),y),steps[i].text,ui::Font::Semibold,ui::size::kBody,now?c.text:col,w-mark-12*s);
            y+=e.y+std::round(12*s);
        }
        y+=std::round(8*s);
        if(running_){
            const uint64_t total=progress_.total.load(),done=progress_.done.load();
            const float fraction=total?float(double(done)/double(total)):0.0f;
            char detail[160]="";
            if(total)std::snprintf(detail,sizeof detail,"%.0f%%   %.2f of %.2f GB",fraction*100.0,double(done)/1e9,double(total)/1e9);
            else std::snprintf(detail,sizeof detail,"%s",progress_.message().c_str());
            ImGui::SetCursorScreenPos(ImVec2(body.Min.x,y));
            ui::progress_bar(ImGui::GetID("##importprogress"),total?fraction:0.0f,w/ui::scale(),10);
            L::item("body","progress",ImRect(ImVec2(body.Min.x,y),ImVec2(body.Max.x,y+ui::px(10))));
            y+=ui::px(10)+std::round(10*s);
            L::text(list,"body","progressdetail",ImVec2(body.Min.x,y),detail,ui::Font::Regular,ui::size::kDetail+0.5f,c.secondary,w);
            prompts_room=foot.Max.x-foot.Min.x;
        }else if(failed){
            para("error",progress_.error(),c.text,ui::size::kDetail+0.5f);
            prompts_room=buttons(nullptr,"Choose files",true)-foot.Min.x;
            if(pressed==2)go(Step::Files);
        }
        break;
    }
    case Step::Ready:{
        heading("ready","Ready");
        para("readytext",mode_==Mode::FirstRun?"Everything is installed. Starting the game...":"The game uses these files from its next start.",c.text);
        para("controlsnote","Change the controls, picture and sound any time in Options. F1 (or both sticks pressed in) opens them from anywhere.",c.secondary,ui::size::kDetail+0.5f);
        prompts_room=buttons(nullptr,mode_==Mode::FirstRun?"Play":"Close",true)-foot.Min.x;
        if(pressed==2)done_=true;
        break;
    }
    }
    ++focus_frames_;
    // ---- Prompts at the left of the footer (never under the buttons).
    L::Device d=L::current_device();
    // B / Escape: the step's way back (Exit on the welcome, Cancel while installing); also a mouse target.
    std::vector<L::Prompt> prompts;
    if(!(step_==Step::Installing&&running_))prompts.push_back({theme::Prompt::Confirm,-1,"Enter",nullptr,"Select"});
    const bool failed_now=step_==Step::Installing&&!running_;
    const char *back_label=step_==Step::Welcome?"Exit":step_==Step::Installing?(running_?"Cancel":(mode_==Mode::FirstRun?"Exit":"Close")):step_==Step::Ready?nullptr:(step_==Step::Files?(mode_==Mode::Reimport?"Close":"Exit"):"Back");
    (void)failed_now;
    if(back_label)prompts.push_back({theme::Prompt::Back,-1,"Esc",nullptr,back_label});
    const float ph=std::round(24*s);
    std::vector<ImRect> rects;
    L::prompts(list,ImVec2(foot.Min.x,foot.Min.y+std::round((foot.GetHeight()-ph)*0.5f)),ph,std::max(0.0f,prompts_room-std::round(20*s)),prompts,d,false,&rects);
    if(const int clicked=L::prompt_clicks(rects);clicked>=0&&prompts[size_t(clicked)].glyph==theme::Prompt::Back)back();
    L::rule(list,foot.Min.x,foot.Max.x,foot.Min.y,0.35f);
    ImGui::End();ImGui::PopStyleVar();
    L::end();
}

// ---- Layout gallery registration (GDL_UI_GALLERY=setup_<step> or players): see pc_menu.h.
namespace {
bool gallery(const std::string &name,float ui_scale){
    if(name.rfind("setup_",0)==0){
        static std::unique_ptr<ImportScreen> screen;
        if(!screen){
            ImportScreen::Mode mode=name=="setup_reimport"?ImportScreen::Mode::Reimport:ImportScreen::Mode::FirstRun;
            screen=std::make_unique<ImportScreen>(mode,std::filesystem::temp_directory_path()/"gdl_gallery_unused",nullptr);
            screen->show_for_test(name=="setup_reimport"?std::string("files"):name.substr(6));
        }
        screen->draw(ui_scale);
        return true;
    }
    if(name=="players"){
        static std::unique_ptr<PlayersScreen> screen;
        static const std::vector<PlayersScreenPad> pads={{1001,"pad-a","Xbox Wireless Controller","Xbox"},{1002,"pad-b","DualSense Wireless Controller","PlayStation"}};
        if(!screen){
            screen=std::make_unique<PlayersScreen>([]{return pads;},[](const std::array<std::string,4>&){},std::array<std::string,4>{"W A S D, J K L","Arrows, keypad 1 2 3","",""});
            for(const auto &p:pads){SDL_Event e{};e.type=SDL_EVENT_GAMEPAD_BUTTON_DOWN;e.gbutton.which=p.instance_id;e.gbutton.button=SDL_GAMEPAD_BUTTON_SOUTH;screen->process_event(e);}
        }
        screen->draw(ui_scale);
        return true;
    }
    return false;
}
struct GalleryRegistration {GalleryRegistration(){set_ui_gallery_hook(gallery);}} gallery_registration;
}
}
