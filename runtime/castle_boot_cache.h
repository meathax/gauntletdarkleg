#pragma once
#include "native_boot.h"
#include "state_archive.h"
#include <chrono>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string_view>
#include <thread>

namespace gdl {
// Each checkpoint belongs to one local installation and its exact starting saves.
struct CastleBootCache {
    std::filesystem::path file;
    std::string key;
    // The installation without its saves (program, disk image, ROM set, profile): a checkpoint made by the same
    // `build` for other saves has the same machine layout and shows the same title, so a start can show it at once
    // while the start-up for the current saves runs unseen (load_stale, main.cpp "stale castle").
    std::string build;

    void configure(const std::filesystem::path& directory, const std::filesystem::path& exe,
                   const std::filesystem::path& disk, const std::filesystem::path& rom,
                   const std::string& profile) {
        namespace fs=std::filesystem;
        std::string identity=profile;
        for(const auto& path:{exe,disk,rom}) {
            identity+='|'+std::to_string(fs::file_size(path))+':'+std::to_string(static_cast<int64_t>(fs::last_write_time(path).time_since_epoch().count()));
        }
        build=sha256_hex(reinterpret_cast<const uint8_t*>(identity.data()),identity.size());
        for(const char* name:{"timekeeper.bin","pic_nvram.bin","disk.gdlovl"}) {
            const auto path=directory/name;
            identity+='|';
            if(!fs::exists(path))continue;
            auto bytes=read(path,StateArchive::limit);
            // VegasIo::load_nvram replaces these clock registers with the live RTC.
            if(std::string_view(name)=="timekeeper.bin"&&bytes.size()==32768) {
                bytes[0x7ff1]=0;
                std::fill(bytes.begin()+0x7ff8,bytes.end(),0);
            }
            identity+=sha256_hex(bytes.data(),bytes.size());
        }
        key=sha256_hex(reinterpret_cast<const uint8_t*>(identity.data()),identity.size());
        file=directory/"castle-boot.cache";
    }

    static std::vector<uint8_t> read(const std::filesystem::path& path,size_t limit) {
        std::ifstream input(path,std::ios::binary|std::ios::ate);
        const auto size=input.tellg();
        if(size<0||uint64_t(size)>limit)throw std::runtime_error("invalid castle cache file size");
        std::vector<uint8_t> bytes(static_cast<size_t>(size));
        input.seekg(0);
        if(!input.read(reinterpret_cast<char*>(bytes.data()),size))throw std::runtime_error("incomplete castle cache read");
        return bytes;
    }

    // File layout (version 2): "GDLCKP02", the 64-character key, the payload length as 16 hex digits, the SHA-256 of
    // the payload as 64 hex digits, then the payload. Nothing of a file is handed out before its length and digest
    // have been checked. A file in the earlier layout (key, digest, payload) or a damaged one counts as absent.
    static constexpr char magic[9]="GDLCKP02";
    static constexpr size_t header_bytes=8+64+16+64;

