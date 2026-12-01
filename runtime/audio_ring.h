#pragma once
// Single-producer/single-consumer lock-free ring of 32-bit words, used to hand
// finished host-audio blocks from the simulation thread to the feeder thread
// that talks to the OS audio stream (platform.cpp). Power-of-two capacity,
// acquire/release atomics, no allocation after construction. Host playback
// only; it never sees or alters the PCM captured from the emulated board.
#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <memory>
#include <stdexcept>

namespace gdl {
class SpscWordRing {
public:
    explicit SpscWordRing(size_t capacity_words)
        :cap_(capacity_words),mask_(capacity_words-1),data_(new uint32_t[capacity_words]) {
        if(capacity_words<2||(capacity_words&(capacity_words-1)))throw std::invalid_argument("ring capacity must be a power of two");
    }
    size_t capacity() const {return cap_;}
    // Producer: all-or-nothing append of a (header, payload) record as one unit.
    bool push(const uint32_t *a,size_t na,const uint32_t *b,size_t nb) {
        const uint64_t head=head_.load(std::memory_order_relaxed),tail=tail_.load(std::memory_order_acquire);
        if(na+nb>cap_-size_t(head-tail))return false;
        put(head,a,na);put(head+na,b,nb);
        head_.store(head+na+nb,std::memory_order_release);
        return true;
    }
    // Consumer: words currently readable.
    size_t available() const {return size_t(head_.load(std::memory_order_acquire)-tail_.load(std::memory_order_relaxed));}
    // Consumer: copy n words starting `skip` words past the read position (n+skip <= available()).
    void peek(uint32_t *out,size_t n,size_t skip=0) const {
        const uint64_t tail=tail_.load(std::memory_order_relaxed)+skip;
        const size_t pos=size_t(tail&mask_),first=std::min(n,cap_-pos);
        std::memcpy(out,data_.get()+pos,first*4);
        if(n>first)std::memcpy(out+first,data_.get(),(n-first)*4);
    }
    // Consumer: release n words back to the producer.
    void pop(size_t n){tail_.store(tail_.load(std::memory_order_relaxed)+n,std::memory_order_release);}
private:
    void put(uint64_t at,const uint32_t *src,size_t n) {
        if(!n)return;
        const size_t pos=size_t(at&mask_),first=std::min(n,cap_-pos);
        std::memcpy(data_.get()+pos,src,first*4);
        if(n>first)std::memcpy(data_.get(),src+first,(n-first)*4);
    }
    const size_t cap_,mask_;
    std::unique_ptr<uint32_t[]> data_;
    alignas(64) std::atomic<uint64_t> head_{0};
    alignas(64) std::atomic<uint64_t> tail_{0};
};
}
