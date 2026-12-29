#include "game_data.h"
#include "../move_file_retry.h"
#include "../user_data_path.h"
#include "chd_image.h"
#include "hashes.h"
#include "fsys.h"
#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <iostream>
#include <thread>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <fstream>
#include <map>
#include <memory>
#include <sstream>
#include <stdexcept>
#include <vector>
#ifndef _WIN32
#include <cerrno>
#include <fcntl.h>
#include <unistd.h>
#endif

// miniz (compiled into gdl_chdr through libchdr's unity build): raw-deflate inflate for ZIP members.
extern "C" size_t tinfl_decompress_mem_to_mem(void *out,size_t out_len,const void *in,size_t in_len,int flags);

namespace gdl::import {
namespace fs=std::filesystem;
namespace {
std::string u8(const fs::path &p){const auto s=p.u8string();return std::string(s.begin(),s.end());}
fs::path from_u8(const std::string &s){
#ifdef __cpp_char8_t
    return fs::path(std::u8string(s.begin(),s.end()));   // C++20: u8path is deprecated
#else
    return fs::u8path(s);
#endif
}
bool same_name_ci(const std::string &a,const std::string &b){   // ZIP member names: ASCII case-insensitive (Linux file names are not)
    if(a.size()!=b.size())return false;
    for(size_t i=0;i<a.size();++i){char x=a[i],y=b[i];if(x>='A'&&x<='Z')x=char(x+32);if(y>='A'&&y<='Z')y=char(y+32);if(x!=y)return false;}
    return true;
}
std::string hex32(uint32_t v){char t[16];std::snprintf(t,sizeof t,"%08x",v);return t;}
std::string mib(uint64_t bytes){char t[32];std::snprintf(t,sizeof t,"%.1f GB",double(bytes)/1e9);return t;}
uint16_t le16(const uint8_t *p){return uint16_t(p[0]|(p[1]<<8));}
uint32_t le32(const uint8_t *p){return uint32_t(p[0])|(uint32_t(p[1])<<8)|(uint32_t(p[2])<<16)|(uint32_t(p[3])<<24);}
constexpr char where[]="\n\nYou need the MAME 0.289 Gauntlet Dark Legacy set: the ROM set gauntdl.zip and the hard disk gauntdl.chd "
    "(or that disk converted to a raw image, 3,228,696,576 bytes). The game ships no game files.";
void cancelled(Progress &progress){if(progress.cancel.load())throw std::runtime_error("The import was cancelled. Nothing was changed.");}
// Large sequential reads and writes; std::fstream with an explicit buffer.
struct Reader {
    std::ifstream in;
    explicit Reader(const fs::path &p):in(p,std::ios::binary){if(!in)throw std::runtime_error("cannot open "+u8(p));}
    size_t read(void *out,size_t n){in.read(static_cast<char*>(out),std::streamsize(n));return size_t(in.gcount());}
};
struct Writer {
    fs::path path;std::ofstream out;
    explicit Writer(const fs::path &p):path(p),out(p,std::ios::binary|std::ios::trunc){if(!out)throw std::runtime_error("cannot create "+u8(p));}
    void write(const void *data,size_t n){out.write(static_cast<const char*>(data),std::streamsize(n));if(!out)throw std::runtime_error("cannot write "+u8(path)+" (is the disk full?)");}
    void close(){out.close();if(!out)throw std::runtime_error("cannot write "+u8(path)+" (is the disk full?)");}
};
void flush_file(const fs::path &p){
#ifdef _WIN32
    HANDLE h=INVALID_HANDLE_VALUE;
    for(int attempt=0;attempt<20;++attempt){
        h=CreateFileW(p.c_str(),GENERIC_WRITE,FILE_SHARE_READ,nullptr,OPEN_EXISTING,FILE_ATTRIBUTE_NORMAL,nullptr);
        if(h!=INVALID_HANDLE_VALUE)break;
        const DWORD err=GetLastError();
        if(err!=ERROR_ACCESS_DENIED&&err!=ERROR_SHARING_VIOLATION&&err!=ERROR_LOCK_VIOLATION)break;
        Sleep(25);
    }
    if(h==INVALID_HANDLE_VALUE)
        throw std::runtime_error("cannot flush "+u8(p)+": "+std::error_code(int(GetLastError()),std::system_category()).message());
    const bool ok=FlushFileBuffers(h)!=0;
    const DWORD ferr=ok?ERROR_SUCCESS:GetLastError();
    CloseHandle(h);
    if(!ok)throw std::runtime_error("cannot flush "+u8(p)+": "+std::error_code(int(ferr),std::system_category()).message());
#else
    int fd=-1;
    do{fd=::open(p.c_str(),O_RDONLY|O_CLOEXEC);}while(fd<0&&errno==EINTR);
    if(fd<0)throw std::runtime_error("cannot flush "+u8(p)+": "+std::error_code(errno,std::generic_category()).message());
    int r=0;
    do{r=::fsync(fd);}while(r!=0&&errno==EINTR);
    const int ferr=r==0?0:errno;
    ::close(fd);
    if(r!=0)throw std::runtime_error("cannot flush "+u8(p)+": "+std::error_code(ferr,std::generic_category()).message());
#endif
}
void write_atomically(const fs::path &target,const std::string &bytes){
    auto tmp=target;tmp+=".tmp";
    std::error_code ec;
    try{Writer w(tmp);w.write(bytes.data(),bytes.size());w.close();flush_file(tmp);}
    catch(...){fs::remove(tmp,ec);throw;}   // a full disk leaves no half-written temporary behind
#ifdef _WIN32
    if(!gdl::move_file_retrying(tmp.c_str(),target.c_str(),MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH)){
        fs::remove(tmp,ec);throw std::runtime_error("cannot replace "+u8(target));
    }
#else
    fs::rename(tmp,target,ec);
    if(ec){fs::remove(tmp,ec);throw std::runtime_error("cannot replace "+u8(target));}
#endif
}
std::string now_text(){
    const std::time_t t=std::time(nullptr);std::tm local{};
#ifdef _WIN32
    localtime_s(&local,&t);
#else
    localtime_r(&t,&local);
#endif
    char text[32];std::strftime(text,sizeof text,"%Y-%m-%d %H:%M:%S",&local);return text;
}
long long mtime_ticks(const fs::path &p){std::error_code ec;const auto t=fs::last_write_time(p,ec);return ec?0:(long long)t.time_since_epoch().count();}
struct ZipMember {std::string name;uint32_t method=0,crc=0,packed=0,size=0,local=0;};
// Central directory of a ZIP (no ZIP64: a MAME ROM set is small).
std::vector<ZipMember> zip_directory(std::ifstream &in,uint64_t file_size,const std::string &label){
    const uint64_t tail=std::min<uint64_t>(file_size,65535+22);
    std::vector<uint8_t> buf(size_t(tail),0);
    in.seekg(std::streamoff(file_size-tail));in.read(reinterpret_cast<char*>(buf.data()),std::streamsize(tail));
    if(!in||tail<22)throw std::runtime_error(label+" is not a ZIP archive.");
    size_t end=tail-22;bool found=false;
    for(;;){if(le32(buf.data()+end)==0x06054b50u){found=true;break;}if(!end)break;--end;}
    if(!found)throw std::runtime_error(label+" is not a ZIP archive (no directory found).");
    const unsigned count=le16(buf.data()+end+10);const uint32_t dir_size=le32(buf.data()+end+12),dir_at=le32(buf.data()+end+16);
    if(dir_at==0xFFFFFFFFu||uint64_t(dir_at)+dir_size>file_size)throw std::runtime_error(label+" is a ZIP64 or damaged archive; a MAME ROM set is a plain ZIP.");
    std::vector<uint8_t> dir(dir_size);in.seekg(dir_at);in.read(reinterpret_cast<char*>(dir.data()),std::streamsize(dir_size));
    if(!in)throw std::runtime_error(label+": cannot read the ZIP directory.");
    std::vector<ZipMember> out;size_t at=0;
    for(unsigned i=0;i<count;++i){
        if(at+46>dir.size()||le32(dir.data()+at)!=0x02014b50u)throw std::runtime_error(label+": the ZIP directory is damaged.");
        ZipMember m;m.method=le16(dir.data()+at+10);m.crc=le32(dir.data()+at+16);m.packed=le32(dir.data()+at+20);m.size=le32(dir.data()+at+24);m.local=le32(dir.data()+at+42);
        const unsigned nl=le16(dir.data()+at+28),xl=le16(dir.data()+at+30),cl=le16(dir.data()+at+32);
        if(at+46+nl>dir.size())throw std::runtime_error(label+": the ZIP directory is damaged.");
        m.name.assign(reinterpret_cast<const char*>(dir.data()+at+46),nl);
        out.push_back(m);at+=46+size_t(nl)+xl+cl;
    }
    return out;
}
std::vector<uint8_t> zip_read(std::ifstream &in,uint64_t file_size,const ZipMember &m,const std::string &label){
    uint8_t lh[30];in.seekg(m.local);in.read(reinterpret_cast<char*>(lh),30);
    if(!in||le32(lh)!=0x04034b50u)throw std::runtime_error(label+": "+m.name+" is damaged (bad local header).");
    const uint64_t start=uint64_t(m.local)+30+le16(lh+26)+le16(lh+28);
    if(start+m.packed>file_size||m.size>64u*1024*1024||m.packed>128u*1024*1024)throw std::runtime_error(label+": "+m.name+" is damaged (data out of range).");
    std::vector<uint8_t> packed(m.packed);in.seekg(std::streamoff(start));in.read(reinterpret_cast<char*>(packed.data()),std::streamsize(m.packed));
    if(!in)throw std::runtime_error(label+": cannot read "+m.name+".");
    if(m.method==0)return packed;
    if(m.method!=8)throw std::runtime_error(label+": "+m.name+" uses an unsupported compression method ("+std::to_string(m.method)+").");
    std::vector<uint8_t> out(m.size?m.size:1);
    const size_t n=tinfl_decompress_mem_to_mem(out.data(),out.size(),packed.data(),packed.size(),0);
    if(n==size_t(-1)||n!=m.size)throw std::runtime_error(label+": "+m.name+" is damaged (it does not decompress).");
    out.resize(m.size);return out;
}
std::map<std::string,std::string> read_ini(const fs::path &p){
    std::map<std::string,std::string> v;std::ifstream in(p,std::ios::binary);std::string line;
    while(std::getline(in,line)){if(!line.empty()&&line.back()=='\r')line.pop_back();if(line.empty()||line[0]=='#')continue;const auto eq=line.find('=');if(eq!=std::string::npos)v[line.substr(0,eq)]=line.substr(eq+1);}
    return v;
}
unsigned import_threads(unsigned most){
    unsigned workers=std::max(1u,std::thread::hardware_concurrency());
    workers=std::min(workers>2?workers-2:1u,most);
    if(const char *v=std::getenv("GDL_IMPORT_THREADS"))if(const int n=std::atoi(v);n>0)workers=unsigned(std::min(n,64));
    return workers;
}
// Runs `logical` bytes through `w` (nullptr: hash only) and returns the SHA-1 of the data. The batches are produced by
// `workers` threads, each with its own source made by `open()` and called as source(offset,out,bytes); the SHA-1 and the
// file writes consume them strictly in order on two further threads. Same bytes, same order, same checks as one
// sequential loop, which was bound by the sum of reading (or LZMA/FLAC decoding), hashing and writing.
template<class Open> std::string ring_import(uint64_t logical,size_t batch_bytes,unsigned workers,Open open,Writer *w,Progress &progress){
    const uint64_t batches=(logical+batch_bytes-1)/batch_bytes;
    const size_t slots=size_t(workers)*2+2;
    struct Slot {std::vector<uint8_t> data;size_t bytes=0;uint64_t batch=UINT64_MAX;};
    std::vector<Slot> ring(slots);
    for(auto &s:ring)s.data.resize(batch_bytes);
    std::mutex m;std::condition_variable cv;
    uint64_t next=0,hashed=0,written=w?0:UINT64_MAX;bool abort=false;std::string error;
    auto fail=[&](const std::string &e){std::lock_guard l(m);if(!abort){abort=true;error=e;}cv.notify_all();};
    auto worker=[&]{
        try{
            auto source=open();
            for(;;){
                uint64_t b;
                {
                    std::unique_lock l(m);
                    if(abort||next>=batches)return;
                    b=next++;
                    // The slot is free once both consumers are past the batch it held.
                    cv.wait(l,[&]{return abort||b-std::min({hashed,written,b})<slots;});
                    if(abort)return;
                }
                if(progress.cancel.load(std::memory_order_relaxed)){fail("cancelled");return;}
                Slot &s=ring[b%slots];
                const uint64_t at=b*batch_bytes;const size_t bytes=size_t(std::min<uint64_t>(batch_bytes,logical-at));
                source(at,s.data.data(),bytes);
                {std::lock_guard l(m);s.bytes=bytes;s.batch=b;}
                cv.notify_all();
            }
        }catch(const std::exception &e){fail(e.what());}
    };
    // In-order consumer: waits for batch b, runs `use`, then advances `counter`.
    auto consume=[&](uint64_t &counter,auto use){
        try{
            for(uint64_t b=0;b<batches;++b){
                Slot *s=nullptr;
                {
                    std::unique_lock l(m);
                    cv.wait(l,[&]{return abort||ring[b%slots].batch==b;});
                    if(abort)return;
                    s=&ring[b%slots];
                }
                use(*s);
                {std::lock_guard l(m);counter=b+1;}
                cv.notify_all();
            }
        }catch(const std::exception &e){fail(e.what());}
    };
    Sha1 sha;uint64_t done=0;
    std::vector<std::thread> pool;
    // If a worker cannot start, wake the threads already waiting on the
    // ring and join them before unwinding. A joinable thread would terminate
    // the application and leave a partial import on disk.
    pool.reserve(workers+1);
    try{
        for(unsigned i=0;i<workers;++i)pool.emplace_back(worker);
        if(w)pool.emplace_back([&]{consume(written,[&](Slot &s){w->write(s.data.data(),s.bytes);done+=s.bytes;progress.done=done;
                                                       if(progress.cancel.load())fail("cancelled");});});
    }catch(const std::exception &e){
        {std::lock_guard l(m);abort=true;}
        cv.notify_all();
        for(auto &t:pool)t.join();
        throw std::runtime_error(std::string("cannot create an import worker: ")+e.what());
    }
    consume(hashed,[&](Slot &s){sha.update(s.data.data(),s.bytes);if(!w){done+=s.bytes;progress.done=done;}});
    for(auto &t:pool)t.join();
    if(abort){if(progress.cancel.load())cancelled(progress);throw std::runtime_error(error);}
    if(done!=logical)throw std::runtime_error("the source holds "+std::to_string(done)+" of "+std::to_string(logical)+" bytes");
    progress.done=done;
    return sha.hex();
}
// Decompresses the whole CHD into `w` and returns the SHA-1 of the raw data. Each worker has its own libchdr handle
// (a handle is not thread-safe).
std::string decompress_chd(const fs::path &disk,const ChdInfo &info,Writer &w,Progress &progress){
    const uint32_t hb=info.hunk_bytes;
    if(!hb||hb>(64u<<20))throw std::runtime_error("the CHD has an unusable hunk size ("+std::to_string(hb)+" bytes)");   // the ring is sized from it
    if(uint64_t(info.total_hunks)*hb<info.logical_bytes)throw std::runtime_error("the CHD holds "+std::to_string(uint64_t(info.total_hunks)*hb)+" of "+std::to_string(info.logical_bytes)+" bytes");
    const uint32_t per_batch=std::max<uint32_t>(1,(4u<<20)/hb);
    return ring_import(info.logical_bytes,size_t(per_batch)*hb,import_threads(24),[&]{
        return [chd=std::make_unique<ChdImage>(disk),hb](uint64_t at,uint8_t *out,size_t bytes){
            for(size_t i=0;i*hb<bytes;++i)chd->read_hunk(uint32_t(at/hb+i),out+i*hb);   // whole hunks: `out` holds a full batch
        };
    },&w,progress);
}
// The raw image, read by a few threads: hashed, and copied into `w` when it is given.
std::string hash_raw(const fs::path &disk,uint64_t size,Writer *w,Progress &progress){
    return ring_import(size,4u<<20,import_threads(4),[&]{
        return [r=std::make_unique<Reader>(disk),label=u8(disk)](uint64_t at,uint8_t *out,size_t bytes){
            r->in.seekg(std::streamoff(at));
            if(!r->in||r->read(out,bytes)!=bytes)throw std::runtime_error("Cannot read all of "+label+".");
        };
    },w,progress);
}
// The game program from a raw image, checked like the boot ROM finds it.
std::vector<uint8_t> extract_executable(const fs::path &image){
    std::vector<uint8_t> file;
    try{
        FsysDisk disk{image};
        const auto &entry=disk.find("/CODE/vmunix");
        if(disk.header(entry.inode).sector!=disk.executable_header_sectors()[disk.copy()])throw std::runtime_error("/CODE/vmunix is not the executable the boot sector names");
        file=disk.read_file("/CODE/vmunix");
    }catch(const std::exception &e){
        throw std::runtime_error(std::string("The disk image is not a Gauntlet Dark Legacy hard disk: ")+e.what()+where);
    }
    Sha256 h;h.update(file.data(),file.size());const auto sha=h.hex();
    if(file.size()!=kExecutableBytes||sha!=kExecutableSha256)
        throw std::runtime_error("The disk holds a different version of the game (program /CODE/vmunix: "+std::to_string(file.size())+" bytes, SHA-256 "+sha+
            "). This build runs DL 2.52 only (SHA-256 "+kExecutableSha256+")."+where);
    return file;
}
}

std::string path_text(const fs::path &p){return u8(p);}
fs::path text_path(const std::string &s){return from_u8(s);}
const char *stage_text(Stage s){
    switch(s){
        case Stage::Idle:return "Waiting";case Stage::CheckingRoms:return "Checking the ROM set";case Stage::CheckingDisk:return "Checking the disk image";
        case Stage::Decompressing:return "Decompressing the CHD";case Stage::Hashing:return "Verifying the disk image";case Stage::Copying:return "Copying the disk image";
        case Stage::Extracting:return "Reading the game program";case Stage::Writing:return "Saving";case Stage::Done:return "Done";
        case Stage::Failed:return "Failed";case Stage::Cancelled:return "Cancelled";
    }
    return "";
}
fs::path default_data_folder(){
    // Wide environment on Windows (user_data_path.h): getenv() would turn a non-ASCII path into the wrong characters.
    if(auto dir=gdl::env_path("GDL_DATA_DIR");!dir.empty())return dir;
    auto root=gdl::env_path("GDL_DATA_ROOT");
    if(root.empty())root=gdl::env_path("RECOMPLAUNCHER_DATA");
    if(!root.empty())return root/"game";
    if(auto folder=gdl::user_data_path();!folder.empty())return folder/"data";
    return fs::current_path()/"GauntletDL-data";
}
std::string disk_kind(const fs::path &disk){
    std::error_code ec;
    if(!fs::is_regular_file(disk,ec))return {};
    if(is_chd_file(disk))return "CHD";
    return fs::file_size(disk,ec)==kDiskBytes&&!ec?"raw":"";
}
void verify_rom_set(const fs::path &rom_zip){
    const std::string label=u8(rom_zip.filename());
    std::error_code ec;
    if(!fs::is_regular_file(rom_zip,ec))throw std::runtime_error("The ROM set was not found:\n"+u8(rom_zip)+where);
    const uint64_t size=fs::file_size(rom_zip,ec);
    if(ec)throw std::runtime_error("Cannot inspect the ROM set:\n"+u8(rom_zip));
    std::ifstream in(rom_zip,std::ios::binary);if(!in)throw std::runtime_error("Cannot open the ROM set:\n"+u8(rom_zip));
    const auto members=zip_directory(in,size,label);
    for(const auto &want:kRomFiles){
        const ZipMember *m=nullptr;
        for(const auto &x:members){const auto slash=x.name.find_last_of("/\\");if(same_name_ci(slash==std::string::npos?x.name:x.name.substr(slash+1),want.name)){m=&x;break;}}
        if(!m)throw std::runtime_error(label+" does not contain "+want.name+" ("+want.what+"). This is not the MAME gauntdl ROM set, or an incomplete one."+where);
        const auto bytes=zip_read(in,size,*m,label);
        const uint32_t crc=crc32(bytes.data(),bytes.size());
        if(bytes.size()!=want.size||crc!=want.crc)
            throw std::runtime_error(std::string(want.name)+" in "+label+" is a wrong or bad dump: "+std::to_string(bytes.size())+" bytes, CRC "+hex32(crc)+
                "; expected "+std::to_string(want.size)+" bytes, CRC "+hex32(want.crc)+"."+where);
        if(crc!=m->crc)throw std::runtime_error(label+": "+want.name+" does not match the CRC stored in the archive (damaged archive).");
    }
}
bool load(const fs::path &folder,GameData &out,std::string *why){
    const auto manifest=folder/"game_data.ini";std::error_code ec;
    auto fail=[&](const std::string &w){if(why)*why=w;return false;};
    if(!fs::is_regular_file(manifest,ec))return fail("no imported game files in "+u8(folder));
    auto v=read_ini(manifest);
    if(v["format"]!="1")return fail("the import manifest has an unknown format");
    GameData d;d.folder=folder;d.manifest=manifest;d.disk_image=from_u8(v["disk_image"]);d.rom_zip=from_u8(v["rom_zip"]);d.executable=from_u8(v["executable"]);
    d.disk_source=v["disk_source"];d.imported_at=v["imported_at"];d.source_disk=v["source_disk"];d.source_roms=v["source_roms"];
    if(v["disk_raw_sha1"]!=kRawSha1)return fail("the import manifest names another disk");
    if(!fs::is_regular_file(d.disk_image,ec)||fs::file_size(d.disk_image,ec)!=kDiskBytes)return fail("the imported disk image is missing or changed: "+u8(d.disk_image));
    if(d.disk_source=="raw"&&std::to_string(mtime_ticks(d.disk_image))!=v["disk_mtime"])return fail("the disk image was changed after the import: "+u8(d.disk_image));
    if(!fs::is_regular_file(d.rom_zip,ec)||std::to_string(fs::file_size(d.rom_zip,ec))!=v["rom_zip_bytes"])return fail("the imported ROM set is missing or changed: "+u8(d.rom_zip));
    if(!fs::is_regular_file(d.executable,ec)||fs::file_size(d.executable,ec)!=kExecutableBytes)return fail("the extracted game program is missing: "+u8(d.executable));
    out=d;return true;
}
GameData import_game_data(const fs::path &destination,const fs::path &rom_zip,const fs::path &disk,Progress &progress,const Options &options){
    auto stage=[&](Stage s,uint64_t total,const std::string &msg){progress.stage=int(s);progress.done=0;progress.total=total;progress.set_message(msg);};
    try{
        std::error_code ec;
        // A launcher may use different working directories for prepare and play.
        const auto folder=fs::absolute(destination);
        fs::create_directories(folder,ec);
        if(!fs::is_directory(folder,ec))throw std::runtime_error("Cannot create the data folder:\n"+u8(folder));
        stage(Stage::CheckingRoms,0,u8(rom_zip.filename()));
        cancelled(progress);
        // Never remove or truncate a selected source as a stale temporary.
        // Check both inputs before cleaning up any files from a previous run.
        constexpr const char *temporary[]={"gauntdl.img.partial","vmunix.elf.tmp","gauntdl.zip.tmp","game_data.ini.tmp"};
        for(const char *name:temporary){
            const auto path=folder/name;
            if(fs::equivalent(path,rom_zip,ec)||fs::equivalent(path,disk,ec))
                throw std::runtime_error("A selected file is in the import staging location. Move it before importing:\n"+u8(path));
        }
        verify_rom_set(rom_zip);
        cancelled(progress);
        stage(Stage::CheckingDisk,0,u8(disk.filename()));
        if(!fs::is_regular_file(disk,ec))throw std::runtime_error("The disk image was not found:\n"+u8(disk)+where);
        for(const char *name:temporary)fs::remove(folder/name,ec);
        const fs::path image_target=folder/"gauntdl.img";
        fs::path image=disk;std::string source="raw";
        const bool chd=is_chd_file(disk);
        const auto old_manifest=read_ini(folder/"game_data.ini");
        const bool target_verified=old_manifest.count("disk_image")&&from_u8(old_manifest.at("disk_image"))==image_target&&
            old_manifest.count("disk_raw_sha1")&&old_manifest.at("disk_raw_sha1")==kRawSha1&&old_manifest.count("disk_mtime");
        // Moves a finished temporary image over gauntdl.img. When that file is open (the running game
        // reads it during a re-import from Options) and was itself verified, the identical old file stays.
        auto place=[&](const fs::path &partial){
            std::error_code e;
#ifdef _WIN32
            if(!gdl::move_file_retrying(partial.c_str(),image_target.c_str(),MOVEFILE_REPLACE_EXISTING))
                e=std::error_code(int(GetLastError()),std::system_category());
#else
            fs::rename(partial,image_target,e);
#endif
            if(e){
                std::error_code sz_ec;
                if(target_verified&&fs::file_size(image_target,sz_ec)==kDiskBytes&&!sz_ec&&
                   std::to_string(mtime_ticks(image_target))==old_manifest.at("disk_mtime")){fs::remove(partial,sz_ec);return;}
                fs::remove(partial,sz_ec);throw std::runtime_error("Cannot replace "+u8(image_target)+". Close other programs that use it and try again.");
            }
        };
        auto need_space=[&](){
            const auto info=fs::space(folder,ec);
            if(!ec&&info.available<kDiskBytes+(64ull<<20))
                throw std::runtime_error("Not enough free space in "+u8(folder)+": the disk image needs "+mib(kDiskBytes)+", "+mib(info.available)+" are free.");
        };
        if(chd){
            std::unique_ptr<ChdImage> chd_image;
            try{chd_image=std::make_unique<ChdImage>(disk);}
            catch(const std::exception &e){throw std::runtime_error(u8(disk.filename())+" cannot be read as a CHD: "+e.what()+where);}
            const auto &info=chd_image->info();
            if(!info.parent_sha1.empty())throw std::runtime_error(u8(disk.filename())+" is a CHD difference file that needs a parent; use the complete gauntdl.chd."+where);
            if(info.logical_bytes!=kDiskBytes||(info.sha1!=kChdSha1&&info.raw_sha1!=kRawSha1))
                throw std::runtime_error(u8(disk.filename())+" is a different disk (CHD SHA-1 "+info.sha1+", "+std::to_string(info.logical_bytes)+" bytes). This build needs the DL 2.52 disk, CHD SHA-1 "+kChdSha1+"."+where);
            need_space();
            const fs::path partial=folder/"gauntdl.img.partial";
            stage(Stage::Decompressing,info.logical_bytes,u8(disk.filename())+" ("+info.codecs+")");
            std::string got;
            {
                Writer w(partial);
                try{
                    got=decompress_chd(disk,info,w,progress);
                    w.close();
                }catch(const std::exception &e){
                    w.out.close();std::error_code e2;fs::remove(partial,e2);
                    if(progress.cancel.load())throw;
                    if(std::string(e.what()).rfind("cannot write",0)==0||std::string(e.what()).rfind("cannot create",0)==0)throw;   // disk full etc.: not the CHD's fault
                    throw std::runtime_error(u8(disk.filename())+" is damaged: "+e.what()+". Get a good copy of the CHD (MAME's -verify reports damaged CHDs)."+where);
                }
            }
            if(got!=kRawSha1){fs::remove(partial,ec);throw std::runtime_error(u8(disk.filename())+" is damaged: its data has SHA-1 "+got+", the CHD header promises "+kRawSha1+"."+where);}
            stage(Stage::Writing,0,"gauntdl.img");
            place(partial);
            image=image_target;source="chd";
        }else{
            const uint64_t size=fs::file_size(disk,ec);
            if(ec||size!=kDiskBytes)
                throw std::runtime_error(u8(disk.filename())+" is neither a CHD nor the raw disk image ("+std::to_string(ec?0:size)+" bytes; the raw image is "+std::to_string(kDiskBytes)+" bytes)."+where);
            std::error_code eq_ec;
            const bool same_disk=fs::equivalent(disk,image_target,eq_ec)&&!eq_ec;
            const bool copy=options.copy_raw&&!same_disk&&fs::absolute(disk)!=fs::absolute(image_target);
            if(copy)need_space();
            const fs::path partial=folder/"gauntdl.img.partial";
            stage(copy?Stage::Copying:Stage::Hashing,size,u8(disk.filename()));
            std::string got;
            {
                std::unique_ptr<Writer> w;if(copy)w=std::make_unique<Writer>(partial);
                try{
                    got=hash_raw(disk,size,w.get(),progress);
                    if(w)w->close();
                }catch(...){if(w){w->out.close();std::error_code e2;fs::remove(partial,e2);}throw;}
            }
            if(got!=kRawSha1){
                if(copy)fs::remove(partial,ec);
                throw std::runtime_error(u8(disk.filename())+" is a wrong or damaged disk image: SHA-1 "+got+", expected "+kRawSha1+
                    " (the raw data of gauntdl.chd, CHD SHA-1 "+kChdSha1+")."+where);
            }
            if(copy){stage(Stage::Writing,0,"gauntdl.img");place(partial);image=image_target;source="raw_copy";}
            else image=fs::absolute(disk);
        }
        stage(Stage::Extracting,0,"/CODE/vmunix");
        const auto executable=extract_executable(image);
        cancelled(progress);
        stage(Stage::Writing,0,"game_data.ini");
        write_atomically(folder/"vmunix.elf",std::string(executable.begin(),executable.end()));
        const fs::path zip_target=folder/"gauntdl.zip";
        std::error_code zip_eq_ec;
        const bool same_zip=fs::equivalent(rom_zip,zip_target,zip_eq_ec)&&!zip_eq_ec;
        if(!same_zip&&fs::absolute(rom_zip)!=fs::absolute(zip_target)){
            std::ifstream in(rom_zip,std::ios::binary);std::ostringstream all;all<<in.rdbuf();
            // Streaming rdbuf() leaves in's state untouched on a read error: compare the byte count.
            auto bytes=all.str();std::error_code size_ec;const auto expected=fs::file_size(rom_zip,size_ec);
            if((!in&&!in.eof())||size_ec||bytes.size()!=expected)throw std::runtime_error("Cannot read "+u8(rom_zip));
            write_atomically(zip_target,bytes);
        }
        std::error_code zip_sz_ec;
        const uint64_t zip_bytes=fs::file_size(zip_target,zip_sz_ec);
        if(zip_sz_ec)throw std::runtime_error("Cannot inspect "+u8(zip_target));
        GameData d;d.folder=folder;d.manifest=folder/"game_data.ini";d.disk_image=image;d.rom_zip=zip_target;d.executable=folder/"vmunix.elf";
        d.disk_source=source;d.imported_at=now_text();d.source_disk=u8(fs::absolute(disk));d.source_roms=u8(fs::absolute(rom_zip));
        std::ostringstream m;
        m<<"# Gauntlet Dark Legacy: game files imported from the player's own MAME set (written by the game; do not edit)\n"
         <<"format=1\nimported_at="<<d.imported_at<<"\ndisk_source="<<source<<"\ndisk_image="<<u8(image)<<"\ndisk_bytes="<<kDiskBytes
         <<"\ndisk_raw_sha1="<<kRawSha1<<"\ndisk_chd_sha1="<<kChdSha1<<"\ndisk_mtime="<<mtime_ticks(image)
         <<"\nrom_zip="<<u8(zip_target)<<"\nrom_zip_bytes="<<zip_bytes
         <<"\nexecutable="<<u8(d.executable)<<"\nexecutable_sha256="<<kExecutableSha256
         <<"\nsource_disk="<<d.source_disk<<"\nsource_roms="<<d.source_roms<<"\n";
        write_atomically(d.manifest,m.str());
        stage(Stage::Done,0,"Imported");
        progress.finished=true;
        return d;
    }catch(const std::exception &e){
        progress.failed_stage=progress.stage.load();
        progress.stage=int(progress.cancel.load()?Stage::Cancelled:Stage::Failed);
        progress.set_error(e.what());progress.finished=true;
        throw;
    }
}
}
