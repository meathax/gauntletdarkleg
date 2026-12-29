// Native boot hand-off state. See native_boot.h and docs/native_boot.md.
//
// Provenance of the constants in this file
// ----------------------------------------
// "OBSERVED" means: read from the official MAME 0.289 `gauntdl` driver
// (-nodrc, user ROM set and disk) stopped at the instant the boot ROM jumps to
// the game, PC=0xA0000000 with the game header word at 0xA000000C equal to
// 0x1598AC, machine time 3.595237004 s. The capture scripts are
// tools/mame_capture_launch.lua and tools/mame_capture_uart_launch_idle.lua;
// the captured files are fixtures_local/replay160/launch_*.{bin,txt}.
// "STUB" means: explained by the boot ROM's final copy-and-jump routine, which
// is stored uncompressed in gauntdl.bin at ROM offset 0x2670 (196 bytes; its
// RAM copy sat at 0x804422E0 in the capture) and was read as MIPS code.
// "ELF" means: computed from the user's executable, not a constant.
// "TESTED" notes refer to the 160 s replay experiments in docs/native_boot.md.
#include "native_boot.h"
#include "move_file_retry.h"
#include "sha256_fast.h"
#include "fsys.h"
#include "hardware.h"
#include <array>
#include <atomic>
#include <cfenv>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <stdexcept>
#include <string>
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <cerrno>
#include <fcntl.h>
#include <unistd.h>
#endif

