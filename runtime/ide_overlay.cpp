// Versioned native save overlay. CRC-64/ECMA-182 detects accidental corruption
// and binds the save to every byte of the original disk; it is not authentication.
#include "move_file_retry.h"
#include "ide.h"
#include "save_writer.h"
#include <atomic>
#include <algorithm>
#include <chrono>
#include <cstring>
#include <vector>
#include <system_error>
#include <cstdio>
#include <cstdlib>
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#else
#include <cerrno>
#include <fcntl.h>
#include <unistd.h>
#endif
namespace gdl {
namespace {
constexpr uint64_t MaxSavedSectors=524288; // 256 MiB of completed sector data.
constexpr uint64_t HeaderSize=64,RecordSize=516;
constexpr char Magic[8]={'G','D','L','I','D','E','1','\0'};
uint64_t crc64(uint64_t crc,const uint8_t* p,size_t length){
    static const auto table=[](){
        std::array<uint64_t,256> result{};
        for(unsigned i=0;i<256;++i){
            uint64_t n=uint64_t(i)<<56;
            for(unsigned j=0;j<8;++j)n=(n<<1)^((n>>63)?UINT64_C(0x42f0e1eba9ea3693):0);
            result[i]=n;
        }
        return result;
    }();
    for(size_t n=0;n<length;++n)crc=table[uint8_t((crc>>56)^p[n])]^(crc<<8);
    return crc;
}
void put(uint8_t* p,uint64_t v,unsigned width){for(unsigned n=0;n<width;++n)p[n]=uint8_t(v>>(8*n));}
uint64_t get(const uint8_t* p,unsigned width){uint64_t v=0;for(unsigned n=0;n<width;++n)v|=uint64_t(p[n])<<(8*n);return v;}
void exact_read(std::istream& in,uint8_t* p,size_t n){
    if(!in.read(reinterpret_cast<char*>(p),static_cast<std::streamsize>(n)))
        throw std::runtime_error("truncated IDE save overlay");
}
void exact_write(std::ostream& out,const uint8_t* p,size_t n){
    if(!out.write(reinterpret_cast<const char*>(p),static_cast<std::streamsize>(n)))
        throw std::runtime_error("failed to write IDE save overlay");
}
// The bytes must be on the disk before the rename is: after a power cut the save would otherwise be the new name with
// zeros in it, which no later start accepts (as the NVRAM, settings and profile files do).
void flush_to_disk(const std::filesystem::path& file){
#ifdef _WIN32
    HANDLE handle=CreateFileW(file.c_str(),GENERIC_WRITE,FILE_SHARE_READ,nullptr,OPEN_EXISTING,FILE_ATTRIBUTE_NORMAL,nullptr);
    if(handle==INVALID_HANDLE_VALUE)throw std::system_error(int(GetLastError()),std::system_category(),"open IDE save for flush");
    const bool flushed=FlushFileBuffers(handle)!=0;const DWORD error=flushed?ERROR_SUCCESS:GetLastError();
    CloseHandle(handle);
    if(!flushed)throw std::system_error(int(error),std::system_category(),"flush IDE save");
#else
    const int handle=::open(file.c_str(),O_RDONLY|O_CLOEXEC);
    if(handle<0)throw std::system_error(errno,std::generic_category(),"open IDE save for flush");
    const bool flushed=::fsync(handle)==0;const int error=errno;
    ::close(handle);
    if(!flushed)throw std::system_error(error,std::generic_category(),"flush IDE save");
#endif
}
void atomic_replace(const std::filesystem::path& from,const std::filesystem::path& to){
#ifdef _WIN32
    if(!gdl::move_file_retrying(from.c_str(),to.c_str(),MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH))
        throw std::system_error(int(GetLastError()),std::system_category(),"replace IDE overlay");
#else
    std::filesystem::rename(from,to);
#endif
}
struct TemporarySave {
    std::filesystem::path directory,file;
    ~TemporarySave(){
        std::error_code ec;std::filesystem::remove(file,ec);std::filesystem::remove(directory,ec);
    }
};
}
// A cheap identity of the base image: CRC-64 over its length and over samples
// (the first 4 MiB, 256 blocks of 64 KiB spread evenly over the image, the last
// 1 MiB): about 21 MiB read instead of the whole image.
//
// It was computed at every start for the overlay and again for every checkpoint save or restore (the boot
// checkpoint, each multiplayer state): about 80 ms each on the 3.2 GB image. Now once per attached image, and for
// images of 256 MiB and more the value is kept across starts in the temporary folder, bound to the image's path,
// size and modification time (the same binding the boot checkpoint uses for the image). GDL_NO_DISK_IDENTITY_CACHE=1
// turns the file off.
namespace {
std::filesystem::path identity_cache_file(){
    if(std::getenv("GDL_NO_DISK_IDENTITY_CACHE"))return {};
    std::error_code ec;auto dir=std::filesystem::temp_directory_path(ec);
    return ec?std::filesystem::path{}:dir/"gdl_disk_identity.txt";
}
std::string identity_cache_key(const std::filesystem::path& image,uint64_t size){
    std::error_code ec;const auto time=std::filesystem::last_write_time(image,ec);
    if(ec)return {};
    const auto name=image.u8string();
    return std::string(name.begin(),name.end())+"|"+std::to_string(size)+"|"+std::to_string(static_cast<long long>(time.time_since_epoch().count()));
}
}
uint64_t IdeController::sampled_disk_identity(){
    if(!attached())throw std::runtime_error("cannot fingerprint detached IDE disk");
    if(sampled_identity_valid_)return sampled_identity_;
    const uint64_t size=image_sectors_*512;
    std::filesystem::path cache_file;std::string cache_key;
    if(size>=UINT64_C(256)*1024*1024){
        cache_file=identity_cache_file();
        if(!cache_file.empty())cache_key=identity_cache_key(image_path_,size);
        if(!cache_key.empty()){
            std::ifstream in(cache_file,std::ios::binary);std::string key,value;
            if(std::getline(in,key)&&std::getline(in,value)&&key==cache_key&&value.size()==16&&
               value.find_first_not_of("0123456789abcdef")==std::string::npos){
                sampled_identity_=std::strtoull(value.c_str(),nullptr,16);sampled_identity_valid_=true;
                return sampled_identity_;
            }
        }
    }
    const auto previous=file_.tellg();file_.clear();
    std::array<uint8_t,8> length{};put(length.data(),size,8);
    uint64_t crc=crc64(0,length.data(),length.size());
    std::vector<uint8_t> buffer(64*1024);
    auto sample=[&](uint64_t offset,uint64_t bytes){
        offset=std::min(offset,size);bytes=std::min(bytes,size-offset);
        file_.seekg(std::streamoff(offset));
        while(bytes){
            const size_t n=static_cast<size_t>(std::min<uint64_t>(bytes,buffer.size()));
            exact_read(file_,buffer.data(),n);crc=crc64(crc,buffer.data(),n);bytes-=n;
        }
    };
    try{
        sample(0,4u*1024u*1024u);
        for(unsigned n=0;n<256;++n)sample((size/256)*n/512*512,64u*1024u);
        sample(size>1024u*1024u?size-1024u*1024u:0,1024u*1024u);
    }catch(...){file_.clear();file_.seekg(previous>=0?previous:std::streampos(0));throw;}
    file_.clear();file_.seekg(previous>=0?previous:std::streampos(0));
    sampled_identity_=crc;sampled_identity_valid_=true;
    if(!cache_key.empty()){
        char value[17];std::snprintf(value,sizeof value,"%016llx",static_cast<unsigned long long>(crc));
        auto tmp=cache_file;
        tmp+="."+std::to_string(std::chrono::high_resolution_clock::now().time_since_epoch().count())+".tmp";
        std::error_code ec;
        {
            std::ofstream out(tmp,std::ios::binary|std::ios::trunc);
            out<<cache_key<<char(10)<<value<<char(10);
            out.flush();out.close();
            if(!out){std::filesystem::remove(tmp,ec);return crc;}
        }
        std::filesystem::rename(tmp,cache_file,ec);
        if(ec)std::filesystem::remove(tmp,ec);
    }
    return crc;
}
// The overlay header binds a save to the CRC-64 of every byte of the base
// image. Hashing a 3 GB image takes about ten seconds, so for images that are
// known in advance the full CRC is taken from this table when the cheap sampled
// identity matches. The header format and old overlay files stay unchanged.
// Any other image is hashed in full, as before.
namespace {
struct KnownImage {uint64_t bytes,sampled,full_crc;const char *name;};
constexpr KnownImage known_images[]={
    {UINT64_C(3228696576),UINT64_C(0x2b8e507ba2f2cf0d),UINT64_C(0x3fc5ed837e8a0308),"Gauntlet Dark Legacy DL 2.52 hard disk"},
};
}
uint64_t IdeController::original_disk_crc64(){
    if(!attached())throw std::runtime_error("cannot fingerprint detached IDE disk");
    if(overlay_disk_crc_valid_)return overlay_disk_crc_;
    const bool report=std::getenv("GDL_OVERLAY_IDENTITY_REPORT")!=nullptr; // prints both values; forces the full hash
    if(image_sectors_*512>=UINT64_C(256)*1024*1024){
        const uint64_t sampled=sampled_disk_identity();
        if(report)std::fprintf(stderr,"overlay identity: bytes=%llu sampled=0x%016llx\n",(unsigned long long)(image_sectors_*512),(unsigned long long)sampled);
        if(!report)for(const auto &image:known_images)if(image.bytes==image_sectors_*512&&image.sampled==sampled){
            overlay_disk_crc_=image.full_crc;overlay_disk_crc_valid_=true;return overlay_disk_crc_;
        }
    }
    const auto previous=file_.tellg();file_.clear();file_.seekg(0);
    uint64_t crc=0,left=image_sectors_*512;
    std::vector<uint8_t> buffer(1024*1024);
    try{
        while(left){
            size_t n=static_cast<size_t>(std::min<uint64_t>(left,buffer.size()));
            exact_read(file_,buffer.data(),n);crc=crc64(crc,buffer.data(),n);left-=n;
        }
    }catch(...){file_.clear();file_.seekg(previous>=0?previous:std::streampos(0));throw;}
    file_.clear();file_.seekg(previous>=0?previous:std::streampos(0));
    if(report)std::fprintf(stderr,"overlay identity: full_crc=0x%016llx\n",(unsigned long long)crc);
    overlay_disk_crc_=crc;overlay_disk_crc_valid_=true;return crc;
}
namespace {
// The durable half of a save: the file exactly as the synchronous code always wrote it (header, sorted records, CRC-64 footer;
// temporary file in its own folder, flush, atomic replace). Runs on the caller's thread, or on the SaveWriter thread with the
// snapshot the simulation thread took.
void write_overlay_file(const std::filesystem::path& path,const std::array<uint8_t,64>& header,const std::vector<uint8_t>& records){
    // An empty file holds no save to protect (left by a full disk or a crash): replace it. Before, its unreadable
    // header made this and every later save throw until the player deleted the file.
    std::error_code size_error;
    const bool empty=std::filesystem::exists(path)&&std::filesystem::is_regular_file(path)&&
                     std::filesystem::file_size(path,size_error)==0&&!size_error;
    if(std::filesystem::exists(path)&&!empty){
        std::array<uint8_t,64> previous{};std::ifstream in(path,std::ios::binary);
        exact_read(in,previous.data(),previous.size());
        if(std::memcmp(previous.data(),header.data(),48)!=0)
            throw std::runtime_error("refusing to replace an unrelated or incompatible IDE save file");
    }
    const auto parent=path.has_parent_path()?path.parent_path():std::filesystem::path(".");
    std::filesystem::create_directories(parent);
    TemporarySave temporary;
    auto stamp=std::chrono::high_resolution_clock::now().time_since_epoch().count();
    for(unsigned attempt=0;attempt<100;++attempt){
        auto candidate=parent/(".gdl-save-"+std::to_string(stamp)+"-"+std::to_string(attempt));
        if(std::filesystem::create_directory(candidate)){temporary.directory=candidate;break;}
    }
    if(temporary.directory.empty())throw std::runtime_error("cannot reserve temporary IDE save directory");
    temporary.file=temporary.directory/"overlay.tmp";
    {
        std::ofstream out(temporary.file,std::ios::binary|std::ios::trunc);
        if(!out)throw std::runtime_error("cannot create temporary IDE save");
        exact_write(out,header.data(),header.size());uint64_t crc=crc64(0,header.data(),header.size());
        exact_write(out,records.data(),records.size());crc=crc64(crc,records.data(),records.size());
        std::array<uint8_t,8> footer{};put(footer.data(),crc,8);exact_write(out,footer.data(),footer.size());
        out.flush();if(!out)throw std::runtime_error("cannot flush IDE save overlay");
        out.close();if(!out)throw std::runtime_error("cannot close IDE save overlay");
    }
    flush_to_disk(temporary.file);
    atomic_replace(temporary.file,path);
}
}
void IdeController::save_overlay(const std::filesystem::path& path){
    if(!attached())throw std::runtime_error("cannot save detached IDE disk");
    if(path.empty())throw std::runtime_error("empty IDE overlay path");
    if(overlay_.size()>MaxSavedSectors)throw std::runtime_error("IDE overlay exceeds 256 MiB save limit");
    // A periodic save (AsyncSaveScope) only copies the bytes here; SaveWriter writes them. Any other save is synchronous and
    // first waits for the writer, so files are never written out of order.
    const bool background=AsyncSaveScope::active();
    if(!background)SaveWriter::get().flush();
    // Nothing was written since this same file was loaded or saved: it is current. Nothing dirty costs no file system
    // call at all between the checks that the file still exists (every 30 s in the background; every call otherwise).
    if(!overlay_dirty()) {
        const auto now=std::chrono::steady_clock::now();
        if(background&&path.is_absolute()&&path==overlay_saved_path_&&now<overlay_next_verify_)return;
        std::error_code ec;
        if(std::filesystem::exists(path,ec)&&std::filesystem::equivalent(path,overlay_saved_path_,ec)&&!ec){
            overlay_next_verify_=now+std::chrono::seconds(30);
            return;
        }
    }
    if(std::filesystem::exists(path)&&std::filesystem::equivalent(path,image_path_))
        throw std::runtime_error("IDE overlay cannot replace its original disk image");
    const uint64_t identity=original_disk_crc64();
    std::array<uint8_t,64> header{};std::memcpy(header.data(),Magic,8);
    put(&header[8],1,4);put(&header[12],HeaderSize,4);
    put(&header[16],image_sectors_*512,8);put(&header[24],identity,8);
    put(&header[32],geometry_.cylinders,4);put(&header[36],geometry_.heads,4);
    put(&header[40],geometry_.sectors,4);put(&header[44],512,4);put(&header[48],overlay_.size(),8);
    std::vector<uint32_t> sectors;sectors.reserve(overlay_.size());
    for(const auto& record:overlay_)sectors.push_back(record.first);
    std::sort(sectors.begin(),sectors.end());
    std::vector<uint8_t> records(sectors.size()*RecordSize);
    {
        size_t at=0;
        for(uint32_t sector:sectors){
            if(sector>=image_sectors_)throw std::runtime_error("out-of-range sector in IDE overlay");
            put(&records[at],sector,4);
            const auto& bytes=overlay_.at(sector);std::copy(bytes.begin(),bytes.end(),records.begin()+ptrdiff_t(at)+4);
            at+=RecordSize;
        }
    }
    const uint64_t generation=overlay_generation_;
    const auto absolute=std::filesystem::absolute(path);
    if(background){
        auto failed=std::make_shared<std::atomic<bool>>(false);
        const auto abs_u8=absolute.u8string();
        SaveWriter::get().submit("overlay:"+std::string(abs_u8.begin(),abs_u8.end()),[absolute,header,records=std::move(records),failed]{
            try{write_overlay_file(absolute,header,records);}
            catch(...){failed->store(true,std::memory_order_relaxed);throw;}
        });
        overlay_write_failed_=std::move(failed);
    }else{
        write_overlay_file(path,header,records);
        overlay_write_failed_.reset();
    }
    overlay_saved_generation_=generation;overlay_saved_valid_=true;overlay_saved_path_=absolute;
    overlay_next_verify_=std::chrono::steady_clock::now()+std::chrono::seconds(30);
}
void IdeController::load_overlay(const std::filesystem::path& path){
    SaveWriter::get().flush();   // a background save of this file must be on disk before it is read back
    if(!attached())throw std::runtime_error("cannot load overlay without original disk");
    if(phase_!=Phase::Idle||(bm_status_&1))throw std::runtime_error("cannot replace IDE overlay during a transfer");
    std::ifstream in(path,std::ios::binary|std::ios::ate);
    if(!in)throw std::runtime_error("cannot open IDE save overlay");
    const auto length=in.tellg();in.seekg(0);
    std::array<uint8_t,64> header{};exact_read(in,header.data(),header.size());
    if(std::memcmp(header.data(),Magic,8)||get(&header[8],4)!=1||get(&header[12],4)!=HeaderSize||
       get(&header[16],8)!=image_sectors_*512||get(&header[32],4)!=geometry_.cylinders||
       get(&header[36],4)!=geometry_.heads||get(&header[40],4)!=geometry_.sectors||
       get(&header[44],4)!=512||get(&header[56],8)!=0)
        throw std::runtime_error("incompatible IDE save overlay header or disk geometry");
    uint64_t count=get(&header[48],8);
    if(count>MaxSavedSectors||count>image_sectors_||length<0||
       uint64_t(length)!=HeaderSize+RecordSize*count+8)
        throw std::runtime_error("invalid IDE save record count or file size");
    decltype(overlay_) next;next.reserve(static_cast<size_t>(count));
    uint64_t crc=crc64(0,header.data(),header.size());uint32_t previous=0;
    std::array<uint8_t,516> record{};
    for(uint64_t n=0;n<count;++n){
        exact_read(in,record.data(),record.size());crc=crc64(crc,record.data(),record.size());
        uint32_t sector=uint32_t(get(record.data(),4));
        if(sector>=image_sectors_||(n&&sector<=previous))
            throw std::runtime_error("duplicate, unsorted, or out-of-range IDE save sector");
        auto& bytes=next[sector];std::copy(record.begin()+4,record.end(),bytes.begin());previous=sector;
    }
    std::array<uint8_t,8> footer{};exact_read(in,footer.data(),footer.size());
    if(get(footer.data(),8)!=crc)throw std::runtime_error("IDE save overlay checksum mismatch");
    if(get(&header[24],8)!=original_disk_crc64())throw std::runtime_error("IDE save belongs to a different original disk");
    overlay_.swap(next);
    overlay_write_failed_.reset();
    overlay_next_verify_={};
    ++overlay_generation_;
    overlay_saved_generation_=overlay_generation_;overlay_saved_valid_=true;overlay_saved_path_=std::filesystem::absolute(path);
}
} // namespace gdl