    // The key the stored checkpoint was made for ("" without a checkpoint in the current layout).
    std::string stored_key() const noexcept {
        try {
            std::ifstream header(file,std::ios::binary);char head[8+64];
            if(!header.read(head,sizeof head)||std::memcmp(head,magic,8))return {};
            return std::string(head+8,64);
        } catch(...) {return {};}
    }
    // The verified payload, or empty when there is none for this key. Never throws. A file that is not a whole
    // checkpoint (empty, cut short, wrong length, changed bytes, earlier layout) is reported on stderr and removed,
    // so the next checkpoint writer makes it again; one made for other saves is left for its writer to replace.
    std::vector<uint8_t> load() const noexcept {return checked_payload({});}
private:
    std::vector<uint8_t> checked_payload(std::string_view preview_digest) const noexcept {
        std::string reason;
        try {
            std::ifstream in(file,std::ios::binary|std::ios::ate);
            if(!in)return {};
            const auto end=in.tellg();
            if(end<0)return {};
            const uint64_t size=uint64_t(end);
            char head[header_bytes];
            in.seekg(0);
            if(size==0)reason="empty file";
            else if(size<header_bytes||!in.read(head,header_bytes)||std::memcmp(head,magic,8))reason="not in the current checkpoint layout";
            else if(preview_digest.empty() ? std::string_view(head+8,64)!=key :
                    (std::string_view(head+8,64)==key||std::string_view(head+88,64)!=preview_digest))return {};
            else {
                uint64_t length=0;bool hex=true;
                for(size_t i=0;i<16;++i) {
                    const char c=head[72+i];
                    const int v=c>='0'&&c<='9'?c-'0':c>='a'&&c<='f'?c-'a'+10:-1;
                    if(v<0){hex=false;break;}
                    length=length<<4|uint64_t(v);
                }
                if(!hex||length==0||length>StateArchive::limit)reason="invalid length field";
                else if(length!=size-header_bytes)reason="length "+std::to_string(size-header_bytes)+" bytes, header says "+std::to_string(length);
                else {
                    std::vector<uint8_t> bytes(static_cast<size_t>(length));
                    if(!in.read(reinterpret_cast<char*>(bytes.data()),std::streamsize(bytes.size())))reason="incomplete read";
                    else if(sha256_hex(bytes.data(),bytes.size())!=std::string_view(head+88,64))reason="checksum mismatch";
                    else return bytes;
                }
            }
        } catch(const std::exception& e){reason=e.what();} catch(...){reason="unreadable";}
        if(preview_digest.empty())discard(reason.c_str());
        return {};
    }
    static std::string utf8(const std::filesystem::path& path){
        const auto s=path.u8string();return std::string(s.begin(),s.end());
    }
public:
    // "<cache>.build": the build of the stored checkpoint and its payload digest (64 + 64 characters).
    // A checkpoint is only taken as this build's when the record names its very payload.
    std::filesystem::path build_record() const {auto p=file;p+=".build";return p;}
    // The stored checkpoint when this build made it for OTHER saves (verified like load()), else empty. Never throws
    // and never removes anything: the file is still its writer's. Display only: its saves are not the player's.
    std::vector<uint8_t> load_stale() const noexcept {
        try {
            if(build.empty())return {};
            char tag[128];
            {std::ifstream in(build_record(),std::ios::binary);if(!in.read(tag,sizeof tag)||std::string_view(tag,64)!=build)return {};}
            return checked_payload(std::string_view(tag+64,64));
        } catch(...) {return {};}
    }
    // Takes a checkpoint that must not be used again out of the way (removed; renamed aside if it cannot be removed).
    void discard(const char *reason) const noexcept {
        try {
            std::error_code ec;
            if(!std::filesystem::remove(file,ec)||ec){auto aside=file;aside+=".bad";std::filesystem::rename(file,aside,ec);}
            std::cerr<<"Fast boot: checkpoint "<<file.filename().string()<<" rejected ("<<reason<<"); it was removed and is made again"<<std::endl;
        } catch(...) {}
    }

