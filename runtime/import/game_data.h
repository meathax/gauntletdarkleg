#ifndef GDL_IMPORT_GAME_DATA_H
#define GDL_IMPORT_GAME_DATA_H
// First-run import of the player's own game files into a per-user data folder
// (docs/pc_front_end.md, "First-run import"). Nothing here ships game data:
// every byte comes from the player's MAME ROM set and disk image.
//
// The data folder (default %LOCALAPPDATA%\GauntletDL\data) holds:
//   game_data.ini   manifest: where each file is, what it was checked against
//   gauntdl.zip     a copy of the player's ROM set (vegassio.bin, gauntdl.bin, the PIC image)
//   gauntdl.img     the raw disk image: decompressed from a CHD, or copied when asked;
//                   a raw image given without copying stays where it is and is referenced
//   vmunix.elf      /CODE/vmunix read from the disk, for the recompile build and a later
//                   native (decompiled) build that does not read the disk image itself
#include <atomic>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <mutex>
#include <string>
namespace gdl::import {

// Known identity of the supported dump (MAME 0.289 gauntdl, DL 2.52).
constexpr uint64_t kDiskBytes=3228696576ull;
constexpr char kChdSha1[]="ba3af48171e727c2f7232c06dcf8411cbcf14de8";     // MAME DISK_IMAGE SHA1 (CHD overall)
constexpr char kRawSha1[]="30bfc810debeca6a4fccd954d0b68c1185f2c384";     // SHA-1 of the raw sectors (CHD rawsha1)
constexpr uint64_t kExecutableBytes=1421216;
constexpr char kExecutableSha256[]="e53b56e40f6e0dcbd710a9b1cd0a576a1c293b28f9b7076e6504f0c52bbe4b49";
struct RomFile {const char *name;uint32_t size,crc;const char *what;};
constexpr RomFile kRomFiles[]={
    {"vegassio.bin",32768,0xd1470e23u,"sound board boot ROM"},
    {"gauntdl.bin",524288,0x3d631518u,"boot EPROM 1.7"},
    {"346_gauntlet-dl.u37",8192,0x09420dd3u,"security PIC"},
};

enum class Stage {Idle,CheckingRoms,CheckingDisk,Decompressing,Hashing,Copying,Extracting,Writing,Done,Failed,Cancelled};
const char *stage_text(Stage stage);

// Progress shared between the import thread and a screen; every field may be read from any thread.
struct Progress {
    std::atomic<int> stage{int(Stage::Idle)};
    std::atomic<int> failed_stage{int(Stage::Idle)}; // stage active when import failed (for launcher wrong-input)
    std::atomic<uint64_t> done{0},total{0};   // bytes of the current stage
    std::atomic<bool> cancel{false};
    std::atomic<bool> finished{false};
    void set_message(const std::string &m){std::lock_guard l(mutex_);message_=m;}
    std::string message() const {std::lock_guard l(mutex_);return message_;}
    void set_error(const std::string &e){std::lock_guard l(mutex_);error_=e;}
    std::string error() const {std::lock_guard l(mutex_);return error_;}
private:
    mutable std::mutex mutex_;std::string message_,error_;
};

struct GameData {
    std::filesystem::path folder,manifest;
    std::filesystem::path disk_image,rom_zip,executable;
    std::string disk_source;   // chd | raw (referenced) | raw_copy
    std::string imported_at;   // local time of the import
    std::string source_disk,source_roms; // where the player's files were
};

// Default data folder: GDL_DATA_DIR, else %LOCALAPPDATA%\GauntletDL\data.
std::filesystem::path default_data_folder();
// Reads the manifest and checks that its files are still there with the recorded sizes (and, for a
// referenced raw image, the recorded modification time). No hashing: fast enough for every start.
// False with `why` set when there is no usable import.
bool load(const std::filesystem::path &folder,GameData &out,std::string *why=nullptr);

struct Options {bool copy_raw=false;};
// Checks the ROM set and the disk image (CHD or raw), brings them into `folder` and writes the
// manifest last, so an interrupted or failed import leaves no manifest (and the old one, if any,
// stays valid). Throws std::runtime_error with a message meant for the player. Synchronous; run it
// on a thread and watch `progress`. Cancel with progress.cancel.
GameData import_game_data(const std::filesystem::path &folder,const std::filesystem::path &rom_zip,
                          const std::filesystem::path &disk,Progress &progress,const Options &options={});
// Checks only the ROM set (each member's size and CRC, decompressed). Throws as above.
void verify_rom_set(const std::filesystem::path &rom_zip);
// UTF-8 text of a path and back (any C++ standard).
std::string path_text(const std::filesystem::path &p);
std::filesystem::path text_path(const std::string &utf8);
// "CHD", "raw", or "" (neither) by content and size.
std::string disk_kind(const std::filesystem::path &disk);
}
#endif
