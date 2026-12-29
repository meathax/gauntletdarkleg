// SPDX-License-Identifier: BSD-3-Clause
// Device-boundary adapter. Pixel math, texture lookup, polygon edge rules and
// selected device register methods are the pinned MAME implementation.
#include "voodoo_raster.h"
#include "hud_overlay_hook.h"
#include "voodoo_setup_math.h"
#include "voodoo.h"
#include "endianness.h"
#include "voodoo_tables.h"
#include "voodoo_tables.inc"
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <mutex>
#include <string_view>
#include <sstream>
#include <iomanip>
#include <functional>
#include <algorithm>

// Raw checkpoint bytes (state_archive.h): 32-bit float/word unions and all-float vertices have no padding.
template<> struct gdl::CheckpointRawBytes<voodoo::voodoo_regs::register_data>:std::true_type {};   // union {u32; float;} (private)
template<> struct gdl::CheckpointRawBytes<voodoo::setup_vertex>:std::bool_constant<sizeof(voodoo::setup_vertex)==14*sizeof(float)> {};
// Save fields from the pinned MAME device implementation; host renderer state
// and cached pointers are rebuilt locally after restore.
namespace voodoo {
void voodoo_regs::register_save(save_proxy& save) {
    save.archive(m_regs,m_starts,m_startt,m_startw,m_dsdx,m_dtdx,m_dwdx,m_dsdy,m_dtdy,m_dwdy);
}
void tmu_state::register_save(save_proxy& save) {m_reg.register_save(save);save.archive(m_palette);}
}
namespace gdl::graphics {
using namespace ::voodoo;
namespace {
constexpr bool DEBUG_STATS=false, LOG_REGISTERS=false, LOG_LFB=false, LOG_TEXTURE_RAM=false;
constexpr int PROFILER_USER2=0;
struct Profile { void stop(){} };
struct Profiler { Profile start(int){return {};} } g_profiler;
constexpr size_t fb_bytes=2*1024*1024, tmu_bytes=4*1024*1024;
#include "voodoo_readers.h"
[[noreturn]] void unsupported(const std::string& reason){throw std::runtime_error("Voodoo raster service: "+reason);}

struct CoverageClip {
    bool enabled=false,y_origin=false;
    s32 yorigin=0,left=0,right=0,top=0,bottom=0;
};
// Reuse the pinned edge interpolation and pixel-center rounding verbatim. This
// proof has private transient pools, no GPU registers or framebuffer pointers,
// and can never dispatch host workers. It is used only after a gradient fails
// the range guard; ordinary draws pay no extra raster traversal.
class SetupCoverageProbe : public poly_manager<float,CoverageClip,0,POLY_FLAG_NO_WORK_QUEUE|POLY_FLAG_NO_CLIPPING> {
    using Base=poly_manager<float,CoverageClip,0,POLY_FLAG_NO_WORK_QUEUE|POLY_FLAG_NO_CLIPPING>;
    bool visible_=false;
    void span(s32 y,const extent_t& extent,const CoverageClip& clip,int) {
        s32 start=extent.startx,stop=extent.stopx;
        if(clip.enabled) {
            const s32 scry=clip.y_origin?clip.yorigin-y:y;
            if(scry<clip.top||scry>=clip.bottom)return;
            // Same geometric clipping as voodoo_renderer::rasterizer, before
            // any attribute interpolation, depth, alpha or texture operation.
            start=std::max(start,clip.left);stop=std::min(stop,clip.right);
        }
        if(start<stop)visible_=true;
    }
public:
    explicit SetupCoverageProbe(running_machine& services):Base(services){}
    bool empty(const setup_vertex* input,const voodoo_regs& regs,s32 yorigin) {
        const auto mode=regs.fbz_mode();
        object_data().next()={bool(mode.enable_clipping()),bool(mode.y_origin()),yorigin,
            s32(regs.clip_left()),s32(regs.clip_right()),s32(regs.clip_top()),s32(regs.clip_bottom())};
        vertex_t vertex[3];
        // check_setup has already proved the source coordinates finite and in
        // signed12.4 range. Match setup_and_draw_triangle and triangle exactly.
        for(unsigned i=0;i<3;++i) {
            vertex[i].x=float(s16(input[i].x*16.0f))*(1.0f/16.0f);
            vertex[i].y=float(s16(input[i].y*16.0f))*(1.0f/16.0f);
        }
        render_triangle<0>(rectangle(0,0,0,0),render_delegate(&SetupCoverageProbe::span,this),vertex[0],vertex[1],vertex[2]);
        wait("setup coverage proof");
        return !visible_;
    }
};
}

// voodoo_renderer with an optional "geometry only" mode for the GPU renderer.
// The generated device methods call m_renderer->enqueue_triangle; this
// overload keeps the pinned scan conversion (and so its pixel count, which
// is the operation cost) and replaces the per-scanline pixel work by nothing.
// The clip rectangle is voodoo_render.cpp's global_cliprect.
class RasterRenderer : public voodoo_renderer {
public:
    using voodoo_renderer::voodoo_renderer;
    // poly_manager::wait() resets its arrays whenever work is queued; poly_array::repopulate() then copies the
    // last palette of every tracking index to the front of the array in ascending index order, and a copy can
    // land on a later index's own last item that has not been copied yet, so that index (e.g. TMU1's NCC table,
    // palette 6) silently holds another table (TMU0's, palette 2), and the same happens to TMU1's texture; a texture
    // also keeps a pointer into the palette array that a reset moves. MAME 0.289 has this fault; real hardware does
    // not. The TMUs therefore rebuild their texture and table from the registers after every reset (on by default since
    // 2026-12-12: heroes drawn with other textures, e.g. a cloud-textured Dwarf axe, in the software renderer that
    // the Linux version uses). GDL_VOODOO_TABLE_FIX=0 restores MAME's behaviour (diagnostic only).
    bool work_pending=false;
    std::function<void()> after_reset;
    void wait(char const* reason="unspecified") {
        const bool had=work_pending;
        voodoo_renderer::wait(reason);
        if(had){
            work_pending=false;
            queued_outfits.clear();
            if(after_reset)after_reset();
        }
    }
    u32 enqueue_fastfill(poly_data& poly) {work_pending=true;return voodoo_renderer::enqueue_fastfill(poly);}
    VoodooRaster::PixelMode mode=VoodooRaster::PixelMode::full;
    voodoo_regs* tmu_regs[2]={nullptr,nullptr};
    const u8* tmu_begin[2]={};
    uint32_t tmu_tex_gen[2]={1,1};
    std::vector<std::shared_ptr<const outfits::Image>> queued_outfits;
    const outfits::Image* outfit(unsigned unit,rasterizer_texture* texture) {
        if(!texture)return nullptr;
        auto& regs=*tmu_regs[unit];
        const u32 mode=regs.read(voodoo_regs::reg_textureMode),tlod=regs.read(voodoo_regs::reg_tLOD);
        const u32 lod=(tlod&63)>>2;
        if(lod>8 || (tlod&((1u<<19)|(1u<<24))))return nullptr; // split and multi-base textures
        const auto* raw=texture->write_ptr(lod,0,0,1);
        const auto* end=tmu_begin[unit]+tmu_bytes;
        if(raw<tmu_begin[unit]||raw>=end)return nullptr;
        const auto* ncc=regs.subset(voodoo_regs::reg_nccTable+(BIT(mode,5)?12u:0u));
        auto image=outfits::lookup(unit,regs.read(voodoo_regs::reg_texBaseAddr),mode,tlod,tmu_tex_gen[unit],raw,end-raw,ncc);
        if(!image)return nullptr;
        // Polygon storage is a raw pool. Keep ownership here until wait() drains the workers.
        if(queued_outfits.empty()||queued_outfits.back()!=image)queued_outfits.push_back(std::move(image));
        return queued_outfits.back().get();
    }
    u64 tests_only_textured=0,tests_only_untextured=0,setup_out_of_range=0,setup_saturated=0,unclipped_clipped=0;
    bool force_pixels=false;    // register-path triangles and fast fills
    // No pixel work is queued for count-only triangles. The upstream
    // polygon pool resets only when there are queued scanlines, so using it
    // here would retain a polygon per triangle and walk ever longer chains.
    // Keep the same raster state computation, but reuse one synchronous slot.
    poly_data count_poly{};
    // False exactly when alloc_poly hands out count_poly: the triangle's pixels are only counted (span_pixels), so its
    // texture pointers are never read (prepare_voodoo_sources.py skips the TMU preparation in triangle()).
    bool texels_needed() const {return mode!=VoodooRaster::PixelMode::none||force_pixels;}
    poly_data& alloc_poly() {
        if(texels_needed())return voodoo_renderer::alloc_poly();
        count_poly.raster.compute(*fbi_regs,tmu_regs[0],tmu_regs[1]);
        return count_poly;
    }
    bool suppress_colour=false; // set around HD HUD overlay packets (set_colour_suppressed)
    u64 skipped=0;
    voodoo_regs* fbi_regs=nullptr;
    // GDL_VOODOO_COUNT_CHECK: compare span_pixels with the rasteriser for every triangle drawn in software.
    const bool count_check=std::getenv("GDL_VOODOO_COUNT_CHECK")!=nullptr;
    u64 count_checked=0;
    ~RasterRenderer() {
        // Silent by default: the fixture replayer treats any stderr output as a failure.
        if(setup_out_of_range&&(std::getenv("GDL_VOODOO_SETUP_LOG")||std::getenv("GDL_VOODOO_READ_STATS")))std::fprintf(stderr,"VOODOO setup: %llu triangles had a start or gradient outside its integer register; converted as the reference does and drawn\n",(unsigned long long)setup_out_of_range);
        if((setup_saturated||unclipped_clipped)&&(std::getenv("GDL_VOODOO_SETUP_LOG")||std::getenv("GDL_VOODOO_READ_STATS")))std::fprintf(stderr,"VOODOO setup: %llu triangles had a vertex coordinate outside signed 12.4 (saturated), %llu unclipped triangles left the framebuffer (clipped to it)\n",(unsigned long long)setup_saturated,(unsigned long long)unclipped_clipped);
        if(tests_only_textured||tests_only_untextured)std::fprintf(stderr,"VOODOO tests-only pass: %llu triangles with texturing, %llu depth-only\n",
            (unsigned long long)tests_only_textured,(unsigned long long)tests_only_untextured);
        if(count_check)std::fprintf(stderr,"VOODOO span-count check: %llu triangles compared with the rasteriser, 0 mismatches\n",(unsigned long long)count_checked);
    }

