#pragma once
#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <deque>
#include <stdexcept>
#include <type_traits>
#include <unordered_map>
#include <vector>

namespace gdl {
class StateArchive;
template<class T,class=void> struct HasCheckpointState:std::false_type {};
template<class T> struct HasCheckpointState<T,std::void_t<decltype(std::declval<T&>().state(std::declval<StateArchive&>()))>>:std::true_type {};
// A value copied as raw bytes must have no padding: padding bytes hold whatever the stack or heap held, so two PCs
// (or a save and its reload) would write different checkpoints for one machine. Structs holding floats cannot be
// checked by the trait; a type that is verified padding-free some other way specializes CheckpointRawBytes.
template<class T> struct CheckpointRawBytes:std::bool_constant<std::has_unique_object_representations_v<T>||
                                                                std::is_arithmetic_v<T>||std::is_enum_v<T>> {};
template<class T,std::size_t N> struct CheckpointRawBytes<T[N]>:CheckpointRawBytes<T> {};
// Same-build little-endian state format. Only explicit device-owned fields enter
// this archive; callbacks, pointers, files, workers and host handles never do.
class StateArchive {
    std::vector<uint8_t>* output_=nullptr;
    const std::vector<uint8_t>* input_=nullptr;
    size_t offset_=0;
public:
    static constexpr size_t limit=64u*1024u*1024u;
    explicit StateArchive(std::vector<uint8_t>& output):output_(&output) {output.clear();}
    explicit StateArchive(const std::vector<uint8_t>& input):input_(&input) {
        if(input.size()>limit)throw std::runtime_error("checkpoint exceeds limit");
    }
    bool reading()const{return !output_;}
    void finish()const {if(reading()&&offset_!=input_->size())throw std::runtime_error("checkpoint trailing bytes");}
    void bytes(void* value,size_t size) {
        if(size>limit-offset_)throw std::runtime_error("checkpoint size exceeds limit");
        if(reading()) {
            if(size>input_->size()-offset_)throw std::runtime_error("truncated checkpoint");
            if(size)std::memcpy(value,input_->data()+offset_,size);
        } else {
            auto* first=static_cast<uint8_t*>(value);
            if(size)output_->insert(output_->end(),first,first+size);
        }
        offset_+=size;
    }
    template<class T> void value(T& v) {
        if constexpr(std::is_same_v<T,bool>) {
            uint8_t byte=v?1:0;bytes(&byte,1);
            if(byte>1)throw std::runtime_error("invalid checkpoint boolean");
            if(reading())v=byte!=0;
        }
        else if constexpr(HasCheckpointState<T>::value)v.state(*this);
        else {
            static_assert(std::is_trivially_copyable_v<T> && !std::is_pointer_v<T>);
            static_assert(CheckpointRawBytes<T>::value,"checkpoint value has padding bytes: serialize its fields or name the padding");
            bytes(&v,sizeof(v));
        }
    }
    template<class T,size_t N> void value(std::array<T,N>& v){for(auto& x:v)value(x);}
    template<class T,class A> void value(std::vector<T,A>& v) {
        uint64_t size=v.size();value(size);
        if(size>limit/std::max<size_t>(1,sizeof(T)))throw std::runtime_error("checkpoint array exceeds limit");
        if(reading())v.resize(size);
        if constexpr(std::is_integral_v<T>)bytes(v.data(),v.size()*sizeof(T));
        else for(auto& x:v)value(x);
    }
    template<class T> void value(std::deque<T>& v) {
        uint64_t size=v.size();value(size);
        if(size>65536)throw std::runtime_error("checkpoint queue exceeds limit");
        if(reading())v.resize(size);
        for(auto& x:v)value(x);
    }
    template<class K,class V> void value(std::unordered_map<K,V>& v) {
        uint64_t size=v.size();value(size);
        if(size>65536)throw std::runtime_error("checkpoint map exceeds limit");
        if(reading()) {
            v.clear();
            for(uint64_t i=0;i<size;++i){K key{};V item{};value(key);value(item);if(!v.emplace(key,std::move(item)).second)throw std::runtime_error("duplicate checkpoint key");}
        } else {
            std::vector<K> keys;for(const auto& pair:v)keys.push_back(pair.first);
            std::sort(keys.begin(),keys.end());for(auto key:keys){value(key);value(v.at(key));}
        }
    }
    template<class... T> void operator()(T&... values){(value(values),...);}
};
template<class Bytes> uint64_t checkpoint_hash(const Bytes& bytes) {
    uint64_t hash=14695981039346656037ull;
    for(auto byte:bytes){hash^=byte;hash*=1099511628211ull;}
    return hash;
}
}
