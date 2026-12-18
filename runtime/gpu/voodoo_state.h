// SPDX-License-Identifier: BSD-3-Clause
// Voodoo2 register/texture/setup state tracker for the GPU renderer.
// Register and setup semantics follow MAME 0.289 voodoo.cpp / voodoo_2.cpp /
// voodoo_render.cpp (copyright Aaron Giles, BSD-3-Clause). No pixels are
// produced here: draws are handed to a Backend with raw register values.
#pragma once
#include <array>
#include <cstdint>
#include <map>
#include <type_traits>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

namespace gdl::glide { class Decoder; struct Packet; }
namespace gdl::gpu {

// One triangle as the GPU receives it: vertex positions plus the Voodoo's own
// fixed-point plane equations. The pixel shader evaluates
//   start + (y - ref_y) * d/dy + (x - ref_x) * d/dx
// in double precision at each pixel, which is exactly what the hardware
// iterators (and the reference rasteriser) compute. GPU attribute
// interpolation is deliberately not used: measured on an RTX 4090 it is too
// coarse for S/W, T/W and 1/W on large triangles (texel-level errors).
struct TriPlanes {
    int32_t ref_x=0,ref_y=0;        // integer pixel of vertex A (ax>>4, ay>>4)
    int32_t c[5][3]={};             // r,g,b,a (12.12) and z (20.12): start, d/dx, d/dy
    int32_t lodbase[2]={0,0};       // per-TMU LOD base, 24.8 log2
    int32_t w[7][3][2]={};          // wb,s0,t0,w0,s1,t1,w1 (32.32): start, d/dx, d/dy as {low, high}
};
static_assert(sizeof(TriPlanes)==61*4);
struct TriangleSetup {
    float x[3]={0,0,0},y[3]={0,0,0};    // framebuffer pixels (1x), before any y flip
    TriPlanes planes;
};

struct TextureInfo {
    uint64_t hash=0;        // content hash; 0 = no texture
    uint32_t wmask=0,hmask=0;
    uint32_t first_lod=0,last_lod=0; // levels that hold decoded texels
};
// Decoded RGBA8 (byte order R,G,B,A) for mip levels 0..8; a level outside
// first_lod..last_lod is filled with zero.
struct DecodedTexture {
    uint32_t width=0,height=0; // level 0
    uint32_t first_lod=0,last_lod=8; // only these levels hold texels and need storage
    std::array<std::vector<uint32_t>,9> level;
};

// Everything that is constant for one draw. Raw register values throughout.
struct DrawState {
    uint32_t fbzcp=0,fogmode=0,alphamode=0,fbzmode=0;
    uint32_t texmode[2]={0,0},tlod[2]={0,0},tdetail[2]={0,0};
    uint32_t color0=0,color1=0,fogcolor=0,zacolor=0;
    uint32_t chromakey=0,chromarange=0,stipple=0;
    uint32_t tex_present=0;         // bit0 TMU0, bit1 TMU1 take part in the texel pipeline
    uint32_t tmu_config_texel=0;    // bit0: TMU0 returns the configuration word instead of a texel
    uint32_t clip_left=0,clip_right=0,clip_top=0,clip_bottom=0;
    uint32_t yorigin=0;
    uint32_t target=0;              // colour buffer index 0..2
    uint64_t fog_epoch=0;           // changes when the fog table changes
    TextureInfo tex[2];
};

struct LfbPixel {
    uint32_t x=0,y=0;       // y is the framebuffer row (y origin already applied for raw writes)
    uint32_t rgba=0;        // A<<24|R<<16|G<<8|B
    uint16_t depth=0;
    bool has_rgb=false,has_alpha=false,has_depth=false;
};

class Backend {
public:
    virtual ~Backend()=default;
    virtual void define_texture(uint64_t hash,DecodedTexture&& texture)=0;
    virtual bool has_texture(uint64_t hash)=0;
    // Changes whenever the backend forgot textures it had (eviction): a hash validated before may be gone.
    virtual uint64_t texture_epoch() const {return 0;}
    virtual void set_fog_table(const std::array<uint8_t,64>& blend,const std::array<uint8_t,64>& delta)=0;
    virtual void triangle(const DrawState& state,const TriangleSetup& triangle)=0;
    // Rows/columns are framebuffer coordinates (y origin already applied).
    virtual void fastfill(const DrawState& state,uint32_t left,uint32_t right,uint32_t top,uint32_t bottom)=0;
    // Raw (non-pipelined) LFB pixels to colour buffer `target`.
    virtual void lfb_raw(uint32_t target,uint32_t fbzmode,const LfbPixel* pixels,size_t count)=0;
    // Pipelined LFB pixels: state as for a triangle; pixel y is before the fbzMode y flip.
    virtual void lfb_pipeline(const DrawState& state,uint32_t lfbmode,const LfbPixel* pixels,size_t count)=0;
};

// An ordered counter map (same iteration order and content as std::map<K,uint64_t>) with a small
// direct-mapped cache of recently used nodes: the per-draw / per-register statistics hit the same
// handful of keys over and over, and a tree walk per counter per triangle is needless overhead.
// std::map nodes never move, so a cached counter address stays valid for the map's lifetime.
template<class K> class CountMap {
public:
    using map_type=std::map<K,uint64_t>;
    CountMap()=default;
    CountMap(const CountMap& other):map_(other.map_){}
    CountMap& operator=(const CountMap& other){if(this!=&other){map_=other.map_;clear_cache();}return *this;}
    uint64_t& operator[](const K& key) {
        Entry& e=cache_[slot(key)];
        if(e.value&&e.key==key)return *e.value;
        uint64_t& v=map_[key];
        e.key=key;e.value=&v;
        return v;
    }
    auto begin() const {return map_.begin();}
    auto end() const {return map_.end();}
    const map_type& map() const {return map_;}
private:
    static constexpr unsigned cache_size=16;
    struct Entry {K key{};uint64_t* value=nullptr;};
    static unsigned slot(const K& key) {
        uint64_t h;
        if constexpr(std::is_integral_v<K>)h=uint64_t(key);else h=key.hash();
        return unsigned((h*0x9E3779B97F4A7C15ull)>>60)&(cache_size-1);
    }
    void clear_cache(){for(auto& e:cache_)e=Entry{};}
    map_type map_;
    Entry cache_[cache_size];
};

struct Census {
    struct Combo {
        uint32_t fbzmode,fbzcp,alphamode,fogmode,texmode0,texmode1,tlod0,tlod1,tex_present;
        auto operator<=>(const Combo&) const=default;
        uint64_t hash() const {
            uint64_t h=fbzmode;
            for(uint32_t v:{fbzcp,alphamode,fogmode,texmode0,texmode1,tlod0,tlod1,tex_present})h=(h^v)*0x100000001b3ull+(h>>29);
            return h;
        }
    };
    CountMap<Combo> combos;
    CountMap<uint32_t> fbzmode,fbzcp,alphamode,fogmode,setup_mode,stipple,chromakey,chromarange,alpha_ref;
    CountMap<uint32_t> texmode[2],tlod[2],tdetail[2],tex_format[2],tex_size[2];
    CountMap<uint64_t> clip;                        // left<<48|right<<32|top<<16|bottom, by triangle
    CountMap<uint32_t> fastfill_fbzmode,lfb_mode,lfb_fbzmode,swap_command;
    // Writes per register handler (index = handler id); only non-zero entries are reported.
    uint64_t register_handler[40]={};
    CountMap<uint32_t> zacolor,fogcolor_count,trex_init1[2];
    CountMap<uint64_t> layouts;                     // yorigin<<32|rowpixels
    uint64_t triangles=0,culled=0,setup_triangles=0,register_triangles=0,null_target=0;
    uint64_t degenerate=0,fastfills=0,lfb_words=0,lfb_pixels_raw=0,lfb_pixels_pipeline=0,lfb_reads=0;
    uint64_t texture_words[2]={0,0},texture_words_ignored=0,fbraw_words=0,swaps=0,frames=0,resets=0;
    uint64_t texture_lookups=0,texture_hashes=0,distinct_textures=0,palette_writes=0,ncc_writes=0,fog_writes=0;
    uint64_t tex_used_by_color_path=0,tex_unused_by_color_path=0;
    uint64_t depth_bias_draws=0,subpixel_adjust_draws=0,stale_iterator_draws=0;
    std::string json() const;
};

class VoodooState {
public:
    explicit VoodooState(Backend* backend);
    ~VoodooState();
    void set_backend(Backend* backend);
    Backend* backend() const {return backend_;}
    void reset();
    void restore_checkpoint(const uint32_t* words,size_t count);
    void set_init_enable(uint32_t value){init_enable_=value;}
    // Arguments exactly as recorded: chipmask already ANDed with the chips the register allows.
    void write_register(uint32_t chipmask,uint32_t index,uint32_t value);
    void vertex_packet(const uint32_t* words,size_t count);
    void write_texture(uint32_t byte_offset,uint32_t value);
    void write_lfb(uint32_t byte_offset,uint32_t value,uint32_t mask);
    void swap(uint32_t command);
    void set_layout(const uint32_t* words,size_t count);
    void flush_lfb();
    uint32_t front_buffer() const {return front_;}
    uint32_t back_buffer() const {return back_;}
    uint32_t yorigin() const {return yorigin_;}
    uint32_t rowpixels() const {return rowpixels_;}
    uint32_t fbi(unsigned index) const {return fbi_[index&255];}
    Census census;
private:
    struct Tmu {
        std::array<uint32_t,256> r{};
        int64_t starts=0,startt=0,startw=0,dsdx=0,dtdx=0,dwdx=0,dsdy=0,dtdy=0,dwdy=0;
        std::vector<uint8_t> ram;
        std::array<uint32_t,256> palette[2]{};  // [0] RGB, [1] ARGB6666
        std::array<uint32_t,256> ncc[2]{};
        bool ncc_dirty[2]={true,true};
        uint64_t ram_epoch=1,palette_epoch=1;
        std::vector<uint64_t> page_epoch;       // 4 KiB pages
        // texture parameters (rasterizer_texture::recompute)
        bool params_dirty=true;
        uint32_t wmask=0xff,hmask=0xff,lodmask=0x1ff,lodoffset[9]={};
        struct Cached {
            uint64_t ram_epoch=0,palette_epoch=0;
            TextureInfo info;
        };
        std::unordered_map<uint64_t,Cached> cache;  // keyed by register state
    };
    struct SetupVertex { float x=0,y=0,z=0,wb=0,r=0,g=0,b=0,a=0,s0=0,t0=0,w0=0,s1=0,t1=0,w1=0; };
    void passive(uint32_t chipmask,uint32_t index,uint32_t value);
    void triangle();
    void setup_and_draw_triangle();
    void begin_triangle();
    void draw_triangle();
    SetupVertex register_vertex() const;
    void fastfill();
    void recompute_texture(Tmu& tmu);
    TextureInfo prepare_texture(unsigned index);
    void ncc_write(Tmu& tmu,uint32_t index,uint32_t value);
    bool fill_draw_state(DrawState& state);
    void flush_checkpoint_fb();
    uint32_t expand_lfb(uint32_t lfbmode,uint32_t data,uint32_t color[2],uint16_t depth[2]) const;

