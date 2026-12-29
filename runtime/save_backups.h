#pragma once
// Save sets contain only the cabinet and profile files. Boot caches, player
// screenshots and achievements have their own lifetimes.
#include <algorithm>
#include <array>
#include <chrono>
#include <cstdio>
#include <ctime>
#include <filesystem>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace gdl::save_backups {
namespace fs=std::filesystem;
inline constexpr std::array<const char *,7> files{
    "disk.gdlovl","timekeeper.bin","pic_nvram.bin","profile.txt","profile.txt.bak","heroes.txt","heroes.txt.bak"
};

inline std::vector<const char *> present(const fs::path &root){
    std::vector<const char *> found;
    for(const auto name:files){
        const auto status=fs::symlink_status(root/name);
        if(!fs::exists(status))continue;
        if(!fs::is_regular_file(status))throw std::runtime_error(std::string("Expected a regular save file: ")+name);
        found.push_back(name);
    }
    return found;
}

inline fs::path reserve(const fs::path &base,const char *prefix,std::time_t now){
    std::tm tm{};
#ifdef _WIN32
    localtime_s(&tm,&now);
#else
    localtime_r(&now,&tm);
#endif
    char stamp[32];std::strftime(stamp,sizeof stamp,"%Y%m%d-%H%M%S",&tm);
    fs::create_directories(base);
    for(unsigned i=0;i<1000;++i){
        char suffix[8]{};
        if(i)std::snprintf(suffix,sizeof suffix,"-%03u",i);
        const auto dir=base/(std::string(prefix)+stamp+suffix);
        if(fs::create_directory(dir))return dir;
    }
    throw std::runtime_error("Cannot reserve a new save backup folder.");
}

// Do not count or delete user folders, links, incomplete copies or extra files.
inline bool managed(const fs::directory_entry &dir,bool wipe){
    if(!fs::is_directory(dir.symlink_status()))return false;
    const auto leaf=dir.path().filename().u8string();
    std::string_view name(reinterpret_cast<const char*>(leaf.data()),leaf.size());
    if(wipe){
        if(name.substr(0,5)!="wipe-")return false;
        name.remove_prefix(5);
    }
    if(name.size()!=15&&name.size()!=19)return false;
    for(size_t i=0;i<name.size();++i)
        if((i==8||i==15)?name[i]!='-':(name[i]<'0'||name[i]>'9'))return false;
    bool any=false;
    for(const auto &entry:fs::directory_iterator(dir.path())){
        if(!fs::is_regular_file(entry.symlink_status()))return false;
        const auto file=entry.path().filename();
        if(std::none_of(files.begin(),files.end(),[&](auto known){return file==known;}))return false;
        any=true;
    }
    return any;
}
inline void rotate(const fs::path &newest,bool wipe){
    std::vector<fs::path> sets;
    for(const auto &dir:fs::directory_iterator(newest.parent_path()))
        if(dir.path()!=newest&&managed(dir,wipe))sets.push_back(dir.path());
    std::sort(sets.begin(),sets.end());
    // Always retain the set just made, even if the PC's clock moved back.
    for(size_t i=0;i+4<sets.size();++i){
        const auto &old=sets[i];
        for(const auto name:files)fs::remove(old/name);
        fs::remove(old);
    }
}
inline fs::path copy(const fs::path &root,bool wipe,std::time_t now=std::time(nullptr)){
    const auto sources=present(root);
    if(sources.empty())return {};
    const auto dir=reserve(root/"autobackup",wipe?"wipe-":"",now);
    const auto marker=dir/".incomplete";
    fs::create_directory(marker);
    for(const auto name:sources)fs::copy_file(root/name,dir/name);
    fs::remove(marker);
    return dir;
}

// A reset is confirmed in the Data menu. Consume the marker only after moving
// the complete set. On error put the already moved files back before stopping.
inline fs::path reset(const fs::path &root,std::time_t now=std::time(nullptr)){
    const auto sources=present(root);
    if(sources.empty()){
        std::error_code ec;
        fs::remove(root/"reset_on_next_start",ec);
        return {};
    }
    const auto dir=reserve(root,"backup-",now);
    auto move_entry=[](const fs::path &from,const fs::path &to,std::error_code &ec){
        for(int attempt=0;;++attempt){
            fs::rename(from,to,ec);
            if(!ec)return;
#ifdef _WIN32
            const int v=ec.value();
            const bool transient=v==5||v==32||v==33; // ACCESS_DENIED / SHARING_VIOLATION / LOCK_VIOLATION
            if(transient&&attempt<40){std::this_thread::sleep_for(std::chrono::milliseconds(50));continue;}
#endif
            return;
        }
    };
    size_t moved=0;
    try{
        for(const auto name:sources){
            std::error_code ec;
            move_entry(root/name,dir/name,ec);
            if(ec)throw fs::filesystem_error("Cannot move save file for reset",root/name,dir/name,ec);
            ++moved;
        }
        std::error_code ec;
        fs::remove(root/"reset_on_next_start",ec);
        if(ec)throw fs::filesystem_error("Cannot remove reset marker",root/"reset_on_next_start",ec);
    }catch(...){
        while(moved){
            const auto name=sources[--moved];
            std::error_code ec;
            move_entry(dir/name,root/name,ec);
        }
        std::error_code rm_ec;
        fs::remove(dir,rm_ec);
        throw;
    }
    return dir;
}
}
