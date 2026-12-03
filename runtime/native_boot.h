#pragma once
// Native boot: start the game from the user's own files with no MAME capture.
//
// On the arcade board the boot ROM (gauntdl.bin) initialises the VRC5074 "Nile"
// bridge and the serial port, reads /CODE/vmunix from the hard disk, copies its
// loadable bytes to 0x80000000 and jumps to 0xA0000000. That ROM is not part of
// the recompiled code, so this module does not run it. It reproduces the state
// the ROM leaves behind at the moment of the jump. Every value and where it was
// observed is listed in native_boot.cpp and docs/native_boot.md.
#include "gdl_runtime.h"
#include <cstdint>
#include <string>
#include <vector>

namespace gdl {

// Loads the PT_LOAD segments of a 32-bit little-endian MIPS ELF into guest RAM
// and sets the entry PC. Machine::load_elf (elf.cpp) is a thin file wrapper.
uint32_t load_elf_image(Machine &machine,const std::vector<uint8_t> &file,const std::string &label);

// Reads the game executable straight from the raw disk image (Atari fsys path
// /CODE/vmunix), checking that it is the file the disk's boot sector names as
// the executable. This is the file the boot ROM loads.
std::vector<uint8_t> read_game_executable_from_disk(const std::string &disk_image);

// Reads one member of a ZIP archive (stored or deflate) and verifies its CRC-32.
// Used for vegassio.bin (the DCS sound boot ROM) inside roms/gauntdl.zip.
std::vector<uint8_t> read_zip_member(const std::string &zip_path,const std::string &member);

// Attaches the 32768-byte DCS2 sound boot ROM from memory (same checks as
// Machine::attach_dcs_rom, which takes a file). Call after attach_disk.
void attach_dcs_rom_bytes(Machine &machine,const std::vector<uint8_t> &rom,const std::string &label);

// Reads the 512 KiB boot EPROM gauntdl.bin from the ROM archive and maps it
// read-only at physical 0x1fc00000 (gdl_hardware_attach_boot_rom). The game
// reads the EPROM version string from it on the operator SELFTEST screen; the
// EPROM code itself is never run. Returns a line for the log. Throws when the
// member is missing or has the wrong size. A different content is attached
// and reported (only the version text is read from it).
std::string attach_boot_rom_from_zip(const std::string &rom_zip);
// Attaches a pre-extracted 512 KiB boot EPROM gauntdl.bin without re-reading the ZIP archive.
std::string attach_boot_rom_bytes(const std::vector<uint8_t> &rom,const std::string &rom_zip);

// Play-mode file checks. Both throw std::runtime_error with a message meant for
// the player: which file, what is wrong, where it belongs. They are cheap: the
// disk image is checked by size and by the identity (size and SHA-256) of the
// 1.4 MB executable read from it, never by hashing the 3 GB image.
std::vector<uint8_t> verify_and_read_game_executable(const std::string &disk_image);
std::vector<uint8_t> verify_and_read_sound_rom(const std::string &rom_zip);
// Reads the ROM archive once, verifying vegassio.bin (throws on mismatch/missing)
// and also extracting gauntdl.bin when present (records any error in boot_rom_error).
void verify_and_read_rom_set(const std::string &rom_zip,std::vector<uint8_t> &sound_rom,
                             std::vector<uint8_t> &boot_rom,std::string &boot_rom_error);
// Writes a complete temporary file beside `path`, flushes it and renames it
// over `path`. The old file survives any failure. Creates the folder.
void write_file_atomically(const std::string &path,const std::vector<uint8_t> &bytes);
// Lower-case hexadecimal SHA-256.
std::string sha256_hex(const uint8_t *data,size_t size);

// Step 1, after the ELF is loaded and before the disk is attached: writes the
// boot ROM's hand-off values into guest RAM and sets every CPU register.
// `elf_file` must be the bytes that were loaded. Throws if the executable does
// not have the layout the constants were derived for.
void native_boot_cpu_and_ram(Machine &machine,const std::vector<uint8_t> &elf_file);

// Board reset of a stopped machine that was started by a native boot: resets
// every board device (battery-backed memory, PIC memory and the disk overlay
// are kept, as on the cabinet), returns the CPU to its power-on state, reloads
// the program and applies step 1 again. Follow with native_boot_devices.
// The instruction and cycle counters keep running.
void native_boot_board_reset(Machine &machine,const std::vector<uint8_t> &elf_file);

// Step 2, after the disk is attached (the board exists): serial port first,
// then the Nile registers, timers and pending interrupt, in the same order the
// capture imports use.
void native_boot_devices(Machine &machine);

}
