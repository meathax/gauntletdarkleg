#pragma once
#include <cstring>
#include "state_archive.h"
#include <map>
#include <optional>
#include <stdexcept>
#include <vector>
#include <string>

namespace gdl::net {
// Ping/Pong carry the sender's millisecond clock in `hash` (unreliable link probes).
// Seat / Seats: local guests' seats (multiplayer_guest_seats.inc).
enum class SyncMessage:uint8_t { Request=1, Begin=2, Data=3, Ready=4, Resume=5, Input=6, Accepted=7, Ping=8, Pong=9, Seat=10, Seats=11 };
struct SyncPacket {SyncMessage kind;uint64_t epoch=0,offset=0,total=0,hash=0;std::vector<uint8_t> payload;};
inline std::vector<uint8_t> encode_sync(const SyncPacket& p) {
    std::vector<uint8_t> out{'G','D','S',2,uint8_t(p.kind)};
    for(auto v:{p.epoch,p.offset,p.total,p.hash})for(unsigned i=0;i<8;++i)out.push_back(uint8_t(v>>(8*i)));
    out.insert(out.end(),p.payload.begin(),p.payload.end());return out;
}
inline std::optional<SyncPacket> decode_sync(const std::vector<uint8_t>& bytes) {
    if(bytes.size()<37||bytes.size()>1170||bytes[0]!='G'||bytes[1]!='D'||bytes[2]!='S'||bytes[3]!=2||bytes[4]<1||bytes[4]>11)return {};
    SyncPacket p{SyncMessage(bytes[4])};size_t at=5;
    for(auto* v:{&p.epoch,&p.offset,&p.total,&p.hash})for(unsigned i=0;i<8;++i)*v|=uint64_t(bytes[at++])<<(i*8);
    if(p.total>StateArchive::limit||p.offset>p.total)return {};
    p.payload.assign(bytes.begin()+37,bytes.end());return p;
}
// Checkpoint framing for the wire. Machine state is dominated by long runs of one
// byte (cleared RAM, empty frame/texture memory), so a run-length stream cuts the
// transfer a joining player waits for. Format: "GDZ1", u64 raw size, then tokens
// 0=literal(varint length, bytes) / 1=run(varint length, byte).
namespace detail {
inline void put_varint(std::vector<uint8_t>& out,uint64_t v){while(v>=0x80){out.push_back(uint8_t(v|0x80));v>>=7;}out.push_back(uint8_t(v));}
inline bool get_varint(const std::vector<uint8_t>& in,size_t& at,uint64_t& v) {
    v=0;
    for(unsigned shift=0;shift<64;shift+=7) {
        if(at>=in.size())return false;
        const uint8_t b=in[at++];
        if(shift==63&&b>1)return false;
        v|=uint64_t(b&0x7f)<<shift;
        if(!(b&0x80))return true;
    }
    return false;
}
}
inline std::vector<uint8_t> compress_checkpoint(const std::vector<uint8_t>& raw) {
    constexpr size_t kMinRun=8;
    std::vector<uint8_t> out{'G','D','Z','1'};
    for(unsigned i=0;i<8;++i)out.push_back(uint8_t(uint64_t(raw.size())>>(8*i)));
    size_t literal=0,at=0;
    auto flush=[&](size_t end){
        if(end>literal){out.push_back(0);detail::put_varint(out,end-literal);out.insert(out.end(),raw.begin()+std::ptrdiff_t(literal),raw.begin()+std::ptrdiff_t(end));}
    };
    while(at<raw.size()) {
        size_t run=1;
        while(at+run<raw.size()&&raw[at+run]==raw[at])++run;
        if(run>=kMinRun) {
            flush(at);out.push_back(1);detail::put_varint(out,run);out.push_back(raw[at]);
            at+=run;literal=at;
        } else at+=run;
    }
    flush(raw.size());
    return out;
}
inline std::vector<uint8_t> decompress_checkpoint(const std::vector<uint8_t>& packed,size_t offset=0) {
    if(offset>packed.size()||packed.size()-offset<12||std::memcmp(packed.data()+offset,"GDZ1",4))
        throw std::runtime_error("checkpoint stream is not compressed state");
    uint64_t size=0;
    for(unsigned i=0;i<8;++i)size|=uint64_t(packed[offset+4+i])<<(8*i);
    if(!size||size>StateArchive::limit)throw std::runtime_error("invalid checkpoint size");
    std::vector<uint8_t> raw;raw.reserve(size_t(size));
    size_t at=offset+12;
    while(at<packed.size()) {
        const uint8_t tag=packed[at++];uint64_t length=0;
        if(tag>1||!detail::get_varint(packed,at,length)||!length||length>size-raw.size())
            throw std::runtime_error("corrupt checkpoint stream");
        if(tag==0) {
            if(length>packed.size()-at)throw std::runtime_error("corrupt checkpoint stream");
            raw.insert(raw.end(),packed.begin()+std::ptrdiff_t(at),packed.begin()+std::ptrdiff_t(at+length));at+=size_t(length);
        } else {
            if(at>=packed.size())throw std::runtime_error("corrupt checkpoint stream");
            raw.insert(raw.end(),size_t(length),packed[at++]);
        }
    }
    if(raw.size()!=size)throw std::runtime_error("truncated checkpoint stream");
    return raw;
}
// Reliable checkpoint chunks. EOS delivers them in order; LAN reliable datagrams can
// arrive out of order, so chunks past the contiguous prefix wait (bounded by the
// declared size) until the gap fills. No allocation until an authenticated Begin is
// accepted by the service. Repeated chunks are harmless; mismatched overlaps fail closed.
class CheckpointReceiver {
    uint64_t expected_=0,hash_=0;
    std::vector<uint8_t> bytes_;
    std::map<uint64_t,std::vector<uint8_t>> pending_;
    uint64_t pending_bytes_=0;
    bool merge(uint64_t offset,const std::vector<uint8_t>& payload) {
        const uint64_t end=offset+payload.size();
        if(offset<bytes_.size()) {
            const uint64_t overlap=std::min<uint64_t>(end,bytes_.size())-offset;
            if(!std::equal(payload.begin(),payload.begin()+std::ptrdiff_t(overlap),bytes_.begin()+std::ptrdiff_t(offset)))return false;
            bytes_.insert(bytes_.end(),payload.begin()+std::ptrdiff_t(overlap),payload.end());
        } else bytes_.insert(bytes_.end(),payload.begin(),payload.end());
        return true;
    }
public:
    void begin(uint64_t size,uint64_t hash) {
        if(!size||size>StateArchive::limit)throw std::runtime_error("invalid checkpoint size");
        expected_=size;hash_=hash;bytes_.clear();bytes_.reserve(size);pending_.clear();pending_bytes_=0;verdict_=0;
    }
    bool append(const SyncPacket& p) {
        if(p.total!=expected_||p.hash!=hash_||p.offset>expected_||p.payload.size()>expected_-p.offset)return false;
        if(p.payload.empty())return true;
        if(p.offset>bytes_.size()) {
            const auto existing=pending_.find(p.offset);
            if(existing!=pending_.end())return existing->second==p.payload;
            if(pending_bytes_+p.payload.size()>expected_)return false;
            // A sender uses ~1100-byte chunks: far more waiting chunks than that means 1-byte
            // chunks at scattered offsets, which would cost ~100x the declared size in map nodes.
            if(pending_.size()>=expected_/512+16)return false;
            pending_.emplace(p.offset,p.payload);pending_bytes_+=p.payload.size();
            return true;
        }
        if(!merge(p.offset,p.payload))return false;
        while(!pending_.empty()&&pending_.begin()->first<=bytes_.size()) {
            auto node=pending_.extract(pending_.begin());
            pending_bytes_-=node.mapped().size();
            if(!merge(node.key(),node.mapped()))return false;
        }
        return true;
    }
    // The hash of a full state is taken once (it is megabytes, and this is asked on every game-thread pass).
    bool complete()const {
        if(!expected_||bytes_.size()!=expected_)return false;
        if(!verdict_)verdict_=checkpoint_hash(bytes_)==hash_?1:2;
        return verdict_==1;
    }
    bool corrupt()const{return expected_&&bytes_.size()==expected_&&!complete();}
    size_t size()const{return bytes_.size();}
    const std::vector<uint8_t>& bytes()const{return bytes_;}
    void clear(){bytes_.clear();pending_.clear();pending_bytes_=0;expected_=hash_=0;verdict_=0;}
private:
    mutable int verdict_=0; // 0 not hashed yet, 1 matches, 2 damaged
};
}
