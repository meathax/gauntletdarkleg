#pragma once
// Measurement only (GDL_PRESENT_PIXELS, runtime/gpu/presenter.cpp): strip rows of a presented back buffer
// compared with the strip of the frame before. Kept in a header so tests/strip_compare_tests.cpp checks it
// against the original compare-all + copy-all formulation.
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <vector>
namespace gdl::gpu {
// Pixels (4-byte groups) of one row where channel byte 0, 1 or 2 differs by more than 6 levels.
inline uint32_t strip_row_differing(const uint8_t* a,const uint8_t* b,size_t bytes) {
    uint32_t differing=0;
    for(size_t x=0;x<bytes;x+=4) {
        const int d0=std::abs(int(a[x])-int(b[x])),d1=std::abs(int(a[x+1])-int(b[x+1])),d2=std::abs(int(a[x+2])-int(b[x+2]));
        differing+=(d0>6)|(d1>6)|(d2>6);
    }
    return differing;
}
// rows rows of bytes bytes at src (row_pitch apart) against prev (rows*bytes, packed). Returns the
// differing-pixel count, or -1 when prev had another size (first strip / size change: nothing compared).
// On return prev holds the rows of src. An equal row is already in prev, so only differing rows are
// copied: the result and prev are the same as comparing every row and then copying all of them.
inline int64_t strip_compare_update(const uint8_t* src,size_t row_pitch,unsigned rows,size_t bytes,std::vector<uint8_t>& prev) {
    if(prev.size()!=bytes*rows) {
        prev.resize(bytes*rows);
        for(unsigned r=0;r<rows;++r)std::memcpy(prev.data()+size_t(r)*bytes,src+size_t(r)*row_pitch,bytes);
        return -1;
    }
    uint32_t differing=0;
    for(unsigned r=0;r<rows;++r) {
        const uint8_t* a=src+size_t(r)*row_pitch;
        uint8_t* b=prev.data()+size_t(r)*bytes;
        if(!std::memcmp(a,b,bytes))continue;
        differing+=strip_row_differing(a,b,bytes);
        std::memcpy(b,a,bytes);
    }
    return differing;
}
}