    void save(std::vector<uint8_t> bytes) const {
        if(bytes.empty()||bytes.size()>StateArchive::limit)throw std::runtime_error("castle cache payload size out of range");
        char length[17];std::snprintf(length,sizeof length,"%016llx",static_cast<unsigned long long>(bytes.size()));
        const auto digest=sha256_hex(bytes.data(),bytes.size());
        const auto header=std::string(magic,8)+key+length+digest;
        bytes.insert(bytes.begin(),header.begin(),header.end());
        // A separate staging directory per writer keeps simultaneous launches independent.
        for(unsigned i=0;i<32;++i) {
            auto staging=file;staging+=".stage-"+std::to_string(i);
            if(!std::filesystem::create_directory(staging)) {
                // A staging folder left by a writer that was killed (not by a live one: those are minutes old at most) would
                // otherwise use up the 32 names for good.
                std::error_code ec;
                const auto written=std::filesystem::last_write_time(staging,ec);
                if(ec||std::filesystem::file_time_type::clock::now()-written<std::chrono::hours(1))continue;
                std::filesystem::remove_all(staging,ec);
                if(ec||!std::filesystem::create_directory(staging))continue;
            }
            const auto candidate=staging/"checkpoint";
            const auto replace_cache=[](const std::filesystem::path& from,const std::filesystem::path& to){
                std::error_code ec;
                for(int attempt=0;;++attempt) {
                    std::filesystem::rename(from,to,ec);
                    if(!ec)return;
#ifdef _WIN32
                    const int v=ec.value();
                    const bool transient=v==5||v==32||v==33; // ACCESS_DENIED / SHARING_VIOLATION / LOCK_VIOLATION
                    if(transient&&attempt<40){std::this_thread::sleep_for(std::chrono::milliseconds(50));continue;}
#endif
                    throw std::filesystem::filesystem_error("cannot replace castle cache",from,to,ec);
                }
            };
            try {
                write_file_atomically(utf8(candidate),bytes);
                replace_cache(candidate,file);
            } catch(...) {
                std::error_code ec;std::filesystem::remove(candidate,ec);std::filesystem::remove(staging,ec);throw;
            }
            // Publish the preview tag only after the checkpoint succeeds.
            // Give each writer its own temporary tag as well as its own payload.
            if(!build.empty()) {
                try {
                    const auto tag=build+digest;
                    write_file_atomically(utf8(candidate),std::vector<uint8_t>(tag.begin(),tag.end()));
                    replace_cache(candidate,build_record());
                } catch(...) {std::error_code ec;std::filesystem::remove(candidate,ec);}
            }
            std::error_code ec;std::filesystem::remove(staging,ec);
            return;
        }
        throw std::runtime_error("castle cache staging unavailable");
    }
};
// The fly-over checkpoints of `set` that are stored for `key`. When the set is recorded as finished for this key (the
// `done` file) but holds a file that is not one of its checkpoints (damaged, earlier layout, other saves), that file
// and the record are removed, so the background preparer makes the set again. Never throws.
inline std::vector<int> flyover_ready(const std::vector<CastleBootCache>& set,const std::string& key,const std::filesystem::path& done) noexcept {
    std::vector<int> ready;
    try {
        if(key.empty())return ready;
        bool finished=false;
        {std::ifstream in(done,std::ios::binary);std::string k(64,' ');finished=!key.empty()&&bool(in.read(k.data(),64))&&k==key;}
        for(int i=0;i<int(set.size());++i) {
            const auto& c=set[size_t(i)];std::error_code ec;
            if(c.stored_key()==key){ready.push_back(i);continue;}
            if(!finished||!std::filesystem::exists(c.file,ec))continue;
            c.discard("not part of the finished fly-over set");
            std::filesystem::remove(done,ec);finished=false;
        }
        // Only unlocked realms are prepared, so gaps are expected. With no
        // usable member at all, let the preparer recreate the set.
        if(finished&&ready.empty()&&!set.empty()){std::error_code ec;std::filesystem::remove(done,ec);}
    } catch(...) {}
    return ready;
}
// A fly-over checkpoint that could not be used: without the `done` record the background preparer makes the set again.
inline void flyover_set_reopen(const std::filesystem::path& done) noexcept {std::error_code ec;std::filesystem::remove(done,ec);}
// Background refresh (runtime/castle_refresh.cpp). castle_refresh_spawn() starts this program again without a window (GDL_PREPARE_CASTLE_CACHE=background, --headless)
// to boot unseen and write the checkpoint for the new saves, so the next launch restores it instead of booting.
// The preparer marks <cache>.pending with its key and process id; a start that finds no valid checkpoint but a
// pending preparer for the same key waits for it rather than booting a second time.
// args: the preparer's arguments without the program (empty: this process's command line); "--headless" is added.
// wait=false: detached, below-normal priority, returns 0 once started. wait=true: returns its exit code, or -2 when it
// is still running after timeout_ms (it then finishes on its own). -1: it could not be started.
// flyovers=false: the child ends after the castle checkpoint (GDL_NO_FLYOVER_BOOT); a later start whose saves are
// still the same makes the fly-overs.
// The child's environment is this process's without the presentation-only variables (castle_refresh.cpp
// presentation_only), plus the job's own; this process's environment is never changed.
int castle_refresh_spawn(const std::vector<std::string>& args,bool wait,unsigned timeout_ms=0,unsigned long *child=nullptr,bool flyovers=true);
// The same start of this program for another background job: `env` is set for the child only ("" removes a variable).
int background_spawn(const std::vector<std::string>& args,const std::vector<std::pair<std::string,std::string>>& env,
                     bool wait,unsigned timeout_ms=0,unsigned long *child=nullptr);
// Ends every detached child this process started that is still running: a closed game leaves nothing behind in
// the process list. A preparer cut short leaves no checkpoint (it is staged, then renamed); a later start makes it.
void background_children_stop();
// pid 0: this process. A parent marks its child at once, so a start right after cannot miss the preparer.
void castle_pending_mark(const std::filesystem::path& cache,const std::string& key,unsigned long pid=0);
void castle_pending_clear(const std::filesystem::path& cache);
// The preparer's sign of progress: it touches its own <cache>.pending (only its own: the process id must be this one)
// about once a second while it emulates. castle_pending_quiet_seconds: seconds for which the preparer has shown no
// progress, 1e9 without a file. Progress is a write of the file (the parent's mark at the spawn counts) or CPU time the
// preparer process used since the previous call (Windows and Linux): its own start-up before it emulates (platform,
// game files) writes nothing and took over 15 s on a loaded PC (2026-12-17), so the file alone would wrongly mark a
// working preparer as hung. A waiting start gives up on a preparer that stays quiet (hung, waiting on nothing) instead
// of waiting out its whole limit with nothing on screen.
void castle_pending_heartbeat(const std::filesystem::path& cache);
double castle_pending_quiet_seconds(const std::filesystem::path& cache);
constexpr double kCastlePendingQuietLimit=15.0;
// True when a preparer for `key` was running and finished within timeout_ms.
bool castle_pending_wait(const std::filesystem::path& cache,const std::string& key,unsigned timeout_ms);
// True while another preparer for `key` is running.
bool castle_pending_active(const std::filesystem::path& cache,const std::string& key);
}
