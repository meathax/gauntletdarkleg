// SPDX-License-Identifier: BSD-3-Clause
// GDL_VOODOO_DUMP stream format (written by runtime/voodoo_device.cpp).
// See docs/gpu_renderer.md. All values are little-endian 32-bit words.
#pragma once
#include <cstdint>
#include <cstdio>
#include <stdexcept>
#include <string>
#include <vector>

namespace gdl::gpu {
enum class DumpTag : uint32_t {
    reg=1,          // pairs [(chipmask<<8)|index, masked value], several per record
    vertex=2,       // raw command-FIFO packet type 3 words, header first
    texture=3,      // [first byte offset in texture port, words...]
    lfb=4,          // triples [byte offset in LFB port, value, lane mask]
    swap=5,         // [swapbufferCMD value, elapsed vblanks] at the real buffer rotation
    frame=6,        // [seq lo, seq hi, bus ticks lo, hi, width, height, has_sink] scanout complete
    partial=7,      // [first row, last row, blank] rows latched from the front buffer
    layout=8,       // [rowpixels, rgb0, rgb1, rgb2, aux, front, back, lfb stride log2, yorigin, width, height, xoffs, yoffs]
    clut=9,         // 32 words = 128 bytes: red[32], green[64], blue[32] output tables
    fbraw=10,       // [first byte offset in framebuffer RAM, words...] (packet type 5 space 0)
    init_enable=11, // [PCI initEnable value]
    lfb_read=12,    // pairs [byte offset in LFB port, value returned]
    reset=13,       // device power-on reset
    checkpoint=14  // restored emulated register/texture/framebuffer state
};
constexpr uint32_t dump_magic0=0x564c4447u,dump_magic1=0x31504d44u,dump_version=1;

class DumpReader {
public:
    explicit DumpReader(const std::string& path) {
        file_=std::fopen(path.c_str(),"rb");
        if(!file_)throw std::runtime_error("cannot open dump "+path);
        std::setvbuf(file_,nullptr,_IOFBF,size_t(16)<<20);
        uint32_t header[4];
        if(std::fread(header,4,4,file_)!=4||header[0]!=dump_magic0||header[1]!=dump_magic1||header[2]!=dump_version) {
            std::fclose(file_);file_=nullptr;   // the destructor does not run when the constructor throws
            throw std::runtime_error("not a GDLVDMP1 version 1 dump: "+path);
        }
    }
    ~DumpReader(){if(file_)std::fclose(file_);}
    DumpReader(const DumpReader&)=delete;
    DumpReader& operator=(const DumpReader&)=delete;
    // Returns false at a clean end of file. A truncated tail record also ends the stream.
    bool next(DumpTag& tag,std::vector<uint32_t>& words) {
        uint32_t head;
        if(std::fread(&head,4,1,file_)!=1)return false;
        const size_t count=head>>8;
        words.resize(count);
        if(count&&std::fread(words.data(),4,count,file_)!=count){truncated_=true;return false;}
        tag=DumpTag(head&255);bytes_+=4+4*uint64_t(count);
        return true;
    }
    bool truncated() const {return truncated_;}
    uint64_t bytes() const {return bytes_+16;}
private:
    std::FILE* file_=nullptr;
    bool truncated_=false;
    uint64_t bytes_=0;
};
}
