#include "gdl_runtime.h"
#include "native_boot.h"
#include <fstream>
#include <iterator>
#include <cstring>
#include <limits>

namespace gdl {
uint32_t Machine::load_elf(const std::string &path) {
    output_paths.add_input(path,"original ELF");
    std::ifstream input(path,std::ios::binary);
    if(!input) throw std::runtime_error("cannot open ELF: "+path);
    std::vector<uint8_t> file((std::istreambuf_iterator<char>(input)),{});
    return load_elf_image(*this,file,path);
}
// Shared by the file loader above and by the native boot, which can take the
// same bytes straight from the game disk (see native_boot.h).
uint32_t load_elf_image(Machine &machine,const std::vector<uint8_t> &file,const std::string &label) {
    auto &ram=machine.ram;
    auto at=[&](uint64_t offset,unsigned width)->uint32_t {
        if(offset+width>file.size()) throw std::runtime_error("truncated ELF field");
        uint32_t v=0;for(unsigned i=0;i<width;i++)v|=(uint32_t)file[(size_t)offset+i]<<(8*i);return v;
    };
    if(file.size()<52 || std::memcmp(file.data(),"\x7f" "ELF",4) || file[4]!=1 || file[5]!=1 || file[6]!=1)
        throw std::runtime_error("expected a 32-bit little-endian ELF version 1");
    if(at(18,2)!=8) throw std::runtime_error("ELF machine is not MIPS");
    uint32_t entry=at(24,4),phoff=at(28,4),phentsize=at(42,2),phnum=at(44,2);
    if(phentsize<32||!phnum || (uint64_t)phoff+(uint64_t)phnum*phentsize>file.size())
        throw std::runtime_error("invalid/truncated ELF program-header table");
    // Validate every load segment before modifying RAM.
    struct Segment {uint32_t offset,address,filesz,memsz;};
    std::vector<Segment> segments;
    bool entry_loaded=false;
    for(uint32_t i=0;i<phnum;i++) {
        uint64_t base=(uint64_t)phoff+(uint64_t)i*phentsize;
        if(at(base,4)!=1) continue;
        Segment s{at(base+4,4),at(base+8,4),at(base+16,4),at(base+20,4)};
        if(s.address<0x80000000u||s.address>=0xc0000000u)
            throw std::runtime_error("load segment requires unsupported initial TLB mapping");
        uint32_t physical=s.address&0x1fffffff;
        if(s.filesz>s.memsz || (uint64_t)s.offset+s.filesz>file.size() || (uint64_t)physical+s.memsz>ram.size())
            throw std::runtime_error("ELF load segment exceeds input or guest RAM bounds");
        if(entry>=s.address && (uint64_t)entry<(uint64_t)s.address+s.filesz) entry_loaded=true;
        segments.push_back(s);
    }
    if(segments.empty()||!entry_loaded||(entry&3)) throw std::runtime_error("ELF entry is not in a loaded instruction segment");
    std::fill(ram.begin(),ram.end(),0);
    for(const auto &s:segments) {
        uint32_t physical=s.address&0x1fffffff;
        std::memcpy(ram.data()+physical,file.data()+s.offset,s.filesz);
        std::memset(ram.data()+physical+s.filesz,0,s.memsz-s.filesz);
    }
    machine.elf_path=label;machine.elf_entry=entry;machine.ctx.pc=entry;machine.game_loaded=true;
    return entry;
}
}