    // poly_manager::round_coordinate, verbatim.
    static s32 round_coordinate(float value) {
        if(value>=float(std::numeric_limits<s32>::max()))return std::numeric_limits<s32>::max();
        const float ipart=std::floor(value);
        if(ipart<float(std::numeric_limits<s32>::min()))return std::numeric_limits<s32>::min();
        const float fpart=value-ipart;
        return s32(ipart)+((fpart>0.5f)?1:0);
    }
    // The number poly_manager::render_triangle returns for these vertices with
    // POLY_FLAG_NO_CLIPPING: the sum over scanlines of the span width. This is
    // the same edge walk in the same single-precision operations (this file is
    // built with the rasteriser's floating-point flags and runs in the same
    // device floating-point environment), without primitives, work units,
    // extents, callbacks or worker threads. It is what the reference charges as
    // operation time and what fbiPixelsIn counts.
    static u32 span_pixels(vertex_t const* vert) {
        vertex_t const* v1=&vert[0];
        vertex_t const* v2=&vert[1];
        vertex_t const* v3=&vert[2];
        if(v2->y<v1->y)std::swap(v1,v2);
        if(v3->y<v2->y) {
            std::swap(v2,v3);
            if(v2->y<v1->y)std::swap(v1,v2);
        }
        const s32 v1y=round_coordinate(v1->y),v3y=round_coordinate(v3->y);
        const float dxdy_v1v2=(v2->y==v1->y)?0.0f:(v2->x-v1->x)/(v2->y-v1->y);
        const float dxdy_v1v3=(v3->y==v1->y)?0.0f:(v3->x-v1->x)/(v3->y-v1->y);
        const float dxdy_v2v3=(v3->y==v2->y)?0.0f:(v3->x-v2->x)/(v3->y-v2->y);
        s32 pixels=0;
        for(s32 scan=v1y;scan<v3y;++scan) {
            const float fully=float(scan)+0.5f;
            const float startx=v1->x+(fully-v1->y)*dxdy_v1v3;
            float stopx;
            if(fully<v2->y)stopx=v1->x+(fully-v1->y)*dxdy_v1v2;
            else stopx=v2->x+(fully-v2->y)*dxdy_v2v3;
            s32 istartx=round_coordinate(startx),istopx=round_coordinate(stopx);
            if(istartx>istopx)std::swap(istartx,istopx);
            if(istartx>=istopx)istartx=istopx=0;
            pixels=s32(u32(pixels)+u32(istopx-istartx));
        }
        return u32(pixels);
    }
    u32 enqueue_triangle(poly_data& poly,vertex_t const* vert) {
        // work_pending means "poly_manager::wait() may reset its arrays" (then the TMUs rebuild their texture and
        // NCC/palette tables). Only a real enqueue can queue work units; the count-only path below never does, and a
        // wait without units returns before the reset. Setting it there made every wait (several per frame with the
        // GPU renderer, whose triangles are all count-only) rebuild both TMUs' tables: compute_ncc and texture
        // recompute were ~3% of the simulation thread (2026-12-17 profile).
        if((mode==VoodooRaster::PixelMode::full&&!suppress_colour)||force_pixels) {
            if(outfits::lookup && !fbi_regs->fbz_mode().enable_chromakey()){
                poly.outfit[0]=outfit(0,poly.tex0);
                poly.outfit[1]=outfit(1,poly.tex1);
            }
            work_pending=true;
            const u32 pixels=voodoo_renderer::enqueue_triangle(poly,vert);
            if(count_check) {
                const u32 walked=span_pixels(vert);
                if(walked!=pixels) {
                    std::ostringstream text;
                    text<<std::setprecision(9)<<"span_pixels "<<walked<<" != rasteriser "<<pixels<<" for ("<<vert[0].x<<','<<vert[0].y<<") ("
                        <<vert[1].x<<','<<vert[1].y<<") ("<<vert[2].x<<','<<vert[2].y<<")";
                    unsupported(text.str());
                }
                ++count_checked;
            }
            return pixels;
        }
        ++skipped;
        if(mode==VoodooRaster::PixelMode::tests_only||(suppress_colour&&mode==VoodooRaster::PixelMode::full)){work_pending=true;return enqueue_tests_only(poly,vert);}
        const u32 pixels=span_pixels(vert);
        // fbiPixelsIn counts span pixels before clipping and before every test,
        // i.e. exactly this scan-conversion count; the guest reads it each frame.
        fbi_regs->add(voodoo_regs::reg_fbiPixelsIn,pixels);
        return pixels;
    }
    // ---- tests_only: exact pixel statistics without colour work -------------
    // Alpha values are tracked as "known constant" or unknown (-1).
    static int texel_alpha(u32 texmode) {
        // Formats whose decoded texel alpha is always 0xff (shared_tables/palette setup):
        // RGB332, YIQ, I8, P8 (RGB palette), 7, RGB565. Bilinear filtering keeps 0xff.
        switch(BIT(texmode,8,4)){case 0:case 1:case 3:case 5:case 7:case 10:return 0xff;default:return -1;}
    }
    // (other - local) * factor + add structure shared by combine_texture and combine_color (alpha channel).
    static int combine_alpha(bool zero_other,bool sub_local,u32 mselect,bool reverse,bool add_local,bool invert,
                             int other,int local,int texel,bool color_path) {
        int blend=zero_other?0:other;
        bool blend_known=zero_other||other>=0;
        if(sub_local){if(local<0)blend_known=false;else blend-=local;}
        int factor=0;bool factor_known=true;
        switch(mselect) {
        case 0:factor=0;break;
        case 1:case 3:factor=local;factor_known=local>=0;break;
        case 2:factor=other;factor_known=other>=0;break;
        case 4:if(color_path){factor=texel;factor_known=texel>=0;}else factor_known=false;break;   // texture alpha / detail factor
        case 5:if(color_path)factor=0;else factor_known=false;break;                                  // (reserved) / LOD fraction
        default:factor=0;break;
        }
        int product;
        if(blend_known&&blend==0)product=0;
        else if(blend_known&&factor_known){if(!reverse)factor^=0xff;product=(blend*(factor+1))>>8;}
        else return -1;
        int add=0;
        if(add_local){if(local<0)return -1;add=local;}
        int result=std::clamp(product+add,0,255);
        if(invert)result^=0xff;
        return result;
    }
    // True when the programmed alpha test passes for every pixel whatever the texels and iterators are.
    bool alpha_test_always_passes(const voodoo_regs& regs) const {
        const u32 alphamode=regs.read(voodoo_regs::reg_alphaMode);
        const u32 function=BIT(alphamode,1,3);
        if(function==7)return true;
        if(function==0)return false;
        int texel=0;
        if(!regs.fbi_init3().disable_tmus()) {
            const bool present[2]={tmu_regs[0]->texture_lod().lod_min()<32,tmu_regs[1]->texture_lod().lod_min()<32};
            if(present[1]) {
                const u32 tm=tmu_regs[1]->read(voodoo_regs::reg_textureMode);
                texel=combine_alpha(BIT(tm,21),BIT(tm,22),BIT(tm,23,3),BIT(tm,26),BIT(tm,27,2)!=0,BIT(tm,29),0,texel_alpha(tm),-1,false);
            }
            if(present[0]) {
                if(tmu_regs[0]->trexinit_send_tmu_config())texel=-1;
                else {
                    const u32 tm=tmu_regs[0]->read(voodoo_regs::reg_textureMode);
                    texel=combine_alpha(BIT(tm,21),BIT(tm,22),BIT(tm,23,3),BIT(tm,26),BIT(tm,27,2)!=0,BIT(tm,29),texel,texel_alpha(tm),-1,false);
                }
            }
        }
        const u32 cp=regs.read(voodoo_regs::reg_fbzColorPath);
        int other;
        switch(BIT(cp,2,2)){case 0:other=-1;break;case 1:other=texel;break;case 2:other=int(regs.read(voodoo_regs::reg_color1)>>24);break;default:other=0;break;}
        const int local=BIT(cp,5,2)==1?int(regs.read(voodoo_regs::reg_color0)>>24):-1;
        const int alpha=combine_alpha(BIT(cp,17),BIT(cp,18),BIT(cp,19,3),BIT(cp,22),BIT(cp,23,2)!=0,BIT(cp,25),other,local,texel,true);
        if(alpha<0)return false;
        const int reference=int(alphamode>>24);
        switch(function) {
        case 1:return alpha<reference;
        case 2:return alpha==reference;
        case 3:return alpha<=reference;
        case 4:return alpha>reference;
        case 5:return alpha!=reference;
        default:return alpha>=reference;
        }
    }
    u32 enqueue_tests_only(poly_data& poly,vertex_t const* vert) {
        voodoo_regs regs=*fbi_regs;
        const auto fbzmode=regs.fbz_mode();
        // Alpha planes store alpha in the aux buffer: needs the full pipeline.
        if(fbzmode.enable_alpha_planes())return voodoo_renderer::enqueue_triangle(poly,vert);
        // No colour store, no fog, no blending: none of them feeds a test, the
        // depth value or a statistics counter.
        regs.write(voodoo_regs::reg_fbzMode,fbzmode.raw()&~(1u<<9));
        regs.write(voodoo_regs::reg_fogMode,0);
        u32 alphamode=regs.read(voodoo_regs::reg_alphaMode)&~(1u<<4);
        bool textures=fbzmode.enable_chromakey()||fbzmode.enable_alpha_mask();
        if(BIT(alphamode,0)) {
            if(alpha_test_always_passes(regs))alphamode&=~1u;
            else textures=true;
        }
        regs.write(voodoo_regs::reg_alphaMode,alphamode);
        if(textures)++tests_only_textured;else ++tests_only_untextured;
        poly.raster.compute(regs,textures?tmu_regs[0]:nullptr,textures?tmu_regs[1]:nullptr);
        return voodoo_renderer::enqueue_triangle(poly,vert);
    }

