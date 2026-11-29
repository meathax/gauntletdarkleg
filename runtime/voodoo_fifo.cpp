// SPDX-License-Identifier: BSD-3-Clause
// Adapted from MAME0.289 voodoo_2.cpp/voodoo_2.h and voodoo.cpp/voodoo.h.
// Copyright Aaron Giles. Source hashes and scope: docs/voodoo_fifo.md.
#include "voodoo_fifo.h"
#include <limits>
#include <stdexcept>

namespace gdl::graphics {
namespace {
uint32_t read_le(std::span<const uint8_t> bytes,uint32_t word){
    const size_t offset=size_t(word)*4;
    return uint32_t(bytes[offset])|(uint32_t(bytes[offset+1])<<8)|
        (uint32_t(bytes[offset+2])<<16)|(uint32_t(bytes[offset+3])<<24);
}
void write_le(std::span<uint8_t> bytes,uint32_t word,uint32_t value){
    const size_t offset=size_t(word)*4;
    for(unsigned byte=0;byte<4;++byte)bytes[offset+byte]=uint8_t(value>>(8*byte));
}
uint32_t word_count(std::span<uint8_t> bytes){
    if(bytes.size()%4||bytes.size()/4>uint32_t(std::numeric_limits<int32_t>::max()))
        throw std::invalid_argument("Voodoo FIFO storage must contain a bounded whole number of 32-bit words");
    if(!bytes.empty()&&!bytes.data())throw std::invalid_argument("Voodoo FIFO has null storage");
    return uint32_t(bytes.size()/4);
}
void aligned(uint32_t address){
    if(address&3)throw std::invalid_argument("Voodoo FIFO write address is not word aligned");
}
}

CommandFifo::CommandFifo(std::span<uint8_t> framebuffer):framebuffer_(framebuffer),mask_(0){
    const uint32_t words=word_count(framebuffer);
    if(!words)throw std::invalid_argument("Voodoo command FIFO requires framebuffer RAM");
    mask_=words-1;
}
bool CommandFifo::write_direct(uint32_t byte_offset,uint32_t value){
    aligned(byte_offset);
    return write(state_.base+byte_offset,value);
}
bool CommandFifo::write_if_in_range(uint32_t byte_address,uint32_t value){
    if(!state_.enabled||byte_address<state_.base||byte_address>=state_.end)return false;
    return write(byte_address,value);
}
bool CommandFifo::write(uint32_t address,uint32_t value){
    aligned(address);
    const bool stored=address<state_.end;
    if(stored)write_le(framebuffer_,(address/4)&mask_,value);

    // Preserve all u32 arithmetic, including base-4 initialization, a wrapped
    // address, and the original behavior for duplicate/out-of-order writes.
    // This is the pinned accounting algorithm, without its execute callback.
    if(state_.count_holes){
        if(state_.holes==0&&address==state_.address_min+4){
            state_.address_min=state_.address_max=address;
            ++state_.depth;
        }else if(address<state_.address_min){
            state_.holes+=(address-state_.base)/4;
            state_.address_min=state_.base;
            state_.address_max=address;
            ++state_.depth;
        }else if(address<state_.address_max){
            --state_.holes;
            if(state_.holes==0){
                state_.depth+=(state_.address_max-state_.address_min)/4;
                state_.address_min=state_.address_max;
            }
        }else{
            state_.holes+=(address-state_.address_max)/4-1;
            state_.address_max=address;
        }
    }
    return stored;
}
uint32_t CommandFifo::peek(uint32_t offset)const{
    if(offset>=state_.depth)throw std::underflow_error("Voodoo command FIFO peek exceeds available depth");
    return read_le(framebuffer_,(state_.read_index+offset)&mask_);
}
void CommandFifo::consume(uint32_t words){
    if(words>state_.depth)throw std::underflow_error("Voodoo command FIFO consume exceeds available depth");
    state_.read_index+=words;state_.depth-=words;
}

WordFifo::WordFifo(){use_pci_storage();}
WordFifo::WordFifo(std::span<uint8_t> storage){configure(storage);}
void WordFifo::configure(std::span<uint8_t> storage){
    const uint32_t words=word_count(storage);
    storage_=storage;state_={words,0,0};
}
void WordFifo::use_pci_storage(){configure(owned_);}
void WordFifo::set_state(const WordFifoState& state){
    if(state.capacity!=state_.capacity||
        (state.capacity?(state.in>=state.capacity||state.out>=state.capacity):(state.in||state.out)))
        throw std::invalid_argument("Voodoo word FIFO state does not match bound storage");
    state_=state;
}
uint32_t WordFifo::items()const noexcept{
    return state_.in>=state_.out?state_.in-state_.out:state_.capacity-(state_.out-state_.in);
}
uint32_t WordFifo::peek(uint32_t offset)const{
    if(offset>=items())throw std::underflow_error("Voodoo word FIFO peek exceeds available items");
    // The sum is bounded by twice INT32_MAX, so it fits the u32 source range.
    uint32_t index=state_.out+offset;
    if(index>=state_.capacity)index-=state_.capacity;
    return read_le(storage_,index);
}
void WordFifo::push(uint32_t value){
    if(!free())throw std::overflow_error("Voodoo word FIFO has no free slot");
    write_le(storage_,state_.in,value);state_.in=next(state_.in);
}
uint32_t WordFifo::pop(){
    if(empty())throw std::underflow_error("Voodoo word FIFO is empty");
    const uint32_t value=read_le(storage_,state_.out);state_.out=next(state_.out);return value;
}
void WordFifo::push_pair(uint32_t address,uint32_t data){
    if(free()<2)throw std::overflow_error("Voodoo word FIFO lacks two slots for an atomic pair");
    const uint32_t second=next(state_.in);
    write_le(storage_,state_.in,address);write_le(storage_,second,data);
    state_.in=next(second);
}
WordFifo::Pair WordFifo::peek_pair()const{
    if(items()<2)throw std::underflow_error("Voodoo word FIFO lacks a complete pair");
    return {read_le(storage_,state_.out),read_le(storage_,next(state_.out))};
}
WordFifo::Pair WordFifo::pop_pair(){
    const Pair result=peek_pair();state_.out=next(next(state_.out));return result;
}
} // namespace gdl::graphics
