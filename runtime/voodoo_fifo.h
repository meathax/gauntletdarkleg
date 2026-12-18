#include <stdexcept>
// SPDX-License-Identifier: BSD-3-Clause
// Storage/accounting adaptation of MAME 0.289 Voodoo FIFOs, Aaron Giles.
// No register execution, packet decoding, device clock, or status fabrication.
#pragma once
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <utility>

namespace gdl::graphics {
struct CommandFifoState {
    bool enabled=false,count_holes=false;
    uint32_t base=0,end=0,read_index=0;
    uint32_t address_min=0,address_max=0,depth=0,holes=0;
    bool operator==(const CommandFifoState&)const=default;
    // Field by field with zero bytes for the padding after the flags: the same 32 bytes as the old raw copy.
    template<class Archive> void state(Archive& ar) {
        uint8_t pad[2]{};ar(enabled,count_holes,pad[0],pad[1],base,end,read_index,address_min,address_max,depth,holes);
    }
};

class CommandFifo {
public:
    // Borrowed little-endian framebuffer bytes; storage must outlive the FIFO.
    // Reads use exactly MAME's (RAM word count - 1) mask.
    explicit CommandFifo(std::span<uint8_t> framebuffer);
    const CommandFifoState& state()const noexcept{return state_;}
    void set_state(const CommandFifoState& state)noexcept{state_=state;}
    void reset()noexcept{state_={};}
    bool enabled()const noexcept{return state_.enabled;}
    bool count_holes()const noexcept{return state_.count_holes;}
    uint32_t base()const noexcept{return state_.base;}
    uint32_t end()const noexcept{return state_.end;}
    uint32_t read_pointer()const noexcept{return state_.read_index*4;}
    uint32_t address_min()const noexcept{return state_.address_min;}
    uint32_t address_max()const noexcept{return state_.address_max;}
    uint32_t depth()const noexcept{return state_.depth;}
    uint32_t holes()const noexcept{return state_.holes;}
    uint32_t word_mask()const noexcept{return mask_;}
    void set_enable(bool enabled)noexcept{state_.enabled=enabled;}
    void set_count_holes(bool enabled)noexcept{state_.count_holes=enabled;}
    void set_base(uint32_t base)noexcept{state_.base=base;}
    void set_end(uint32_t end)noexcept{state_.end=end;}
    void set_size(uint32_t bytes)noexcept{state_.end=state_.base+bytes;}
    // Source setter intentionally discards low two bits. Local JMPs belong to
    // the device owner and use this setter; consume() never wraps at end().
    void set_read_pointer(uint32_t pointer)noexcept{state_.read_index=pointer/4;}
    void set_address_min(uint32_t address)noexcept{state_.address_min=address;}
    void set_address_max(uint32_t address)noexcept{state_.address_max=address;}
    void set_depth(uint32_t words)noexcept{state_.depth=words;}
    void set_holes(uint32_t holes)noexcept{state_.holes=holes;}

    // Direct aperture is RELATIVE BYTE OFFSET, equivalent to MAME's word
    // offset times four. Ignores enable. It accounts holes even beyond end;
    // return value says whether a framebuffer RAM store occurred.
    bool write_direct(uint32_t byte_offset,uint32_t value);
    // Absolute framebuffer byte address; false means no state/memory change.
    bool write_if_in_range(uint32_t byte_address,uint32_t value);
    // Inline: the device reads every command FIFO word through these two.
    uint32_t peek(uint32_t offset_words=0)const{
        if(offset_words>=state_.depth)throw std::underflow_error("Voodoo command FIFO peek exceeds available depth");
        const uint8_t* at=framebuffer_.data()+size_t((state_.read_index+offset_words)&mask_)*4;
        return uint32_t(at[0])|(uint32_t(at[1])<<8)|(uint32_t(at[2])<<16)|(uint32_t(at[3])<<24);
    }
    void consume(uint32_t words){
        if(words>state_.depth)throw std::underflow_error("Voodoo command FIFO consume exceeds available depth");
        state_.read_index+=words;state_.depth-=words;
    }
    template<class Archive> void state(Archive& ar) {
        ar(state_);
        if(state_.depth>framebuffer_.size()/4)throw std::runtime_error("invalid command FIFO checkpoint");
    }
private:
    std::span<uint8_t> framebuffer_;
    uint32_t mask_;
    CommandFifoState state_{};
    bool write(uint32_t byte_address,uint32_t value);
};

struct WordFifoState {
    uint32_t capacity=0,in=0,out=0;
    bool operator==(const WordFifoState&)const=default;
};

class WordFifo {
public:
    static constexpr uint32_t FLAGS_MASK=0xf0000000u,TYPE_MASK=0xc0000000u;
    static constexpr uint32_t TYPE_REGISTER=0,TYPE_LFB=0x40000000u,TYPE_TEXTURE=0x80000000u;
    static constexpr uint32_t NO_16_31=0x20000000u,NO_0_15=0x10000000u;
    using Pair=std::pair<uint32_t,uint32_t>;
    // PCI FIFO: original 128 words, with one word reserved by the ring.
    WordFifo();
    // Framebuffer FIFO: supplied byte span is its complete word storage.
    // An empty span produces an unconfigured FIFO.
    explicit WordFifo(std::span<uint8_t> storage);
    WordFifo(const WordFifo&)=delete;
    WordFifo& operator=(const WordFifo&)=delete;
    WordFifo(WordFifo&&)=delete;
    WordFifo& operator=(WordFifo&&)=delete;
    void configure(std::span<uint8_t> storage);
    void use_pci_storage();
    void reset()noexcept{state_.in=state_.out=0;}
    const WordFifoState& state()const noexcept{return state_;}
    // Restores indices only if the declared capacity matches bound storage.
    void set_state(const WordFifoState& state);
    bool configured()const noexcept{return state_.capacity!=0;}
    bool empty()const noexcept{return state_.in==state_.out;}
    bool full()const noexcept{return configured()&&free()==0;}
    uint32_t capacity()const noexcept{return state_.capacity;}
    uint32_t items()const noexcept;
    uint32_t free()const noexcept{return configured()?state_.capacity-1-items():0;}
    uint32_t space()const noexcept{return free();}
    uint32_t peek(uint32_t offset_words=0)const;
    void push(uint32_t value);
    uint32_t pop();
    // Pair operations are atomic with respect to bounds errors. No dropped
    // second word or fabricated 0xffffffff value on underflow.
    void push_pair(uint32_t address,uint32_t data);
    void push_pair(Pair pair){push_pair(pair.first,pair.second);}
    Pair peek_pair()const;
    Pair pop_pair();
    template<class Archive> void state(Archive& ar) {
        ar(owned_);auto next=state_;ar(next);if(ar.reading())set_state(next);
    }
private:
    std::array<uint8_t,128*4> owned_{};
    std::span<uint8_t> storage_;
    WordFifoState state_{};
    uint32_t next(uint32_t index)const noexcept{return index+1==state_.capacity?0:index+1;}
};
} // namespace gdl::graphics
