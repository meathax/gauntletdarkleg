// SPDX-License-Identifier: BSD-3-Clause
// Direct3D 12 backend for the offline Voodoo2 GPU prototype.
//
// Orientation: the render target stores framebuffer row r at target row
// (H-1-r). The game draws everything with fbzMode y-origin set
// (row = yorigin - y), so its vertex y maps to the target by an integer
// translation and the Voodoo top-left fill rule is reproduced exactly.
#define WIDL_EXPLICIT_AGGREGATE_RETURNS
#define NOMINMAX
#include <windows.h>
#include <d3d12.h>
#include <dxgi1_6.h>
#include <d3dcompiler.h>
#undef DrawState   // winuser.h macro
#include "d3d12_backend.h"
#include "gpu_context.h"
#include "voodoo_shader.h"
#include "../user_data_path.h"
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <chrono>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <sstream>
#include <stdexcept>
#include <unordered_map>

namespace gdl::gpu {
namespace {
template<class T> class Com {
public:
    Com()=default;
    Com(const Com& o):p_(o.p_){if(p_)p_->AddRef();}
    Com(Com&& o) noexcept:p_(o.p_){o.p_=nullptr;}
    ~Com(){reset();}
    Com& operator=(Com o){std::swap(p_,o.p_);return *this;}
    void reset(){if(p_){p_->Release();p_=nullptr;}}
    T* get() const {return p_;}
    T* operator->() const {return p_;}
    T** put(){reset();return &p_;}
    explicit operator bool() const {return p_!=nullptr;}
private:
    T* p_=nullptr;
};
void check(HRESULT hr,const char* what) {
    if(FAILED(hr)) {
        char text[160];std::snprintf(text,sizeof text,"D3D12: %s failed (0x%08lx)",what,(unsigned long)hr);
        throw std::runtime_error(text);
    }
}
struct DrawConstants {
    uint32_t fbzcp,fogmode,alphamode,fbzmode;
    uint32_t texmode0,texmode1,tlod0,tlod1;
    uint32_t tdetail0,tdetail1,color0,color1;
    uint32_t fogcolor,zacolor,chromakey,chromarange;
    uint32_t stipple,flags,yorigin,scale;
    float rt_w,rt_h,ymul,yadd;
    uint32_t wmask0,hmask0,wmask1,hmask1;
    float two32,inv_two32,inv_two24,c256;
    uint32_t miplevel0,miplevel1,reserved0,reserved1;
    uint32_t fog[64];
};
constexpr uint32_t constants_stride=512;
static_assert(sizeof(DrawConstants)<=constants_stride);
constexpr uint32_t flag_tex0=1,flag_tex1=2,flag_tmu_config=4,flag_raw=8,flag_exact=16,flag_fill=32,flag_float_depth=64;
constexpr size_t max_vertices=3u<<18,max_ops=16384,max_textures=16384;
struct GpuVertex { float x,y; uint32_t tri; };
constexpr unsigned context_count=3;
constexpr uint64_t staging_bytes=uint64_t(48)<<20;
struct LatchConstants { uint32_t clut[32]; uint32_t flags,yorigin,scale,height; };
constexpr DXGI_FORMAT color_format=DXGI_FORMAT_R8G8B8A8_UNORM;

D3D12_HEAP_PROPERTIES heap(D3D12_HEAP_TYPE type){D3D12_HEAP_PROPERTIES h{};h.Type=type;return h;}
D3D12_RESOURCE_DESC buffer_desc(uint64_t size) {
    D3D12_RESOURCE_DESC d{};
    d.Dimension=D3D12_RESOURCE_DIMENSION_BUFFER;d.Width=size;d.Height=1;d.DepthOrArraySize=1;d.MipLevels=1;
    d.SampleDesc.Count=1;d.Layout=D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    return d;
}
D3D12_RESOURCE_BARRIER transition(ID3D12Resource* r,D3D12_RESOURCE_STATES from,D3D12_RESOURCE_STATES to) {
    D3D12_RESOURCE_BARRIER b{};
    b.Type=D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;b.Transition.pResource=r;
    b.Transition.Subresource=D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;b.Transition.StateBefore=from;b.Transition.StateAfter=to;
    return b;
}

class D3D12Backend final : public GpuBackend {
public:
    D3D12Backend(unsigned scale,bool warp,bool exact):scale_(scale),exact_(exact) {
        // Above 1x (and outside the bit-exact mode) depth is kept as a float:
        // the same W scale and bias units as the 16-bit hardware value, without
        // its quantisation. GDL_RENDER_DEPTH=16 keeps the 16-bit buffer.
        const char* depth_bits=std::getenv("GDL_RENDER_DEPTH");
        float_depth_=scale>1&&!exact&&!(depth_bits&&std::strcmp(depth_bits,"16")==0);
        depth_format_=float_depth_?DXGI_FORMAT_D32_FLOAT:DXGI_FORMAT_D16_UNORM;
        // The port's one device and queue (gpu_context.h), shared with the
        // presenter; the offline tool's WARP option gets a private device.
        {
            GpuContext local;
            if(warp)local=create_private_context(true);
            const GpuContext& context=warp?local:shared_context();
            shared_=!warp;
            adapter_name_=context.adapter_name;
            *device_.put()=context.device;*queue_.put()=context.queue;
            if(!warp){context.device->AddRef();context.queue->AddRef();}
            else{context.factory->Release();context.adapter->Release();}
        }
        for(auto& a:publish_allocators_)
            check(device_->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT,__uuidof(ID3D12CommandAllocator),reinterpret_cast<void**>(a.put())),"CreateCommandAllocator");
        check(device_->CreateCommandList(0,D3D12_COMMAND_LIST_TYPE_DIRECT,publish_allocators_[0].get(),nullptr,__uuidof(ID3D12GraphicsCommandList),reinterpret_cast<void**>(publish_list_.put())),"CreateCommandList");
        check(publish_list_->Close(),"Close");
        auto make_allocator=[&](Com<ID3D12CommandAllocator>& a) {
            check(device_->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT,__uuidof(ID3D12CommandAllocator),reinterpret_cast<void**>(a.put())),"CreateCommandAllocator");
        };
        make_allocator(immediate_allocator_);
        for(auto& c:contexts_){make_allocator(c.upload_allocator);make_allocator(c.draw_allocator);}
        check(device_->CreateCommandList(0,D3D12_COMMAND_LIST_TYPE_DIRECT,immediate_allocator_.get(),nullptr,__uuidof(ID3D12GraphicsCommandList),reinterpret_cast<void**>(list_.put())),"CreateCommandList");
        check(list_->Close(),"Close");
        check(device_->CreateCommandList(0,D3D12_COMMAND_LIST_TYPE_DIRECT,contexts_[0].upload_allocator.get(),nullptr,__uuidof(ID3D12GraphicsCommandList),reinterpret_cast<void**>(upload_list_.put())),"CreateCommandList");
        check(upload_list_->Close(),"Close");
        check(device_->CreateFence(0,D3D12_FENCE_FLAG_NONE,__uuidof(ID3D12Fence),reinterpret_cast<void**>(fence_.put())),"CreateFence");
        event_.h=CreateEventW(nullptr,FALSE,FALSE,nullptr);
        if(!event_.h)throw std::runtime_error("D3D12: CreateEvent failed");

        D3D12_DESCRIPTOR_HEAP_DESC rtv{};rtv.Type=D3D12_DESCRIPTOR_HEAP_TYPE_RTV;rtv.NumDescriptors=4;
        check(device_->CreateDescriptorHeap(&rtv,__uuidof(ID3D12DescriptorHeap),reinterpret_cast<void**>(rtv_heap_.put())),"RTV heap");
        D3D12_DESCRIPTOR_HEAP_DESC dsv{};dsv.Type=D3D12_DESCRIPTOR_HEAP_TYPE_DSV;dsv.NumDescriptors=1;
        check(device_->CreateDescriptorHeap(&dsv,__uuidof(ID3D12DescriptorHeap),reinterpret_cast<void**>(dsv_heap_.put())),"DSV heap");
        D3D12_DESCRIPTOR_HEAP_DESC srv{};srv.Type=D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;srv.NumDescriptors=UINT(max_textures);
        srv.Flags=D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
        check(device_->CreateDescriptorHeap(&srv,__uuidof(ID3D12DescriptorHeap),reinterpret_cast<void**>(srv_heap_.put())),"SRV heap");
        rtv_size_=device_->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
        srv_size_=device_->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);

