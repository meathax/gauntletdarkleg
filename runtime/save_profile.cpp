// The single save: see save_profile.h and docs/save_game.md.
#include "save_profile.h"
#include "save_health.h"
#include "save_writer.h"
#include <algorithm>
#include <array>
#include <atomic>
#include <charconv>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iomanip>
#include <locale>
#include <mutex>
#include <random>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string_view>
#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include "move_file_retry.h"
#include <io.h>
#else
#include <unistd.h>
#endif

namespace gdl::profile {
namespace {
std::mutex mutex;                // the save in memory; never held by the background writer
std::filesystem::path save_folder;
std::vector<Hero> rows;
std::string last_name;
std::set<std::string> retired;   // "INI CODE" of deleted heroes: their passports stay on the disk, never handed out again
std::atomic<uint64_t> changes{1};   // read every UI tick without the mutex (a save write may hold it)
// Which state is on the disk. Every change takes the next `version`; `written` is set only once that version's file has
// replaced profile.txt, so "unsaved" lasts until the write has succeeded, whichever thread made it.
std::atomic<uint64_t> version{0},written{0};
bool unsaved(){return written.load(std::memory_order_acquire)!=version.load(std::memory_order_acquire);}
// One file operation at a time. Lock order: mutex, then disk_mutex. A queued older state finds written >= its own
// version and does nothing, so a background write can never land on top of a newer synchronous one.
std::mutex disk_mutex;
bool backup_primary=false;       // profile.txt is a good file worth keeping as profile.txt.bak (disk_mutex)
bool failure_told=false;         // disk_mutex
// Its own writer: the results of SaveWriter::get() belong to the arcade's save files (main.cpp, PlaySaves::pump).
// Function static, so it is destroyed (after finishing its queue) before the state above.
SaveWriter &writer(){static SaveWriter w;return w;}

uint64_t now_seconds(){return uint64_t(std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count());}
std::string hex(const std::vector<uint8_t> &b){
    static const char *d="0123456789ABCDEF";std::string s;s.reserve(b.size()*2);
    for(const uint8_t v:b){s+=d[v>>4];s+=d[v&15];}
    return s;
}
std::vector<uint8_t> unhex(const std::string &s){
    std::vector<uint8_t> out;
    auto nib=[](char c)->int{return c>='0'&&c<='9'?c-'0':c>='A'&&c<='F'?c-'A'+10:c>='a'&&c<='f'?c-'a'+10:-1;};
    if(s.size()%2)return {};
    for(size_t i=0;i<s.size();i+=2){const int a=nib(s[i]),b=nib(s[i+1]);if(a<0||b<0)return {};out.push_back(uint8_t(a*16+b));}
    return out;
}
std::filesystem::path file(){return save_folder.empty()?std::filesystem::path():save_folder/"profile.txt";}
// A comment keeps version 1 readable by older builds. Cover the complete roster,
// including retired keys, so truncation at a line boundary is detectable too.
uint64_t checksum(const std::string &body){
    uint64_t hash=14695981039346656037ull;
    for(unsigned char c:body)hash=(hash^c)*1099511628211ull;
    return hash;
}
constexpr float kMinCameraZoom=0.25f,kMaxCameraZoom=4.0f;
float sanitize_zoom(float z){
    if(!std::isfinite(z)||!(z>0.0f))return 1.0f;
    z=std::clamp(z,kMinCameraZoom,kMaxCameraZoom);
    return std::fabs(z-1.0f)<5e-4f?1.0f:z;
}
std::string contents_locked(){
    std::ostringstream out;
    // from_chars reads plain decimal timestamps regardless of the UI locale.
    out.imbue(std::locale::classic());
    if(!last_name.empty())out<<"last\t"<<last_name<<'\n';
    for(const auto &h:rows){
        out<<"hero\t"<<h.name<<'\t'<<h.initials<<'\t'<<h.code<<'\t'<<h.created<<'\t'<<h.used<<'\t'<<(h.pending?1:0)<<'\t'<<(h.block.empty()?std::string("-"):hex(h.block))<<'\n';
        if(std::fabs(h.camera_zoom-1.0f)>=5e-4f)
            out<<"# camera\t"<<h.name<<'\t'<<std::fixed<<std::setprecision(4)<<h.camera_zoom<<'\n';
    }
    for(const auto &r:retired)out<<"retired\t"<<r<<'\n';
    const auto body=out.str();
    return "gdl-profile 1\n# fnv1a64 "+std::to_string(checksum(body))+"\n"+body;
}
bool replace_file(const std::filesystem::path &from,const std::filesystem::path &to,std::error_code &ec){
    ec.clear();
#ifdef _WIN32
    // A virus scanner or the indexer may hold a file just written for a moment.
    if(!move_file_retrying(from.c_str(),to.c_str(),MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH))
        ec=std::error_code(int(GetLastError()),std::system_category());
#else
    std::filesystem::rename(from,to,ec);
#endif
    return !ec;
}
// On the disk, not only in the system's cache: a power cut after the replacement must not leave an empty file.
bool write_through(const std::filesystem::path &path,const std::string &text){
#ifdef _WIN32
    std::FILE *f=_wfopen(path.c_str(),L"wb");
#else
    std::FILE *f=std::fopen(path.c_str(),"wb");
#endif
    if(!f)return false;
    bool ok=std::fwrite(text.data(),1,text.size(),f)==text.size()&&std::fflush(f)==0;
#ifdef _WIN32
    ok=ok&&_commit(_fileno(f))==0;
#else
    ok=ok&&fsync(fileno(f))==0;
#endif
    return std::fclose(f)==0&&ok;
}
bool replace_profile(const std::filesystem::path &path,const std::string &text){   // disk_mutex held
    std::error_code ec;
    std::filesystem::create_directories(path.parent_path(),ec);
    auto tmp=path;tmp+=".tmp";
    if(!write_through(tmp,text)){if(std::filesystem::is_regular_file(tmp,ec))std::filesystem::remove(tmp,ec);return false;}
    // A failed replacement must leave both the original and any recovery copy intact.
    if(backup_primary){
        auto bak=path;bak+=".bak";
        auto stage=bak;stage+=".tmp";
        std::filesystem::copy_file(path,stage,std::filesystem::copy_options::overwrite_existing,ec);
        if(!ec)replace_file(stage,bak,ec);
        if(ec)std::fprintf(stderr,"Save: could not update profile backup: %s\n",ec.message().c_str());
    }
    if(!replace_file(tmp,path,ec)){std::filesystem::remove(tmp,ec);return false;}
    backup_primary=true;
    return true;
}
// Any thread. True when `state` (or a newer one) is on the disk. `progress`: a failure leaves play progress in memory
// only, which the player is told (set under the same lock as the success that clears it).
bool write_file(const std::filesystem::path &path,const std::string &text,uint64_t state,bool progress){
    std::lock_guard disk(disk_mutex);
    if(written.load(std::memory_order_acquire)>=state)return true;
    if(replace_profile(path,text)){
        failure_told=false;
        save_health::failed.fetch_and(~save_health::profile);
        written.store(state,std::memory_order_release);
        return true;
    }
    if(progress){
        save_health::failed.fetch_or(save_health::profile);
        if(!failure_told)std::fprintf(stderr,"Save: profile write failed. Progress is in memory only. Retrying.\n");
        failure_told=true;
    }
    return false;
}
// On this thread: the file holds the present state when this returns true.
bool persist_locked(bool progress=false){
    const auto path=file();
    if(path.empty()){written.store(version.load());return true;}
    return write_file(path,contents_locked(),version.load(),progress);
}
// A change that is only kept if it can be saved (create, delete, New Game): the caller takes it back on false, and the
// state before it is the current one again.
bool commit_locked(){
    const auto before=version.load();
    ++changes;++version;
    if(persist_locked())return true;
    version=before;
    return false;
}
// Progress during play: kept in memory at once, written by the background thread. The newest queued state wins.
void queue_locked(){
    const auto path=file();
    if(path.empty()){written.store(version.load());return;}
    writer().take_results();   // not used: write_file records what happened
    writer().submit("profile",[path,text=contents_locked(),state=version.load()]{
        write_file(path,text,state,true);
    });
}
Hero *find_locked(const std::string &name){
    for(auto &h:rows)if(h.name==name)return &h;
    return nullptr;
}
bool key_taken_locked(const std::string &initials,const std::string &code){
    if(retired.count(initials+" "+code))return true;
    return std::any_of(rows.begin(),rows.end(),[&](const Hero &h){return h.initials==initials&&h.code==code;});
}
std::vector<std::string> split_tabs(const std::string &line){
    std::vector<std::string> f;std::string cur;
    for(const char c:line){if(c=='\t'){f.push_back(cur);cur.clear();}else if(c!='\r')cur+=c;}
    f.push_back(cur);return f;
}
uint32_t be32(const std::vector<uint8_t> &b,size_t o){return o+4<=b.size()?(uint32_t(b[o])<<24)|(uint32_t(b[o+1])<<16)|(uint32_t(b[o+2])<<8)|b[o+3]:0;}
int be16(const std::vector<uint8_t> &b,size_t o){return o+2<=b.size()?int(int16_t(uint16_t((b[o]<<8)|b[o+1]))):0;}
}

bool name_char(char c){return (c>='A'&&c<='Z')||(c>='0'&&c<='9')||c==' ';}
std::string normalize_name(const std::string &raw){
    std::string out;
    for(char c:raw){
        if(c>='a'&&c<='z')c=char(c-'a'+'A');
        if(c=='\t')c=' ';
        if(c==' '&&(out.empty()||out.back()==' '))continue;
        out+=c;
    }
    while(!out.empty()&&out.back()==' ')out.pop_back();
    return out;
}
std::string name_error(const std::string &name){
    if(name.empty())return "Type a name first.";
    if(name.size()>kNameMax)return "A name has at most 6 characters.";
    if(!(name[0]>='A'&&name[0]<='Z'))return "A name starts with a letter.";
    for(const char c:name)if(!name_char(c))return "Use the letters A-Z, the digits 0-9 and spaces.";
    return {};
}
std::string initials_of(const std::string &name){
    std::string s;
    for(size_t i=0;i<3;++i){const char c=i<name.size()?name[i]:'_';s+=c==' '?'_':c;}
    return s;
}
bool reserved_code(const std::string &code){
    // Read from the game's own tables (extract/gauntdl_game_complete.elf): the 26 secret characters
    // (G_PASSPORT_MODELS 0x80152F4C), the default heroes (G_PP_DEFAULTS 0x80154E6C), EGG/911 and the
    // level cheat's 961 (src/game/game_main.c). Any code they use is avoided whatever the initials.
    static const std::set<std::string> taken{"600","069","222","105","666","900","118","333","292","721","984","626","742",
        "300","555","400","200","700","100","224","434","964","760","743","911","961"};
    return taken.count(code)!=0;
}
std::string online_code(const std::string &name){
    uint32_t h=2166136261u;for(const char c:name){h^=uint8_t(c);h*=16777619u;}
    for(uint32_t i=0;i<100;++i){
        char b[4];std::snprintf(b,sizeof b,"9%02u",(h+i)%100u);
        if(!reserved_code(b))return b;
    }
    return "990";
}
bool valid_block(const std::vector<uint8_t> &block){
    if(block.size()!=kBlockBytes||be16(block,0)!=0x2001||unsigned(be16(block,2))>=16)return false;
    // PassportClassesClear initializes even unplayed classes to level 1.
    for(size_t i=0x40;i<0x180;i+=0x14)
        if(const int level=be16(block,i);level<1||level>99)return false;
    return true;
}
bool ahead(const std::vector<uint8_t> &candidate,const std::vector<uint8_t> &disk){
    if(!valid_block(candidate)||!valid_block(disk))return false;
    bool newer=false;
    for(size_t i=0x40;i<0x180;i+=0x14){
        const int level=be16(candidate,i),other=be16(disk,i);
        const auto xp=be32(candidate,i+4),other_xp=be32(disk,i+4);
        if(level<other||xp<other_xp)return false;
        newer|=level>other||xp>other_xp;
    }
    return newer;
}
Summary summarize(const std::vector<uint8_t> &block){
    Summary s;
    if(!valid_block(block))return s;
    s.valid=true;s.gold=int32_t(be32(block,4));
    for(int i=0;i<16;++i){
        const int level=be16(block,0x40+size_t(i)*0x14);
        if(level>s.best_level){s.best_level=level;s.best_class=i;}
    }
    const int current=be16(block,2);
    if(current>=0&&current<16&&be16(block,0x40+size_t(current)*0x14)==s.best_level)s.best_class=current;
    return s;
}

static bool load_locked(const std::filesystem::path &source){
    rows.clear();last_name.clear();retired.clear();
    if(!std::filesystem::exists(source))return false;
    if(!std::filesystem::is_regular_file(source))throw std::runtime_error("Hero profile path is not a regular file.");
    std::ifstream in(source,std::ios::binary);std::string line;
    if(!in)throw std::runtime_error("Cannot open the hero profile. Check permissions or close other programs using the save.");
    in.exceptions(std::ios::badbit);
    if(!std::getline(in,line))return false;
    if(!line.empty()&&line.back()=='\r')line.pop_back();
    constexpr std::string_view header="gdl-profile ";
    if(!line.starts_with(header)||line.size()==header.size())return false;
    if(line!="gdl-profile 1")throw std::runtime_error("Unsupported hero profile version. Save files left intact.");
    const auto timestamp=[](const std::string &s,uint64_t &v){
        const auto end=s.data()+s.size();
        const auto result=std::from_chars(s.data(),end,v);
        return result.ec==std::errc{}&&result.ptr==end&&v!=UINT64_MAX;
    };
    constexpr std::string_view checksum_tag="# fnv1a64 ";
    std::string body,expected;
    bool saw_hero=false;
    while(std::getline(in,line)){
        if(!line.empty()&&line.back()=='\r')line.pop_back();
        if(line.starts_with(checksum_tag)){
            if(!expected.empty()||!body.empty()||line.size()==checksum_tag.size())return false;
            expected=line.substr(checksum_tag.size());
            continue;
        }
        // A file cut inside the checksum tag would otherwise look like a
        // comment-only legacy save and hide the complete roster in the backup.
        if(body.empty()&&!line.empty()&&checksum_tag.starts_with(line)&&
           in.peek()==std::char_traits<char>::eof())return false;
        body+=line;body+='\n';
        const auto f=split_tabs(line);
        if(f.size()==2&&f[0]=="last")last_name=f[1];
        else if(f.size()==2&&f[0]=="retired")retired.insert(f[1]);
        else if(f.size()==8&&f[0]=="hero") {
            saw_hero=true;
            Hero h;h.name=f[1];h.initials=f[2];h.code=f[3];
            if(!timestamp(f[4],h.created)||!timestamp(f[5],h.used)||(f[6]!="0"&&f[6]!="1"))return false;
            h.pending=f[6]=="1";
            if(f[7]!="-"&&f[7].size()!=2*kBlockBytes)return false;
            if(f[7]!="-")h.block=unhex(f[7]);
            if((f[7]!="-"||h.pending)&&!valid_block(h.block))return false;
            if(!name_error(h.name).empty()||normalize_name(h.name)!=h.name||h.initials!=initials_of(h.name)||
               h.code.size()!=3||h.code[0]=='9'||h.code.find_first_not_of("0123456789")!=std::string::npos||
               reserved_code(h.code)||find_locked(h.name)||key_taken_locked(h.initials,h.code)){
                if(!expected.empty())return false;
                continue; // legacy files may contain duplicate keys, keep the first
            }
            rows.push_back(std::move(h));
        }else if(f.size()==3&&f[0]=="# camera"){
            auto *h=find_locked(f[1]);
            float z=1.0f;
            std::istringstream zs(f[2]);
            zs.imbue(std::locale::classic());
            if(!h||!(zs>>z)||!(zs>>std::ws).eof()||!std::isfinite(z)||z<kMinCameraZoom||z>kMaxCameraZoom)return false;
            h->camera_zoom=sanitize_zoom(z);
        }else if(!line.empty()&&line[0]!='#'&&line!="\r")return false;
    }
    if(expected.empty()?body.empty():expected!=std::to_string(checksum(body)))return false;
    if(!in.eof()||in.bad()||(saw_hero&&rows.empty()))return false;
    // Resolve a missing Continue choice once, before a joining player can
    // change the most recently played hero or create a new one.
    if(last_name.empty()&&!rows.empty())
        last_name=std::max_element(rows.begin(),rows.end(),[](const Hero &a,const Hero &b){return a.used<b.used;})->name;
    return last_name.empty()||find_locked(last_name);
}
static bool open_locked(const std::filesystem::path &folder){
    save_folder=folder;rows.clear();last_name.clear();retired.clear();backup_primary=false;
    const auto path=file();
    if(path.empty())return true;
    auto bak=path;bak+=".bak";
    if(load_locked(path)){backup_primary=true;return false;}
    const bool fresh=!std::filesystem::exists(path)&&!std::filesystem::exists(bak);
    // Builds before the checksum comment wrote exactly the header line for an
    // empty roster. With no backup there is nothing to restore and no record
    // in the file to lose, so accept it rather than refuse to start. Any other
    // content, or an existing backup, still takes the recovery path below.
    bool legacy_empty=false;
    if(!fresh&&!std::filesystem::exists(bak)&&std::filesystem::is_regular_file(path)){
        std::ifstream in(path,std::ios::binary);
        char text[32];
        in.read(text,sizeof text);
        const std::string_view seen(text,size_t(in.gcount()));
        legacy_empty=in.eof()&&(seen=="gdl-profile 1\n"||seen=="gdl-profile 1\r\n");
    }
    if(legacy_empty){
        rows.clear();last_name.clear();retired.clear();
    }else if(!fresh){
        if(!load_locked(bak))throw std::runtime_error("Cannot read hero profile or backup. Save files left intact. Check saves/autobackup.");
        if(std::filesystem::exists(path)){
            // Keep the damaged file for manual recovery. It may hold records newer
            // than the fallback, and can be the only copy of a newly created hero.
            auto damaged=path;damaged+=".damaged-"+std::to_string(std::chrono::system_clock::now().time_since_epoch().count());
            std::filesystem::copy_file(path,damaged);
        }
        std::fprintf(stderr,"Save: restoring heroes from profile.txt.bak.\n");
    }
    ++version;   // what is in memory now is in no file yet
    if(!persist_locked())throw std::runtime_error("Cannot initialize hero profile. Check save folder permissions and free space.");
    return fresh;
}
bool open(const std::filesystem::path &folder){
    std::lock_guard lock(mutex);
    // Reopening must not discard progress waiting for a successful write.
    if(unsaved()&&!persist_locked())
        throw std::runtime_error("Cannot reopen the hero profile while progress is waiting to be saved.");
    auto previous_folder=std::move(save_folder);
    auto previous_rows=std::move(rows);
    auto previous_last=std::move(last_name);
    auto previous_retired=std::move(retired);
    // Everything up to `version` is written: queued background writes are void, none can touch the new folder.
    const bool previous_backup=backup_primary;
    const auto previous_version=version.load();
    try{
        const bool fresh=open_locked(folder);
        ++changes;
        return fresh;
    }catch(...){
        // A parse or recovery failure must never redirect a future write
        // to the unreadable file, even when the caller catches the error.
        save_folder=std::move(previous_folder);
        rows=std::move(previous_rows);
        last_name=std::move(previous_last);
        retired=std::move(previous_retired);
        backup_primary=previous_backup;
        version=previous_version;
        throw;
    }
}
std::filesystem::path folder(){std::lock_guard lock(mutex);return save_folder;}
bool has_save(){std::lock_guard lock(mutex);return !rows.empty();}
std::vector<Hero> heroes(){
    std::lock_guard lock(mutex);
    auto list=rows;
    std::stable_sort(list.begin(),list.end(),[](const Hero &a,const Hero &b){return a.used>b.used;});
    return list;
}
std::optional<Hero> find(const std::string &name){
    std::lock_guard lock(mutex);
    if(auto *h=find_locked(normalize_name(name)))return *h;
    return std::nullopt;
}
std::optional<Hero> last(){
    std::lock_guard lock(mutex);
    if(auto *h=find_locked(last_name))return *h;
    return std::nullopt;
}
Created create(const std::string &raw){
    Created r;
    const std::string name=normalize_name(raw);
    r.error=name_error(name);
    if(!r.error.empty())return r;
    std::lock_guard lock(mutex);
    if(find_locked(name)){r.error="There is already a hero called "+name+".";return r;}
    Hero h;h.name=name;h.initials=initials_of(name);h.created=h.used=now_seconds();
    // 000..899: 9xx is kept for online parties (online_code), so a local hero's passport can never be one of them.
    std::mt19937 rng(uint32_t(std::random_device{}())^uint32_t(h.created));
    for(int tries=0;tries<4000&&h.code.empty();++tries){
        char b[4];std::snprintf(b,sizeof b,"%03u",unsigned(rng()%900u));
        if(!reserved_code(b)&&!key_taken_locked(h.initials,b))h.code=b;
    }
    for(unsigned n=0;n<900&&h.code.empty();++n){
        char b[4];std::snprintf(b,sizeof b,"%03u",n);
        if(!reserved_code(b)&&!key_taken_locked(h.initials,b))h.code=b;
    }
    if(h.code.empty()){r.error="No passport is left for names starting "+name.substr(0,3)+".";return r;}
    const auto previous_last=last_name;
    rows.push_back(h);if(last_name.empty())last_name=name;
    if(!commit_locked()){
        rows.pop_back();last_name=previous_last;
        r.error="Could not save hero. Check the save folder and free space.";return r;
    }
    r.ok=true;r.hero=h;return r;
}
bool remove(const std::string &raw){
    std::lock_guard lock(mutex);
    const std::string name=normalize_name(raw);
    const auto it=std::find_if(rows.begin(),rows.end(),[&](const Hero &h){return h.name==name;});
    if(it==rows.end())return false;
    const auto previous_last=last_name;
    const Hero removed=*it;
    const auto key=it->initials+" "+it->code;
    retired.insert(key);
    const auto next=rows.erase(it);
    if(last_name==name){
        last_name.clear();uint64_t best=0;
        for(const auto &h:rows)if(h.used>=best){best=h.used;last_name=h.name;}
    }
    if(commit_locked())return true;
    rows.insert(next,removed);retired.erase(key);last_name=previous_last;
    return false;
}
void touch(const std::string &name,bool continue_hero){
    std::lock_guard lock(mutex);
    auto *h=find_locked(name);
    if(!h)return;
    // Newest in the list even when two heroes are played within one second (the list sorts by this).
    uint64_t newest=0;for(const auto &o:rows)if(&o!=h)newest=std::max(newest,o.used);
    const auto used=std::max({now_seconds(),h->used,newest+1});
    if(h->used==used&&(!continue_hero||last_name==name)&&!unsaved())return;
    h->used=used;
    if(continue_hero)last_name=name;
    ++changes;++version;
    queue_locked();
}
void set_camera_zoom(const std::string &name,float zoom){
    const float z=sanitize_zoom(zoom);
    std::lock_guard lock(mutex);
    auto *h=find_locked(normalize_name(name));
    if(!h)return;
    if(std::fabs(h->camera_zoom-z)<5e-4f&&!unsaved())return;
    h->camera_zoom=z;
    ++changes;++version;
    queue_locked();
}
bool note_blocks(const std::vector<Capture> &captures){
    std::lock_guard lock(mutex);
    bool changed=false,accepted=true;
    for(const auto &c:captures){
        auto *h=find_locked(c.name);
        if(!h||!valid_block(c.block)||(!c.local_code.empty()&&h->code!=c.local_code)){accepted=false;continue;}
        if(h->block==c.block&&h->pending==c.pending)continue;
        h->block=c.block;h->pending=c.pending;changed=true;
    }
    if(changed){++changes;++version;queue_locked();}
    return accepted;
}
bool flush(){
    if(!unsaved())return true;
    std::lock_guard lock(mutex);
    return !unsaved()||persist_locked(true);
}
bool saved(){return !unsaved();}
void retry(){
    if(!unsaved()||!writer().idle())return;
    std::lock_guard lock(mutex);
    if(unsaved())queue_locked();
}
void wipe(){
    std::lock_guard lock(mutex);
    auto old_rows=std::move(rows);
    auto old_last=std::move(last_name);
    auto old_retired=std::move(retired);
    rows.clear();last_name.clear();retired.clear();
    if(!commit_locked()){
        rows=std::move(old_rows);last_name=std::move(old_last);retired=std::move(old_retired);
        throw std::runtime_error("Could not reset hero profile. Check save folder permissions and free space.");
    }
}
uint64_t generation(){return changes.load(std::memory_order_acquire);}
namespace {
std::mutex shown_mutex;
std::array<std::string,4> shown;
}
void set_shown_name(int slot,const std::string &name){if(slot<0||slot>3)return;std::lock_guard lock(shown_mutex);shown[size_t(slot)]=name;}
std::string shown_name(int slot){if(slot<0||slot>3)return {};std::lock_guard lock(shown_mutex);return shown[size_t(slot)];}

std::vector<uint8_t> encode_hero(const Hero &hero){
    // Only the used part of the block (0x180 bytes) travels; the rest of a block is always zero.
    std::vector<uint8_t> out{1,uint8_t(std::min<size_t>(hero.name.size(),kNameMax))};
    out.insert(out.end(),hero.name.begin(),hero.name.begin()+out[1]);
    const size_t n=valid_block(hero.block)?0x180:0;
    out.push_back(uint8_t(n>>8));out.push_back(uint8_t(n&0xFF));
    out.insert(out.end(),hero.block.begin(),hero.block.begin()+std::ptrdiff_t(n));
    return out;
}
std::optional<Hero> decode_hero(const std::vector<uint8_t> &b){
    if(b.size()<4||b[0]!=1||b[1]>kNameMax||b.size()<size_t(2+b[1]+2))return std::nullopt;
    Hero h;h.name.assign(b.begin()+2,b.begin()+2+b[1]);
    if(!name_error(h.name).empty()||normalize_name(h.name)!=h.name)return std::nullopt;
    const size_t at=2+b[1],n=size_t(b[at])<<8|b[at+1];
    if((n!=0&&n!=0x180&&n!=kBlockBytes)||b.size()!=at+2+n)return std::nullopt;
    if(n){
        h.block.assign(kBlockBytes,0);
        std::copy(b.begin()+std::ptrdiff_t(at+2),b.end(),h.block.begin());
        if(!valid_block(h.block))return std::nullopt;
    }
    h.initials=initials_of(h.name);
    return h;
}
std::vector<uint8_t> encode_seat_table(const std::vector<std::pair<int,std::vector<uint8_t>>> &heroes){
    std::vector<uint8_t> out{'G','S','T','1',0};
    for(const auto &[slot,hero]:heroes){
        if(slot<0||slot>3||hero.empty()||hero.size()>0xFFFF)continue;
        out.push_back(uint8_t(slot));out.push_back(uint8_t(hero.size()>>8));out.push_back(uint8_t(hero.size()&0xFF));
        out.insert(out.end(),hero.begin(),hero.end());++out[4];
    }
    return out;
}
std::optional<std::vector<std::pair<int,Hero>>> decode_seat_table(const std::vector<uint8_t> &t){
    if(t.size()<5||t[0]!='G'||t[1]!='S'||t[2]!='T'||t[3]!='1'||t[4]>4)return std::nullopt;
    std::vector<std::pair<int,Hero>> out;
    size_t at=5;unsigned occupied=0;
    for(unsigned i=0;i<t[4];++i){
        if(at+3>t.size())return std::nullopt;
        const int slot=t[at];const size_t n=size_t(t[at+1])<<8|t[at+2];at+=3;
        if(at+n>t.size()||slot>3||(occupied&(1u<<slot)))return std::nullopt;
        occupied|=1u<<slot;
        auto hero=decode_hero(std::vector<uint8_t>(t.begin()+std::ptrdiff_t(at),t.begin()+std::ptrdiff_t(at+n)));
        if(!hero)return std::nullopt;
        out.emplace_back(slot,std::move(*hero));
        at+=n;
    }
    if(at!=t.size())return std::nullopt;
    return out;
}
namespace {
constexpr std::array<uint8_t,8> kSeatTag{'G','D','L','S','E','A','T','1'};
}
void append_seat_table(std::vector<uint8_t> &checkpoint,const std::vector<uint8_t> &table){
    const uint32_t n=uint32_t(table.size());
    checkpoint.insert(checkpoint.end(),table.begin(),table.end());
    for(int i=0;i<4;++i)checkpoint.push_back(uint8_t(n>>(8*i)));
    checkpoint.insert(checkpoint.end(),kSeatTag.begin(),kSeatTag.end());
}
std::optional<std::vector<uint8_t>> take_seat_table(std::vector<uint8_t> &c){
    if(c.size()<12||!std::equal(kSeatTag.begin(),kSeatTag.end(),c.end()-8))return std::nullopt;
    uint32_t n=0;for(int i=0;i<4;++i)n|=uint32_t(c[c.size()-12+size_t(i)])<<(8*i);
    if(size_t(n)+12>c.size())return std::nullopt;
    std::vector<uint8_t> table(c.end()-12-std::ptrdiff_t(n),c.end()-12);
    c.resize(c.size()-12-n);
    return table;
}

}
