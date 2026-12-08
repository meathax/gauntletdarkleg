#pragma once
#include "native_boot.h"
#include "state_archive.h"
#include <filesystem>
#include <fstream>
#include <string_view>

namespace gdl {
// Each checkpoint belongs to one local installation and its exact starting saves.
struct CastleBootCache {
    std::filesystem::path file;
    std::string key;

    void configure(const std::filesystem::path& directory, const std::filesystem::path& exe,
                   const std::filesystem::path& disk, const std::filesystem::path& rom,
                   const std::string& profile) {
        namespace fs=std::filesystem;
        std::string identity=profile;
        for(const auto& path:{exe,disk,rom}) {
            identity+='|'+std::to_string(fs::file_size(path))+':'+std::to_string(static_cast<int64_t>(fs::last_write_time(path).time_since_epoch().count()));
        }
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

    // The key the stored checkpoint was made for ("" without a checkpoint).
    std::string stored_key() const {
        std::ifstream header(file,std::ios::binary);std::string stored(64,' ');
        return header.read(stored.data(),64)?stored:std::string();
    }
    std::vector<uint8_t> load() const {
        std::ifstream header(file,std::ios::binary);
        std::string stored_key(64,' '),digest(64,' ');
        if(!header.read(stored_key.data(),64)||stored_key!=key||!header.read(digest.data(),64))return {};
        auto size=std::filesystem::file_size(file);
        if(size<=128||size-128>StateArchive::limit)return {};
        std::vector<uint8_t> bytes(size-128);
        if(!header.read(reinterpret_cast<char*>(bytes.data()),bytes.size())||sha256_hex(bytes.data(),bytes.size())!=digest)return {};
        return bytes;
    }

    void save(std::vector<uint8_t> bytes) const {
        const auto header=key+sha256_hex(bytes.data(),bytes.size());
        bytes.insert(bytes.begin(),header.begin(),header.end());
        // A separate staging directory per writer keeps simultaneous launches independent.
        for(unsigned i=0;i<32;++i) {
            auto staging=file;staging+=".stage-"+std::to_string(i);
            if(!std::filesystem::create_directory(staging))continue;
            const auto candidate=staging/"checkpoint";
            try {
                write_file_atomically(candidate.string(),bytes);
                std::filesystem::rename(candidate,file);
            } catch(...) {
                std::error_code ec;std::filesystem::remove(candidate,ec);std::filesystem::remove(staging,ec);throw;
            }
            std::filesystem::remove(staging);
            return;
        }
        throw std::runtime_error("castle cache staging unavailable");
    }
};
// Background refresh (runtime/castle_refresh.cpp). castle_refresh_spawn() starts this program again without a window (GDL_PREPARE_CASTLE_CACHE=background, --headless)
// to boot unseen and write the checkpoint for the new saves, so the next launch restores it instead of booting.
// The preparer marks <cache>.pending with its key and process id; a start that finds no valid checkpoint but a
// pending preparer for the same key waits for it rather than booting a second time.
// args: the preparer's arguments without the program (empty: this process's command line); "--headless" is added.
// wait=false: detached, below-normal priority, returns 0 once started. wait=true: returns its exit code, or -2 when it
// is still running after timeout_ms (it then finishes on its own). -1: it could not be started.
int castle_refresh_spawn(const std::vector<std::string>& args,bool wait,unsigned timeout_ms=0,unsigned long *child=nullptr);
// The same start of this program for another background job: `env` is set for the child only.
int background_spawn(const std::vector<std::string>& args,const std::vector<std::pair<std::string,std::string>>& env,
                     bool wait,unsigned timeout_ms=0,unsigned long *child=nullptr);
// Ends every detached child this process started that is still running: a closed game leaves nothing behind in
// the process list. A preparer cut short leaves no checkpoint (it is staged, then renamed); a later start makes it.
void background_children_stop();
// pid 0: this process. A parent marks its child at once, so a start right after cannot miss the preparer.
void castle_pending_mark(const std::filesystem::path& cache,const std::string& key,unsigned long pid=0);
void castle_pending_clear(const std::filesystem::path& cache);
// True when a preparer for `key` was running and finished within timeout_ms.
bool castle_pending_wait(const std::filesystem::path& cache,const std::string& key,unsigned timeout_ms);
// True while another preparer for `key` is running.
bool castle_pending_active(const std::filesystem::path& cache,const std::string& key);
}
