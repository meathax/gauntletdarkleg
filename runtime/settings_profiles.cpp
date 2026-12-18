#include "settings_profiles.h"
#include <algorithm>
#include <cctype>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <system_error>

namespace fs=std::filesystem;
namespace gdl {
namespace {
constexpr const char *kPrefix="gdl_profile.";
constexpr const char *kSuffix=".ini";
constexpr const char *kHeader="# GDL settings profile: ";
std::string lower(std::string s){for(auto &c:s)c=char(std::tolower(static_cast<unsigned char>(c)));return s;}
// Menu actions resolve a profile by the slug of its displayed name. Reject
// renamed copies that would otherwise load or manage a different file.
std::string profile_name(const fs::path &p){
    std::ifstream in(p,std::ios::binary);
    if(!in)throw std::runtime_error("cannot read "+p.u8string());
    std::string first;
    std::getline(in,first);
    if(!first.empty()&&first.back()=='\r')first.pop_back();
    const std::string head=kHeader;
    if(first.compare(0,head.size(),head)!=0||first.size()==head.size())
        throw std::runtime_error("not a settings profile (no profile name line)");
    const auto name=ProfileStore::clean_name(first.substr(head.size()));
    const auto expected=std::string(kPrefix)+ProfileStore::slug(name)+kSuffix;
    auto file=p.filename().u8string();
#ifdef _WIN32
    file=lower(file);
#endif
    if(file!=expected)throw std::runtime_error("profile name does not match the filename");
    return name;
}
}

ProfileStore::ProfileStore(std::string settings_file){
    if(settings_file.empty())return;
    std::error_code ec;
    const fs::path abs=fs::absolute(fs::u8path(settings_file),ec);
    if(ec)return;
    folder_=abs.parent_path().u8string();
}
std::string ProfileStore::clean_name(const std::string &name){
    size_t a=0,b=name.size();
    while(a<b&&std::isspace(static_cast<unsigned char>(name[a])))++a;
    while(b>a&&std::isspace(static_cast<unsigned char>(name[b-1])))--b;
    const std::string n=name.substr(a,b-a);
    if(n.empty())throw std::invalid_argument("a profile needs a name");
    if(n.size()>32)throw std::invalid_argument("a profile name has at most 32 characters");
    for(unsigned char c:n)if(c<0x20||c==0x7f)throw std::invalid_argument("a profile name cannot contain control characters");
    if(std::all_of(n.begin(),n.end(),[](unsigned char c){return !std::isalnum(c)&&c<0x80;}))throw std::invalid_argument("a profile name needs a letter or digit");
    return n;
}
std::string ProfileStore::slug(const std::string &name){
    std::string out;bool dash=false;
    for(unsigned char c:name){
        if(std::isalnum(c)&&c<0x80){out+=char(std::tolower(c));dash=false;}
        else if(c>=0x80){char t[4];std::snprintf(t,sizeof t,"%02x",c);out+=t;dash=false;}
        else if(!dash&&!out.empty()){out+='-';dash=true;}
    }
    while(!out.empty()&&out.back()=='-')out.pop_back();
    return out.empty()?std::string("profile"):out;
}
PcSettings ProfileStore::stored_part(const PcSettings &settings){
    PcSettings s=settings;
    s.unknown_keys.clear();
    s.quality_source="player";
    return s;
}
bool ProfileStore::same(const PcSettings &settings,const PcSettings &profile){
    return stored_part(settings)==stored_part(profile);
}
std::string ProfileStore::path_of(const std::string &name)const{
    if(!available())throw std::runtime_error("profiles are not available in this session (no settings file)");
    return (fs::u8path(folder_)/(std::string(kPrefix)+slug(clean_name(name))+kSuffix)).u8string();
}
std::vector<SettingsProfile> ProfileStore::list()const{
    std::vector<SettingsProfile> out;
    if(!available())return out;
    std::error_code ec;
    for(fs::directory_iterator it(fs::u8path(folder_),ec),end;!ec&&it!=end;it.increment(ec)){
        const std::string file=it->path().filename().u8string();
        const std::string prefix=kPrefix,suffix=kSuffix;
        if(file.size()<=prefix.size()+suffix.size()||lower(file).compare(0,prefix.size(),prefix)!=0||
           lower(file).compare(file.size()-suffix.size(),suffix.size(),suffix)!=0)continue;
        std::error_code fe;if(!it->is_regular_file(fe))continue;
        SettingsProfile p;p.path=it->path().u8string();
        p.name=file.substr(prefix.size(),file.size()-prefix.size()-suffix.size());
        try{
            p.name=profile_name(it->path());
            PcSettings::load(p.path);
        }catch(const std::exception &e){p.error=e.what();}
        out.push_back(std::move(p));
    }
    std::sort(out.begin(),out.end(),[](const SettingsProfile &a,const SettingsProfile &b){return lower(a.name)<lower(b.name);});
    return out;
}
bool ProfileStore::exists(const std::string &name)const{
    std::error_code ec;
    return available()&&fs::exists(fs::u8path(path_of(name)),ec);
}
void ProfileStore::save(const std::string &name,const PcSettings &settings,bool overwrite)const{
    const std::string clean=clean_name(name);
    const fs::path target=fs::u8path(path_of(clean));
    std::error_code ec;
    if(!overwrite&&fs::exists(target,ec))throw std::runtime_error("a profile named \""+clean+"\" exists already");
    // Stage the complete file privately and flush once. Fixed .body and
    // .tmp siblings can belong to another running session or the player.
    stored_part(settings).save_with_header(target.u8string(),nullptr,std::string(kHeader)+clean+"\n");
}
PcSettings ProfileStore::load(const std::string &name)const{
    const fs::path target=fs::u8path(path_of(name));
    std::error_code ec;
    if(!fs::exists(target,ec))throw std::runtime_error("no profile named \""+clean_name(name)+"\"");
    profile_name(target);
    // Selecting an older or imported profile is an explicit choice too.
    // A missing quality_source must not trigger detection on the next boot.
    return stored_part(PcSettings::load(target.u8string()));
}
void ProfileStore::rename(const std::string &from,const std::string &to)const{
    const std::string clean_from=clean_name(from),clean_to=clean_name(to);
    const PcSettings s=load(clean_from);
    const bool same_file=slug(clean_from)==slug(clean_to);
    if(!same_file&&exists(clean_to))throw std::runtime_error("a profile named \""+clean_to+"\" exists already");
    save(clean_to,s,true);
    if(!same_file){std::error_code ec;fs::remove(fs::u8path(path_of(clean_from)),ec);
        if(ec)throw std::runtime_error("renamed, but the old file could not be removed: "+ec.message());}
}
void ProfileStore::remove(const std::string &name)const{
    const fs::path target=fs::u8path(path_of(name));
    std::error_code ec;
    if(!fs::remove(target,ec)||ec)throw std::runtime_error("cannot delete the profile \""+clean_name(name)+"\""+(ec?": "+ec.message():std::string()));
}
}
