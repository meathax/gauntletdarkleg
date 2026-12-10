// The single save: see save_profile.h and docs/save_game.md.
#include "save_profile.h"
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <mutex>
#include <random>
#include <set>
#include <sstream>

namespace gdl::profile {
namespace {
std::mutex mutex;
std::filesystem::path save_folder;
std::vector<Hero> rows;
std::string last_name;
std::set<std::string> retired;   // "INI CODE" of deleted heroes: their passports stay on the disk, never handed out again
std::atomic<uint64_t> changes{1};   // read every UI tick without the mutex (a save write may hold it)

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
void write_locked(){
    ++changes;
    const auto path=file();
    if(path.empty())return;
    std::ostringstream out;
    out<<"gdl-profile 1\n# The save's heroes (docs/save_game.md): name, initials, code, created, last played, pending, passport block.\n";
    if(!last_name.empty())out<<"last\t"<<last_name<<'\n';
    for(const auto &h:rows)
        out<<"hero\t"<<h.name<<'\t'<<h.initials<<'\t'<<h.code<<'\t'<<h.created<<'\t'<<h.used<<'\t'<<(h.pending?1:0)<<'\t'<<(h.block.empty()?std::string("-"):hex(h.block))<<'\n';
    for(const auto &r:retired)out<<"retired\t"<<r<<'\n';
    const std::string text=out.str();
    std::error_code ec;
    std::filesystem::create_directories(path.parent_path(),ec);
    const auto tmp=path.string()+".tmp";
    bool written=false;
    {std::ofstream f(tmp,std::ios::binary|std::ios::trunc);f.write(text.data(),std::streamsize(text.size()));f.flush();written=bool(f);}
    if(!written){std::filesystem::remove(tmp,ec);return;}
    std::filesystem::rename(tmp,path,ec);
    if(ec){
        // The target could not be replaced in place: move the old save aside (not delete it) so a failed second rename never loses it.
        const auto bak=path.string()+".bak";
        std::error_code e2;
        std::filesystem::remove(bak,e2);
        std::filesystem::rename(path,bak,e2);
        std::filesystem::rename(tmp,path,ec);
        if(ec){std::filesystem::rename(bak,path,e2);std::filesystem::remove(tmp,e2);}
        else std::filesystem::remove(bak,e2);
    }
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
bool valid_block(const std::vector<uint8_t> &block){return block.size()==kBlockBytes&&be16(block,0)==0x2001;}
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

void open(const std::filesystem::path &folder){
    std::lock_guard lock(mutex);
    save_folder=folder;rows.clear();last_name.clear();retired.clear();++changes;
    const auto path=file();
    if(path.empty())return;
    // A crash between the two renames of write_locked leaves only profile.txt.bak (the previous good save): read that instead of starting empty.
    std::error_code rec_ec;
    const auto bak=path.string()+".bak";
    const bool use_bak=!std::filesystem::exists(path,rec_ec)&&std::filesystem::exists(bak,rec_ec);
    std::ifstream in(use_bak?std::filesystem::path(bak):path,std::ios::binary);std::string line;
    while(std::getline(in,line)){
        const auto f=split_tabs(line);
        if(f.size()>=2&&f[0]=="last")last_name=f[1];
        else if(f.size()>=2&&f[0]=="retired")retired.insert(f[1]);
        else if(f.size()>=8&&f[0]=="hero") {
            Hero h;h.name=f[1];h.initials=f[2];h.code=f[3];
            h.created=std::strtoull(f[4].c_str(),nullptr,10);h.used=std::strtoull(f[5].c_str(),nullptr,10);
            h.pending=f[6]=="1";
            if(f[7]!="-")h.block=unhex(f[7]);
            if(!valid_block(h.block)){h.block.clear();h.pending=false;}
            if(name_error(h.name).empty()&&h.initials==initials_of(h.name)&&h.code.size()==3&&!find_locked(h.name)&&!key_taken_locked(h.initials,h.code))rows.push_back(std::move(h));
        }
    }
    if(!last_name.empty()&&!find_locked(last_name))last_name.clear();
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
    // No (valid) last line: the hero played most recently.
    const Hero *best=nullptr;
    for(const auto &h:rows)if(!best||h.used>best->used)best=&h;
    if(best)return *best;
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
    rows.push_back(h);if(last_name.empty())last_name=name;write_locked();
    r.ok=true;r.hero=h;return r;
}
bool remove(const std::string &raw){
    std::lock_guard lock(mutex);
    const std::string name=normalize_name(raw);
    const auto it=std::find_if(rows.begin(),rows.end(),[&](const Hero &h){return h.name==name;});
    if(it==rows.end())return false;
    retired.insert(it->initials+" "+it->code);
    rows.erase(it);
    if(last_name==name){
        last_name.clear();uint64_t best=0;
        for(const auto &h:rows)if(h.used>=best){best=h.used;last_name=h.name;}
    }
    write_locked();return true;
}
void touch(const std::string &name,bool continue_hero){
    std::lock_guard lock(mutex);
    auto *h=find_locked(name);
    if(!h)return;
    // Newest in the list even when two heroes are played within one second (the list sorts by this).
    uint64_t newest=0;for(const auto &o:rows)if(&o!=h)newest=std::max(newest,o.used);
    h->used=std::max({now_seconds(),h->used,newest+1});
    if(continue_hero)last_name=name;
    write_locked();
}
void note_block(const std::string &name,const std::vector<uint8_t> &block,bool pending){
    if(!valid_block(block))return;
    std::lock_guard lock(mutex);
    auto *h=find_locked(name);
    if(!h||(h->block==block&&h->pending==pending))return;
    h->block=block;h->pending=pending;write_locked();
}
void wipe(){
    std::lock_guard lock(mutex);
    rows.clear();last_name.clear();retired.clear();write_locked();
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
    if(!name_error(h.name).empty())return std::nullopt;
    const size_t at=2+b[1],n=size_t(b[at])<<8|b[at+1];
    if(n>kBlockBytes||b.size()!=at+2+n)return std::nullopt;
    if(n){h.block.assign(kBlockBytes,0);std::copy(b.begin()+std::ptrdiff_t(at+2),b.end(),h.block.begin());if(!valid_block(h.block))h.block.clear();}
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
    if(t.size()<5||t[0]!='G'||t[1]!='S'||t[2]!='T'||t[3]!='1')return std::nullopt;
    std::vector<std::pair<int,Hero>> out;
    size_t at=5;
    for(unsigned i=0;i<t[4];++i){
        if(at+3>t.size())return std::nullopt;
        const int slot=t[at];const size_t n=size_t(t[at+1])<<8|t[at+2];at+=3;
        if(at+n>t.size()||slot>3)return std::nullopt;
        if(auto hero=decode_hero(std::vector<uint8_t>(t.begin()+std::ptrdiff_t(at),t.begin()+std::ptrdiff_t(at+n))))out.emplace_back(slot,std::move(*hero));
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
