#include "move_file_retry.h"
#include "settings_profiles.h"
#include <algorithm>
#include <cctype>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <stdexcept>
#include <system_error>

namespace fs=std::filesystem;
namespace gdl {
namespace {
constexpr const char *kPrefix="gdl_profile.";
constexpr const char *kSuffix=".ini";
constexpr const char *kHeader="# GDL settings profile: ";
std::string lower(std::string s){for(auto &c:s)c=char(std::tolower(static_cast<unsigned char>(c)));return s;}
std::string read_all(const fs::path &p){
    std::ifstream in(p,std::ios::binary);
    if(!in)throw std::runtime_error("cannot read "+p.u8string());
    std::ostringstream text;text<<in.rdbuf();
    return text.str();
}
// The display name from the file's first line, or empty when it is not a profile file.
std::string header_name(const std::string &text){
    std::string first=text.substr(0,text.find('\n'));
    if(!first.empty()&&first.back()=='\r')first.pop_back();
    const std::string head=kHeader;
    if(first.compare(0,head.size(),head)!=0)return {};
    return first.substr(head.size());
}
void write_atomic(const fs::path &target,const std::string &contents){
    const fs::path tmp=target.parent_path()/(target.filename().u8string()+".tmp");
    {
        std::ofstream out(tmp,std::ios::binary|std::ios::trunc);
        out<<contents;out.flush();
        if(!out){std::error_code ec;fs::remove(tmp,ec);throw std::runtime_error("cannot write "+tmp.u8string());}
    }
    std::error_code ec;
    // Replace in place and never delete the old profile first: a failed second rename would lose it.
#ifdef _WIN32
    // A virus scanner or indexer may hold either file for a moment: retry those errors (move_file_retry.h).
    if(!move_file_retrying(tmp.c_str(),target.c_str(),MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH))
        ec=std::error_code(int(GetLastError()),std::system_category());
#else
    fs::rename(tmp,target,ec);
#endif
    if(ec){std::error_code ignored;fs::remove(tmp,ignored);throw std::runtime_error("cannot replace "+target.u8string()+": "+ec.message());}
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
            const std::string text=read_all(it->path());
            const std::string named=header_name(text);
            if(named.empty())p.error="not a settings profile (no profile name line)";
            else{
                p.name=named;
                PcSettings::load(p.path).validate();
            }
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
    const PcSettings stored=stored_part(settings);
    stored.validate();
    // The body is exactly what PcSettings::save writes (validated, every key), the name line goes first.
    const fs::path body=target.parent_path()/(target.filename().u8string()+".body");
    stored.save(body.u8string());
    std::string text;
    try{text=read_all(body);}catch(...){fs::remove(body,ec);throw;}
    fs::remove(body,ec);
    write_atomic(target,std::string(kHeader)+clean+"\n"+text);
}
PcSettings ProfileStore::load(const std::string &name)const{
    const fs::path target=fs::u8path(path_of(name));
    std::error_code ec;
    if(!fs::exists(target,ec))throw std::runtime_error("no profile named \""+clean_name(name)+"\"");
    if(header_name(read_all(target)).empty())throw std::runtime_error(target.u8string()+" is not a settings profile");
    PcSettings s=PcSettings::load(target.u8string());
    s.validate();
    s.unknown_keys.clear();
    return s;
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