        create_pipeline_layout();
        for(auto& c:contexts_) {
            c.vertex=create_upload(max_vertices*sizeof(GpuVertex),&c.vertex_map);
            c.plane=create_upload((max_vertices/3)*sizeof(TriPlanes),&c.plane_map);
            c.constant=create_upload(max_ops*constants_stride,&c.constant_map);
            c.staging=create_upload(staging_bytes,&c.staging_map);
        }
        planes_.reserve(max_vertices/3);
        open_context();
        vertices_.reserve(max_vertices);
        // slot 0: 1x1 texture bound when a unit is not in the pipeline
        DecodedTexture blank;blank.width=blank.height=1;
        blank.first_lod=blank.last_lod=0;
        for(auto& level:blank.level)level.assign(1,0);
        define_texture(0,std::move(blank));
    }
    ~D3D12Backend() override {
        try{wait_for(fence_value_);}catch(...){}
    }

    void reset() override {sync();}

    void set_dimensions(uint32_t width,uint32_t height) override {
        if(!width||!height||(width==width_&&height==height_))return;
        sync();
        width_=width;height_=height;
        D3D12_RESOURCE_DESC d{};
        d.Dimension=D3D12_RESOURCE_DIMENSION_TEXTURE2D;d.Width=uint64_t(width)*scale_;d.Height=height*scale_;
        d.DepthOrArraySize=1;d.MipLevels=1;d.SampleDesc.Count=1;
        const auto props=heap(D3D12_HEAP_TYPE_DEFAULT);
        D3D12_CPU_DESCRIPTOR_HANDLE rtv=rtv_heap_->GetCPUDescriptorHandleForHeapStart();
        for(unsigned i=0;i<3;++i) {
            d.Format=color_format;d.Flags=D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
            D3D12_CLEAR_VALUE clear{};clear.Format=color_format;
            check(device_->CreateCommittedResource(&props,D3D12_HEAP_FLAG_NONE,&d,D3D12_RESOURCE_STATE_RENDER_TARGET,&clear,
                __uuidof(ID3D12Resource),reinterpret_cast<void**>(color_[i].put())),"colour target");
            device_->CreateRenderTargetView(color_[i].get(),nullptr,rtv);
            rtv.ptr+=rtv_size_;
        }
        d.Format=depth_format_;d.Flags=D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL;
        D3D12_CLEAR_VALUE clear{};clear.Format=depth_format_;clear.DepthStencil.Depth=0.0f;
        check(device_->CreateCommittedResource(&props,D3D12_HEAP_FLAG_NONE,&d,D3D12_RESOURCE_STATE_DEPTH_WRITE,&clear,
            __uuidof(ID3D12Resource),reinterpret_cast<void**>(depth_.put())),"depth target");
        device_->CreateDepthStencilView(depth_.get(),nullptr,dsv_heap_->GetCPUDescriptorHandleForHeapStart());
        d.Format=color_format;d.Flags=D3D12_RESOURCE_FLAG_NONE;
        check(device_->CreateCommittedResource(&props,D3D12_HEAP_FLAG_NONE,&d,D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE,nullptr,
            __uuidof(ID3D12Resource),reinterpret_cast<void**>(dst_copy_.put())),"destination copy");
        // scanout image (display row order) and shader views of the colour targets for the scanout pass
        d.Flags=D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
        {
            D3D12_CLEAR_VALUE scanout_clear{};scanout_clear.Format=color_format;
            check(device_->CreateCommittedResource(&props,D3D12_HEAP_FLAG_NONE,&d,D3D12_RESOURCE_STATE_RENDER_TARGET,&scanout_clear,
                __uuidof(ID3D12Resource),reinterpret_cast<void**>(scanout_.put())),"scanout target");
            D3D12_CPU_DESCRIPTOR_HANDLE scanout_rtv=rtv_heap_->GetCPUDescriptorHandleForHeapStart();
            scanout_rtv.ptr+=3*size_t(rtv_size_);
            device_->CreateRenderTargetView(scanout_.get(),nullptr,scanout_rtv);
            for(unsigned i=0;i<3;++i) {
                D3D12_CPU_DESCRIPTOR_HANDLE view=srv_heap_->GetCPUDescriptorHandleForHeapStart();
                view.ptr+=size_t(max_textures-2-i)*srv_size_;
                device_->CreateShaderResourceView(color_[i].get(),nullptr,view);
            }
        }
        d.Flags=D3D12_RESOURCE_FLAG_NONE;
        D3D12_CPU_DESCRIPTOR_HANDLE copy_srv=srv_heap_->GetCPUDescriptorHandleForHeapStart();
        copy_srv.ptr+=size_t(max_textures-1)*srv_size_;
        device_->CreateShaderResourceView(dst_copy_.get(),nullptr,copy_srv);
        D3D12_RESOURCE_DESC cd=color_[0]->GetDesc();
        UINT64 total=0;
        device_->GetCopyableFootprints(&cd,0,1,0,&readback_footprint_,nullptr,nullptr,&total);
        const auto rb=heap(D3D12_HEAP_TYPE_READBACK);
        const auto bd=buffer_desc(total);
        check(device_->CreateCommittedResource(&rb,D3D12_HEAP_FLAG_NONE,&bd,D3D12_RESOURCE_STATE_COPY_DEST,nullptr,
            __uuidof(ID3D12Resource),reinterpret_cast<void**>(readback_.put())),"readback buffer");
        // Power-on framebuffer memory is zero: black colour, depth 0.
        begin_immediate();
        const float black[4]={0,0,0,0};
        {
            D3D12_CPU_DESCRIPTOR_HANDLE scanout_rtv=rtv_heap_->GetCPUDescriptorHandleForHeapStart();
            scanout_rtv.ptr+=3*size_t(rtv_size_);
            const float opaque_black[4]={0,0,0,1};
            list_->ClearRenderTargetView(scanout_rtv,opaque_black,0,nullptr);
        }
        rtv=rtv_heap_->GetCPUDescriptorHandleForHeapStart();
        for(unsigned i=0;i<3;++i){list_->ClearRenderTargetView(rtv,black,0,nullptr);rtv.ptr+=rtv_size_;}
        list_->ClearDepthStencilView(dsv_heap_->GetCPUDescriptorHandleForHeapStart(),D3D12_CLEAR_FLAG_DEPTH,0.0f,0,0,nullptr);
        end_immediate();
        ++target_recreations_;
    }

    bool has_texture(uint64_t hash) override {return textures_.count(hash)!=0;}

    // Texture memory. A committed resource per game texture cost about 0.33 ms each in the display driver (its own
    // kernel allocation): a level's first frame defines 600-900 of them, 230-270 ms during which the game's first
    // picture after a restored boot checkpoint (and after any level load) waited (measured 2026-12-02, RTX 4090,
    // driver 621.40). Textures are now placed in 16 MiB heaps, one after the other; they are never freed one by one
    // (texture_resources_ only grows), so offsets are not reused. Small textures take 4 KiB placement where the
    // device allows it, 64 KiB otherwise. A texture that does not fit, or a refusal, falls back to a committed one.
    // GDL_VOODOO_PLACED_TEXTURES=0: committed resources as before.
    void create_texture_resource(D3D12_RESOURCE_DESC& d,Com<ID3D12Resource>& texture) {
        constexpr uint64_t heap_bytes=16u<<20;
        static const bool placed=[]{const char* v=std::getenv("GDL_VOODOO_PLACED_TEXTURES");return !(v&&v[0]=='0');}();
        if(placed) {
            const uint64_t shape=(uint64_t(d.Width)<<24)^(uint64_t(d.Height)<<8)^d.MipLevels;
            auto found=texture_allocations_.find(shape);
            if(found==texture_allocations_.end()) {
                TextureAllocation a;
                D3D12_RESOURCE_DESC small=d;small.Alignment=D3D12_SMALL_RESOURCE_PLACEMENT_ALIGNMENT;
                a.info=device_->GetResourceAllocationInfo(0,1,&small);
                a.small=a.info.SizeInBytes!=UINT64_MAX&&a.info.SizeInBytes&&a.info.Alignment==D3D12_SMALL_RESOURCE_PLACEMENT_ALIGNMENT;
                if(!a.small)a.info=device_->GetResourceAllocationInfo(0,1,&d);
                found=texture_allocations_.emplace(shape,a).first;
            }
            const TextureAllocation& a=found->second;
            if(a.info.Alignment&&a.info.SizeInBytes&&a.info.SizeInBytes!=UINT64_MAX&&a.info.SizeInBytes<=heap_bytes/2) {
                uint64_t offset=(texture_heap_used_+a.info.Alignment-1)&~(a.info.Alignment-1);
                if(texture_heaps_.empty()||offset+a.info.SizeInBytes>heap_bytes) {
                    D3D12_HEAP_DESC hd{};
                    hd.SizeInBytes=heap_bytes;hd.Properties=heap(D3D12_HEAP_TYPE_DEFAULT);
                    hd.Flags=D3D12_HEAP_FLAG_ALLOW_ONLY_NON_RT_DS_TEXTURES;
                    Com<ID3D12Heap> next;
                    if(SUCCEEDED(device_->CreateHeap(&hd,__uuidof(ID3D12Heap),reinterpret_cast<void**>(next.put())))){texture_heaps_.push_back(std::move(next));offset=0;}
                    else offset=heap_bytes;   // no heap: committed below
                }
                if(!texture_heaps_.empty()&&offset+a.info.SizeInBytes<=heap_bytes) {
                    D3D12_RESOURCE_DESC pd=d;pd.Alignment=a.small?D3D12_SMALL_RESOURCE_PLACEMENT_ALIGNMENT:0;
                    if(SUCCEEDED(device_->CreatePlacedResource(texture_heaps_.back().get(),offset,&pd,D3D12_RESOURCE_STATE_COPY_DEST,nullptr,
                        __uuidof(ID3D12Resource),reinterpret_cast<void**>(texture.put())))){texture_heap_used_=offset+a.info.SizeInBytes;return;}
                    texture.reset();
                }
            }
        }
        const auto props=heap(D3D12_HEAP_TYPE_DEFAULT);
        check(device_->CreateCommittedResource(&props,D3D12_HEAP_FLAG_NONE,&d,D3D12_RESOURCE_STATE_COPY_DEST,nullptr,
            __uuidof(ID3D12Resource),reinterpret_cast<void**>(texture.put())),"texture");
    }
    void define_texture(uint64_t hash,DecodedTexture&& t) override {
        if(textures_.count(hash))return;
        if(texture_resources_.size()>=max_textures-5)throw std::runtime_error("D3D12: texture descriptor heap exhausted");
        // Only the levels the sampler can reach are stored; the shader subtracts first_lod.
        const uint32_t first=std::min(t.first_lod,8u),last=std::min(std::max(t.last_lod,first),8u);
        D3D12_RESOURCE_DESC d{};
        d.Dimension=D3D12_RESOURCE_DIMENSION_TEXTURE2D;
        d.Width=std::max(1u,t.width>>first);d.Height=std::max(1u,t.height>>first);d.DepthOrArraySize=1;
        UINT chain=1;
        while((std::max<uint64_t>(d.Width,d.Height)>>chain)!=0)++chain;
        const UINT levels=std::min<UINT>(last-first+1,chain);
        d.MipLevels=UINT16(levels);d.Format=color_format;d.SampleDesc.Count=1;
        Com<ID3D12Resource> texture;
        create_texture_resource(d,texture);
        std::vector<D3D12_PLACED_SUBRESOURCE_FOOTPRINT> footprints(levels);
        UINT64 total=0;
        device_->GetCopyableFootprints(&d,0,levels,0,footprints.data(),nullptr,nullptr,&total);
        // The upload rides in this context's staging buffer and its own command
        // list, executed before the draws of the same flush. No GPU wait.
        staging_used_=(staging_used_+511)&~uint64_t(511);
        if(total>staging_bytes)throw std::runtime_error("D3D12: texture upload larger than the staging buffer");
        if(staging_used_+total>staging_bytes){flush();staging_used_=0;}
        Context& c=contexts_[current_];
        for(UINT level=0;level<levels;++level) {
            const uint32_t w=std::max(1u,t.width>>(first+level)),h=std::max(1u,t.height>>(first+level));
            const auto& src=t.level[first+level];
            for(uint32_t y=0;y<h;++y) {
                uint8_t* dst=c.staging_map+staging_used_+footprints[level].Offset+size_t(y)*footprints[level].Footprint.RowPitch;
                if(src.size()>=size_t(w)*h)std::memcpy(dst,src.data()+size_t(y)*w,size_t(w)*4);
                else std::memset(dst,0,size_t(w)*4);
            }
            D3D12_TEXTURE_COPY_LOCATION dst{};dst.pResource=texture.get();dst.Type=D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;dst.SubresourceIndex=level;
            D3D12_TEXTURE_COPY_LOCATION src_location{};src_location.pResource=c.staging.get();src_location.Type=D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
            src_location.PlacedFootprint=footprints[level];src_location.PlacedFootprint.Offset+=staging_used_;
            upload_list_->CopyTextureRegion(&dst,0,0,0,&src_location,nullptr);
        }
        const auto barrier=transition(texture.get(),D3D12_RESOURCE_STATE_COPY_DEST,D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
        upload_list_->ResourceBarrier(1,&barrier);
        staging_used_+=total;uploads_pending_=true;
        const uint32_t slot=uint32_t(texture_resources_.size());
        D3D12_CPU_DESCRIPTOR_HANDLE handle=srv_heap_->GetCPUDescriptorHandleForHeapStart();
        handle.ptr+=size_t(slot)*srv_size_;
        device_->CreateShaderResourceView(texture.get(),nullptr,handle);
        texture_resources_.push_back(texture);
        textures_[hash]={slot,first};
        texture_bytes_+=total;
    }

    void set_fog_table(const std::array<uint8_t,64>& blend,const std::array<uint8_t,64>& delta) override {
        for(unsigned i=0;i<64;++i)fog_[i]=uint32_t(blend[i])|(uint32_t(delta[i])<<8);
    }

    void triangle(const DrawState& s,const TriangleSetup& t) override {
        if(!width_)return;
        if(!(s.fbzmode&((1u<<9)|(1u<<10)))){++skipped_masked_;return;}
        if(vertices_.size()+3>max_vertices||ops_.size()>=max_ops)flush();
        if(ops_.empty()||ops_.back().kind!=Op::draw||!same_state(s)) {
            Op op;
            op.kind=Op::draw;op.first=uint32_t(vertices_.size());op.count=0;op.target=s.target;
            fill_constants(op.constants,s);
            const bool flip=(s.fbzmode>>17)&1;
            op.constants.ymul=flip?1.0f:-1.0f;
            op.constants.yadd=flip?float(int32_t(height_)-1-int32_t(s.yorigin)):float(height_);
            for(unsigned unit=0;unit<2;++unit) {
                op.srv[unit]=0;
                if(!(s.tex_present&(1u<<unit)))continue;
                const auto found=textures_.find(s.tex[unit].hash);
                if(found==textures_.end()) {
                    // never defined (a caller bug): skip this triangle instead of failing the whole renderer
                    if(!missing_texture_logged_){missing_texture_logged_=true;std::fprintf(stderr,"D3D12: triangle skipped, texture %016llx was never defined\n",(unsigned long long)s.tex[unit].hash);}
                    ++skipped_masked_;return;
                }
                const auto& entry=found->second;
                op.srv[unit]=entry.slot;
                (unit?op.constants.miplevel1:op.constants.miplevel0)=entry.first_lod;
            }
            op.pso=pso_key(s.fbzmode,exact_?0:s.alphamode,false);
            op.per_triangle_copy=exact_&&((s.alphamode>>4)&1)&&((s.fbzmode>>9)&1);
            op.scissor=scissor_for(s);
            ops_.push_back(op);
            last_state_=s;++batches_;
        }
        const uint32_t index=uint32_t(planes_.size());
        planes_.push_back(t.planes);
        for(unsigned k=0;k<3;++k)vertices_.push_back({t.x[k],t.y[k],index});
        ops_.back().count+=3;++triangles_;
    }

    void fastfill(const DrawState& s,uint32_t left,uint32_t right,uint32_t top,uint32_t bottom) override {
        if(!width_)return;
        right=std::min(right,width_);bottom=std::min(bottom,height_);
        if(left>=right||top>=bottom)return;
        if(exact_) {
            // Dithered fill through the pixel shader so the stored RGB565 pattern matches.
            if(vertices_.size()+6>max_vertices||ops_.size()>=max_ops)flush();
            Op op;
            op.kind=Op::draw;op.first=uint32_t(vertices_.size());op.count=6;op.target=s.target;
            fill_constants(op.constants,s);
            op.constants.flags=flag_fill|flag_exact;op.constants.ymul=1.0f;op.constants.yadd=0.0f;
            op.srv[0]=op.srv[1]=0;
            op.pso=pso_key((s.fbzmode&~((1u<<4)|(7u<<5)))|(7u<<5),0,false);   // no depth test, masks as programmed
            op.scissor={0,0,LONG(width_*scale_),LONG(height_*scale_)};
            const float x0=float(left),x1=float(right),y0=float(height_-bottom),y1=float(height_-top);
            const uint32_t index=uint32_t(planes_.size());
            planes_.emplace_back();
            const float quad[6][2]={{x0,y0},{x1,y0},{x0,y1},{x0,y1},{x1,y0},{x1,y1}};
            for(const auto& q:quad)vertices_.push_back({q[0],q[1],index});
            ops_.push_back(op);last_state_valid_=false;++fastfills_;
            return;
        }
        if(ops_.size()>=max_ops)flush();
        Op op;
        op.kind=Op::clear;op.target=s.target;
        op.clear_color=(s.fbzmode>>9)&1;op.clear_depth=(s.fbzmode>>10)&1;
        const uint32_t tag=((s.fbzmode>>8)&1)|(((s.fbzmode>>11)&1)<<1)|((((s.fbzmode>>17)&1)&&((s.fbzmode>>8)&1))?4u:0u);
        op.color[0]=float((s.color1>>16)&255)/255.0f;op.color[1]=float((s.color1>>8)&255)/255.0f;
        op.color[2]=float(s.color1&255)/255.0f;op.color[3]=float(tag)/255.0f;
        op.depth=float(s.zacolor&0xffff)/65535.0f;
        op.scissor.left=LONG(left*scale_);op.scissor.right=LONG(right*scale_);
        op.scissor.top=LONG((height_-bottom)*scale_);op.scissor.bottom=LONG((height_-top)*scale_);
        ops_.push_back(op);++fastfills_;
    }

    void lfb_raw(uint32_t target,uint32_t fbzmode,const LfbPixel* pixels,size_t count) override {
        if(!width_)return;
        for(size_t at=0;at<count;) {
            if(vertices_.size()+6>max_vertices||ops_.size()>=max_ops)flush();
            Op op;
            op.kind=Op::draw;op.first=uint32_t(vertices_.size());op.count=0;op.target=target;
            DrawState s;s.fbzmode=fbzmode;
            fill_constants(op.constants,s);
            op.constants.flags=flag_raw|(exact_?flag_exact:0);op.constants.ymul=1.0f;op.constants.yadd=0.0f;
            op.srv[0]=op.srv[1]=0;
            op.pso=pso_key(0,0,true);
            op.scissor={0,0,LONG(width_*scale_),LONG(height_*scale_)};
            for(;at<count&&vertices_.size()+6<=max_vertices;++at) {
                const LfbPixel& p=pixels[at];
                if(!p.has_rgb){++lfb_depth_only_;continue;}
                if(p.x>=width_||p.y>=height_){++lfb_outside_;continue;}
                const float x0=float(p.x),x1=float(p.x+1),y0=float(height_-1-p.y),y1=y0+1.0f;
                const uint32_t index=uint32_t(planes_.size());
                TriPlanes planes;
                planes.c[0][0]=int32_t((p.rgba>>16)&255)<<12;planes.c[1][0]=int32_t((p.rgba>>8)&255)<<12;
                planes.c[2][0]=int32_t(p.rgba&255)<<12;planes.c[3][0]=int32_t(p.rgba>>24)<<12;
                planes.c[4][0]=int32_t(p.depth)<<12;
                planes_.push_back(planes);
                const float quad[6][2]={{x0,y0},{x1,y0},{x0,y1},{x0,y1},{x1,y0},{x1,y1}};
                for(const auto& q:quad)vertices_.push_back({q[0],q[1],index});
                op.count+=6;++lfb_pixels_;
            }
            if(op.count)ops_.push_back(op);
            last_state_valid_=false;
        }
    }

    void lfb_pipeline(const DrawState&,uint32_t,const LfbPixel*,size_t count) override {
        // Not used by the game in the captured replay (census: 0 pixels).
        lfb_pipeline_unsupported_+=count;
    }

    std::vector<uint32_t> read_color(uint32_t index) override {
        if(!width_||index>2)return {};
        begin_immediate();
        auto barrier=transition(color_[index].get(),D3D12_RESOURCE_STATE_RENDER_TARGET,D3D12_RESOURCE_STATE_COPY_SOURCE);
        list_->ResourceBarrier(1,&barrier);
        D3D12_TEXTURE_COPY_LOCATION dst{};dst.pResource=readback_.get();dst.Type=D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;dst.PlacedFootprint=readback_footprint_;
        D3D12_TEXTURE_COPY_LOCATION src{};src.pResource=color_[index].get();src.Type=D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        list_->CopyTextureRegion(&dst,0,0,0,&src,nullptr);
        barrier=transition(color_[index].get(),D3D12_RESOURCE_STATE_COPY_SOURCE,D3D12_RESOURCE_STATE_RENDER_TARGET);
        list_->ResourceBarrier(1,&barrier);
        end_immediate();
        const uint32_t w=width_*scale_,h=height_*scale_;
        std::vector<uint32_t> result(size_t(w)*h);
        uint8_t* mapped=nullptr;
        D3D12_RANGE range{0,SIZE_T(readback_footprint_.Footprint.RowPitch)*h};
        check(readback_->Map(0,&range,reinterpret_cast<void**>(&mapped)),"Map readback");
        for(uint32_t row=0;row<h;++row)   // framebuffer row order: flip
            std::memcpy(result.data()+size_t(row)*w,mapped+size_t(h-1-row)*readback_footprint_.Footprint.RowPitch,size_t(w)*4);
        D3D12_RANGE none{0,0};
        readback_->Unmap(0,&none);
        ++readbacks_;
        return result;
    }

    void latch_scanout(uint32_t front,uint32_t first_row,uint32_t last_row,bool blank,const uint8_t* clut128,uint32_t yorigin) override {
        if(!width_||front>2||first_row>last_row||first_row>=height_)return;
        if(ops_.size()>=max_ops)flush();
        Op op;
        op.kind=Op::latch;op.target=front;
        LatchConstants latch{};
        if(clut128)std::memcpy(latch.clut,clut128,128);
        latch.flags=(blank?1u:0u)|(clut128?2u:0u);latch.yorigin=yorigin;latch.scale=scale_;latch.height=height_;
        std::memcpy(&op.constants,&latch,sizeof latch);
        op.scissor={0,LONG(first_row*scale_),LONG(width_*scale_),LONG(std::min(last_row+1,height_)*scale_)};
        ops_.push_back(op);last_state_valid_=false;++latches_;
    }

    void read_scanout(uint32_t width,uint32_t height,std::vector<uint32_t>& rgba) override {
        const uint32_t w=std::min(width,width_)*scale_,h=std::min(height,height_)*scale_;
        rgba.resize(size_t(width)*scale_*height*scale_);
        if(!w||!h){std::fill(rgba.begin(),rgba.end(),0xff000000u);return;}
        begin_immediate();
        auto barrier=transition(scanout_.get(),D3D12_RESOURCE_STATE_RENDER_TARGET,D3D12_RESOURCE_STATE_COPY_SOURCE);
        list_->ResourceBarrier(1,&barrier);
        D3D12_TEXTURE_COPY_LOCATION dst{};dst.pResource=readback_.get();dst.Type=D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;dst.PlacedFootprint=readback_footprint_;
        D3D12_TEXTURE_COPY_LOCATION src{};src.pResource=scanout_.get();src.Type=D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        const D3D12_BOX box{0,0,0,w,h,1};
        list_->CopyTextureRegion(&dst,0,0,0,&src,&box);
        barrier=transition(scanout_.get(),D3D12_RESOURCE_STATE_COPY_SOURCE,D3D12_RESOURCE_STATE_RENDER_TARGET);
        list_->ResourceBarrier(1,&barrier);
        end_immediate();
        uint8_t* mapped=nullptr;
        D3D12_RANGE range{0,SIZE_T(readback_footprint_.Footprint.RowPitch)*h};
        check(readback_->Map(0,&range,reinterpret_cast<void**>(&mapped)),"Map readback");
        const size_t out_w=size_t(width)*scale_;
        if(out_w!=w||size_t(height)*scale_!=h)std::fill(rgba.begin(),rgba.end(),0xff000000u);
        if(out_w==w&&readback_footprint_.Footprint.RowPitch==size_t(w)*4)
            std::memcpy(rgba.data(),mapped,size_t(w)*4*h);   // packed rows: one copy, same bytes
        else for(uint32_t row=0;row<h;++row)
            std::memcpy(rgba.data()+size_t(row)*out_w,mapped+size_t(row)*readback_footprint_.Footprint.RowPitch,size_t(w)*4);
        D3D12_RANGE none{0,0};
        readback_->Unmap(0,&none);
        ++readbacks_;
    }
    void publish_scanout(uint32_t width,uint32_t height,uint64_t sequence,uint64_t bus_ticks,uint64_t refresh_attoseconds) override {
        const uint32_t w=std::min(width,width_)*scale_,h=std::min(height,height_)*scale_;
        if(!w||!h||!shared_)return;
        flush();   // everything drawn so far is submitted before the copy
        SourceExchange& exchange=source_exchange();
        struct WriteGuard{SourceExchange& e;bool done=false;~WriteGuard(){if(!done)e.cancel_write();}} write_guard{exchange};   // a throwing check() must not leave the write open
        SourceImage* image=exchange.begin_write(w,h);
        const unsigned slot=publish_next_;publish_next_=(publish_next_+1)%publish_count;
        wait_for(publish_fences_[slot]);
        check(publish_allocators_[slot]->Reset(),"allocator Reset");
        check(publish_list_->Reset(publish_allocators_[slot].get(),nullptr),"list Reset");
        D3D12_RESOURCE_BARRIER before[2]={transition(scanout_.get(),D3D12_RESOURCE_STATE_RENDER_TARGET,D3D12_RESOURCE_STATE_COPY_SOURCE),
            transition(image->texture,D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE,D3D12_RESOURCE_STATE_COPY_DEST)};
        publish_list_->ResourceBarrier(image->shader_resource?2:1,before);
        D3D12_TEXTURE_COPY_LOCATION dst{};dst.pResource=image->texture;dst.Type=D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        D3D12_TEXTURE_COPY_LOCATION src{};src.pResource=scanout_.get();src.Type=D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        const D3D12_BOX box{0,0,0,w,h,1};
        publish_list_->CopyTextureRegion(&dst,0,0,0,&src,&box);
        D3D12_RESOURCE_BARRIER after[2]={transition(scanout_.get(),D3D12_RESOURCE_STATE_COPY_SOURCE,D3D12_RESOURCE_STATE_RENDER_TARGET),
            transition(image->texture,D3D12_RESOURCE_STATE_COPY_DEST,D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE)};
        publish_list_->ResourceBarrier(2,after);
        check(publish_list_->Close(),"list Close");
        ID3D12CommandList* lists[]={publish_list_.get()};
        queue_->ExecuteCommandLists(1,lists);
        check(queue_->Signal(fence_.get(),++fence_value_),"Signal");
        publish_fences_[slot]=fence_value_;
        image->shader_resource=true;
        image->image_width=w;image->image_height=h;image->base_width=width;image->base_height=height;
        image->sequence=sequence;image->bus_ticks=bus_ticks;image->refresh_attoseconds=refresh_attoseconds;
        exchange.end_write(image);write_guard.done=true;
        ++publishes_;
    }
    unsigned scale() const override {return scale_;}

    void finish() override {sync();}
    uint32_t target_width() const override {return width_;}
    uint32_t target_height() const override {return height_;}

    std::string statistics() const override {
        std::ostringstream o;
        o<<"D3D12 adapter=\""<<adapter_name_<<"\" scale="<<scale_<<" target="<<width_*scale_<<"x"<<height_*scale_
         <<" triangles="<<triangles_<<" batches="<<batches_<<" flushes="<<flushes_<<" fastfills="<<fastfills_
         <<" textures="<<texture_resources_.size()-1<<" texture_bytes="<<texture_bytes_<<" pipelines="<<pipelines_.size()
         <<" shader_compile_ms="<<shader_compile_ms_<<" shader_cache_hits="<<shader_cache_hits_<<" readbacks="<<readbacks_<<" publishes="<<publishes_<<" latches="<<latches_<<" gpu_waits="<<gpu_waits_<<" lfb_pixels="<<lfb_pixels_<<" lfb_depth_only_skipped="<<lfb_depth_only_
         <<" lfb_outside="<<lfb_outside_<<" lfb_pipeline_unsupported="<<lfb_pipeline_unsupported_
         <<" float_depth="<<int(float_depth_)<<" exact="<<int(exact_)<<" destination_copies="<<exact_copies_<<" masked_triangles_skipped="<<skipped_masked_<<" target_recreations="<<target_recreations_;
        return o.str();
    }

private:
    struct Op {
        enum Kind{draw,clear,latch} kind=draw;
        DrawConstants constants{};
        uint32_t first=0,count=0,target=0,srv[2]={0,0},pso=0;
        D3D12_RECT scissor{};
        bool clear_color=false,clear_depth=false,per_triangle_copy=false;
        float color[4]={0,0,0,0},depth=0;
    };

    Com<ID3D12Resource> create_upload(uint64_t size,uint8_t** mapped) {
        Com<ID3D12Resource> r;
        const auto props=heap(D3D12_HEAP_TYPE_UPLOAD);
        const auto d=buffer_desc(size);
        check(device_->CreateCommittedResource(&props,D3D12_HEAP_FLAG_NONE,&d,D3D12_RESOURCE_STATE_GENERIC_READ,nullptr,
            __uuidof(ID3D12Resource),reinterpret_cast<void**>(r.put())),"upload buffer");
        check(r->Map(0,nullptr,reinterpret_cast<void**>(mapped)),"Map upload");
        return r;
    }

    void create_pipeline_layout() {
        D3D12_DESCRIPTOR_RANGE range0{};range0.RangeType=D3D12_DESCRIPTOR_RANGE_TYPE_SRV;range0.NumDescriptors=1;range0.BaseShaderRegister=0;
        D3D12_DESCRIPTOR_RANGE range1=range0;range1.BaseShaderRegister=1;
        D3D12_DESCRIPTOR_RANGE range2=range0;range2.BaseShaderRegister=2;
        D3D12_ROOT_PARAMETER params[5]{};
        params[0].ParameterType=D3D12_ROOT_PARAMETER_TYPE_CBV;params[0].ShaderVisibility=D3D12_SHADER_VISIBILITY_ALL;
        params[1].ParameterType=D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;params[1].DescriptorTable.NumDescriptorRanges=1;
        params[1].DescriptorTable.pDescriptorRanges=&range0;params[1].ShaderVisibility=D3D12_SHADER_VISIBILITY_PIXEL;
        params[2]=params[1];params[2].DescriptorTable.pDescriptorRanges=&range1;
        params[3]=params[1];params[3].DescriptorTable.pDescriptorRanges=&range2;
        params[4].ParameterType=D3D12_ROOT_PARAMETER_TYPE_SRV;params[4].Descriptor.ShaderRegister=3;params[4].ShaderVisibility=D3D12_SHADER_VISIBILITY_PIXEL;
        D3D12_ROOT_SIGNATURE_DESC desc{};desc.NumParameters=5;desc.pParameters=params;
        desc.Flags=D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT;
        Com<ID3DBlob> blob,error;
        HRESULT hr=D3D12SerializeRootSignature(&desc,D3D_ROOT_SIGNATURE_VERSION_1,blob.put(),error.put());
        if(FAILED(hr))throw std::runtime_error(std::string("root signature: ")+(error?static_cast<const char*>(error->GetBufferPointer()):"?"));
        check(device_->CreateRootSignature(0,blob->GetBufferPointer(),blob->GetBufferSize(),__uuidof(ID3D12RootSignature),
            reinterpret_cast<void**>(root_.put())),"CreateRootSignature");
        vs_=compile(voodoo_shader_source,sizeof voodoo_shader_source-1,"vs_main","vs_5_0");
        ps_=compile(voodoo_shader_source,sizeof voodoo_shader_source-1,"ps_main","ps_5_0");
        // scanout pass: constants + one texture, full-screen triangle
        D3D12_ROOT_PARAMETER scanout_params[2]{};
        scanout_params[0].ParameterType=D3D12_ROOT_PARAMETER_TYPE_CBV;scanout_params[0].ShaderVisibility=D3D12_SHADER_VISIBILITY_PIXEL;
        scanout_params[1]=params[1];
        D3D12_ROOT_SIGNATURE_DESC scanout_desc{};scanout_desc.NumParameters=2;scanout_desc.pParameters=scanout_params;
        Com<ID3DBlob> scanout_blob,scanout_error;
        check(D3D12SerializeRootSignature(&scanout_desc,D3D_ROOT_SIGNATURE_VERSION_1,scanout_blob.put(),scanout_error.put()),"scanout root signature");
        check(device_->CreateRootSignature(0,scanout_blob->GetBufferPointer(),scanout_blob->GetBufferSize(),__uuidof(ID3D12RootSignature),
            reinterpret_cast<void**>(scanout_root_.put())),"CreateRootSignature");
        const auto scanout_vs=compile(scanout_shader_source,sizeof scanout_shader_source-1,"vs_scanout","vs_5_0");
        const auto scanout_ps=compile(scanout_shader_source,sizeof scanout_shader_source-1,"ps_scanout","ps_5_0");
        D3D12_GRAPHICS_PIPELINE_STATE_DESC sd{};
        sd.pRootSignature=scanout_root_.get();
        sd.VS={scanout_vs->GetBufferPointer(),scanout_vs->GetBufferSize()};sd.PS={scanout_ps->GetBufferPointer(),scanout_ps->GetBufferSize()};
        sd.SampleMask=~0u;sd.RasterizerState.FillMode=D3D12_FILL_MODE_SOLID;sd.RasterizerState.CullMode=D3D12_CULL_MODE_NONE;
        sd.PrimitiveTopologyType=D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;sd.NumRenderTargets=1;sd.RTVFormats[0]=color_format;sd.SampleDesc.Count=1;
        sd.BlendState.RenderTarget[0].RenderTargetWriteMask=D3D12_COLOR_WRITE_ENABLE_ALL;
        check(device_->CreateGraphicsPipelineState(&sd,__uuidof(ID3D12PipelineState),reinterpret_cast<void**>(scanout_pso_.put())),"scanout pipeline");
    }
    // Shader bytecode is cached on disk, keyed by a hash of the source, entry
    // point, target and debug view, so D3DCompile runs once per shader version
    // (GDL_GPU_SHADER_CACHE=0 disables the cache).
    Com<ID3DBlob> compile(const char* source,size_t length,const char* entry,const char* target) {
        const auto started=std::chrono::steady_clock::now();
        const char* view=std::getenv("GDL_GPU_DEBUG_VIEW");
        uint64_t hash=1469598103934665603ull;
        auto mix=[&](const char* text,size_t n){for(size_t k=0;k<n;++k){hash^=uint8_t(text[k]);hash*=1099511628211ull;}};
        mix(source,length);mix(entry,std::strlen(entry));mix(target,std::strlen(target));
        if(view)mix(view,std::strlen(view));
        const char* cache_switch=std::getenv("GDL_GPU_SHADER_CACHE");
        const bool use_cache=!(cache_switch&&cache_switch[0]=='0');
        std::filesystem::path cache_file;
        Com<ID3DBlob> code;
        if(use_cache) {
            std::error_code ec;
            char name[64];std::snprintf(name,sizeof name,"gdl_voodoo_shader_%016llx.cso",(unsigned long long)hash);
            std::filesystem::path data=gdl::env_path("GDL_DATA_ROOT");
            if(data.empty())data=gdl::env_path("RECOMPLAUNCHER_DATA");
            if(!data.empty())cache_file=data/"cache"/name;
            else cache_file=std::filesystem::temp_directory_path(ec)/name;
            if(!cache_file.parent_path().empty())std::filesystem::create_directories(cache_file.parent_path(),ec);
            if(!ec) {
                std::ifstream in(cache_file,std::ios::binary|std::ios::ate);
                const std::streamoff size=in?std::streamoff(in.tellg()):0;
                if(size>0&&SUCCEEDED(D3DCreateBlob(SIZE_T(size),code.put()))) {
                    in.seekg(0);
                    in.read(static_cast<char*>(code->GetBufferPointer()),size);
                    if(in){++shader_cache_hits_;return code;}
                    code.reset();
                }
            }
        }
        Com<ID3DBlob> error;
        // GDL_GPU_DEBUG_VIEW=n replaces the pipeline output with an iterator view (see voodoo_shader.h).
        const D3D_SHADER_MACRO macros[]={{"DEBUG_VIEW",view},{nullptr,nullptr}};
        const HRESULT hr=D3DCompile(source,length,"voodoo_shader",(view&&*view)?macros:nullptr,nullptr,entry,target,
            D3DCOMPILE_OPTIMIZATION_LEVEL3|D3DCOMPILE_ENABLE_STRICTNESS,0,code.put(),error.put());
        if(FAILED(hr))throw std::runtime_error(std::string("shader ")+entry+": "+(error?static_cast<const char*>(error->GetBufferPointer()):"compile failed"));
        if(use_cache&&!cache_file.empty()) {
            // Write to a private name and rename, so a concurrent process never reads a partial file.
            std::error_code ec;
            auto temporary=cache_file;temporary+="."+std::to_string(GetCurrentProcessId());
            bool written=false;
            {
                std::ofstream out(temporary,std::ios::binary);
                out.write(static_cast<const char*>(code->GetBufferPointer()),std::streamsize(code->GetBufferSize()));
                out.close();
                written=!out.fail();
            }
            // A short write (disk full) must not become the cache entry: the next start would load a truncated blob.
            if(written)std::filesystem::rename(temporary,cache_file,ec);
            if(!written||ec)std::filesystem::remove(temporary,ec);
        }
        shader_compile_ms_+=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-started).count();
        return code;
    }

    // Pipeline variants: blend class, depth function/write, colour write mask.
    static uint32_t pso_key(uint32_t fbzmode,uint32_t alphamode,bool raw) {
        if(raw)return 1u<<31;
        uint32_t blend=0;
        if((alphamode>>4)&1) {
            const uint32_t sf=(alphamode>>8)&15;
            blend=sf==6?3:1;   // everything else is folded into ONE + dest*SRC1 by the shader
        }
        const bool depth_enable=(fbzmode>>4)&1;
        const uint32_t func=depth_enable?((fbzmode>>5)&7):7;
        const bool depth_write=(fbzmode>>10)&1,color_write=(fbzmode>>9)&1;
        return blend|(func<<2)|(uint32_t(depth_write)<<5)|(uint32_t(color_write)<<6);
    }
    ID3D12PipelineState* pipeline(uint32_t key) {
        auto found=pipelines_.find(key);
        if(found!=pipelines_.end())return found->second.get();
        static const D3D12_INPUT_ELEMENT_DESC layout[]={
            {"POSITION",0,DXGI_FORMAT_R32G32_FLOAT,0,0,D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA,0},
            {"TRIANGLE",0,DXGI_FORMAT_R32_UINT,0,8,D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA,0}};
        D3D12_GRAPHICS_PIPELINE_STATE_DESC d{};
        d.pRootSignature=root_.get();
        d.VS={vs_->GetBufferPointer(),vs_->GetBufferSize()};d.PS={ps_->GetBufferPointer(),ps_->GetBufferSize()};
        d.SampleMask=~0u;
        d.RasterizerState.FillMode=D3D12_FILL_MODE_SOLID;d.RasterizerState.CullMode=D3D12_CULL_MODE_NONE;
        d.RasterizerState.DepthClipEnable=FALSE;
        d.InputLayout={layout,UINT(std::size(layout))};
        d.PrimitiveTopologyType=D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
        d.NumRenderTargets=1;d.RTVFormats[0]=color_format;d.DSVFormat=depth_format_;d.SampleDesc.Count=1;
        auto& rt=d.BlendState.RenderTarget[0];
        rt.SrcBlend=D3D12_BLEND_ONE;rt.DestBlend=D3D12_BLEND_ZERO;rt.BlendOp=D3D12_BLEND_OP_ADD;
        rt.SrcBlendAlpha=D3D12_BLEND_ONE;rt.DestBlendAlpha=D3D12_BLEND_ZERO;rt.BlendOpAlpha=D3D12_BLEND_OP_ADD;
        rt.RenderTargetWriteMask=D3D12_COLOR_WRITE_ENABLE_ALL;
        if(key&(1u<<31)) {
            d.DepthStencilState.DepthEnable=FALSE;
        } else {
            const uint32_t blend=key&3,func=(key>>2)&7;
            if(blend) {
                rt.BlendEnable=TRUE;
                rt.SrcBlend=blend==2?D3D12_BLEND_DEST_COLOR:(blend==3?D3D12_BLEND_INV_DEST_COLOR:D3D12_BLEND_ONE);
                rt.DestBlend=D3D12_BLEND_SRC1_COLOR;
            }
            if(!((key>>6)&1))rt.RenderTargetWriteMask=0;
            d.DepthStencilState.DepthEnable=TRUE;
            d.DepthStencilState.DepthWriteMask=((key>>5)&1)?D3D12_DEPTH_WRITE_MASK_ALL:D3D12_DEPTH_WRITE_MASK_ZERO;
            d.DepthStencilState.DepthFunc=D3D12_COMPARISON_FUNC(func+1);   // Voodoo 0..7 = never..always
        }
        Com<ID3D12PipelineState> pso;
        check(device_->CreateGraphicsPipelineState(&d,__uuidof(ID3D12PipelineState),reinterpret_cast<void**>(pso.put())),"CreateGraphicsPipelineState");
        return (pipelines_[key]=pso).get();
    }

    bool same_state(const DrawState& s) const {
        if(!last_state_valid_)return false;
        const DrawState& a=last_state_;
        return a.fbzcp==s.fbzcp&&a.fogmode==s.fogmode&&a.alphamode==s.alphamode&&a.fbzmode==s.fbzmode&&
            a.texmode[0]==s.texmode[0]&&a.texmode[1]==s.texmode[1]&&a.tlod[0]==s.tlod[0]&&a.tlod[1]==s.tlod[1]&&
            a.tdetail[0]==s.tdetail[0]&&a.tdetail[1]==s.tdetail[1]&&a.color0==s.color0&&a.color1==s.color1&&
            a.fogcolor==s.fogcolor&&a.zacolor==s.zacolor&&a.chromakey==s.chromakey&&a.chromarange==s.chromarange&&
            a.stipple==s.stipple&&a.tex_present==s.tex_present&&a.tmu_config_texel==s.tmu_config_texel&&
            a.clip_left==s.clip_left&&a.clip_right==s.clip_right&&a.clip_top==s.clip_top&&a.clip_bottom==s.clip_bottom&&
            a.yorigin==s.yorigin&&a.target==s.target&&a.fog_epoch==s.fog_epoch&&
            a.tex[0].hash==s.tex[0].hash&&a.tex[1].hash==s.tex[1].hash;
    }
    void fill_constants(DrawConstants& c,const DrawState& s) {
        c.fbzcp=s.fbzcp;c.fogmode=s.fogmode;c.alphamode=s.alphamode;c.fbzmode=s.fbzmode;
        c.texmode0=s.texmode[0];c.texmode1=s.texmode[1];c.tlod0=s.tlod[0];c.tlod1=s.tlod[1];
        c.tdetail0=s.tdetail[0];c.tdetail1=s.tdetail[1];c.color0=s.color0;c.color1=s.color1;
        c.fogcolor=s.fogcolor;c.zacolor=s.zacolor;c.chromakey=s.chromakey;c.chromarange=s.chromarange;
        c.stipple=s.stipple;
        c.flags=((s.tex_present&1)?flag_tex0:0)|((s.tex_present&2)?flag_tex1:0)|(s.tmu_config_texel?flag_tmu_config:0)|(exact_?flag_exact:0)|(float_depth_?flag_float_depth:0);
        c.yorigin=s.yorigin;c.scale=scale_;
        c.rt_w=float(width_);c.rt_h=float(height_);
        c.wmask0=s.tex[0].wmask;c.hmask0=s.tex[0].hmask;c.wmask1=s.tex[1].wmask;c.hmask1=s.tex[1].hmask;
        c.two32=4294967296.0f;c.inv_two32=1.0f/4294967296.0f;c.inv_two24=1.0f/16777216.0f;c.c256=256.0f;
        std::memcpy(c.fog,fog_,sizeof fog_);
        last_state_valid_=true;
    }
    D3D12_RECT scissor_for(const DrawState& s) const {
        D3D12_RECT r{0,0,LONG(width_*scale_),LONG(height_*scale_)};
        if(s.fbzmode&1) {
            // clip rows are framebuffer rows [top,bottom); target row = H-1-row
            const uint32_t left=std::min(s.clip_left,width_),right=std::min(s.clip_right,width_);
            const uint32_t top=std::min(s.clip_top,height_),bottom=std::min(s.clip_bottom,height_);
            r.left=LONG(left*scale_);r.right=LONG(std::max(left,right)*scale_);
            r.top=LONG((height_-std::max(top,bottom))*scale_);r.bottom=LONG((height_-top)*scale_);
        }
        return r;
    }

    struct Context {
        Com<ID3D12CommandAllocator> upload_allocator,draw_allocator;
        Com<ID3D12Resource> vertex,plane,constant,staging;
        uint8_t* vertex_map=nullptr;
        uint8_t* plane_map=nullptr;
        uint8_t* constant_map=nullptr;
        uint8_t* staging_map=nullptr;
        uint64_t fence=0;   // GPU work that still reads this context's buffers
    };
    void wait_for(uint64_t value) {
        if(!fence_||fence_->GetCompletedValue()>=value)return;
        check(fence_->SetEventOnCompletion(value,event_.h),"SetEventOnCompletion");
        WaitForSingleObject(event_.h,INFINITE);
        ++gpu_waits_;
        const HRESULT removed=device_->GetDeviceRemovedReason();
        if(FAILED(removed))check(removed,"device removed");
    }
    // Take the current context into use: its previous GPU work must be done.
    void open_context() {
        Context& c=contexts_[current_];
        wait_for(c.fence);
        check(c.upload_allocator->Reset(),"allocator Reset");
        check(c.draw_allocator->Reset(),"allocator Reset");
        check(upload_list_->Reset(c.upload_allocator.get(),nullptr),"list Reset");
        staging_used_=0;uploads_pending_=false;
    }
    void sync(){flush();wait_for(fence_value_);}
    // Rare synchronous work (target creation, readback): GPU idle before and after.
    void begin_immediate() {
        sync();
        check(immediate_allocator_->Reset(),"allocator Reset");
        check(list_->Reset(immediate_allocator_.get(),nullptr),"list Reset");
    }
    void end_immediate() {
        check(list_->Close(),"list Close");
        ID3D12CommandList* lists[]={list_.get()};
        queue_->ExecuteCommandLists(1,lists);
        check(queue_->Signal(fence_.get(),++fence_value_),"Signal");
        wait_for(fence_value_);
    }

    // Submit everything recorded so far and move to the next context. Does not wait
    // for the GPU unless every context is still in flight.
    void flush() {
        if(ops_.empty()&&!uploads_pending_){vertices_.clear();planes_.clear();return;}
        Context& c=contexts_[current_];
        if(!vertices_.empty())std::memcpy(c.vertex_map,vertices_.data(),vertices_.size()*sizeof(GpuVertex));
        if(!planes_.empty())std::memcpy(c.plane_map,planes_.data(),planes_.size()*sizeof(TriPlanes));
        for(size_t i=0;i<ops_.size();++i)
            if(ops_[i].kind!=Op::clear)std::memcpy(c.constant_map+i*constants_stride,&ops_[i].constants,sizeof(DrawConstants));
        check(upload_list_->Close(),"list Close");
        check(list_->Reset(c.draw_allocator.get(),nullptr),"list Reset");
        ID3D12DescriptorHeap* heaps[]={srv_heap_.get()};
        list_->SetDescriptorHeaps(1,heaps);
        list_->SetGraphicsRootSignature(root_.get());
        list_->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        list_->SetGraphicsRootShaderResourceView(4,c.plane->GetGPUVirtualAddress());
        D3D12_VERTEX_BUFFER_VIEW vbv{c.vertex->GetGPUVirtualAddress(),UINT(vertices_.size()*sizeof(GpuVertex)),sizeof(GpuVertex)};
        list_->IASetVertexBuffers(0,1,&vbv);
        const D3D12_VIEWPORT viewport{0,0,float(width_*scale_),float(height_*scale_),0,1};
        list_->RSSetViewports(1,&viewport);
        const D3D12_CPU_DESCRIPTOR_HANDLE rtv_base=rtv_heap_->GetCPUDescriptorHandleForHeapStart();
        const D3D12_CPU_DESCRIPTOR_HANDLE dsv=dsv_heap_->GetCPUDescriptorHandleForHeapStart();
        const D3D12_GPU_DESCRIPTOR_HANDLE srv_base=srv_heap_->GetGPUDescriptorHandleForHeapStart();
        uint32_t bound_target=~0u,bound_pso=~0u,bound_srv[2]={~0u,~0u};
        {
            D3D12_GPU_DESCRIPTOR_HANDLE copy_handle=srv_base;copy_handle.ptr+=uint64_t(max_textures-1)*srv_size_;
            list_->SetGraphicsRootDescriptorTable(3,copy_handle);
        }
        for(size_t i=0;i<ops_.size();++i) {
            const Op& op=ops_[i];
            D3D12_CPU_DESCRIPTOR_HANDLE rtv=rtv_base;rtv.ptr+=size_t(op.target)*rtv_size_;
            if(op.kind==Op::clear) {
                if(op.clear_color)list_->ClearRenderTargetView(rtv,op.color,1,&op.scissor);
                if(op.clear_depth)list_->ClearDepthStencilView(dsv,D3D12_CLEAR_FLAG_DEPTH,op.depth,0,1,&op.scissor);
                continue;
            }
            if(op.kind==Op::latch) {
                auto to_read=transition(color_[op.target].get(),D3D12_RESOURCE_STATE_RENDER_TARGET,D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
                list_->ResourceBarrier(1,&to_read);
                D3D12_CPU_DESCRIPTOR_HANDLE scanout_rtv=rtv_base;scanout_rtv.ptr+=3*size_t(rtv_size_);
                list_->OMSetRenderTargets(1,&scanout_rtv,FALSE,nullptr);
                list_->SetPipelineState(scanout_pso_.get());
                list_->SetGraphicsRootSignature(scanout_root_.get());
                list_->SetGraphicsRootConstantBufferView(0,c.constant->GetGPUVirtualAddress()+i*constants_stride);
                D3D12_GPU_DESCRIPTOR_HANDLE view=srv_base;view.ptr+=uint64_t(max_textures-2-op.target)*srv_size_;
                list_->SetGraphicsRootDescriptorTable(1,view);
                list_->RSSetScissorRects(1,&op.scissor);
                list_->DrawInstanced(3,1,0,0);
                auto to_draw=transition(color_[op.target].get(),D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE,D3D12_RESOURCE_STATE_RENDER_TARGET);
                list_->ResourceBarrier(1,&to_draw);
                // back to the draw pipeline
                list_->SetGraphicsRootSignature(root_.get());
                list_->SetGraphicsRootShaderResourceView(4,c.plane->GetGPUVirtualAddress());
                D3D12_GPU_DESCRIPTOR_HANDLE copy_handle=srv_base;copy_handle.ptr+=uint64_t(max_textures-1)*srv_size_;
                list_->SetGraphicsRootDescriptorTable(3,copy_handle);
                bound_target=bound_pso=bound_srv[0]=bound_srv[1]=~0u;
                continue;
            }
            if(op.target!=bound_target){list_->OMSetRenderTargets(1,&rtv,FALSE,&dsv);bound_target=op.target;}
            if(op.pso!=bound_pso){list_->SetPipelineState(pipeline(op.pso));bound_pso=op.pso;}
            for(unsigned t=0;t<2;++t)if(op.srv[t]!=bound_srv[t]) {
                D3D12_GPU_DESCRIPTOR_HANDLE handle=srv_base;handle.ptr+=uint64_t(op.srv[t])*srv_size_;
                list_->SetGraphicsRootDescriptorTable(1+t,handle);bound_srv[t]=op.srv[t];
            }
            list_->SetGraphicsRootConstantBufferView(0,c.constant->GetGPUVirtualAddress()+i*constants_stride);
            list_->RSSetScissorRects(1,&op.scissor);
            if(!op.per_triangle_copy){list_->DrawInstanced(op.count,1,op.first,0);continue;}
            // Exact mode: each blended triangle reads the destination as it is right now.
            for(uint32_t tri=0;tri<op.count;tri+=3) {
                const GpuVertex* v=&vertices_[op.first+tri];
                float minx=v[0].x,maxx=v[0].x,miny=v[0].y,maxy=v[0].y;
                for(unsigned k=1;k<3;++k){minx=std::min(minx,v[k].x);maxx=std::max(maxx,v[k].x);miny=std::min(miny,v[k].y);maxy=std::max(maxy,v[k].y);}
                float ya=miny*op.constants.ymul+op.constants.yadd,yb=maxy*op.constants.ymul+op.constants.yadd;
                if(ya>yb)std::swap(ya,yb);
                D3D12_BOX box;
                box.left=UINT(std::clamp<LONG>(LONG(std::floor(minx*scale_)),op.scissor.left,op.scissor.right));
                box.right=UINT(std::clamp<LONG>(LONG(std::ceil(maxx*scale_))+1,op.scissor.left,op.scissor.right));
                box.top=UINT(std::clamp<LONG>(LONG(std::floor(ya*scale_)),op.scissor.top,op.scissor.bottom));
                box.bottom=UINT(std::clamp<LONG>(LONG(std::ceil(yb*scale_))+1,op.scissor.top,op.scissor.bottom));
                box.front=0;box.back=1;
                if(box.left>=box.right||box.top>=box.bottom)continue;
                D3D12_RESOURCE_BARRIER to_copy[2]={transition(color_[op.target].get(),D3D12_RESOURCE_STATE_RENDER_TARGET,D3D12_RESOURCE_STATE_COPY_SOURCE),
                    transition(dst_copy_.get(),D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE,D3D12_RESOURCE_STATE_COPY_DEST)};
                list_->ResourceBarrier(2,to_copy);
                D3D12_TEXTURE_COPY_LOCATION dst{};dst.pResource=dst_copy_.get();dst.Type=D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
                D3D12_TEXTURE_COPY_LOCATION src{};src.pResource=color_[op.target].get();src.Type=D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
                list_->CopyTextureRegion(&dst,box.left,box.top,0,&src,&box);
                D3D12_RESOURCE_BARRIER to_draw[2]={transition(color_[op.target].get(),D3D12_RESOURCE_STATE_COPY_SOURCE,D3D12_RESOURCE_STATE_RENDER_TARGET),
                    transition(dst_copy_.get(),D3D12_RESOURCE_STATE_COPY_DEST,D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE)};
                list_->ResourceBarrier(2,to_draw);
                list_->DrawInstanced(3,1,op.first+tri,0);
                ++exact_copies_;
            }
        }
        check(list_->Close(),"list Close");
        ID3D12CommandList* lists[]={upload_list_.get(),list_.get()};
        queue_->ExecuteCommandLists(2,lists);
        check(queue_->Signal(fence_.get(),++fence_value_),"Signal");
        c.fence=fence_value_;
        current_=(current_+1)%context_count;
        open_context();
        ops_.clear();vertices_.clear();planes_.clear();last_state_valid_=false;++flushes_;
    }

    unsigned scale_;
    bool exact_=false,float_depth_=false;
    DXGI_FORMAT depth_format_=DXGI_FORMAT_D16_UNORM;
    uint64_t exact_copies_=0;
    Com<ID3D12Resource> dst_copy_;
    std::string adapter_name_;
    Com<ID3D12Device> device_;
    Com<ID3D12CommandQueue> queue_;
    Com<ID3D12CommandAllocator> immediate_allocator_;
    static constexpr unsigned publish_count=4;
    Com<ID3D12CommandAllocator> publish_allocators_[publish_count];
    Com<ID3D12GraphicsCommandList> publish_list_;
    uint64_t publish_fences_[publish_count]={},publishes_=0;
    unsigned publish_next_=0;
    bool shared_=false;
    Com<ID3D12GraphicsCommandList> upload_list_;
    Context contexts_[context_count];
    unsigned current_=0;
    uint64_t staging_used_=0,gpu_waits_=0,latches_=0,shader_cache_hits_=0;
    double shader_compile_ms_=0;
    bool uploads_pending_=false,missing_texture_logged_=false;
    Com<ID3D12RootSignature> scanout_root_;
    Com<ID3D12PipelineState> scanout_pso_;
    Com<ID3D12Resource> scanout_;
    Com<ID3D12GraphicsCommandList> list_;
    Com<ID3D12Fence> fence_;
    struct EventHandle {HANDLE h=nullptr;EventHandle()=default;EventHandle(const EventHandle&)=delete;EventHandle& operator=(const EventHandle&)=delete;~EventHandle(){if(h)CloseHandle(h);}} event_;   // closed even when the constructor throws
    uint64_t fence_value_=0;
    Com<ID3D12DescriptorHeap> rtv_heap_,dsv_heap_,srv_heap_;
    UINT rtv_size_=0,srv_size_=0;
    Com<ID3D12RootSignature> root_;
    Com<ID3DBlob> vs_,ps_;
    std::map<uint32_t,Com<ID3D12PipelineState>> pipelines_;
    Com<ID3D12Resource> color_[3],depth_,readback_;
    D3D12_PLACED_SUBRESOURCE_FOOTPRINT readback_footprint_{};
    uint32_t width_=0,height_=0;
    std::vector<GpuVertex> vertices_;
    std::vector<TriPlanes> planes_;

    std::vector<Op> ops_;
    DrawState last_state_;
    bool last_state_valid_=false;
    uint32_t fog_[64]={};
    struct TextureEntry { uint32_t slot=0,first_lod=0; };
    std::unordered_map<uint64_t,TextureEntry> textures_;
    // Heaps before the resources placed in them: members are destroyed in reverse order.
    struct TextureAllocation { D3D12_RESOURCE_ALLOCATION_INFO info{}; bool small=false; };
    std::unordered_map<uint64_t,TextureAllocation> texture_allocations_;   // by shape (width, height, levels)
    std::vector<Com<ID3D12Heap>> texture_heaps_;
    uint64_t texture_heap_used_=0;   // in texture_heaps_.back()
    std::vector<Com<ID3D12Resource>> texture_resources_;
    uint64_t triangles_=0,batches_=0,flushes_=0,fastfills_=0,readbacks_=0,texture_bytes_=0;
    uint64_t lfb_pixels_=0,lfb_depth_only_=0,lfb_outside_=0,lfb_pipeline_unsupported_=0,skipped_masked_=0,target_recreations_=0;
};
}

std::unique_ptr<GpuBackend> create_d3d12_backend(unsigned scale,bool warp,bool exact) {
    return std::make_unique<D3D12Backend>(scale,warp,exact);
}
}
// Shared context and source exchange: part of this translation unit until the
// root CMakeLists lists runtime/gpu/gpu_context.cpp (then define GDL_GPU_SEPARATE_UNITS).
#ifndef GDL_GPU_SEPARATE_UNITS
#include "gpu_context.cpp"
#endif