    Backend* backend_;
    std::vector<uint8_t> checkpoint_fb_;
    std::array<uint32_t,3> checkpoint_offsets_{{0xffffffffu,0xffffffffu,0xffffffffu}};
    uint32_t checkpoint_aux_=0;
    std::unique_ptr<glide::Decoder> decoder_;
    std::unique_ptr<glide::Packet> packet_;
    std::array<uint32_t,256> fbi_{};
    int64_t fbi_startw_=0,fbi_dwdx_=0,fbi_dwdy_=0;
    Tmu tmu_[2];
    std::array<uint8_t,64> fogblend_{},fogdelta_{};
    uint64_t fog_epoch_=1;
    bool fog_sent_=false;
    SetupVertex svert_[3];
    uint32_t sverts_=0;
    uint32_t init_enable_=0;
    uint32_t front_=0,back_=1,buffers_=2,yorigin_=0,rowpixels_=0,lfb_stride_=10;
    std::vector<LfbPixel> lfb_raw_;
    uint32_t lfb_raw_target_=0,lfb_raw_fbzmode_=0;
    std::vector<LfbPixel> lfb_pipe_;
    DrawState lfb_pipe_state_;
    uint32_t lfb_pipe_mode_=0;
    std::unordered_map<uint64_t,bool> seen_textures_;
    uint64_t backend_texture_epoch_=0;   // Backend::texture_epoch() the Tmu caches were validated against
};
}
