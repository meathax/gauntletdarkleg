#ifndef GDL_IMPORT_HASHES_H
#define GDL_IMPORT_HASHES_H
// Streaming SHA-1, SHA-256 and CRC-32 for the first-run import (runtime/import/game_data.cpp).
#include <cstddef>
#include <cstdint>
#include <string>
namespace gdl::import {
class Sha1 {
public:
    Sha1();
    void update(const void *data,size_t size);
    std::string hex(); // finishes; call once
    // True when update() uses the CPU's SHA instructions (x86-64 SHA-NI); same digest either way.
    static bool hardware();
private:
    void blocks(const uint8_t *p,size_t count);
    uint32_t h_[5];uint8_t buffer_[64];size_t used_=0;uint64_t bytes_=0;
};
class Sha256 {
public:
    Sha256();
    void update(const void *data,size_t size);
    std::string hex();
private:
    void block(const uint8_t *p);
    uint32_t h_[8];uint8_t buffer_[64];size_t used_=0;uint64_t bytes_=0;
};
uint32_t crc32(const void *data,size_t size,uint32_t crc=0);
}
#endif
