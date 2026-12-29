#pragma once
// Optional immutable HD pack (docs/HD_WORLD_TEXTURES.md): 4x images keyed by the content identity of the decoded
// arcade texture, consumed ONLY by world texture uploads. Never HUD, lightmaps or anything the pack does not list.
// A second, separate pack (hd_hud/, GDL_HUD_TEXTURE_DIR, docs/HD_HUD_TEXTURES.md) serves the 2D layer's own cache only
// (HUD, text): it is looked up only by the HUD path, and only when that layer is drawn at output resolution.
//
// Pack folder (first that exists): GDL_TEXTURE_DIR, else <program folder>/hd_textures. It holds index.txt
// ("<key> <jpg|png|webp>" per line), <key>.jpg (opaque) / <key>.png (cut-out) / <key>.webp (either; size-reduced packs,
// tools/textures/webp_pack.py) at exactly 4x the source size, or 8x (HUD lettering; world backdrop panoramas,
// tools/textures/hd_backdrops.py), and optionally manifest.json. A CURRENT file naming a sub-folder is also accepted. PNG/JPG decode through WIC (Windows only); WebP
// decodes through the vendored libwebp on every platform when the target links gdl_texture_webp (GDL_TEXTURE_WEBP=1).
// The pack contains derived art only; the original texels still come from the player's own game data.
#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstdlib>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>
#include "../user_data_path.h"
#include "pack_paths.h"
#ifdef _WIN32
#include <wincodec.h>
#endif
#if defined(GDL_TEXTURE_WEBP)
#include "webp/decode.h"
#endif
namespace gdl::textures {
inline std::atomic<bool> enabled{[] { const char* p=std::getenv("GDL_HD_TEXTURES"); return !(p&&std::string(p)=="0"); }()};
// Redrawn outfits of the playable heroes (settings character_models): off keeps the arcade's, even with the other packs on.
inline std::atomic<bool> characters_enabled{[] { const char* p=std::getenv("GDL_HD_HEROES"); return !(p&&(std::string(p)=="0"||std::string(p)=="arcade")); }()};
inline std::atomic<bool> hud_enabled{[] { const char* p=std::getenv("GDL_HD_HUD"); return !(p&&std::string(p)=="0"); }()};
inline std::atomic<uint64_t> revision{1},world_revision{1},hud_revision{1},hits{0},misses{0},hud_hits{0};
inline std::mutex path_mutex;
inline std::filesystem::path root;       // set_folder() or GDL_TEXTURE_DIR; empty = <program folder>/hd_textures
using gdl::packs::program_folder;
inline std::filesystem::path texture_folder(const char* name) {
    const auto folder=gdl::packs::asset_folder(program_folder(),name);
#ifndef _WIN32
    // Preserve loose developer packs supplied in the working directory.
    std::error_code ec;
    if(!std::filesystem::is_directory(folder,ec)){
        const auto loose=std::filesystem::current_path(ec)/name;
        if(!ec&&std::filesystem::is_directory(loose,ec))return loose;
    }
#endif
    return folder;
}
// The pack folder holding index.txt, or empty.
inline std::filesystem::path pack_path(bool hud=false) {
    std::filesystem::path folder;
    if(!hud){ std::lock_guard lock(path_mutex); folder=root; }
    if(folder.empty()){
        // Wide environment on Windows (non-ASCII folders survive); not the deprecated u8path.
        folder=gdl::env_path(hud?"GDL_HUD_TEXTURE_DIR":"GDL_TEXTURE_DIR");
        if(folder.empty())folder=texture_folder(hud?"hd_hud":"hd_textures");
    }
    std::error_code ec;
    if(std::filesystem::is_regular_file(folder/"index.txt",ec))return folder;
    std::ifstream in(folder/"CURRENT");std::string name;std::getline(in,name);
    if(!name.empty()&&name.back()=='\r')name.pop_back();
    if(name.empty()||name=="."||name==".."||name.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789-_.")!=std::string::npos)return {};
    const auto p=folder/name;
    return std::filesystem::is_regular_file(p/"index.txt",ec)?p:std::filesystem::path();
}
inline bool available() { return !pack_path().empty(); }
inline void set_folder(const std::filesystem::path& folder) { std::lock_guard lock(path_mutex); root=folder; ++world_revision; ++revision; }
inline void select(bool value) { if(enabled.exchange(value)!=value){++world_revision;++revision;} }
inline void select_characters(bool value) { if(characters_enabled.exchange(value)!=value){++world_revision;++revision;} }
inline void select_hud(bool value) { if(hud_enabled.exchange(value)!=value){++hud_revision;++revision;} }
inline std::string identity(const uint8_t* rgba,uint32_t w,uint32_t h) {
    uint64_t hash=14695981039346656037ull;
    auto add=[&](uint8_t c){hash=(hash^c)*1099511628211ull;};
    for(uint32_t v:{w,h})for(int b=0;b<4;++b)add(uint8_t(v>>(8*b)));
    for(size_t i=0;i<size_t(w)*h*4;++i)add(rgba[i]);
    char text[17];std::snprintf(text,sizeof(text),"%016llx",static_cast<unsigned long long>(hash));return text;
}
struct Index {
    uint64_t revision=0;std::filesystem::path pack;std::unordered_map<std::string,char> files; // key -> 'j' | 'p' | 'w' (webp)
    // key -> key whose file holds the identical image (index line "KEY EXT@OTHER", written by tools/textures/webp_pack.py)
    std::unordered_map<std::string,std::string> alias;
    const std::string& stem(const std::string& key) const { const auto a=alias.find(key); return a==alias.end()?key:a->second; }
    // Merged packs (monster_index): key -> the folder holding that key's file. Empty for an ordinary one-folder pack.
    std::unordered_map<std::string,std::filesystem::path> folders;
    const std::filesystem::path& dir(const std::string& key) const { const auto f=folders.find(key); return f==folders.end()?pack:f->second; }
};
inline std::shared_ptr<const Index> read_index(std::filesystem::path folder, uint64_t rev) {
    auto next=std::make_shared<Index>();
    next->revision=rev;
    next->pack=std::move(folder);
    if(!next->pack.empty()){
        std::ifstream in(next->pack/"index.txt");std::string key,ext;
        while(in>>key>>ext){
            // Keys become file names: no path separators or dots (a pack index must not reach outside its folder).
            auto plain=[](const std::string& k){return k.find_first_of("/\\.:")==std::string::npos;};
            if(key.size()!=16||!plain(key))continue;
            const size_t at=ext.find('@');
            if(at!=std::string::npos){if(ext.size()-at-1!=16||!plain(ext.substr(at+1)))continue;next->alias[key]=ext.substr(at+1);ext.resize(at);}
            next->files[key]=ext=="png"?'p':ext=="webp"?'w':'j';
        }
    }
    return next;
}
inline std::shared_ptr<const Index> index(bool hud=false) {
    // Render and prepare threads can still upload textures during static teardown.
    static auto& mutex=*new std::mutex;
    static auto* const current=new std::shared_ptr<const Index>[2];
    std::lock_guard lock(mutex);
    const uint64_t rev=(hud ? hud_revision : world_revision).load();
    auto& entry=current[hud ? 1 : 0];
    if(!entry || entry->revision!=rev) entry=read_index(pack_path(hud),rev);
    return entry;
}
inline std::shared_ptr<const Index> character_index(const std::string& model) {
    if(model.compare(0,8,"players/")!=0 || model.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789_-/")!=std::string::npos)
        return {};
    static auto& mutex=*new std::mutex;
    static auto& entries=*new std::unordered_map<std::string,std::shared_ptr<const Index>>;
    std::lock_guard lock(mutex);
    const uint64_t rev=world_revision.load();
    auto& entry=entries[model];
    if(!entry || entry->revision!=rev) {
        const auto base=texture_folder("character_textures");
        entry=read_index(base/model,rev);
        if(entry->files.empty() && model=="players/sor/yel00")
            entry=read_index(base/"yellow-sorceress",rev);
    }
    return entry;
}
// Boss and enemy packs: <program folder>/character_textures/monsters/<arcade model>/index.txt, one folder per model, merged
// into one index. A texture is the same arcade image whichever monster shows it, so the lookup is by key alone; when
// several folders list a key the alphabetically first folder supplies the file. Rebuilt when the revision changes.
inline std::shared_ptr<const Index> monster_index() {
    static auto& mutex=*new std::mutex;
    static auto& current=*new std::shared_ptr<const Index>;
    std::lock_guard lock(mutex);
    const uint64_t rev=world_revision.load();
    if(!current || current->revision!=rev) {
        auto next=std::make_shared<Index>();
        next->revision=rev;next->pack=texture_folder("character_textures")/"monsters";
        std::error_code ec;std::vector<std::filesystem::path> packs;
        for(std::filesystem::directory_iterator it(next->pack,ec),end;!ec&&it!=end;it.increment(ec)) {
            std::error_code entry_ec;
            if(it->is_directory(entry_ec)&&!entry_ec)packs.push_back(it->path());
        }
        std::sort(packs.begin(),packs.end(),[](const auto& a,const auto& b){return a.filename().generic_u8string()<b.filename().generic_u8string();});
        for(const auto& folder:packs){
            const auto one=read_index(folder,rev);
            for(const auto& [key,kind]:one->files){
                if(!next->files.emplace(key,kind).second)continue;      // an earlier folder already supplies this key
                next->folders.emplace(key,folder);
                const auto a=one->alias.find(key);if(a!=one->alias.end())next->alias.emplace(key,a->second);
            }
        }
        current=std::move(next);
    }
    return current;
}
// Decodes a .webp pack image to straight (non-premultiplied) RGBA, the same layout WIC's 32bppRGBA gives for PNG/JPG.
// Returns false when the file is missing, not WebP, or not w*4 x h*4 (or 8x when allow8).
inline bool decode_webp(const std::filesystem::path& file,uint32_t w,uint32_t h,bool allow8,std::vector<uint8_t>& result,uint32_t& factor) {
#if defined(GDL_TEXTURE_WEBP)
    std::ifstream in(file,std::ios::binary|std::ios::ate);if(!in)return false;
    const auto size=in.tellg();if(size<=0||size>(std::streamoff(256)<<20))return false;
    std::vector<uint8_t> data(static_cast<size_t>(size));
    if(!in.seekg(0).read(reinterpret_cast<char*>(data.data()),std::streamsize(data.size())))return false;
    int iw=0,ih=0;
    if(data.empty()||!WebPGetInfo(data.data(),data.size(),&iw,&ih)||iw<=0||ih<=0)return false;
    const uint32_t rw=uint32_t(iw),rh=uint32_t(ih);
    factor=allow8&&rw==w*8&&rh==h*8?8u:4u;
    if(rw!=w*factor||rh!=h*factor)return false;
    result.resize(size_t(rw)*rh*4);
    return WebPDecodeRGBAInto(data.data(),data.size(),result.data(),result.size(),int(rw*4))!=nullptr;
#else
    (void)file;(void)w;(void)h;(void)allow8;(void)result;(void)factor;return false;
#endif
}
// hud: the HUD pack and its switch (the 2D layer's cache); otherwise the world pack.
// scale (optional) receives the factor of the image: 4 or 8 (HUD lettering, world backdrop panoramas). Callers that pass no
// scale accept 4x only.
inline bool replacement_key(const std::string& key,uint32_t w,uint32_t h,std::vector<uint8_t>& result,bool hud=false,uint32_t* scale=nullptr,const Index* scoped_pack=nullptr) {
    if(!(hud?hud_enabled:enabled).load()||!w||!h||w>256||h>256)return false;
#if defined(_WIN32)||defined(GDL_TEXTURE_WEBP)
    static const bool trace=std::getenv("GDL_TEXTURE_TRACE")!=nullptr,hud_trace=std::getenv("GDL_HUD_TEXTURE_TRACE")!=nullptr;   // launch switches, read once
    if(hud&&hud_trace)std::fprintf(stderr,"HUD texture: %s %ux%u\n",key.c_str(),w,h);
    const auto idx_ptr = scoped_pack ? nullptr : index(hud);
    const Index& idx = scoped_pack ? *scoped_pack : *idx_ptr;
    if(idx.files.empty())return false;
    const auto found=idx.files.find(key);
    if(found==idx.files.end()){if(hud)return false;++misses;if(trace)std::fprintf(stderr,"HD texture miss: %s %ux%u\n",key.c_str(),w,h);return false;}
    auto active=[&]{if((hud?hud_hits:hits).fetch_add(1)==0)std::fprintf(stderr,hud?"HD HUD textures active: %s\n":"HD world textures active: %s\n",idx.pack.string().c_str());return true;};
    if(found->second=='w'){
        uint32_t factor=4;
        if(decode_webp(idx.dir(key)/(idx.stem(key)+".webp"),w,h,scale!=nullptr,result,factor)){if(scale)*scale=factor;return active();}
        if(hud?hud_trace:trace)std::fprintf(stderr,"HD texture webp rejected: %s %ux%u\n",key.c_str(),w,h);
        if(!hud)++misses;
        return false;
    }
#endif
#ifdef _WIN32
    const auto file=idx.dir(key)/(idx.stem(key)+(found->second=='p'?".png":".jpg"));
    struct Wic {
        IWICImagingFactory* factory=nullptr;bool com=false;
        Wic(){HRESULT hr=CoInitializeEx(nullptr,COINIT_MULTITHREADED);com=SUCCEEDED(hr);CoCreateInstance(CLSID_WICImagingFactory,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&factory));}
        ~Wic(){if(factory)factory->Release();if(com)CoUninitialize();}
    };
    // Release the factory on the decoding thread before its COM apartment
    // goes away. A TLS destructor can run after Windows tears down WIC.
    Wic wic;if(!wic.factory)return false;
    IWICBitmapDecoder* dec=nullptr;IWICBitmapFrameDecode* frame=nullptr;IWICFormatConverter* conv=nullptr;
    HRESULT hr=wic.factory->CreateDecoderFromFilename(file.c_str(),nullptr,GENERIC_READ,WICDecodeMetadataCacheOnLoad,&dec);
    if(SUCCEEDED(hr))hr=dec->GetFrame(0,&frame);
    UINT rw=0,rh=0;if(SUCCEEDED(hr))hr=frame->GetSize(&rw,&rh);
    const uint32_t factor=scale&&rw==w*8&&rh==h*8?8u:4u;
    if(SUCCEEDED(hr)&&(rw!=w*factor||rh!=h*factor))hr=E_INVALIDARG;
    if(SUCCEEDED(hr))hr=wic.factory->CreateFormatConverter(&conv);
    if(SUCCEEDED(hr))hr=conv->Initialize(frame,GUID_WICPixelFormat32bppRGBA,WICBitmapDitherTypeNone,nullptr,0,WICBitmapPaletteTypeCustom);
    if(SUCCEEDED(hr)){result.resize(size_t(rw)*rh*4);hr=conv->CopyPixels(nullptr,rw*4,UINT(result.size()),result.data());}
    if(conv)conv->Release();if(frame)frame->Release();if(dec)dec->Release();
    if(SUCCEEDED(hr)){if(scale)*scale=factor;return active();}
    if(!hud)++misses;
#elif !defined(GDL_TEXTURE_WEBP)
    (void)key;(void)result;(void)hud;(void)scale;
#endif
    return false;
}

inline bool replacement(const uint8_t* rgba,uint32_t w,uint32_t h,std::vector<uint8_t>& result,bool hud=false,
                        uint32_t* scale=nullptr,const std::string& character_model={}) {
    if(!(hud?hud_enabled:enabled).load()||!w||!h||w>256||h>256)return false;
    if(!hud&&!character_model.empty()&&!characters_enabled.load())return false;
    const auto key = identity(rgba,w,h);
    if (!character_model.empty() && !hud) {
        const auto pack=character_index(character_model);
        if (pack && pack->files.count(key) && replacement_key(key,w,h,result,false,scale,pack.get())) return true;
    }
    if (!hud) {   // bosses and enemies: after the player's own outfit, before the optional world pack
        const auto pack=monster_index();
        if (pack->files.count(key) && replacement_key(key,w,h,result,false,scale,pack.get())) return true;
    }
    return replacement_key(key,w,h,result,hud,scale);
}

// HUD key aliases (runtime/code_char_art.cpp, simulation thread): arcade HUD key -> pack key the 2D layer shows instead
// while it holds (a code character's select column). Empty almost always; lookups then cost one relaxed load.
inline std::mutex& hud_alias_mutex() { static std::mutex& m=*new std::mutex; return m; }
inline std::unordered_map<uint64_t,std::string>& hud_alias_table() { static auto& t=*new std::unordered_map<uint64_t,std::string>; return t; }
inline std::atomic<bool> hud_alias_active{false};
inline void set_hud_aliases(std::unordered_map<uint64_t,std::string> next) {
    if(next.empty()&&!hud_alias_active.load(std::memory_order_relaxed))return;
    std::lock_guard lock(hud_alias_mutex());
    hud_alias_table().swap(next);
    hud_alias_active.store(!hud_alias_table().empty());
}
// The aliases belong to a captured frame, not to "now": the scene is drawn later from snapshots, so a table set from
// the live game would show one or two frames of the plain class whenever a code character's base class changes.
// The provider (code_char_art) is called on the simulation thread at every scene capture; the presenter merges the
// tables of the capture pair it draws and calls set_hud_aliases (runtime/gpu/scene_source.cpp).
using HudAliases=std::unordered_map<uint64_t,std::string>;
using HudAliasProvider=std::shared_ptr<const HudAliases>(*)(const uint8_t* ram,size_t size);
inline std::atomic<HudAliasProvider> hud_alias_provider{nullptr};
inline std::shared_ptr<const HudAliases> capture_hud_aliases(const uint8_t* ram,size_t size) {
    const HudAliasProvider f=hud_alias_provider.load(std::memory_order_acquire);
    return f&&ram?f(ram,size):nullptr;
}
inline std::string hud_alias(uint64_t key) {
    if(!key||!hud_alias_active.load(std::memory_order_relaxed))return {};
    std::lock_guard lock(hud_alias_mutex());
    const auto found=hud_alias_table().find(key);
    return found==hud_alias_table().end()?std::string():found->second;
}
}