    // GDL_VOODOO_COUNT_SELFTEST=N: N generated triangles (on-grid, off-grid,
    // degenerate, huge, off-screen) through the real scan converter with an
    // empty callback against span_pixels. Throws on the first mismatch.
    void selftest(u64 count) {
        u64 state=0x9e3779b97f4a7c15ull,mismatches=0;
        auto next=[&]{state^=state<<13;state^=state>>7;state^=state<<17;return state;};
        auto coordinate=[&](unsigned kind)->float {
            const s32 r=s32(next()>>33);
            switch(kind) {
            case 0:return float(r%(512*16))*(1.0f/16.0f);                 // on screen, 1/16 grid
            case 1:return float(r%(8192*16)-4096*16)*(1.0f/16.0f);        // whole signed 12.4 range
            case 2:return float(r%1024)*(1.0f/16.0f)+float(r%7)*100.0f;   // clustered
            case 3:return float(r%4096)-2048.0f+float(next()>>40)*(1.0f/16777216.0f); // off grid
            default:return float(r%64)*0.5f;                               // many exact ties at .5
            }
        };
        for(u64 n=0;n<count;++n) {
            vertex_t v[3];
            const unsigned kind=unsigned(next()>>60)%5,shape=unsigned(next()>>56)&15;
            for(auto& vertex:v){vertex.x=coordinate(kind);vertex.y=coordinate(kind);}
            if(shape==0)v[1]=v[0];                                   // coincident vertices
            else if(shape==1)v[1].y=v[0].y;                          // flat top or bottom
            else if(shape==2){v[1].y=v[0].y;v[2].y=v[0].y;}          // zero height
            else if(shape==3){v[1].x=v[0].x;v[2].x=v[0].x;}          // zero width
            else if(shape==4){v[2].x=v[0].x+2.0f*(v[1].x-v[0].x);v[2].y=v[0].y+2.0f*(v[1].y-v[0].y);} // collinear
            else if(shape==5){v[0].x-=6000.0f;v[1].x-=6000.0f;v[2].x-=6000.0f;}  // far off screen
            else if(shape==6){v[0].y+=9000.0f;v[1].y+=9000.0f;v[2].y+=9000.0f;}
            const u32 reference=render_triangle<0>(rectangle(-4096,4095,-4096,4095),render_delegate(&RasterRenderer::no_pixels,this),v[0],v[1],v[2]);
            const u32 walked=span_pixels(v);
            if(reference!=walked&&!mismatches++) {
                std::ostringstream text;
                text<<std::setprecision(9)<<"span_pixels self-test: "<<walked<<" != "<<reference<<" for ("<<v[0].x<<','<<v[0].y<<") ("
                    <<v[1].x<<','<<v[1].y<<") ("<<v[2].x<<','<<v[2].y<<")";
                unsupported(text.str());
            }
            if((n&1023)==1023)wait("span count self-test");
        }
        wait("span count self-test");
        std::fprintf(stderr,"VOODOO span-count self-test: %llu generated triangles, %llu mismatches\n",(unsigned long long)count,(unsigned long long)mismatches);
    }
private:
    void no_pixels(s32,const extent_t&,const poly_data&,int){}
};

struct VoodooRaster::Impl {
    static constexpr u8 LFB_RGB_PRESENT_0=0x01,LFB_ALPHA_PRESENT_0=0x02,LFB_DEPTH_PRESENT_0=0x04,LFB_DEPTH_PRESENT_MSW_0=0x08,LFB_PIXEL0_MASK=0x0f;
    static constexpr u8 LFB_RGB_PRESENT_1=0x10,LFB_ALPHA_PRESENT_1=0x20,LFB_DEPTH_PRESENT_1=0x40,LFB_PIXEL1_MASK=0x70;
    static constexpr u32 TRIANGLE_SETUP_CLOCKS=100; // upstream estimate, never reported as verified device time
    running_machine services;
    std::unique_ptr<shared_tables> m_shared=std::make_unique<shared_tables>();
    voodoo_regs m_reg;
    tmu_state m_tmu[2];
    std::vector<u8> fb=std::vector<u8>(fb_bytes);
    std::array<std::vector<u8>,2> tex={std::vector<u8>(tmu_bytes),std::vector<u8>(tmu_bytes)};
    u8* m_fbram=fb.data();
    u32 m_fbmask=fb_bytes-1,m_chipmask=7,m_rgboffs[3]={0,0x2000,~0u},m_auxoffs=0x4000;
    int m_frontbuf=0,m_backbuf=1,m_lfb_stride=10;
    bool m_video_changed=false;
    setup_vertex m_svert[3]{};
    u32 m_sverts=0;
    thread_stats_block m_lfb_stats{};
    std::unique_ptr<RasterRenderer> m_renderer;
    raster_work::Queue* work_queue=nullptr;
    // Every draw copies its state, so queued pixel work survives register writes; queue_draw() flushes where the
    // row buckets of the polygon manager would no longer order two draws. GDL_RASTER_DEFER=0 waits at every write.
    bool defer_draws=true;
    struct QueuedTarget{u32 dest=0,aux=0;bool flip=false,safe=false;u64 dest_begin=0,dest_end=0,aux_begin=0,aux_end=0;};
    mutable QueuedTarget m_queued;
    void queue_draw(QueuedTarget next) const;
    bool must_drain(glide::RegisterHandler handler,u32 index,u32 value) const;
    struct Stats {
        u64 m_texture_mode[16]{},m_triangles=0,m_lfb_reads=0,m_lfb_writes=0,m_tex_writes=0;
        void add_emulation_stats(const thread_stats_block&){}
    } m_stats;
    u64 draw_count=0,swap_count=0;
    Impl();
    const char* tag() const{return "gdl_voodoo_raster";}
    u16* draw_buffer(int index) const{return reinterpret_cast<u16*>(m_fbram+m_rgboffs[index]);}
    u16* front_buffer() const{return draw_buffer(m_frontbuf);}
    u16* back_buffer() const{return draw_buffer(m_backbuf);}
    u16* aux_buffer() const{return m_auxoffs!=~0u?reinterpret_cast<u16*>(m_fbram+m_auxoffs):nullptr;}
    u16* ram_end() const{return reinterpret_cast<u16*>(m_fbram+fb.size());}
    void check_region(u32 offset,u32 x,u32 y,u32 width,u32 height) const;
    bool check_draw(bool fixed_triangle=true,bool fastfill=false) const;
    bool check_vertex_bounds(const setup_vertex*) const;
    bool check_setup(setup_vertex* vertices,u32 vertex_count);
    // An unclipped triangle that would leave the framebuffer is drawn with
    // clipping forced to the allocated framebuffer for that one triangle.
    struct ForcedClip{u32 fbz=0,lr=0,tb=0;bool active=false;} m_forced_clip;
    void begin_forced_clip();
    void end_forced_clip();
    void log_setup_event(const char* kind,const setup_vertex* v) const;
    u64 append_batch(const glide::VertexBatch&);
    u64 texture_writes=0;      // HD HUD overlay: texture memory generation (hud_overlay_hook.h)
    bool offer_hud(const glide::VertexBatch&);
    u32 write(u16 encoded,u32 value);
    void swap_pixels(u32 data,u32 elapsed_vblanks);
    void write_texture_bounded(u32 offset,u32 value);
    u32 read_lfb_bounded(u32 offset);
    void write_lfb_bounded(u32 offset,u32 data,u32 mem_mask);
#include "voodoo_declarations.h"
};

VoodooRaster::Impl::Impl(){
    static std::once_flag tables;
    std::call_once(tables,[]{dither_helper::init_static();});
    for(int i=0;i<2;i++)m_tmu[i].init(i,*m_shared,tex[i].data(),u32(tex[i].size()));
    {
        raster_work::BindQueue binding(&work_queue);
        m_renderer=std::make_unique<RasterRenderer>(services,0x8d1,m_shared->rgb565,m_reg,&m_tmu[0].regs(),&m_tmu[1].regs());
    }
    m_renderer->fbi_regs=&m_reg;
    // Repair of the reference's texture/palette fault (see RasterRenderer::wait); GDL_VOODOO_TABLE_FIX=0 turns it off.
    {const char* fix=std::getenv("GDL_VOODOO_TABLE_FIX");
     // Without the repair the picture depends on where the resets fall: keep the original ones.
     if(fix&&*fix=='0')defer_draws=false;
     else m_renderer->after_reset=[this]{for(auto& unit:m_tmu)unit.post_load();};}
    {const char* defer=std::getenv("GDL_RASTER_DEFER");if(defer&&*defer=='0')defer_draws=false;}
    m_renderer->tmu_regs[0]=&m_tmu[0].regs();m_renderer->tmu_regs[1]=&m_tmu[1].regs();
    for(unsigned i=0;i<2;++i)m_renderer->tmu_begin[i]=tex[i].data();
    {
        static std::atomic<uint32_t> next_tmu_seed{1};
        const uint32_t seed=next_tmu_seed.fetch_add(1u,std::memory_order_relaxed);
        m_renderer->tmu_tex_gen[0]=(seed<<20)|1u;
        m_renderer->tmu_tex_gen[1]=(seed<<20)|1u;
    }
    if(const char* selftest=std::getenv("GDL_VOODOO_COUNT_SELFTEST")) {
        static std::once_flag once;
        std::call_once(once,[&]{m_renderer->selftest(std::strtoull(selftest,nullptr,10));});
    }
    m_renderer->set_rowpixels(64);m_renderer->set_yorigin(63);
    m_renderer->set_bilinear_mask(0xff);m_renderer->set_fogdelta_mask(0xfc);
}

#include "voodoo_methods.inc"

void VoodooRaster::Impl::check_region(u32 offset,u32 x,u32 y,u32 width,u32 height) const{
    const u64 pitch=m_renderer->rowpixels();
    if(!width||!height)return;
    if(offset==~0u || (offset&1) || !pitch || u64(x)+width>pitch ||
       u64(offset)+2*((u64(y)+height-1)*pitch+x+width)>fb.size())
        unsupported("framebuffer rectangle exceeds the configured memory layout");
}
// Called before a draw is queued. Buckets order work by screen row, which orders the memory only while all queued
// draws use the same buffers and row direction and no colour row overlaps a depth row.
void VoodooRaster::Impl::queue_draw(QueuedTarget next) const{
    if(m_renderer->work_pending){
        auto& q=m_queued;
        const auto overlap=[](u64 a,u64 b,u64 c,u64 d){return a<b&&c<d&&a<d&&c<b;};
        if(q.dest!=next.dest||q.aux!=next.aux||q.flip!=next.flip||q.safe!=next.safe||
           (next.safe&&(overlap(next.dest_begin,next.dest_end,q.aux_begin,q.aux_end)||overlap(next.aux_begin,next.aux_end,q.dest_begin,q.dest_end))))
            m_renderer->wait("draw target change");
        else{
            const auto merge=[](u64& begin,u64& end,u64 b,u64 e){if(b>=e)return;if(begin>=end){begin=b;end=e;}else{begin=std::min(begin,b);end=std::max(end,e);}};
            merge(next.dest_begin,next.dest_end,q.dest_begin,q.dest_end);
            merge(next.aux_begin,next.aux_end,q.aux_begin,q.aux_end);
        }
    }
    m_queued=next;
    raster_work::set_draw_safety(work_queue,next.safe);
}
// Registers that queued pixel work still reads live, or that move the framebuffer. Texture memory and LFB accesses
// drain in their own routines. write_fog's own wait is the upstream one, which skips after_reset: drain here first.
bool VoodooRaster::Impl::must_drain(glide::RegisterHandler handler,u32 index,u32 value) const{
    using H=glide::RegisterHandler;
    if(!defer_draws)return true;
    switch(handler){
    case H::passive:return index==voodoo_regs::reg_chromaRange&&m_reg.read(index)!=value;
    case H::fastfill:case H::triangle:case H::begin_tri:case H::draw_tri:
    case H::fpassive_4:case H::fpassive_12:case H::starts:case H::startt:case H::dsdx:case H::dtdx:case H::dsdy:case H::dtdy:
    case H::fstarts:case H::fstartt:case H::fdsdx:case H::fdtdx:case H::fdsdy:case H::fdtdy:
    case H::startw:case H::dwdx:case H::dwdy:case H::fstartw:case H::fdwdx:case H::fdwdy:
    case H::texture:case H::palette:case H::sargb:return false;
    default:return true;
    }
}
bool VoodooRaster::Impl::check_draw(bool fixed_triangle,bool fastfill) const{
    const auto mode=m_reg.fbz_mode();
    if(mode.draw_buffer()>1)unsupported("reserved drawing buffer selection");
    if(m_reg.clip_right()<m_reg.clip_left()||m_reg.clip_bottom()<m_reg.clip_top())unsupported("inverted clip rectangle");
    u32 top=m_reg.clip_top(),height=m_reg.clip_bottom()-top;
    if(mode.y_origin()){
        if(m_renderer->yorigin()<int(m_reg.clip_bottom())-1)unsupported("negative framebuffer Y origin");
        top=m_renderer->yorigin()-m_reg.clip_bottom()+1;
    }
    u32 dest=m_rgboffs[mode.draw_buffer()==0?m_frontbuf:m_backbuf];
    check_region(dest,m_reg.clip_left(),top,m_reg.clip_right()-m_reg.clip_left(),height);
    // A fast fill walks y over the clip rows and writes row yorigin-y (the
    // range above). A clipped triangle compares the flipped row with the clip
    // rectangle, so it writes rows clip_top..clip_bottom-1: validate those too.
    const bool triangle_rows=!fastfill&&mode.y_origin()&&mode.enable_clipping()&&height&&m_reg.clip_top()!=top;
    if(triangle_rows)check_region(dest,m_reg.clip_left(),m_reg.clip_top(),m_reg.clip_right()-m_reg.clip_left(),height);
    const bool auxiliary_used=mode.aux_buffer_mask()||mode.enable_depthbuf()||mode.enable_alpha_planes();
    if(auxiliary_used){
        check_region(m_auxoffs,m_reg.clip_left(),top,m_reg.clip_right()-m_reg.clip_left(),height);
        if(triangle_rows)check_region(m_auxoffs,m_reg.clip_left(),m_reg.clip_top(),m_reg.clip_right()-m_reg.clip_left(),height);
    }
    // Polygon buckets order work by screen row. Retain serial execution for
    // unclipped primitives or color/depth aliases that can map different rows
    // onto the same bytes. These unusual valid layouts keep their old ordering.
    bool parallel_safe=mode.enable_clipping();
    if(auxiliary_used&&dest!=m_auxoffs&&height&&m_reg.clip_right()>m_reg.clip_left()){
        const auto aliases=[&](u32 first){
            const u64 start=2*(u64(first)*m_renderer->rowpixels()+m_reg.clip_left());
            const u64 end=2*((u64(first)+height-1)*m_renderer->rowpixels()+m_reg.clip_right());
            return u64(dest)+start<u64(m_auxoffs)+end&&u64(m_auxoffs)+start<u64(dest)+end;
        };
        if(aliases(top)||(triangle_rows&&aliases(m_reg.clip_top())))
            parallel_safe=false;
    }
    {
        QueuedTarget next{dest,m_auxoffs,bool(mode.y_origin()),parallel_safe};
        if(height&&m_reg.clip_right()>m_reg.clip_left()){
            const u64 pitch=m_renderer->rowpixels();
            const u32 low=triangle_rows?std::min(top,u32(m_reg.clip_top())):top,high=(triangle_rows?std::max(top,u32(m_reg.clip_top())):top)+height;
            const u64 begin=2*(low*pitch+m_reg.clip_left()),end=2*((high-1)*pitch+m_reg.clip_right());
            next.dest_begin=dest+begin;next.dest_end=dest+end;
            if(auxiliary_used){next.aux_begin=m_auxoffs+begin;next.aux_end=m_auxoffs+end;}
        }
        queue_draw(next);
    }
    if(fixed_triangle&&!mode.enable_clipping()){
        setup_vertex v[3]{};v[0].x=m_reg.ax()/16.0f;v[0].y=m_reg.ay()/16.0f;v[1].x=m_reg.bx()/16.0f;v[1].y=m_reg.by()/16.0f;v[2].x=m_reg.cx()/16.0f;v[2].y=m_reg.cy()/16.0f;
        if(check_vertex_bounds(v)){log_setup_event("GDL_SETUP_UNCLIPPED_V1",v);return true;}
    }
    return false;
}
// True when the unclipped triangle would leave the framebuffer: the caller
// then draws it with clipping forced to the framebuffer (never a stop;
// GDL_VOODOO_SETUP_STOP=1 restores the stop for diagnosis).
bool VoodooRaster::Impl::check_vertex_bounds(const setup_vertex* v) const{
    if(m_reg.fbz_mode().enable_clipping())return false;
    static const bool setup_stop=std::getenv("GDL_VOODOO_SETUP_STOP")!=nullptr;
    const auto leaves=[&]{++m_renderer->unclipped_clipped;if(setup_stop)unsupported("unclipped triangle leaves the framebuffer");return true;};
    const float left=std::min({v[0].x,v[1].x,v[2].x}),right=std::max({v[0].x,v[1].x,v[2].x});
    float top=std::min({v[0].y,v[1].y,v[2].y}),bottom=std::max({v[0].y,v[1].y,v[2].y});
    if(m_reg.fbz_mode().y_origin()){const float old=top;top=m_renderer->yorigin()-bottom+1;bottom=m_renderer->yorigin()-old+1;}
    if(left<0||top<0||!std::isfinite(left)||!std::isfinite(right)||!std::isfinite(top)||!std::isfinite(bottom))return leaves();
    const u32 x=u32(std::floor(left)),y=u32(std::floor(top)),w=u32(std::ceil(right))-x,h=u32(std::ceil(bottom))-y;
    const auto inside=[&](u32 offset){
        const u64 pitch=m_renderer->rowpixels();
        if(!w||!h)return true;
        return !(offset==~0u||(offset&1)||!pitch||u64(x)+w>pitch||u64(offset)+2*((u64(y)+h-1)*pitch+x+w)>fb.size());
    };
    if(!inside(m_rgboffs[m_reg.fbz_mode().draw_buffer()==0?m_frontbuf:m_backbuf]))return leaves();
    if((m_reg.fbz_mode().aux_buffer_mask()||m_reg.fbz_mode().enable_depthbuf()||m_reg.fbz_mode().enable_alpha_planes())&&!inside(m_auxoffs))return leaves();
    return false;
}
void VoodooRaster::Impl::begin_forced_clip(){
    // Largest rectangle whose every row lies inside the allocated memory of
    // each buffer the draw can touch. Destination rows are compared after the
    // Y-origin flip, so the same rectangle is right in both orientations.
    const auto mode=m_reg.fbz_mode();
    const u64 pitch=m_renderer->rowpixels();
    u64 rows=~0ull;
    const auto limit=[&](u32 offset){
        if(offset==~0u||(offset&1)||!pitch||offset>=fb.size()){rows=0;return;}
        rows=std::min<u64>(rows,(fb.size()-offset)/2/pitch);
    };
    limit(m_rgboffs[mode.draw_buffer()==0?m_frontbuf:m_backbuf]);
    if(mode.aux_buffer_mask()||mode.enable_depthbuf()||mode.enable_alpha_planes())limit(m_auxoffs);
    const u32 right=rows?u32(std::min<u64>(pitch,1023)):0,bottom=u32(std::min<u64>(rows,1023));
    m_forced_clip={m_reg.read(voodoo_regs::reg_fbzMode),m_reg.read(voodoo_regs::reg_clipLeftRight),m_reg.read(voodoo_regs::reg_clipLowYHighY),true};
    m_reg.write(voodoo_regs::reg_fbzMode,m_forced_clip.fbz|1u);
    m_reg.write(voodoo_regs::reg_clipLeftRight,right);
    m_reg.write(voodoo_regs::reg_clipLowYHighY,bottom);
    raster_work::set_draw_safety(work_queue,false);
}
void VoodooRaster::Impl::end_forced_clip(){
    if(!m_forced_clip.active)return;
    // Queued pixel work may still read the live registers.
    m_renderer->wait("forced framebuffer clip");
    m_reg.write(voodoo_regs::reg_fbzMode,m_forced_clip.fbz);
    m_reg.write(voodoo_regs::reg_clipLeftRight,m_forced_clip.lr);
    m_reg.write(voodoo_regs::reg_clipLowYHighY,m_forced_clip.tb);
    m_forced_clip.active=false;
}
void VoodooRaster::Impl::log_setup_event(const char* kind,const setup_vertex* v) const{
    static const char* const setup_log=std::getenv("GDL_VOODOO_SETUP_LOG");
    if(!setup_log)return;
    if(std::FILE* out=std::fopen(setup_log,"a")){
        std::fprintf(out,"%s={\"xy_bits\":[",kind);
        for(unsigned n=0;n<3;++n)std::fprintf(out,"%s\"%08x\",\"%08x\"",n?",":"",std::bit_cast<uint32_t>(v[n].x),std::bit_cast<uint32_t>(v[n].y));
        std::fprintf(out,"],\"fbz_mode\":\"%08x\",\"setup_mode\":\"%08x\",\"layout\":[%d,%u,%u,%u,%u,%u,%u,%d]}\n",m_reg.read(voodoo_regs::reg_fbzMode),m_reg.read(voodoo_regs::reg_sSetupMode),
            int(m_renderer->rowpixels()),m_rgboffs[0],m_rgboffs[1],m_rgboffs[2],m_auxoffs,unsigned(m_frontbuf),unsigned(m_backbuf),int(m_renderer->yorigin()));
        std::fclose(out);
    }
}
// Returns true when the triangle must be drawn with the forced framebuffer clip.
bool VoodooRaster::Impl::check_setup(setup_vertex* v,u32 vertex_count){
    static const bool stop_requested=std::getenv("GDL_VOODOO_SETUP_STOP")!=nullptr;
    // Coordinates outside signed 12.4 (or non-finite) saturate, every vertex
    // alike, before anything else looks at them; the saturated value stays in
    // the vertex history exactly as the GPU renderer keeps it.
    {
        bool any=false;
        for(int i=0;i<3;++i)any|=!setup_math::coordinate_in_range(v[i].x)||!setup_math::coordinate_in_range(v[i].y);
        if(any){
            ++m_renderer->setup_saturated;
            log_setup_event("GDL_SETUP_SATURATED_V1",v);
            if(stop_requested)unsupported("nonfinite or out-of-range setup coordinates");
            for(int i=0;i<3;++i){v[i].x=setup_math::saturate_coordinate(v[i].x);v[i].y=setup_math::saturate_coordinate(v[i].y);}
        }
    }
    // The retained setup method culls before any framebuffer access or
    // float-to-integer conversion. Preserve even a culled degenerate input.
    const auto mode=m_reg.setup_mode();
    const float divisor=(v[0].x-v[1].x)*(v[0].y-v[2].y)-(v[0].x-v[2].x)*(v[0].y-v[1].y);
    if(mode.enable_culling()){
        int sign=mode.culling_sign();
        if(!mode.fan_mode()&&!mode.disable_ping_pong_correction())sign^=(vertex_count-3)&1;
        if(int(divisor<0)==sign)return false;
    }
    check_draw(false);
    const bool force_clip=check_vertex_bounds(v);
    if(force_clip)log_setup_event("GDL_SETUP_UNCLIPPED_V1",v);
    // From here on nothing stops the machine. The reference (MAME 0.289,
    // x86-64) converts every setup start and gradient with a truncating
    // float-to-integer instruction whose result for NaN, infinity and any
    // value outside the integer type is the most negative integer; the
    // retained setup routine does the same through setup_math::to_s32 and
    // to_s64 (tests/fixtures/voodoo_setup_*). Such triangles are drawn with
    // those values. They are counted, and GDL_VOODOO_SETUP_LOG=FILE appends
    // the full record of each (GDL_VOODOO_SETUP_STOP=1 restores the stop).
    static const char* const setup_log=std::getenv("GDL_VOODOO_SETUP_LOG");
    static const bool setup_stop=std::getenv("GDL_VOODOO_SETUP_STOP")!=nullptr;
    if(!std::isfinite(divisor)){++m_renderer->setup_out_of_range;if(setup_stop)unsupported("nonfinite setup triangle determinant");}
    bool counted=false;
    const float reciprocal=1.0f/divisor,dx1=v[0].y-v[2].y,dx2=v[0].y-v[1].y,dy1=v[0].x-v[1].x,dy2=v[0].x-v[2].x;
    bool coverage_checked=false,empty_coverage=false;
    auto check=[&](float setup_vertex::*member,float scale,double limit){
        float a=v[0].*member,b=v[1].*member,c=v[2].*member;
        float values[]={a*scale,((a-b)*dx1-(a-c)*dx2)*(scale*reciprocal),((a-c)*dy1-(a-b)*dy2)*(scale*reciprocal)};
        for(unsigned i=0;i<3;++i){
            const float value=values[i];
            if(!std::isfinite(value)||double(value)<-limit||double(value)>=limit) {
                if(!counted){counted=true;++m_renderer->setup_out_of_range;}
                if(!setup_log&&!setup_stop)continue;
                if(i) {
                    if(!coverage_checked) {
                        // A zero float determinant does not itself prove that
                        // quantized geometry is empty. Use the actual retained
                        // scan converter, then preserve original setup effects.
                        running_machine proof_services;
                        SetupCoverageProbe proof(proof_services);
                        empty_coverage=proof.empty(v,m_reg,m_renderer->yorigin());
                        coverage_checked=true;
                    }
                    if(empty_coverage&&setup_stop)continue;
                }
                // Preserve exact evidence for every remaining guarded case.
                // Queued FIFO work may fail long after its CPU store, so the
                // current CPU snapshot cannot recover these exact setup inputs.
                const char* field=member==&setup_vertex::r?"r":member==&setup_vertex::g?"g":
                    member==&setup_vertex::b?"b":member==&setup_vertex::a?"a":
                    member==&setup_vertex::z?"z":member==&setup_vertex::wb?"wb":
                    member==&setup_vertex::w0?"w0":member==&setup_vertex::s0?"s0":
                    member==&setup_vertex::t0?"t0":member==&setup_vertex::w1?"w1":
                    member==&setup_vertex::s1?"s1":"t1";
                std::ostringstream detail;
                detail<<"setup fixed-point conversion exceeds reference integer range; GDL_SETUP_FAILURE_V1={"
                    <<"\"field\":\""<<field<<"\",\"component\":\""<<(i==0?"start":i==1?"dx":"dy")
                    <<"\",\"vertex_count\":"<<vertex_count<<",\"value_bits\":\""
                    <<std::hex<<std::setfill('0')<<std::setw(8)<<std::bit_cast<uint32_t>(value)
                    <<"\",\"divisor_bits\":\""<<std::setw(8)<<std::bit_cast<uint32_t>(divisor)
                    <<"\",\"setup_mode\":\""<<std::setw(8)<<m_reg.read(voodoo_regs::reg_sSetupMode)
                    <<"\",\"fields\":[\"x\",\"y\",\"z\",\"wb\",\"r\",\"g\",\"b\",\"a\",\"s0\",\"t0\",\"w0\",\"s1\",\"t1\",\"w1\"],\"vertices\":[";
                for(unsigned vertex=0;vertex<3;++vertex) {
                    if(vertex)detail<<',';detail<<'[';
                    const auto& s=v[vertex];
                    const float raw[]={s.x,s.y,s.z,s.wb,s.r,s.g,s.b,s.a,s.s0,s.t0,s.w0,s.s1,s.t1,s.w1};
                    for(unsigned f=0;f<std::size(raw);++f){if(f)detail<<',';detail<<'"'<<std::setw(8)<<std::bit_cast<uint32_t>(raw[f])<<'"';}
                    detail<<']';
                }
                detail<<"],\"registers\":[";
                for(unsigned bank=0;bank<3;++bank) {
                    if(bank)detail<<',';detail<<'[';
                    const auto& regs=bank==0?m_reg:m_tmu[bank-1].regs();
                    for(unsigned n=0;n<256;++n){if(n)detail<<',';detail<<'"'<<std::setw(8)<<regs.read(n)<<'"';}
                    detail<<']';
                }
                detail<<"],\"setup64\":[";
                for(unsigned bank=0;bank<3;++bank) {
                    if(bank)detail<<',';detail<<'[';
                    const auto& regs=bank==0?m_reg:m_tmu[bank-1].regs();
                    const s64 prior[]={regs.start_s(),regs.start_t(),regs.start_w(),regs.ds_dx(),regs.dt_dx(),regs.dw_dx(),regs.ds_dy(),regs.dt_dy(),regs.dw_dy()};
                    for(unsigned n=0;n<std::size(prior);++n){if(n)detail<<',';detail<<'"'<<std::setw(16)<<uint64_t(prior[n])<<'"';}
                    detail<<']';
                }
                detail<<"],\"layout\":["<<std::dec<<m_renderer->rowpixels()<<','<<m_rgboffs[0]<<','<<m_rgboffs[1]<<','<<m_rgboffs[2]
                    <<','<<m_auxoffs<<','<<m_frontbuf<<','<<m_backbuf<<','<<m_lfb_stride<<','<<m_renderer->yorigin()<<"]}";
                if(setup_stop)unsupported(detail.str());
                detail<<",\"empty_coverage\":"<<(coverage_checked?(empty_coverage?1:0):-1);
                if(std::FILE* out=std::fopen(setup_log,"a")){std::fprintf(out,"%s\n",detail.str().c_str());std::fclose(out);}
            }
        }
    };
    if(mode.setup_rgb())for(auto m:{&setup_vertex::r,&setup_vertex::g,&setup_vertex::b})check(m,4096.0f,2147483648.0);
    if(mode.setup_alpha())check(&setup_vertex::a,4096.0f,2147483648.0);
    if(mode.setup_z())check(&setup_vertex::z,4096.0f,2147483648.0);
    if(mode.setup_wb())check(&setup_vertex::wb,4294967296.0f,9223372036854775808.0);
    if(mode.setup_w0())check(&setup_vertex::w0,4294967296.0f,9223372036854775808.0);
    if(mode.setup_st0()){check(&setup_vertex::s0,4294967296.0f,9223372036854775808.0);check(&setup_vertex::t0,4294967296.0f,9223372036854775808.0);}
    if(mode.setup_w1())check(&setup_vertex::w1,4294967296.0f,9223372036854775808.0);
    if(mode.setup_st1()){check(&setup_vertex::s1,4294967296.0f,9223372036854775808.0);check(&setup_vertex::t1,4294967296.0f,9223372036854775808.0);}
    return force_clip;
}

void VoodooRaster::Impl::swap_pixels(u32 data,u32 elapsed_vblanks){
    m_renderer->wait("synchronous replay swap");
    m_reg.update_swap_history(std::min<u32>(elapsed_vblanks,15));
    if(!(data&(1u<<9))){
        const u32 buffers=m_rgboffs[2]==~0u?2:3;
        m_frontbuf=(m_frontbuf+1)%buffers;m_backbuf=(m_frontbuf+1)%buffers;
    }
    m_video_changed=true;++swap_count;
}

u32 VoodooRaster::Impl::write(u16 encoded,u32 value){
    if(encoded>=0x1000)unsupported("register encoding exceeds Voodoo chip-select space");
    const u32 index=encoded&255;const auto& info=glide::register_info(u16(index*4));
    if(!info.writable)unsupported("unimplemented or reserved register write");
    u32 chips=(encoded>>8)&15;if(!chips)chips=7;chips&=info.chips;
    value&=info.mask;
    const glide::RegisterHandler handler=info.id;
    // Complete outstanding pixel work before changing state it shares. Per-draw state is captured by upstream
    // poly_data, so most writes need no wait (one per write left batches too small for the worker threads).
    if(must_drain(handler,index,value))m_renderer->wait("register replay boundary");
    using H=glide::RegisterHandler;
    switch(handler){
    case H::fastfill:
    case H::triangle:{
        // Register triangles and fast fills always need queued polygon storage.
        struct Force{bool& flag;~Force(){flag=false;}} force{m_renderer->force_pixels};
        m_renderer->force_pixels=true;
        if(handler==H::fastfill){check_draw(false,true);return reg_fastfill_w(chips,index,value);}
        const bool force_clip=check_draw();
        if(force_clip)begin_forced_clip();
        struct Unclip{Impl& impl;~Unclip(){impl.end_forced_clip();}} unclip{*this};
        auto cost=reg_triangle_w(chips,index,value);++draw_count;return cost;
    }
    case H::swapbuffer:if(value&1)unsupported("vblank-synchronized swap requires the clocked device service");swap_pixels(value,0);return 0;
    case H::begin_tri:return begin_triangle();
    case H::draw_tri:{
        setup_vertex predicted[3]={m_svert[0],m_svert[1],m_svert[2]};
        if(!m_reg.setup_mode().fan_mode())predicted[0]=predicted[1];predicted[1]=predicted[2];
        auto& s=predicted[2];
        s.x=m_reg.read_float(voodoo_regs::reg_sVx);s.y=m_reg.read_float(voodoo_regs::reg_sVy);
        s.wb=m_reg.read_float(voodoo_regs::reg_sWb);s.w0=m_reg.read_float(voodoo_regs::reg_sWtmu0);s.s0=m_reg.read_float(voodoo_regs::reg_sS_W0);s.t0=m_reg.read_float(voodoo_regs::reg_sT_W0);
        s.w1=m_reg.read_float(voodoo_regs::reg_sWtmu1);s.s1=m_reg.read_float(voodoo_regs::reg_sS_Wtmu1);s.t1=m_reg.read_float(voodoo_regs::reg_sT_Wtmu1);
        s.r=m_reg.read_float(voodoo_regs::reg_sRed);s.g=m_reg.read_float(voodoo_regs::reg_sGreen);s.b=m_reg.read_float(voodoo_regs::reg_sBlue);s.a=m_reg.read_float(voodoo_regs::reg_sAlpha);
        // Pinned MAME begin/draw helpers do not assign Z; preserve that behavior.
        bool force_clip=false;
        if(m_sverts+1>=3){
            force_clip=check_setup(predicted,m_sverts+1);
            // check_setup may have saturated coordinates: give the retained
            // routine the same three vertices (it shifts the history itself).
            if(!m_reg.setup_mode().fan_mode())m_svert[1]=predicted[0];else m_svert[0]=predicted[0];
            m_svert[2]=predicted[1];
            m_reg.write(voodoo_regs::reg_sVx,std::bit_cast<u32>(predicted[2].x));m_reg.write(voodoo_regs::reg_sVy,std::bit_cast<u32>(predicted[2].y));
        }
        if(force_clip)begin_forced_clip();
        struct Unclip{Impl& impl;~Unclip(){impl.end_forced_clip();}} unclip{*this};
        auto cost=draw_triangle();if(m_sverts>=3)++draw_count;return cost;
    }
    case H::fbiinit:
        if(index==voodoo_regs::reg_fbiInit0)unsupported("device/FIFO reset is outside the raster-only service");
        m_reg.write(index,value);
        if(index==voodoo_regs::reg_fbiInit1||index==voodoo_regs::reg_fbiInit2||index==voodoo_regs::reg_fbiInit5||index==voodoo_regs::reg_fbiInit6)recompute_video_memory();
        if(index==voodoo_regs::reg_fbiInit3)m_renderer->set_yorigin(m_reg.fbi_init3().yorigin_subtract());
        return 0;
    case H::palette:{
        const u32 cost=reg_palette_w(chips,index,value);
        if(chips&2u)++m_renderer->tmu_tex_gen[0];
        if(chips&4u)++m_renderer->tmu_tex_gen[1];
        return cost;
    }
#define REG_DISPATCH(n) case H::n:return reg_##n##_w(chips,index,value);
    REG_DISPATCH(passive) REG_DISPATCH(fpassive_4) REG_DISPATCH(fpassive_12)
    REG_DISPATCH(starts) REG_DISPATCH(startt) REG_DISPATCH(dsdx) REG_DISPATCH(dtdx) REG_DISPATCH(dsdy) REG_DISPATCH(dtdy)
    REG_DISPATCH(fstarts) REG_DISPATCH(fstartt) REG_DISPATCH(fdsdx) REG_DISPATCH(fdtdx) REG_DISPATCH(fdsdy) REG_DISPATCH(fdtdy)
    REG_DISPATCH(startw) REG_DISPATCH(dwdx) REG_DISPATCH(dwdy) REG_DISPATCH(fstartw) REG_DISPATCH(fdwdx) REG_DISPATCH(fdwdy)
    REG_DISPATCH(texture) REG_DISPATCH(fogtable) REG_DISPATCH(sargb) REG_DISPATCH(nop)
#undef REG_DISPATCH
    default:break;
    }
    unsupported("clocked or unimplemented register handler: "+std::string(info.handler));
}

u64 VoodooRaster::Impl::append_batch(const glide::VertexBatch& batch){
    u64 cycles=0;
    m_reg.write(voodoo_regs::reg_sSetupMode,batch.setup_mode);
    for(size_t i=0;i<batch.vertices.size();++i){
        const auto& v=batch.vertices[i];using V=glide::Vertex;
        setup_vertex s{v.value(V::x),v.value(V::y),v.value(V::z),v.value(V::wb),v.value(V::r),v.value(V::g),v.value(V::b),v.value(V::a),v.value(V::s0),v.value(V::t0),v.value(V::w0),v.value(V::s1),v.value(V::t1),v.value(V::w1)};
        if((batch.command==1&&i==0)||(batch.command==0&&i%3==0)){m_sverts=1;m_svert[0]=m_svert[1]=m_svert[2]=s;}
        else{
            if(!m_reg.setup_mode().fan_mode())m_svert[0]=m_svert[1];
            m_svert[1]=m_svert[2];m_svert[2]=s;
            if(++m_sverts>=3){
                const bool force_clip=check_setup(m_svert,m_sverts);
                if(force_clip)begin_forced_clip();
                struct Unclip{Impl& impl;~Unclip(){impl.end_forced_clip();}} unclip{*this};
                cycles+=setup_and_draw_triangle();++draw_count;
            }
        }
    }
    return cycles;
}

// HD HUD overlay (hud_overlay_hook.h): offer an independent textured triangle with its state. true: the host draws it.
bool VoodooRaster::Impl::offer_hud(const glide::VertexBatch& batch){
    const auto hook=gdl::hud_overlay::raster_triangle_hook;
    // setup_mode parameter bits: 3 Wb, 4 W0, 5 S0/T0 (glide_bridge.cpp: header bits 10..17)
    if(!hook||batch.command>1||batch.vertices.size()!=3||!(batch.setup_mode&0x20)||!(batch.setup_mode&0x18))return false;
    using V=glide::Vertex;
    gdl::hud_overlay::RasterTriangle t{};
    for(int i=0;i<3;++i){
        const auto& v=batch.vertices[size_t(i)];
        t.x[i]=v.value(V::x);t.y[i]=v.value(V::y);
        t.oow[i]=(batch.setup_mode&0x10)?v.value(V::w0):v.value(V::wb);
        t.sow[i]=v.value(V::s0);t.tow[i]=v.value(V::t0);
    }
    // TMU 0 passing TMU 1 through: colour and alpha combine both "other x factor", factor = 1 - zero (mselect 0 with
    // reverse_blend clear inverts the factor), nothing local added, no inversion. The texture is then TMU 1's.
    const u32 mode0=m_tmu[0].regs().read(voodoo_regs::reg_textureMode);
    const bool pass=BIT(mode0,12,9)==0&&BIT(mode0,21,9)==0;
    const unsigned unit=pass?1u:0u;
    const auto& tmu=m_tmu[unit].regs();
    t.tmu=unit;
    t.fbz_color_path=m_reg.read(voodoo_regs::reg_fbzColorPath);t.alpha_mode=m_reg.read(voodoo_regs::reg_alphaMode);
    t.fbz_mode=m_reg.read(voodoo_regs::reg_fbzMode);t.color0=m_reg.read(voodoo_regs::reg_color0);
    t.texture_mode=tmu.read(voodoo_regs::reg_textureMode);t.tlod=tmu.read(voodoo_regs::reg_tLOD);t.tex_base=tmu.read(voodoo_regs::reg_texBaseAddr);
    u32 ncc[12];
    for(u32 i=0;i<12;++i)ncc[i]=tmu.read(voodoo_regs::reg_nccTable+(BIT(t.texture_mode,5)?12u:0u)+i);
    t.ncc=ncc;t.tmem=tex[unit].data();t.tmem_size=u32(tex[unit].size());t.texture_writes=texture_writes;
    t.yorigin=m_renderer->yorigin();
    return hook(t);
}
void VoodooRaster::Impl::write_texture_bounded(u32 word_offset,u32 value){
    ++texture_writes;
    const u32 tmu=BIT(word_offset,19,2),lod=BIT(word_offset,15,4);
    if(tmu>=2||lod>8)return; // Pinned absent-unit/out-of-range-LOD behavior.
    const auto& regs=m_tmu[tmu].regs();
    const u32 bytes=regs.texture_mode().format()<8?1:2;
    const bool sequential=m_tmu[0].regs().texture_mode().seq_8_downld();
    const u32 ts=(word_offset<<((sequential&&bytes==1)?2:1))&255,tt=BIT(word_offset,7,8);
    auto& texture=m_tmu[tmu].prepare_texture(*m_renderer);
    const u8* start=texture.write_ptr(lod,ts,tt,bytes);
    if(start<tex[tmu].data()||size_t(start-tex[tmu].data())+4>tex[tmu].size())unsupported("texture download crosses the selected TMU allocation");
    internal_texture_w(word_offset,value);
    ++m_renderer->tmu_tex_gen[tmu];
}
u32 VoodooRaster::Impl::read_lfb_bounded(u32 word_offset){
    const auto mode=m_reg.lfb_mode();const u32 selection=mode.read_buffer_select();
    if(selection>2)return 0xffffffffu;
    const u32 base=selection==2?m_auxoffs:m_rgboffs[selection==0?m_frontbuf:m_backbuf];
    if(base==~0u)return 0xffffffffu;
    const u32 index=word_offset*2,x=index&((1u<<m_lfb_stride)-1),y=(index>>m_lfb_stride)&1023;
    const s64 row=mode.y_origin()?s64(m_renderer->yorigin())-y:s64(y);
    const s64 at=s64(base)+2*(row*m_renderer->rowpixels()+x);
    if((base&1)||at<0)unsupported("LFB read precedes allocated framebuffer memory");
    if(u64(at)+4>fb.size())return 0xffffffffu;
    // X may exceed pitch: the pinned LFB port addresses flat memory.
    return internal_lfb_r(word_offset);
}
void VoodooRaster::Impl::write_lfb_bounded(u32 word_offset,u32 data,u32 mem_mask){
    const auto mode=m_reg.lfb_mode();
    const u32 format=mode.write_format();
    if(format!=0&&format!=1&&format!=2&&format!=4&&format!=5&&format!=12&&format!=13&&format!=14&&format!=15)
        unsupported("reserved LFB pixel format");
    const u32 selection=mode.write_buffer_select();if(selection>1)return;
    // Match expand_lfb_data and mask order in voodoo.cpp1590-1610.
    u32 expanded_data=data,expanded_mask=mem_mask;
    if(mode.byte_swizzle_writes()){expanded_data=swapendian_int32(expanded_data);expanded_mask=swapendian_int32(expanded_mask);}
    if(mode.word_swap_writes()){expanded_data=std::rotl(expanded_data,16);expanded_mask=std::rotl(expanded_mask,16);}
    rgb_t color[2];u16 depth[2];u32 mask=expand_lfb_data(mode,expanded_data,color,depth);
    const u32 pixels=(mask&LFB_PIXEL1_MASK)?2:1,index=word_offset*pixels;
    const u32 x=index&((1u<<m_lfb_stride)-1),y=(index>>m_lfb_stride)&1023;
    if(!(expanded_mask&0xffffu))mask&=~(LFB_PIXEL0_MASK-LFB_DEPTH_PRESENT_MSW_0);
    if(!(expanded_mask&0xffff0000u))mask&=~(LFB_PIXEL1_MASK+LFB_DEPTH_PRESENT_MSW_0);
    const auto fbz=m_reg.fbz_mode();
    const bool flip=mode.enable_pixel_pipeline()?fbz.y_origin():mode.y_origin();
    const s64 row=flip?s64(m_renderer->yorigin())-y:s64(y);
    const u32 color_base=m_rgboffs[selection==0?m_frontbuf:m_backbuf];
    const s64 color_at=s64(color_base)+2*(row*m_renderer->rowpixels()+x);
    const s64 depth_at=s64(m_auxoffs)+2*(row*m_renderer->rowpixels()+x);
    if((color_base&1)||color_at<0||(m_auxoffs!=~0u&&((m_auxoffs&1)||depth_at<0)))
        unsupported("LFB write precedes allocated framebuffer memory");
    const bool color_in=u64(color_at)+2*pixels<=fb.size();
    const bool depth_in=m_auxoffs==~0u||u64(depth_at)+2*pixels<=fb.size();
    if(color_in&&depth_in){internal_lfb_w(word_offset,data,mem_mask);return;}
    if(mode.enable_pixel_pipeline())unsupported("pipelined LFB access has no bounded reference memory behavior");
    // The raw reference path ignores each out-of-range write independently and
    // still counts requested pixels. Use integer byte positions here so the
    // defined behavior does not create an invalid host pointer first.
    m_renderer->wait("bounded raw LFB write");
    dither_helper dither(int(row),fbz);
    for(u32 pix=0;mask;pix++,mask>>=4){
        if(mask&LFB_PIXEL0_MASK){
            const s64 c=color_at+2*pix,z=depth_at+2*pix;
            if((mask&LFB_RGB_PRESENT_0)&&u64(c)+2<=fb.size()){
                u16 value=dither.pixel(x+pix,color[pix].r(),color[pix].g(),color[pix].b());std::memcpy(fb.data()+c,&value,2);
            }
            if(m_auxoffs!=~0u&&u64(z)+2<=fb.size()){
                if(fbz.enable_alpha_planes()){
                    if(mask&LFB_ALPHA_PRESENT_0){u16 value=color[pix].a();std::memcpy(fb.data()+z,&value,2);}
                }else if(mask&(LFB_DEPTH_PRESENT_0|LFB_DEPTH_PRESENT_MSW_0))std::memcpy(fb.data()+z,&depth[pix],2);
            }
            m_reg.add(voodoo_regs::reg_fbiPixelsOut,1);
        }
    }
}

VoodooRaster::VoodooRaster():impl_([]{
    setup_math::ScopedDeviceEnvironment environment;
    return std::make_unique<Impl>();
}()){}
VoodooRaster::~VoodooRaster(){
    setup_math::ScopedDeviceEnvironment environment;
    impl_->m_renderer->wait("raster service destruction");
    impl_.reset();
}
void VoodooRaster::set_layout(const Layout& l){
    if(!l.rowpixels||l.rowpixels>2048||l.lfb_stride_log2<1||l.lfb_stride_log2>11||l.yorigin<0||l.yorigin>2047)unsupported("invalid replay layout");
    for(u32 offset:{l.front,l.back,l.auxiliary})if((offset&1)||offset>=fb_bytes)unsupported("invalid replay buffer offset");
    flush();auto& p=*impl_;p.m_rgboffs[0]=l.front;p.m_rgboffs[1]=l.back;p.m_rgboffs[2]=~0u;p.m_auxoffs=l.auxiliary;p.m_frontbuf=0;p.m_backbuf=1;p.m_lfb_stride=l.lfb_stride_log2;
    p.m_renderer->set_rowpixels(l.rowpixels);p.m_renderer->set_yorigin(l.yorigin);
}
VoodooRaster::Layout VoodooRaster::layout() const{auto& p=*impl_;return {p.m_renderer->rowpixels(),p.m_rgboffs[p.m_frontbuf],p.m_rgboffs[p.m_backbuf],p.m_auxoffs,u32(p.m_lfb_stride),p.m_renderer->yorigin()};}
void VoodooRaster::set_device_layout(const DeviceLayout& l){
    if(l.rowpixels>2048||l.lfb_stride_log2<1||l.lfb_stride_log2>11||l.yorigin<0||l.yorigin>2047||l.front_buffer>2||l.back_buffer>2)unsupported("invalid device layout metadata");
    for(u32 offset:l.color_offsets)if(offset!=~0u&&offset>=fb_bytes)unsupported("invalid device color-buffer offset");
    if(l.auxiliary!=~0u&&l.auxiliary>=fb_bytes)unsupported("invalid device auxiliary-buffer offset");
    if(l.color_offsets[l.front_buffer]==~0u||l.color_offsets[l.back_buffer]==~0u)unsupported("selected device color buffer is absent");
    flush();auto& p=*impl_;std::copy(l.color_offsets.begin(),l.color_offsets.end(),p.m_rgboffs);p.m_auxoffs=l.auxiliary;p.m_frontbuf=l.front_buffer;p.m_backbuf=l.back_buffer;p.m_lfb_stride=l.lfb_stride_log2;
    p.m_renderer->set_rowpixels(l.rowpixels);p.m_renderer->set_yorigin(l.yorigin);
}
VoodooRaster::DeviceLayout VoodooRaster::device_layout() const{
    auto& p=*impl_;return {p.m_renderer->rowpixels(),{p.m_rgboffs[0],p.m_rgboffs[1],p.m_rgboffs[2]},p.m_auxoffs,u8(p.m_frontbuf),u8(p.m_backbuf),u32(p.m_lfb_stride),p.m_renderer->yorigin()};
}
uint32_t VoodooRaster::write_register(u16 encoded,u32 value){setup_math::ScopedDeviceEnvironment environment;return impl_->write(encoded,value);}
uint32_t VoodooRaster::read_register(u16 offset){
    if(offset&3||offset>=0x400)unsupported("invalid read register offset");
    // 0 other, 1 passive, 2 statistics; resolved once from the generated reader names.
    static const std::array<u8,256> kinds=[]{
        std::array<u8,256> k{};
        for(unsigned i=0;i<256;++i){const std::string_view r=raster_readers[i];k[i]=r=="passive"?1:r=="stats"?2:0;}
        return k;
    }();
    const u8 kind=kinds[offset/4];
    if(!kind)unsupported("register read requires a clocked device or is invalid: "+std::string(raster_readers[offset/4]));
    flush();if(kind==2)impl_->update_statistics(true);return impl_->m_reg.read(offset/4);
}
void VoodooRaster::write_texture(u32 offset,u32 value){setup_math::ScopedDeviceEnvironment environment;if(offset&3||offset>=0x800000)unsupported("out-of-range texture-port write");impl_->write_texture_bounded(offset/4,value);}
void VoodooRaster::write_lfb(u32 offset,u32 value,u32 mask){setup_math::ScopedDeviceEnvironment environment;if(offset&3||offset>=0x400000)unsupported("out-of-range LFB write");flush();impl_->write_lfb_bounded(offset/4,value,mask);}
uint32_t VoodooRaster::read_lfb(u32 offset){setup_math::ScopedDeviceEnvironment environment;if(offset&3||offset>=0x400000)unsupported("out-of-range LFB read");return impl_->read_lfb_bounded(offset/4);}
uint64_t VoodooRaster::replay(const glide::Packet& packet){
    setup_math::ScopedDeviceEnvironment environment;
    try {
    u64 cycles=0;
    for(const auto& op:packet.operations){
        if(auto* w=std::get_if<glide::RegisterWrite>(&op))cycles+=write_register(w->encoded_target,w->raw_value);
        else if(auto* batch=std::get_if<glide::VertexBatch>(&op)){
            if(impl_->offer_hud(*batch)){
                // HD HUD overlay: tests, statistics and cost as before, no colour (the host draws this triangle).
                struct Restore{bool& flag;~Restore(){flag=false;}} restore{impl_->m_renderer->suppress_colour};
                impl_->m_renderer->suppress_colour=true;
                cycles+=impl_->append_batch(*batch);
            } else cycles+=impl_->append_batch(*batch);
        }
        else if(auto* memory=std::get_if<glide::MemoryWrite>(&op)){
            for(size_t i=0;i<memory->words.size();++i){u64 at=u64(memory->address)+4*i;if(at>0xffffffffu)unsupported("memory packet address overflow");
                if(memory->space==glide::MemorySpace::texture_port)write_texture(u32(at),memory->words[i]);
                else if(memory->space==glide::MemorySpace::lfb_pipeline)write_lfb(u32(at),memory->words[i]);
                else{if(at+4>impl_->fb.size())unsupported("linear framebuffer packet out of bounds");flush();u32 value=memory->words[i];for(unsigned b=0;b<4;++b)impl_->fb[at+b]=u8(value>>(8*b));}
            }
        }else if(auto* control=std::get_if<glide::Control>(&op);control&&control->kind!=glide::Control::Kind::nop)
            unsupported("FIFO control transfer must be resolved by the stream owner");
    }
    return cycles;
    }catch(const std::runtime_error& error) {
        std::ostringstream detail;
        detail<<error.what()<<"; GDL_FIFO_PACKET_V1={\"address\":\""<<std::hex<<std::setfill('0')<<std::setw(8)<<packet.address
            <<"\",\"header\":\""<<std::setw(8)<<packet.header<<"\",\"words\":[";
        for(size_t i=0;i<packet.raw_words.size();++i){if(i)detail<<',';detail<<'"'<<std::setw(8)<<packet.raw_words[i]<<'"';}
        detail<<"]}";throw std::runtime_error(detail.str());
    }
}
void VoodooRaster::set_colour_suppressed(bool suppressed){impl_->m_renderer->suppress_colour=suppressed;}
void VoodooRaster::set_pixel_mode(PixelMode mode){flush();impl_->m_renderer->mode=mode;}
VoodooRaster::PixelMode VoodooRaster::pixel_mode() const{return impl_->m_renderer->mode;}
uint64_t VoodooRaster::skipped_triangles() const{return impl_->m_renderer->skipped;}
uint64_t VoodooRaster::setup_out_of_range_triangles() const{return impl_->m_renderer->setup_out_of_range;}
uint64_t VoodooRaster::setup_saturated_triangles() const{return impl_->m_renderer->setup_saturated;}
uint64_t VoodooRaster::unclipped_clipped_triangles() const{return impl_->m_renderer->unclipped_clipped;}
void VoodooRaster::flush(){setup_math::ScopedDeviceEnvironment environment;impl_->m_renderer->wait("host readback");}
void VoodooRaster::set_render_options(unsigned threads,unsigned anisotropy){
    flush();raster_work::set_options(impl_->work_queue,threads,anisotropy);
}
VoodooRaster::RenderDiagnostics VoodooRaster::render_diagnostics() const{
    const auto state=raster_work::diagnostics(impl_->work_queue);
    return {state.queued_units,state.serial_flushes,state.parallel_flushes,state.unsafe_serial_flushes,state.threads,state.anisotropy};
}
void VoodooRaster::complete_swap(u32 command,u32 elapsed_vblanks){
    setup_math::ScopedDeviceEnvironment environment;impl_->swap_pixels(command,elapsed_vblanks);
    if(const auto hook=gdl::hud_overlay::raster_swap_hook)hook();   // HD HUD overlay: the drawn frame is on screen
}
uint8_t VoodooRaster::displayed_buffer() const{return u8(impl_->m_frontbuf);}
uint32_t VoodooRaster::register_value(unsigned bank,uint8_t index) const{
    if(bank>2)unsupported("invalid register bank");return bank==0?impl_->m_reg.read(index):impl_->m_tmu[bank-1].regs().read(index);
}
std::array<int64_t,9> VoodooRaster::setup_parameters(unsigned bank) const{
    if(bank>2)unsupported("invalid setup register bank");
    const auto& r=bank==0?impl_->m_reg:impl_->m_tmu[bank-1].regs();
    return {r.start_s(),r.start_t(),r.start_w(),r.ds_dx(),r.dt_dx(),r.dw_dx(),r.ds_dy(),r.dt_dy(),r.dw_dy()};
}
uint32_t VoodooRaster::setup_vertex_count() const{return impl_->m_sverts;}
void VoodooRaster::set_device_register(uint8_t index,uint32_t value,bool recompute_layout){
    flush();auto& p=*impl_;p.m_reg.write(index,value);
    if(recompute_layout&&(index==voodoo_regs::reg_fbiInit1||index==voodoo_regs::reg_fbiInit2||index==voodoo_regs::reg_fbiInit5||index==voodoo_regs::reg_fbiInit6))p.recompute_video_memory();
    if(recompute_layout&&index==voodoo_regs::reg_fbiInit3)p.m_renderer->set_yorigin(p.m_reg.fbi_init3().yorigin_subtract());
}
std::span<uint8_t> VoodooRaster::framebuffer_storage(){return impl_->fb;}
std::span<const uint8_t> VoodooRaster::texture_storage(unsigned tmu) const{if(tmu>1)unsupported("invalid TMU index");return impl_->tex[tmu];}
std::vector<uint16_t> VoodooRaster::read_surface(Surface which,u32 x,u32 y,u32 width,u32 height){
    flush();auto& p=*impl_;u32 offset=which==Surface::auxiliary?p.m_auxoffs:p.m_rgboffs[which==Surface::front?p.m_frontbuf:p.m_backbuf];
    p.check_region(offset,x,y,width,height);std::vector<u16> result(size_t(width)*height);
    for(u32 row=0;row<height;++row)std::memcpy(result.data()+size_t(row)*width,p.fb.data()+offset+2*((u64(y)+row)*p.m_renderer->rowpixels()+x),width*2);
    return result;
}
const std::vector<uint8_t>& VoodooRaster::framebuffer_bytes(){flush();return impl_->fb;}
void VoodooRaster::state(gdl::StateArchive& ar) {
    flush();auto& p=*impl_;voodoo::save_proxy proxy(ar);
    // The pixel statistics the game reads (fbiPixelsIn .. fbiPixelsOut) are the registers plus counts still held per
    // render thread. Those are not saved: fold them into the registers before a save, and drop this PC's own before
    // a load, or the PC that loads a state reports other counts than the PC that made it (an online party's guests
    // against their host: the game keeps what it reads).
    p.update_statistics(!ar.reading());
    p.m_reg.register_save(proxy);for(auto& t:p.m_tmu)t.register_save(proxy);
    p.m_renderer->register_save(proxy);
    // Keep framebuffer/texture allocations stable: FIFOs and TMUs borrow them.
    ar.bytes(p.fb.data(),p.fb.size());for(auto& t:p.tex)ar.bytes(t.data(),t.size());
    ar(p.m_fbmask,p.m_chipmask,p.m_rgboffs,p.m_auxoffs,p.m_frontbuf,p.m_backbuf,p.m_lfb_stride,
       p.m_svert,p.m_sverts,p.m_lfb_stats,p.draw_count,p.swap_count);
    if(p.m_frontbuf<0||p.m_frontbuf>2||p.m_backbuf<0||p.m_backbuf>2)throw std::runtime_error("invalid framebuffer checkpoint");
    // The pinned LFB ports shift by m_lfb_stride and mask with m_fbmask; buffer
    // offsets are either absent or clamped inside framebuffer memory.
    if(p.m_fbmask!=fb_bytes-1||p.m_lfb_stride<1||p.m_lfb_stride>11||
       std::any_of(std::begin(p.m_rgboffs),std::end(p.m_rgboffs),[](u32 o){return o!=~0u&&o>=fb_bytes;})||
       (p.m_auxoffs!=~0u&&p.m_auxoffs>=fb_bytes))
        throw std::runtime_error("invalid framebuffer checkpoint");
    if(ar.reading()){for(auto& t:p.m_tmu)t.post_load();++p.m_renderer->tmu_tex_gen[0];++p.m_renderer->tmu_tex_gen[1];++p.texture_writes;p.m_video_changed=true;}
}
std::vector<uint32_t> VoodooRaster::gpu_checkpoint() {
    static_assert(sizeof(rgb_t)==4&&sizeof(setup_vertex)==14*sizeof(float));
    flush();auto& p=*impl_;std::vector<uint8_t> bytes;gdl::StateArchive ar(bytes);
    for(unsigned bank=0;bank<3;++bank) {
        std::array<uint32_t,256> regs{};
        for(unsigned i=0;i<256;++i)regs[i]=register_value(bank,uint8_t(i));
        auto gradients=setup_parameters(bank);ar(regs,gradients);
    }
    for(auto& t:p.m_tmu) {
        std::vector<uint8_t> saved;gdl::StateArchive capture(saved);voodoo::save_proxy proxy(capture);t.register_save(proxy);
        constexpr size_t palette_bytes=2*256*4;
        if(saved.size()<palette_bytes)throw std::runtime_error("invalid TMU checkpoint");
        ar.bytes(saved.data()+saved.size()-palette_bytes,palette_bytes);
    }
    voodoo::save_proxy proxy(ar);p.m_renderer->register_save(proxy);
    ar(p.m_svert,p.m_sverts);
    for(auto& t:p.tex)ar.bytes(t.data(),t.size());
    ar.bytes(p.fb.data(),p.fb.size());
    const auto layout=device_layout();auto colors=layout.color_offsets;auto aux=layout.auxiliary;
    ar(colors,aux);
    bytes.resize((bytes.size()+3)&~size_t(3));
    std::vector<uint32_t> words(bytes.size()/4);std::memcpy(words.data(),bytes.data(),bytes.size());return words;
}
uint64_t VoodooRaster::draws() const{return impl_->draw_count;}
uint64_t VoodooRaster::swaps() const{return impl_->swap_count;}
}