namespace gdl {
namespace {

constexpr uint32_t ram_bytes_expected=8u*1024u*1024u; // The board has 8 MiB; SDRAM0 below says the same.
constexpr uint32_t game_base=0x80000000u;             // ELF: PT_LOAD address of the game.
constexpr uint32_t game_entry_kseg1=0xa0000000u;      // STUB: `or a0,a0,0x20000000`, `jr s0`.
// OBSERVED: RAM address of the boot ROM's buffer holding the whole vmunix file.
// The file's bytes start here; the loadable text therefore starts at
// staging_file+p_offset (0x802E7454 for this game, the captured s2).
constexpr uint32_t staging_file=0x802e73b0u;
// OBSERVED: address of the boot ROM's argument block, on its stack near the top
// of RAM. STUB: `sw a3,0(a2)` with a2=0xA0000034 stores it into the game image.
constexpr uint32_t boot_arguments=0x807ffa90u;
constexpr uint32_t boot_argument_slot=0x34;           // ELF header +0x34 of the loaded image.

uint32_t le32(const uint8_t *p){return uint32_t(p[0])|(uint32_t(p[1])<<8)|(uint32_t(p[2])<<16)|(uint32_t(p[3])<<24);}
uint16_t le16(const uint8_t *p){return uint16_t(p[0]|(p[1]<<8));}
template<class Bytes> void put32(Bytes &ram,uint32_t physical,uint32_t value){
    for(unsigned i=0;i<4;++i)ram.at(physical+i)=uint8_t(value>>(8*i));
}
uint64_t sign32(uint32_t value){return uint64_t(int64_t(int32_t(value)));}

struct LoadSegment {uint32_t offset=0,address=0,filesz=0,memsz=0;};
LoadSegment game_segment(const std::vector<uint8_t> &file){
    if(file.size()<52||std::memcmp(file.data(),"\x7f" "ELF",4))throw std::runtime_error("native boot: executable is not an ELF file");
    const uint32_t entry=le32(file.data()+24),phoff=le32(file.data()+28);
    const unsigned phentsize=le16(file.data()+42),phnum=le16(file.data()+44);
    if(phentsize<32||uint64_t(phoff)+uint64_t(phnum)*phentsize>file.size())throw std::runtime_error("native boot: bad ELF program headers");
    LoadSegment found;unsigned loads=0;
    for(unsigned i=0;i<phnum;++i){
        const uint8_t *p=file.data()+phoff+size_t(i)*phentsize;
        if(le32(p)!=1)continue;
        found={le32(p+4),le32(p+8),le32(p+16),le32(p+20)};++loads;
    }
    // The hand-off below describes one image copied to 0x80000000 and entered at
    // its first word. Anything else is a different executable; refuse to guess.
    if(loads!=1||found.address!=game_base||entry!=game_base||found.filesz<0x38||(found.filesz&3))
        throw std::runtime_error("native boot: expected one load segment at 0x80000000 entered at its start");
    return found;
}

// ---- Nile (NEC VRC5074) registers at physical 0x1FA00000 -------------------
// OBSERVED as 32-bit little-endian words (`save launch_nile.bin,bfa00000,200`).
// Offsets not listed are zero. Register names follow MAME's vrc5074.cpp.
// TESTED (160 s replay, one change at a time, docs/native_boot.md):
//  - all 512 bytes zero: the game still boots and plays, because it programs
//    its own chip selects, PCI windows and interrupt routing, but the run is
//    not identical (4 fewer draws, 599,642 more instructions).
//  - only the timer 3 words (0x1F0..0x1FF) kept, everything else zero: identical.
//  - everything kept except the timer words: not identical (same result as all zero).
//  - timer 3 remaining count changed from 96143 to a full period: identical.
// So the one thing the game depends on is that timer 3 is already running with
// a 100000-clock period when it starts. The other words are reproduced because
// they are what the boot ROM leaves, and they keep the first instructions equal
// to the MAME trace (the pending watchdog interrupt sets Cause.IP3).
struct NileWord {uint16_t offset;uint32_t value;const char *meaning;};
constexpr NileWord nile_words[]={
    {0x000,0x000000fd,"SDRAM0: RAM at 0, mask field 0xD = 8 MiB, enabled"},
    {0x00c,0x0000000f,"SDRAM1 upper word as captured; second RAM bank unused, meaning of this word not established"},
    {0x010,0x0100000f,"DCS2: 2 MiB at 0x01000000"},
    {0x018,0x0120000f,"DCS3: 2 MiB at 0x01200000"},
    {0x020,0x0140000f,"DCS4: 2 MiB at 0x01400000"},
    {0x028,0x0160000f,"DCS5: 2 MiB at 0x01600000"},
    {0x030,0x0180004f,"DCS6: 2 MiB at 0x01800000 (I/O ASIC side of the board)"},
    {0x038,0x01a0004f,"DCS7: 2 MiB at 0x01A00000"},
    {0x040,0x0200008b,"DCS8: 32 MiB at 0x02000000"},
    {0x060,0x0400009f,"PCIW0: CPU window, 2 MiB at 0x04000000"},
    {0x068,0x08000099,"PCIW1: CPU window, 128 MiB at 0x08000000"},
    {0x080,0x00000008,"CPUSTAT as left by the boot ROM"},
    {0x088,0x00900000,"INTCTRL low: source 5 (timer 3, the watchdog) enabled on CPU interrupt line 1"},
    {0x08c,0x8000ba00,"INTCTRL high: PCI INTC on line 2, INTD (IDE) on line 3, PCI error on line 0, all enabled"},
    {0x090,0x00200000,"INTSTAT0: source 5 pending on line 1. This is why Cause=0x800 at entry"},
    {0x0a0,0x00000020,"INTCLR: last value written (clear source 5)"},
    {0x0a8,0x000003ff,"INTPPES: PCI interrupt polarity/edge select"},
    {0x0c0,0x00000018,"MEMCTRL"},
    {0x0c8,0x0000011f,"ACSTIME"},
    {0x0e4,0x003f001f,"PCICTRL upper word"},
    {0x0e8,0x1100003f,"PCIARB"},
    {0x0ec,0x00500011,"PCIARB upper word"},
    {0x0f0,0x04000012,"PCIINIT0: window 0 does PCI I/O cycles (IDE task file) at 0x04000000"},
    {0x0f8,0x08000016,"PCIINIT1: window 1 does PCI memory cycles (Voodoo) at 0x08000000"},
    {0x110,0x00028413,"LCST2: local-bus timing for chip select 2"},
    {0x118,0x002a269b,"LCST3"},
    {0x120,0x00028823,"LCST4"},
    {0x128,0x003f8e3f,"LCST5"},
    {0x130,0x0002861b,"LCST6"},
    {0x138,0x02c28823,"LCST7"},
    {0x140,0x020a8823,"LCST8"},
    {0x150,0x01111111,"DCSFN: chip-select pin functions"},
    {0x178,0x003f8e3f,"BCST: boot chip-select timing"},
    {0x1c0,0x00000186,"T0CTRL: timer 0 (SDRAM refresh) period 390 bus clocks"},
    {0x1c4,0x00000001,"T0CTRL upper: enabled"},
    {0x1cc,0x5d8a0000,"T0CNTR upper word as captured (the low word, the remaining count, is 0)"},
    {0x1e0,0x00018704,"T2CTRL: timer 2 (general purpose) period 100100, not enabled"},
    {0x1e8,0x0000004a,"T2CNTR: stopped count"},
    {0x1f0,0x000186a0,"T3CTRL: timer 3 (watchdog source) period 100000 bus clocks = 1 ms at 100 MHz"},
    {0x1f4,0x00000001,"T3CTRL upper: enabled"},
    {0x1f8,0x0001778f,"T3CNTR: 96143 bus clocks left until the next expiry. This is the timer phase at hand-off"},
    {0x1fc,0x00000020,"T3CNTR upper word as captured"},
};

// ---- NS16550 serial port (console), idle at hand-off -----------------------
// OBSERVED from MAME's ns16550 save items. The boot ROM set 8 data bits, no
// parity, 1 stop bit, divisor 54 on the 8.333333 MHz clock (about 9645 baud),
// FIFOs on, DTR and RTS asserted, all interrupts masked, and had finished
// sending its banner. TESTED: the replay result is the same without this
// state; it is kept so the first console byte the game sends sees the same
// transmitter the reference did.
struct UartField {const char *name;uint64_t value;};
constexpr UartField uart_fields[]={
    {"clock_hz",8333333},
    {"m_regs.dl",54},{"m_regs.lcr",3},{"m_regs.fcr",1},{"m_regs.mcr",3},{"m_regs.ier",0},
    {"m_regs.iir",193},  // 0xC1: FIFOs enabled, no interrupt pending
    {"m_regs.lsr",96},   // 0x60: holding register and shifter both empty
    {"m_regs.msr",0},{"m_regs.rbr",0},{"m_regs.scr",0},
    {"m_regs.thr",10},   // last byte written by the boot ROM: line feed
    {"m_int_pending",2}, // transmitter-empty latched, masked by IER=0
    {"m_txd",1},{"m_rxd",1},{"m_dcd",1},{"m_dsr",1},{"m_ri",1},{"m_cts",1},
    {"m_rintlvl",1},{"m_rhead",0},{"m_rtail",0},{"m_rnum",0},
    {"m_thead",5},{"m_ttail",5}, // transmit FIFO empty, pointers at slot 5
    {"m_df_start_bit_count",1},{"m_df_word_length",8},{"m_df_parity",0},
    {"m_df_stop_bit_count",1},{"m_df_min_rx_stop_bit_count",1},
    {"m_rcv_register_data",49152},{"m_rcv_flags",1},{"m_rcv_bit_count_received",0},
    {"m_rcv_bit_count",9},{"m_rcv_byte_received",0},{"m_rcv_framing_error",0},{"m_rcv_parity_error",0},
    {"m_tra_register_data",33953},{"m_tra_flags",1},{"m_tra_bit_count_transmitted",10},{"m_tra_bit_count",10},
    {"m_rcv_line",1},{"m_tra_clock_state",1},{"m_rcv_clock_state",0},
    {"m_rcv_rate.seconds",0},{"m_rcv_rate.attoseconds",51840002073600ull}, // 16 x 54 / 8333333 Hz
    {"m_tra_rate.seconds",0},{"m_tra_rate.attoseconds",51840002073600ull},
};
// OBSERVED: stale transmit FIFO slots, the tail of the boot ROM banner
// ("...ghts reserved.\r\n" wrapped around the 16-byte ring). Already sent.
constexpr uint8_t uart_tx_fifo_residue[16]={'e','d','.','\r','\n','g','h','t','s',' ','r','e','s','e','r','v'};

// ---- minimal inflate (RFC 1951) and ZIP member reader ----------------------
struct BitReader {
    const uint8_t *data;size_t size,pos=0;uint32_t hold=0;int count=0;
    uint32_t bits(int need){
        uint32_t value=hold;
        while(count<need){
            if(pos>=size)throw std::runtime_error("zip: deflate stream is truncated");
            value|=uint32_t(data[pos++])<<count;count+=8;
        }
        hold=value>>need;count-=need;
        return value&((uint32_t(1)<<need)-1);
    }
};
struct Huffman {
    std::array<uint16_t,16> count{};std::array<uint16_t,288> symbol{};
    void build(const uint8_t *lengths,unsigned n){
        count.fill(0);
        for(unsigned i=0;i<n;++i)++count[lengths[i]];
        count[0]=0;
        std::array<uint16_t,16> offset{};
        for(unsigned len=1;len<15;++len)offset[len+1]=uint16_t(offset[len]+count[len]);
        for(unsigned i=0;i<n;++i)if(lengths[i])symbol[offset[lengths[i]]++]=uint16_t(i);
    }
    unsigned decode(BitReader &in)const{
        int code=0,first=0,index=0;
        for(unsigned len=1;len<=15;++len){
            code|=int(in.bits(1));
            const int n=count[len];
            if(code-n<first)return symbol[size_t(index+(code-first))];
            index+=n;first+=n;first<<=1;code<<=1;
        }
        throw std::runtime_error("zip: invalid deflate code");
    }
};
std::vector<uint8_t> inflate(const uint8_t *data,size_t size,size_t expected){
    static constexpr uint16_t length_base[29]={3,4,5,6,7,8,9,10,11,13,15,17,19,23,27,31,35,43,51,59,67,83,99,115,131,163,195,227,258};
    static constexpr uint8_t length_extra[29]={0,0,0,0,0,0,0,0,1,1,1,1,2,2,2,2,3,3,3,3,4,4,4,4,5,5,5,5,0};
    static constexpr uint16_t distance_base[30]={1,2,3,4,5,7,9,13,17,25,33,49,65,97,129,193,257,385,513,769,1025,1537,2049,3073,4097,6145,8193,12289,16385,24577};
    static constexpr uint8_t distance_extra[30]={0,0,0,0,1,1,2,2,3,3,4,4,5,5,6,6,7,7,8,8,9,9,10,10,11,11,12,12,13,13};
    static constexpr uint8_t order[19]={16,17,18,0,8,7,9,6,10,5,11,4,12,3,13,2,14,1,15};
    BitReader in{data,size};std::vector<uint8_t> out;out.reserve(expected);
    auto emit=[&](uint8_t byte){if(out.size()>=expected)throw std::runtime_error("zip: member is larger than its directory size");out.push_back(byte);};
    for(bool last=false;!last;){
        last=in.bits(1)!=0;
        const unsigned type=in.bits(2);
        if(type==0){
            in.hold=0;in.count=0;
            if(in.pos+4>size)throw std::runtime_error("zip: stored block is truncated");
            const unsigned n=le16(data+in.pos),inverse=le16(data+in.pos+2);in.pos+=4;
            if((n^inverse)!=0xffffu||in.pos+n>size)throw std::runtime_error("zip: stored block is corrupt");
            for(unsigned i=0;i<n;++i)emit(data[in.pos+i]);
            in.pos+=n;continue;
        }
        if(type==3)throw std::runtime_error("zip: invalid deflate block type");
        Huffman literal,distance;std::array<uint8_t,320> lengths{};
        if(type==1){
            for(unsigned i=0;i<288;++i)lengths[i]=i<144?8:i<256?9:i<280?7:8;
            literal.build(lengths.data(),288);
            for(unsigned i=0;i<30;++i)lengths[i]=5;
            distance.build(lengths.data(),30);
        }else{
            const unsigned nlen=in.bits(5)+257,ndist=in.bits(5)+1,ncode=in.bits(4)+4;
            if(nlen>286||ndist>30)throw std::runtime_error("zip: invalid deflate table sizes");
            std::array<uint8_t,19> code_lengths{};
            for(unsigned i=0;i<ncode;++i)code_lengths[order[i]]=uint8_t(in.bits(3));
            Huffman codes;codes.build(code_lengths.data(),19);
            for(unsigned i=0;i<nlen+ndist;){
                unsigned symbol=codes.decode(in),repeat=1;uint8_t value=uint8_t(symbol);
                if(symbol==16){if(!i)throw std::runtime_error("zip: invalid deflate repeat");value=lengths[i-1];repeat=3+in.bits(2);}
                else if(symbol==17){value=0;repeat=3+in.bits(3);}
                else if(symbol==18){value=0;repeat=11+in.bits(7);}
                if(i+repeat>nlen+ndist)throw std::runtime_error("zip: deflate code lengths overflow");
                while(repeat--)lengths[i++]=value;
            }
            literal.build(lengths.data(),nlen);distance.build(lengths.data()+nlen,ndist);
        }
        for(;;){
            const unsigned symbol=literal.decode(in);
            if(symbol<256){emit(uint8_t(symbol));continue;}
            if(symbol==256)break;
            if(symbol>285)throw std::runtime_error("zip: invalid deflate length symbol");
            const unsigned length=length_base[symbol-257]+in.bits(length_extra[symbol-257]);
            const unsigned dsymbol=distance.decode(in);
            if(dsymbol>29)throw std::runtime_error("zip: invalid deflate distance symbol");
            const size_t back=distance_base[dsymbol]+in.bits(distance_extra[dsymbol]);
            if(back>out.size())throw std::runtime_error("zip: deflate distance before start of data");
            for(unsigned i=0;i<length;++i)emit(out[out.size()-back]);
        }
    }
    return out;
}
uint32_t crc32(const std::vector<uint8_t> &bytes){
    static const std::array<uint32_t,256> table=[]{
        std::array<uint32_t,256> t{};
        for(uint32_t i=0;i<256;++i){
            uint32_t c=i;
            for(unsigned k=0;k<8;++k)c=(c>>1)^(0xedb88320u&(0u-(c&1u)));
            t[i]=c;
        }
        return t;
    }();
    uint32_t crc=0xffffffffu;
    for(uint8_t byte:bytes)crc=table[(crc^byte)&0xffu]^(crc>>8);
    return ~crc;
}
// Identity of the supported game files (Gauntlet Dark Legacy DL 2.52).
constexpr uint64_t disk_image_bytes=3228696576ull;      // raw hard-disk image (MAME gauntdl CHD converted to raw)
constexpr size_t game_executable_bytes=1421216;         // /CODE/vmunix
constexpr char game_executable_sha256[]="e53b56e40f6e0dcbd710a9b1cd0a576a1c293b28f9b7076e6504f0c52bbe4b49";
constexpr char sound_rom_sha256[]="48cd4ef54890c9d03292b3f4230346dd622e6529d0e40157c655e4edf9e8e2ce"; // vegassio.bin
constexpr char where_files_go[]=
    "\n\nPut gauntdl.img and gauntdl.zip in a folder named \"roms\" next to the game "
    "(the project folder, or the folder holding gdl_port.exe), or pass --disk PATH and --rom-zip PATH.";
std::vector<uint8_t> read_whole_file(const std::string &path,size_t limit){
    std::ifstream in(std::filesystem::path(std::u8string(path.begin(),path.end())),std::ios::binary|std::ios::ate);
    if(!in)throw std::runtime_error("cannot open "+path);
    const std::streamoff size=in.tellg();
    if(size<0||uint64_t(size)>limit)throw std::runtime_error("invalid file size for "+path);
    std::vector<uint8_t> bytes(static_cast<size_t>(size));
    if(!in.seekg(0)|| (size&&!in.read(reinterpret_cast<char*>(bytes.data()),size)) ||
       in.peek()!=std::char_traits<char>::eof()||in.bad())
        throw std::runtime_error("incomplete or changing file "+path);
    return bytes;
}
// Mirrors the last lines of Machine::load_cpu_state (runtime.cpp), which are
// file-local there: the cached Status fields, the FP condition bits and the
// host rounding mode all follow from Status and FCR31.
void publish_cpu_state(recomp_context &ctx){
    ctx.status_reg=uint32_t(ctx.cp0[12]);
    ctx.mips3_float_mode=(ctx.status_reg&0x04000000u)!=0; // Status.FR
    ctx.f_odd=ctx.mips3_float_mode?&ctx.fregs[1].u32l:&ctx.fregs[0].u32h;
    ctx.fcc[0]=(ctx.fcr31>>23)&1;
    for(unsigned i=1;i<8;++i)ctx.fcc[i]=(ctx.fcr31>>(24+i))&1;
    const int modes[]={FE_TONEAREST,FE_TOWARDZERO,FE_UPWARD,FE_DOWNWARD};
    fesetround(modes[ctx.fcr31&3]);
}
std::vector<uint8_t> read_zip_member_from_bytes(const std::vector<uint8_t> &zip,const std::string &zip_path,const std::string &member){
    if(zip.size()<22)throw std::runtime_error("zip: file too small: "+zip_path);
    size_t end=zip.size()-22;
    for(;;--end){
        if(le32(zip.data()+end)==0x06054b50u)break;
        if(!end||zip.size()-end>22+65535)throw std::runtime_error("zip: no end-of-directory record in "+zip_path);
    }
    const unsigned entries=le16(zip.data()+end+10);
    size_t at=le32(zip.data()+end+16);
    for(unsigned i=0;i<entries;++i){
        if(at+46>zip.size()||le32(zip.data()+at)!=0x02014b50u)throw std::runtime_error("zip: corrupt directory in "+zip_path);
        const unsigned method=le16(zip.data()+at+10),name_length=le16(zip.data()+at+28);
        const unsigned extra=le16(zip.data()+at+30),comment=le16(zip.data()+at+32);
        const uint32_t crc=le32(zip.data()+at+16),packed=le32(zip.data()+at+20),size=le32(zip.data()+at+24),local=le32(zip.data()+at+42);
        if(at+46+name_length>zip.size())throw std::runtime_error("zip: corrupt directory name in "+zip_path);
        const std::string name(reinterpret_cast<const char*>(zip.data()+at+46),name_length);
        at+=46+size_t(name_length)+extra+comment;
        if(name!=member)continue;
        if(uint64_t(local)+30>zip.size()||le32(zip.data()+local)!=0x04034b50u)throw std::runtime_error("zip: corrupt local header for "+member);
        const uint64_t start=uint64_t(local)+30+le16(zip.data()+local+26)+le16(zip.data()+local+28);
        if(start+packed>zip.size()||size>64u*1024u*1024u)throw std::runtime_error("zip: member data out of range: "+member);
        std::vector<uint8_t> bytes;
        if(method==0){
            if(packed!=size)throw std::runtime_error("zip: stored member size mismatch: "+member);
            bytes.assign(zip.begin()+ptrdiff_t(start),zip.begin()+ptrdiff_t(start+size));
        }else if(method==8)bytes=inflate(zip.data()+start,packed,size);
        else throw std::runtime_error("zip: unsupported compression method for "+member);
        if(bytes.size()!=size||crc32(bytes)!=crc)throw std::runtime_error("zip: size or CRC mismatch for "+member);
        return bytes;
    }
    throw std::runtime_error("zip: "+member+" not found in "+zip_path);
}
}

std::vector<uint8_t> read_zip_member(const std::string &zip_path,const std::string &member){
    const auto zip=read_whole_file(zip_path,64u*1024u*1024u);
    return read_zip_member_from_bytes(zip,zip_path,member);
}

void write_file_atomically(const std::string &path,const std::vector<uint8_t> &bytes){
    const auto target=std::filesystem::path(std::u8string(path.begin(),path.end()));
    std::error_code ec;
    if(target.has_parent_path())std::filesystem::create_directories(target.parent_path(),ec);
    static std::atomic<uint64_t> tmp_seq{0};
#ifdef _WIN32
    const uint64_t pid=uint64_t(GetCurrentProcessId());
#else
    const uint64_t pid=uint64_t(getpid());
#endif
    auto temporary=target;
    temporary+=".tmp."+std::to_string(pid)+"."+std::to_string(tmp_seq.fetch_add(1,std::memory_order_relaxed));
    {
        std::ofstream out(temporary,std::ios::binary|std::ios::trunc);
        if(!bytes.empty())out.write(reinterpret_cast<const char*>(bytes.data()),std::streamsize(bytes.size()));
        out.flush();
        out.close();
        if(!out){std::filesystem::remove(temporary,ec);throw std::runtime_error("cannot write "+path);}
    }
#ifdef _WIN32
    {
        HANDLE h=INVALID_HANDLE_VALUE;
        for(int attempt=0;attempt<20;++attempt){
            h=CreateFileW(temporary.c_str(),GENERIC_WRITE,FILE_SHARE_READ,nullptr,OPEN_EXISTING,FILE_ATTRIBUTE_NORMAL,nullptr);
            if(h!=INVALID_HANDLE_VALUE)break;
            const DWORD err=GetLastError();
            if(err!=ERROR_ACCESS_DENIED&&err!=ERROR_SHARING_VIOLATION&&err!=ERROR_LOCK_VIOLATION)break;
            Sleep(25);
        }
        if(h==INVALID_HANDLE_VALUE){
            const DWORD err=GetLastError();
            std::filesystem::remove(temporary,ec);
            throw std::runtime_error("cannot flush "+path+": "+std::error_code(int(err),std::system_category()).message());
        }
        const bool flushed=FlushFileBuffers(h)!=0;
        const DWORD ferr=flushed?ERROR_SUCCESS:GetLastError();
        CloseHandle(h);
        if(!flushed){std::filesystem::remove(temporary,ec);throw std::runtime_error("cannot flush "+path+": "+std::error_code(int(ferr),std::system_category()).message());}
    }
    if(!gdl::move_file_retrying(temporary.c_str(),target.c_str(),MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH)){
        const DWORD err=GetLastError();
        std::error_code ignored;std::filesystem::remove(temporary,ignored);
        throw std::runtime_error("cannot replace "+path+": "+std::error_code(int(err),std::system_category()).message());
    }
#else
    {
        int fd=-1;
        do{fd=::open(temporary.c_str(),O_RDONLY|O_CLOEXEC);}while(fd<0&&errno==EINTR);
        if(fd<0){
            const int oerr=errno;
            std::filesystem::remove(temporary,ec);
            throw std::runtime_error("cannot flush "+path+": "+std::error_code(oerr,std::generic_category()).message());
        }
        int r=0;
        do{r=::fsync(fd);}while(r!=0&&errno==EINTR);
        const int ferr=r==0?0:errno;
        ::close(fd);
        if(r!=0){std::filesystem::remove(temporary,ec);throw std::runtime_error("cannot flush "+path+": "+std::error_code(ferr,std::generic_category()).message());}
    }
    std::filesystem::rename(temporary,target,ec);
    if(ec){std::error_code ignored;std::filesystem::remove(temporary,ignored);throw std::runtime_error("cannot replace "+path+": "+ec.message());}
#endif
}

std::string sha256_hex(const uint8_t *data,size_t size){return sha256_fast::hex(data,size);}

std::vector<uint8_t> verify_and_read_game_executable(const std::string &disk_image){
    const auto path=std::filesystem::path(std::u8string(disk_image.begin(),disk_image.end()));
    std::error_code ec;
    if(!std::filesystem::is_regular_file(path,ec))
        throw std::runtime_error("The game disk image was not found:\n"+disk_image+
            "\n\nIt is the Gauntlet Dark Legacy hard disk as a raw image named gauntdl.img ("+std::to_string(disk_image_bytes)+" bytes)."+where_files_go);
    const auto size=std::filesystem::file_size(path,ec);
    if(ec||size!=disk_image_bytes)
        throw std::runtime_error("The game disk image has the wrong size:\n"+disk_image+"\n\nFound "+(ec?std::string("an unreadable file"):std::to_string(size)+" bytes")+
            ", expected "+std::to_string(disk_image_bytes)+" bytes. It must be the raw (uncompressed) Gauntlet Dark Legacy DL 2.52 hard disk image, not a CHD."+where_files_go);
    std::vector<uint8_t> file;
    try{file=read_game_executable_from_disk(disk_image);}
    catch(const std::exception &error){
        throw std::runtime_error("The game disk image could not be read as a Gauntlet hard disk:\n"+disk_image+"\n\n"+error.what()+where_files_go);
    }
    if(file.size()!=game_executable_bytes||sha256_hex(file.data(),file.size())!=game_executable_sha256)
        throw std::runtime_error("The game program on the disk image is not the supported version:\n"+disk_image+
            "\n\nThis build runs Gauntlet Dark Legacy DL 2.52 only (program /CODE/vmunix, "+std::to_string(game_executable_bytes)+
            " bytes, SHA-256 "+game_executable_sha256+"). Found "+std::to_string(file.size())+" bytes, SHA-256 "+sha256_hex(file.data(),file.size())+".");
    return file;
}

std::vector<uint8_t> verify_and_read_sound_rom(const std::string &rom_zip){
    const auto path=std::filesystem::path(std::u8string(rom_zip.begin(),rom_zip.end()));
    std::error_code ec;
    if(!std::filesystem::is_regular_file(path,ec))
        throw std::runtime_error("The ROM archive was not found:\n"+rom_zip+
            "\n\nIt is the MAME ROM set gauntdl.zip, which holds the sound boot ROM vegassio.bin."+where_files_go);
    std::vector<uint8_t> rom;
    try{rom=read_zip_member(rom_zip,"vegassio.bin");}
    catch(const std::exception &error){
        throw std::runtime_error("The sound ROM vegassio.bin could not be read from the ROM archive:\n"+rom_zip+"\n\n"+error.what()+where_files_go);
    }
    if(rom.size()!=32768||sha256_hex(rom.data(),rom.size())!=sound_rom_sha256)
        throw std::runtime_error("vegassio.bin in the ROM archive is not the expected sound ROM:\n"+rom_zip+
            "\n\nExpected 32768 bytes, SHA-256 "+sound_rom_sha256+". Found "+std::to_string(rom.size())+" bytes, SHA-256 "+sha256_hex(rom.data(),rom.size())+".");
    return rom;
}

void verify_and_read_rom_set(const std::string &rom_zip,std::vector<uint8_t> &sound_rom,
                             std::vector<uint8_t> &boot_rom,std::string &boot_rom_error){
    const auto path=std::filesystem::path(std::u8string(rom_zip.begin(),rom_zip.end()));
    std::error_code ec;
    if(!std::filesystem::is_regular_file(path,ec))
        throw std::runtime_error("The ROM archive was not found:\n"+rom_zip+
            "\n\nIt is the MAME ROM set gauntdl.zip, which holds the sound boot ROM vegassio.bin."+where_files_go);
    std::vector<uint8_t> zip;
    try{zip=read_whole_file(rom_zip,64u*1024u*1024u);}
    catch(const std::exception &error){
        throw std::runtime_error("The sound ROM vegassio.bin could not be read from the ROM archive:\n"+rom_zip+"\n\n"+error.what()+where_files_go);
    }
    try{sound_rom=read_zip_member_from_bytes(zip,rom_zip,"vegassio.bin");}
    catch(const std::exception &error){
        throw std::runtime_error("The sound ROM vegassio.bin could not be read from the ROM archive:\n"+rom_zip+"\n\n"+error.what()+where_files_go);
    }
    if(sound_rom.size()!=32768||sha256_hex(sound_rom.data(),sound_rom.size())!=sound_rom_sha256)
        throw std::runtime_error("vegassio.bin in the ROM archive is not the expected sound ROM:\n"+rom_zip+
            "\n\nExpected 32768 bytes, SHA-256 "+sound_rom_sha256+". Found "+std::to_string(sound_rom.size())+" bytes, SHA-256 "+sha256_hex(sound_rom.data(),sound_rom.size())+".");
    boot_rom.clear();boot_rom_error.clear();
    try{boot_rom=read_zip_member_from_bytes(zip,rom_zip,"gauntdl.bin");}
    catch(const std::exception &error){boot_rom_error=error.what();}
}

std::string attach_boot_rom_bytes(const std::vector<uint8_t> &rom,const std::string &rom_zip){
    static const char *const expected="6ddcaef23b87f626dd0b9fc2debf90e6622638e007400b4cbf424d2b5606a975";
    if(rom.size()!=524288)throw std::runtime_error("gauntdl.bin in "+rom_zip+" is "+std::to_string(rom.size())+" bytes; the boot EPROM is 524288 bytes");
    if(!gdl_hardware_attach_boot_rom(rom.data(),rom.size()))throw std::runtime_error(std::string("boot EPROM rejected: ")+gdl_hardware_last_error());
    const auto hash=sha256_hex(rom.data(),rom.size());
    return "Attached boot EPROM gauntdl.bin from "+rom_zip+" (read-only at 0x1fc00000; its code is not run)"+
        (hash==expected?std::string():"; NOTE: its SHA-256 "+hash+" is not the DL 2.52 set's "+expected);
}

std::string attach_boot_rom_from_zip(const std::string &rom_zip){
    return attach_boot_rom_bytes(read_zip_member(rom_zip,"gauntdl.bin"),rom_zip);
}

std::vector<uint8_t> read_game_executable_from_disk(const std::string &disk_image){
    try{
        auto disk=FsysDisk::open_shared(disk_image);
        const auto &entry=disk->find("/CODE/vmunix");
        // The boot ROM does not look the name up: the disk's first sector names
        // the executable's file header directly. Make sure both agree.
        if(disk->header(entry.inode).sector!=disk->executable_header_sectors()[disk->copy()])
            throw std::runtime_error("/CODE/vmunix is not the executable named by the disk boot sector");
        return disk->read_file("/CODE/vmunix");
    }catch(const FsysError &error){
        throw std::runtime_error(std::string("cannot read the game executable from the disk image: ")+error.what());
    }
}

void attach_dcs_rom_bytes(Machine &machine,const std::vector<uint8_t> &rom,const std::string &label){
    if(machine.executing||!machine.hardware_attached)throw std::runtime_error("attach DCS ROM after board/disk setup and before execution");
    if(rom.size()!=32768)throw std::runtime_error("DCS ROM must be exactly 32768 bytes: "+label);
    if(!gdl_hardware_attach_dcs_rom(rom.data(),rom.size()))
        throw std::runtime_error(std::string("DCS ROM rejected: ")+gdl_hardware_last_error());
    machine.dcs_attached=true;
}

void native_boot_cpu_and_ram(Machine &machine,const std::vector<uint8_t> &elf_file){
    if(machine.executing)throw std::runtime_error("native boot must be prepared before the guest executes");
    if(machine.ram.size()!=ram_bytes_expected)throw std::runtime_error("native boot describes the 8 MiB board");
    const LoadSegment game=game_segment(elf_file);
    auto &ram=machine.ram;
    if(le32(ram.data()+boot_argument_slot)!=0)throw std::runtime_error("native boot: boot-argument slot at image +0x34 is not empty");
    const uint32_t text_source=staging_file+game.offset; // where the boot ROM's copy loop read from

    // ---- RAM ----------------------------------------------------------------
    // The loaded ELF already equals the captured RAM over the whole image and
    // its zeroed BSS (0..0x289A50) except for the one word below.
    // STUB + OBSERVED: the only word of the game image the boot ROM changes.
    put32(ram,boot_argument_slot,boot_arguments);
    // TEST FIXTURE ONLY, never for players: GDL_DEV_BOARD=1 makes the hand-off look like a development board,
    // whose host debugger leaves a hook address in the word at physical 0x10 (production boards leave 0). The game
    // reads that word as "development version" (game_services_800c45e4: the release flag G_INPUT_MASK_BIT3 is 0, so
    // the developer options display works) and the board init calls the hook once (dcs_driver_800da2f8, with the
    // board record word 0x1C still 0). The hook given is the game's own empty routine 0x800DA2F0, so the call is a
    // no-op. Unset (the default), nothing changes. Used only for effect-reference captures (tools/fx/README.md).
    if(const char *dev=std::getenv("GDL_DEV_BOARD");dev&&std::strcmp(dev,"1")==0)put32(ram,0x10,0x800da2f0u);
    // OBSERVED: the argument block that pointer names (12 words on the boot
    // ROM's stack). TESTED: the replay is identical with this block left zero,
    // and the game's own stack later overwrites it, so nothing here is known to
    // be consumed. It is written because it is the documented hand-off.
    const uint32_t arguments[12]={
        game_base,                 // [0] start of RAM (KSEG0)
        game_base+ram_bytes_expected, // [1] end of RAM
        0xa00122a0u,               // [2] address inside the boot ROM's own RAM image, which the game
        0xa0012264u,               // [3]   has since overwritten; meaning not established (s7 holds [3] too)
        0x807fc000u,               // [4] 16 KiB below the top of RAM; meaning not established
        text_source,               // [5] ELF: source of the copied text in the staging buffer
        game.filesz,               // [6] ELF: number of bytes copied
        game_entry_kseg1,          // [7] entry address
        staging_file,              // [8] start of the staged vmunix file
        0x005089c0u,               // [9] meaning not established
        0x80016d30u,               // [10] meaning not established
        0};                        // [11]
    for(unsigned i=0;i<12;++i)put32(ram,(boot_arguments&0x1fffffffu)+4*i,arguments[i]);
    // OBSERVED residue with no known reader. TESTED: with these 68 bytes zero the
    // replay's frames, audio and counters are identical and the final RAM
    // differs only here, because the game never writes these addresses. They
    // are reproduced only so the regression snapshot is byte-identical to the
    // capture-based run. Everything else the boot ROM left in RAM (its staged
    // copy of vmunix at 0x802E73B0, its stack) is overwritten by the game
    // before the end of the replay and is left zero.
    put32(ram,0x7fff48,0x8004778cu); // one boot ROM stack slot the game's stack never touches
    static constexpr uint32_t top_words[6]={8,0x14,4,0,1,4}; // boot ROM tag list headers at 0x807FFFC0
    for(unsigned i=0;i<6;++i)put32(ram,0x7fffc0+4*i,top_words[i]);
    static constexpr char command_line[]="root=/dev/hda1 console=ttyS0"; // boot ROM environment string
    std::memcpy(ram.data()+0x7fffd8,command_line,sizeof(command_line)-1);
    put32(ram,0x7ffff8,0x13);put32(ram,0x7ffffc,0x20);

    // ---- CPU ----------------------------------------------------------------
    // In its first 3,000,000 instructions the game reads only sp, s8 and ra
    // before writing them (it parks them in CP0 Context/XContext/Compare) and
    // reads PRId. It overwrites Status, Cause, Count, Compare, Config, FCR31,
    // k0, k1, at, v0, v1 and a0 within its first 35 instructions
    // (tools/boot/entry_register_use.py). The other values are still set so
    // that the first instructions match the MAME start-up trace register for
    // register.
    machine.materialize_cpu_clock();
    auto &c=machine.ctx;
    for(auto &r:c.regs)r=0;
    for(auto &f:c.fregs)f.u64=0;          // OBSERVED: all 32 FPU registers zero
    c.pc=game_entry_kseg1;                // STUB: jr s0 with s0 = destination | 0x20000000
    c.regs[1]=0x20000000u;                // at  STUB: lui at,0x2000 (KSEG0 to KSEG1 offset)
    c.regs[2]=0;                          // v0  STUB: last word copied (image ends in zero)
    c.regs[3]=sign32(0xa0000400u);        // v1  STUB: copy loop skips destination 0xA0000400..
    c.regs[8]=sign32(0xa00007ffu);        // t0  STUB:   ..0xA00007FF (lui/ori constants)
    c.regs[4]=sign32(game_entry_kseg1+game.filesz); // a0 STUB+ELF: destination pointer after the copy
    c.regs[5]=sign32(text_source+game.filesz);      // a1 STUB+ELF: source pointer after the copy
    c.regs[6]=sign32(0xa0000034u);        // a2  STUB: address of the boot-argument slot
    c.regs[7]=sign32(boot_arguments);     // a3  STUB: value stored into that slot
    c.regs[9]=sign32(game_base);          // t1  OBSERVED: cache flush base
    c.regs[10]=c.regs[11]=0x4000;         // t2,t3 OBSERVED: 16 KiB cache size (matches CP0 Config)
    c.regs[12]=c.regs[13]=0x20;           // t4,t5 OBSERVED: 32-byte cache line
    c.regs[16]=c.regs[17]=c.regs[21]=sign32(game_entry_kseg1); // s0 STUB (jump target); s1,s5 OBSERVED equal
    c.regs[18]=sign32(text_source);       // s2  OBSERVED+ELF: staging buffer + ELF p_offset
    c.regs[19]=game.filesz;               // s3  OBSERVED+ELF: bytes to copy
    c.regs[20]=c.regs[22]=sign32(boot_arguments); // s4,s6 OBSERVED: boot-argument block
    c.regs[23]=sign32(0x80012264u);       // s7  OBSERVED: boot ROM routine address, see arguments[3]
    c.regs[26]=sign32(0x807ff6a0u);       // k0  OBSERVED: boot ROM exception frame; game sets k0 in its 2nd instruction
    c.regs[27]=0x02585780u;               // k1  OBSERVED: same value as LO
    // sp(29), s8(30), ra(31) = 0. STUB: loaded from CP0 Context/XContext/Compare, all zero here.
    c.hi=0x03e80000u;                     // OBSERVED: boot ROM leftover; the game writes HI/LO at instruction 47
    c.lo=0x02585780u;                     // OBSERVED
    c.cp0[0]=0x1f;                        // Index    OBSERVED
    c.cp0[1]=0;                           // Random   OBSERVED. TESTED: the only CPU field besides PC, Count,
                                          //          Status and Cause whose value changes the replay result
    c.cp0[2]=c.cp0[3]=c.cp0[5]=c.cp0[6]=c.cp0[8]=c.cp0[10]=0; // EntryLo0/1, PageMask, Wired, BadVAddr, EntryHi OBSERVED
    c.cp0[9]=0x070308e8u;                 // Count    OBSERVED: boot ROM run time; the game zeroes Count at instruction 26
    c.count_remainder=1;                  // OBSERVED: Count is 0x070308E9 one CPU cycle later, so the half-rate
                                          //          divider is on its second cycle (docs/startup_validation.md)
    c.cp0[11]=0;                          // Compare  OBSERVED
    c.cp0[12]=0x3000ff00u;                // Status   OBSERVED: CU1|CU0, all interrupt masks set, IE=0. STUB clears IE
    c.cp0[13]=0x00000800u;                // Cause    OBSERVED: IP3 = Nile line 1 = pending watchdog interrupt
    c.cp0[14]=0x800147bcu;                // EPC      OBSERVED: last boot ROM exception return
    c.cp0[17]=0x80004aa4u;                // LLAddr   OBSERVED: boot ROM scratch use of this register
    // PRId (15) and Config (16) are properties of the CPU model and keep the Machine defaults.
    c.fcr31=0x01000e00u;                  // OBSERVED: flush-to-zero, invalid/divide/overflow traps enabled
    publish_cpu_state(c);
}

void native_boot_board_reset(Machine &machine,const std::vector<uint8_t> &elf_file){
    if(machine.executing||!machine.hardware_attached)throw std::runtime_error("board reset needs a stopped machine with its board attached");
    machine.materialize_cpu_clock();
    gdl_hardware_reset();
    // CPU power-on state, as the Machine constructor sets it (runtime.cpp). The
    // retirement counters and the bus-clock remainder continue: device time and
    // the host's pacing are measured against them.
    auto &c=machine.ctx;
    const uint64_t instructions=c.instructions,cycles=c.cycles,bus_remainder=c.bus_remainder;
    void *const runtime=c.runtime;gdl_quiet_state *const quiet=c.quiet;
    c=recomp_context{};
    c.runtime=runtime;c.quiet=quiet;c.instructions=instructions;c.cycles=cycles;c.bus_remainder=bus_remainder;
    c.cp0[12]=0x00400004u;      // Status: BEV|ERL
    c.cp0[11]=0xffffffffu;      // Compare
    c.cp0[15]=0x2300;           // PRId: R5000
    c.cp0[16]=0xb00264b0u;      // Config: Vegas, 16 KiB caches, little endian
    c.cp0[1]=47;                // Random
    c.fcr0=0x2300;
    for(auto &entry:c.tlb){entry.entry_hi=0xffffffffu;entry.entry_lo[0]=entry.entry_lo[1]=0xfffffff8u;}
    machine.cp0_materialized_cycles=cycles;
    const std::string label=machine.elf_path;
    load_elf_image(machine,elf_file,label); // clears RAM and loads the program again
    native_boot_cpu_and_ram(machine,elf_file);
}

void native_boot_devices(Machine &machine){
    if(machine.executing||!machine.hardware_attached)throw std::runtime_error("native boot devices need the attached board before execution");
    std::string uart="format=GDL_UART_IDLE_STATE_V1\n";
    for(const auto &field:uart_fields)uart+=std::string(field.name)+"="+std::to_string(field.value)+"\n";
    for(unsigned i=0;i<16;++i){
        uart+="m_rfifo["+std::to_string(i)+"]=0\nm_efifo["+std::to_string(i)+"]=0\n";
        uart+="m_tfifo["+std::to_string(i)+"]="+std::to_string(unsigned(uart_tx_fifo_residue[i]))+"\n";
    }
    if(!gdl_hardware_load_uart_state(reinterpret_cast<const uint8_t*>(uart.data()),uart.size()))
        throw std::runtime_error(std::string("native boot UART state rejected: ")+gdl_hardware_last_error());
    std::array<uint8_t,512> nile{};
    for(const auto &word:nile_words)for(unsigned i=0;i<4;++i)nile[word.offset+i]=uint8_t(word.value>>(8*i));
    if(!gdl_hardware_load_nile_registers(nile.data(),nile.size()))
        throw std::runtime_error(std::string("native boot Nile state rejected: ")+gdl_hardware_last_error());
}

}
