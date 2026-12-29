// SPDX-License-Identifier: BSD-3-Clause
// Presenter implementation (presenter.h, presenter_stages.h, docs/gpu_live.md).
// Compiled as part of live_renderer.cpp until the root CMakeLists lists it.
#include "presenter.h"
#include "presenter_stages.h"
#include "hud_layout.h"
#include "presenter_picture.h"
#include "strip_compare.h"
#include <d3dcompiler.h>
#include "../perf_hub.h"
#include "../presentation_clock.h"
#include "../shader_disk_cache.h"
#include "../scene_render/scene_pso.h"
#include <cstdlib>
#include <filesystem>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdio>
#include <cstring>
#include <cwchar>
#include <deque>
#include <mutex>
#include <stdexcept>
#include <thread>
#include <unordered_map>

namespace gdl::gpu {
namespace {
using Clock=std::chrono::steady_clock;
template<class T> class Ref {
public:
    Ref()=default;
    Ref(const Ref& o):p_(o.p_){if(p_)p_->AddRef();}
    Ref(Ref&& o) noexcept:p_(o.p_){o.p_=nullptr;}
    ~Ref(){reset();}
    Ref& operator=(Ref o){std::swap(p_,o.p_);return *this;}
    void reset(){if(p_){p_->Release();p_=nullptr;}}
    T* get() const {return p_;}
    T* operator->() const {return p_;}
    T** put(){reset();return &p_;}
    explicit operator bool() const {return p_!=nullptr;}
private:
    T* p_=nullptr;
};
struct HrError : std::runtime_error {
    HRESULT hr;
    HrError(const char* what,HRESULT code):std::runtime_error([&]{char t[160];std::snprintf(t,sizeof t,"presenter: %s failed (0x%08lx)",what,(unsigned long)code);return std::string(t);}()),hr(code){}
};
void ok(HRESULT hr,const char* what){if(FAILED(hr))throw HrError(what,hr);}
template<class T> void** out(Ref<T>& r){return reinterpret_cast<void**>(r.put());}
D3D12_RESOURCE_BARRIER barrier(ID3D12Resource* r,D3D12_RESOURCE_STATES from,D3D12_RESOURCE_STATES to) {
    D3D12_RESOURCE_BARRIER b{};
    b.Type=D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;b.Transition.pResource=r;
    b.Transition.Subresource=D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;b.Transition.StateBefore=from;b.Transition.StateAfter=to;
    return b;
}
D3D12_HEAP_PROPERTIES heap_of(D3D12_HEAP_TYPE type){D3D12_HEAP_PROPERTIES p{};p.Type=type;return p;}
D3D12_RESOURCE_DESC buffer_of(uint64_t bytes) {
    D3D12_RESOURCE_DESC d{};
    d.Dimension=D3D12_RESOURCE_DIMENSION_BUFFER;d.Width=bytes;d.Height=1;d.DepthOrArraySize=1;d.MipLevels=1;
    d.SampleDesc.Count=1;d.Layout=D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    return d;
}

const char presenter_shader[]=R"hlsl(
cbuffer C : register(b0) {
    float4 uv_rect;      // overlay UV scale/clamp, or point-sampled logo bounds for the 2D layer
    float4 sizes;        // xy: valid source size in texels, zw: destination size in pixels
    float4 effect;       // x: filter (0 nearest, 1 linear, 2 sharp bilinear), y: 1/gamma, z: scanline strength, w: sharpness
    float4 extra;        // x: emulated lines (scanline effect), yz: 1/texture size, w: 0 or 1 + brightness factor
    float4x4 projection; // overlay
    float4 hdr;          // x: 1 = write linear light (scRGB units, 1.0 = 80 nits), y: paper white / 80, z: peak / 80, w: 1 = sRGB decode
    float4 adjust;       // x: contrast, y: brightness, z: saturation, w: 1 = apply (the post chain's order and formulas)
    float4 assist[3];    // colour-blind assist rows (linear light, runtime/colour_assist.h); assist[0].w: 1 = apply,
                         // assist[1].w: 2D layer opacity over the 3D scene (0 = opaque, as 1)
};
// SDR value -> linear light for an HDR target: the post stage's encode (docs/post_chain.md "HDR"):
// linearise (gamma 2.2 or the sRGB curve), SDR white at paper white, limited to peak.
float3 decode_sdr(float3 c) {
    c=saturate(c);
    if(hdr.w>0.5)return c<=0.04045?c/12.92:pow((c+0.055)/1.055,2.4);
    return pow(c,2.2);
}
float3 to_output(float3 c) { return hdr.x>0.5?min(decode_sdr(c)*hdr.y,hdr.z):c; }
Texture2D<float4> image : register(t0);
SamplerState point_clamp : register(s0);
SamplerState linear_clamp : register(s1);
struct BlitVs { float4 position : SV_Position; float2 uv : TEXCOORD0; };
BlitVs vs_blit(uint id : SV_VertexID) {
    BlitVs o;
    o.uv=float2((id<<1)&2,id&2);
    o.position=float4(o.uv*float2(2,-2)+float2(-1,1),0,1);
    return o;
}
float3 fetch(float2 texel) {
    // texel: position in source texels inside the valid region
    float2 low=float2(0.5,0.5),high=sizes.xy-float2(0.5,0.5);
    if(effect.x<0.5)return image.SampleLevel(point_clamp,clamp(texel,low,high)*extra.yz,0).rgb;
    if(effect.x>1.5) {
        // Sharp bilinear: whole-pixel blocks with a one-output-pixel blend at their edges.
        float2 scale=max(floor(sizes.zw/sizes.xy),float2(1,1));
        float2 base=floor(texel-0.5),f=texel-0.5-base;
        f=saturate((f-0.5)*scale+0.5);
        texel=base+0.5+f;
    }
    return image.SampleLevel(linear_clamp,clamp(texel,low,high)*extra.yz,0).rgb;
}
// The display-wide picture controls (settings contrast, brightness, saturation, gamma; docs/pc_graphics_options.md, "The HUD is
// never touched"): the picture and the 2D layer take exactly this mapping, so that a HUD colour and the same colour in the picture
// always arrive alike. Neutral values change nothing.
float3 picture_controls(float3 c) {
    if(adjust.w>0.5) {
        c=(c-0.5)*adjust.x+0.5+adjust.y;
        c=max(lerp(dot(c,float3(0.2126,0.7152,0.0722)).xxx,c,adjust.z),0.0);
    }
    if(effect.y!=1.0)c=pow(saturate(c),effect.y);
    if(assist[0].w>0.5) {
        float3 l=pow(saturate(c),2.2);
        l=float3(dot(assist[0].xyz,l),dot(assist[1].xyz,l),dot(assist[2].xyz,l));
        c=pow(saturate(l),1.0/2.2);
    }
    return c;
}
float4 ps_blit(BlitVs i) : SV_Target {
    float2 texel=i.uv*sizes.xy;
    float3 c=fetch(texel);
    if(effect.w>0) {
        float3 n=fetch(texel+float2(0,-1)),s=fetch(texel+float2(0,1)),e=fetch(texel+float2(1,0)),w=fetch(texel+float2(-1,0));
        float3 sharp=c+effect.w*(c-0.25*(n+s+e+w));
        c=clamp(sharp,min(c,min(min(n,s),min(e,w))),max(c,max(max(n,s),max(e,w))));
    }
    c=picture_controls(c);
    if(effect.z>0&&(uint(i.uv.y*extra.x)&1u))c*=1.0-effect.z;
    if(extra.w>0.5)c*=extra.w-1.0;
    return float4(to_output(c),1);
}
// 2D layer (HUD, text) over the picture: premultiplied colour, same three filters, no effects.
float4 layer_sample(BlitVs i) {
    float2 texel=i.uv*sizes.xy;
    float2 low=float2(0.5,0.5),high=sizes.xy-float2(0.5,0.5);
    // Include the filter's half-texel footprint to avoid a blended rim outside the logo.
    bool logo=uv_rect.z>uv_rect.x&&all(texel>=uv_rect.xy-0.5)&&all(texel<uv_rect.zw+0.5);
    if(logo||effect.x<0.5)return image.SampleLevel(point_clamp,clamp(texel,low,high)*extra.yz,0);
    if(effect.x>1.5) {
        float2 scale=max(floor(sizes.zw/sizes.xy),float2(1,1));
        float2 base=floor(texel-0.5),f=texel-0.5-base;
        f=saturate((f-0.5)*scale+0.5);
        texel=base+0.5+f;
    }
    return image.SampleLevel(linear_clamp,clamp(texel,low,high)*extra.yz,0);
}
float4 ps_layer(BlitVs i) : SV_Target {
    float4 r=layer_sample(i);
    // display-wide controls (the same mapping as the picture; sharpening is the picture's alone). Skipped when neutral: the layer then
    // arrives bit for bit as the scene renderer drew it.
    if(adjust.w>0.5||effect.y!=1.0||effect.z>0||assist[0].w>0.5) {
        if(r.a>0) {
            float3 c=picture_controls(r.rgb/r.a);
            if(effect.z>0&&(uint(i.uv.y*extra.x)&1u))c*=1.0-effect.z;
            r.rgb=c*r.a;
        } else r.rgb=float3(0,0,0);
    }
    if(assist[1].w>0.0&&assist[1].w<1.0)r*=assist[1].w;   // HUD opacity in play (settings hud_opacity)
    if(extra.w>0.5)r.rgb*=extra.w-1.0;   // backdrop: the layer's colour dimmed, coverage kept (the backdrop covers the scene behind it)
    // premultiplied: encode the colour, then premultiply again (blended in linear light on HDR targets)
    if(hdr.x>0.5)r.rgb=r.a>0?to_output(r.rgb/r.a)*r.a:float3(0,0,0);
    return r;
}
struct UiVs { float4 position : SV_Position; float4 color : COLOR0; float2 uv : TEXCOORD0; };
UiVs vs_ui(float2 position : POSITION,float2 uv : TEXCOORD0,float4 color : COLOR0) {
    UiVs o;
    o.position=mul(projection,float4(position,0,1));
    o.color=color;o.uv=uv;
    return o;
}
float4 ps_ui(UiVs i) : SV_Target { float4 c=i.color*image.Sample(linear_clamp,i.uv); c.rgb=to_output(c.rgb); return c; }
// HDR10: the linear picture (scRGB units, BT.709) -> BT.2020 primaries -> ST.2084 PQ, 1:1.
float4 ps_encode_pq(BlitVs i) : SV_Target {
    float3 nits=max(image.Load(int3(int2(i.position.xy),0)).rgb,0)*80.0;
    const float3x3 to2020={0.6274040,0.3292820,0.0433136, 0.0690970,0.9195400,0.0113612, 0.0163916,0.0880132,0.8955950};
    float3 y=saturate(mul(to2020,nits)/10000.0);
    const float m1=0.1593017578125,m2=78.84375,c1=0.8359375,c2=18.8515625,c3=18.6875;
    float3 p=pow(y,m1);
    return float4(pow((c1+c2*p)/(1.0+c3*p),m2),1);
}
// Ambient light (settings ambient_light; docs/pc_graphics_options.md "Ambient light"). Two passes:
// 1) ps_ambient_sample: the shown picture boxed down to a small grid (16x32), blended into the previous grid with weight effect.x
//    (time smoothing: flashes and cuts settle over ~0.15 s instead of flickering the borders).
//    uv_rect: valid source rectangle in texels, sizes.xy: grid size, extra.yz: 1/source texture size.
float4 ps_ambient_sample(BlitVs i) : SV_Target {
    float2 cell=(uv_rect.zw-uv_rect.xy)/sizes.xy;
    float2 origin=uv_rect.xy+floor(i.position.xy)*cell;
    float3 sum=0;
    [unroll] for(int y=0;y<4;++y) [unroll] for(int x=0;x<4;++x) {
        float2 t=clamp(origin+(float2(x,y)+0.5)*0.25*cell,uv_rect.xy+0.5,uv_rect.zw-0.5);
        sum+=image.SampleLevel(linear_clamp,t*extra.yz,0).rgb;   // a premultiplied 2D layer reads as itself over black
    }
    return float4(sum*(1.0/16.0),effect.x);
}
// 2) ps_ambient: drawn only outside the picture (scissored bars). The grid colours just inside the nearest picture edge,
//    blurred along the edge (wider the further out) and fading towards the screen edge, like light spilling off the picture.
//    uv_rect: picture rectangle on the target (x0,y0,x1,y1 pixels), sizes.zw: target size, effect.x: strength; picture controls apply.
float4 ps_ambient(BlitVs i) : SV_Target {
    float2 p=i.position.xy,lo=uv_rect.xy,hi=uv_rect.zw,span=max(hi-lo,1.0);
    float2 q=clamp(p,lo,hi),off=p-q;
    float len=max(length(off),1e-3);
    float2 dir=off/len,along=float2(-dir.y,dir.x);
    float room=abs(dir.x)>=abs(dir.y)?(dir.x<0?lo.x:sizes.z-hi.x):(dir.y<0?lo.y:sizes.w-hi.y);
    float f=saturate(len/max(room,1.0));               // 0 at the picture edge, 1 at the screen edge
    float d=len/sizes.w;                               // distance in screen heights
    float2 n=(q-lo)/span;
    float r=0.06+0.7*d,inward=0.05+0.3*d;           // blur along the edge, sampling depth into the picture
    float3 c=0;float wsum=0;
    [unroll] for(int k=-6;k<=6;++k) {
        float w=exp(-float(k*k)/18.0);
        float2 u=n-dir*inward+along*(r*float(k)/6.0);
        c+=w*image.SampleLevel(linear_clamp,saturate(u),0).rgb;
        c+=0.55*w*image.SampleLevel(linear_clamp,saturate(u-dir*inward*2.2),0).rgb;
        wsum+=1.55*w;
    }
    c=picture_controls(max(c/wsum,0.0));
    float l=dot(c,float3(0.2126,0.7152,0.0722));
    float peak=max(c.r,max(c.g,c.b));
    c=max(lerp(l.xxx,c,1.35),0.0);                     // extra colour: light reads more saturated than the art,
    c*=peak/max(max(c.r,max(c.g,c.b)),1e-4);           // at the same peak (never brighter than the picture's own colour)
    float glow=effect.x*pow(1.0-f,1.25)*(0.85+0.15*exp(-len/(0.02*sizes.w)));
    c*=glow;
    // dither against 8-bit banding in the long gradient
    float h=frac(sin(dot(floor(p),float2(12.9898,78.233)))*43758.5453);
    c=max(c+(h-0.5)/255.0,0.0);
    return float4(to_output(c),1);
}
)hlsl";
struct Constants { float uv_rect[4],sizes[4],effect[4],extra[4],projection[16],hdr[4],adjust[4],assist[12]; };
// Colour-blind assist rows and the HUD opacity (PresentOptions colour_assist / hud_opacity) into the constants.
void set_assist_constants(Constants& c,const PresentOptions& o,float layer_opacity) {
    if(o.colour_assist)for(int r=0;r<3;++r){for(int k=0;k<3;++k)c.assist[r*4+k]=o.colour_matrix[size_t(r*3+k)];}
    c.assist[3]=o.colour_assist?1.0f:0.0f;
    c.assist[7]=layer_opacity>0.0f&&layer_opacity<1.0f?layer_opacity:0.0f;
}
constexpr unsigned frame_slots=3;         // command lists that may be in flight
constexpr unsigned back_buffers=3;        // Streamline wants three; it may reduce the count itself
constexpr unsigned overlay_texture_slots=24;
constexpr unsigned srv_source_base=0;     // frame_slots descriptors for the source image
constexpr unsigned srv_overlay_base=frame_slots;
constexpr unsigned srv_layer_base=srv_overlay_base+overlay_texture_slots*frame_slots;
constexpr unsigned srv_hdr_index=srv_layer_base+frame_slots;   // the linear picture of an HDR10 frame (encode pass)
constexpr unsigned srv_ambient_index=srv_hdr_index+1;          // the ambient light grid (16x32, time-smoothed)
constexpr unsigned srv_hold_index=srv_ambient_index+1;         // the held picture of a screen change (presenter_picture.h)
constexpr unsigned rtv_hdr_index=back_buffers+2;              // its render target view
constexpr unsigned rtv_ui_index=back_buffers+3;               // the UI layer for a frame generator (hud-free inputs)
constexpr unsigned rtv_hudless_index=back_buffers+4;          // the picture without the 2D layer, for HDR10 (PQ encode target)
constexpr unsigned rtv_ambient_index=back_buffers+5;          // the ambient light grid
constexpr unsigned constant_stride=512;
constexpr unsigned constants_per_slot=6;  // picture, overlay, 2D layer, ambient grid update, ambient bars, overlay's held picture

std::atomic<ImageSource*> scene_source{nullptr};
std::atomic<UpscaleStage*> upscale_stage{nullptr};
std::atomic<PostStage*> post_stage{nullptr};
std::atomic<OverlayTextureSource*> overlay_texture_source{nullptr};   // select3d hook (presenter_stages.h)

// High-resolution sleep (frame cap, vblank fallback).
class Sleeper {
public:
    Sleeper(){timer_=CreateWaitableTimerExW(nullptr,nullptr,0x00000002/*CREATE_WAITABLE_TIMER_HIGH_RESOLUTION*/,TIMER_ALL_ACCESS);}
    ~Sleeper(){if(timer_)CloseHandle(timer_);}
    void until(Clock::time_point when) {
        for(;;) {
            const auto left=when-Clock::now();
            if(left<=Clock::duration::zero())return;
            const auto ns=std::chrono::duration_cast<std::chrono::nanoseconds>(left).count();
            if(timer_&&ns>200000) {
                LARGE_INTEGER due;due.QuadPart=-(ns-100000)/100;
                if(SetWaitableTimer(timer_,&due,0,nullptr,nullptr,FALSE)){WaitForSingleObject(timer_,INFINITE);continue;}
            }
            if(ns>2000000)Sleep(1);else std::this_thread::yield();
        }
    }
private:
    HANDLE timer_=nullptr;
};

// A Win32 event closed by its owner's destructor, also when the owner's constructor throws.
struct OwnedEvent {
    HANDLE h=nullptr;
    OwnedEvent()=default;
    OwnedEvent(const OwnedEvent&)=delete;OwnedEvent& operator=(const OwnedEvent&)=delete;
    ~OwnedEvent(){if(h)CloseHandle(h);}
    operator HANDLE() const {return h;}
};

// Driver background shader work (ID3D12Device6::SetBackgroundProcessingMode). By default the D3D12 runtime lets the
// driver run "D3D Background Thread"s that profile and recompile shaders already in use; with the scene renderer's
// thousand-odd pipelines the NVIDIA compiler (nvgpucomp64) kept four of them busy for the whole session, about two
// cores, writing to the D3D shader cache (2026-12-17 profile of a 4K four-hero benchmark). GDL_D3D_BACKGROUND_WORK:
// 0 = DISABLE_BACKGROUND_WORK, 1 or unset = the driver's default. Once per device.
void limit_driver_background_work(ID3D12Device* device) {
    static ID3D12Device* done=nullptr;
    if(!device||device==done)return;
    done=device;
    const char* v=std::getenv("GDL_D3D_BACKGROUND_WORK");
    if(!(v&&*v=='0'))return;
    ID3D12Device6* d6=nullptr;
    if(SUCCEEDED(device->QueryInterface(__uuidof(ID3D12Device6),reinterpret_cast<void**>(&d6)))&&d6) {
        const HRESULT hr=d6->SetBackgroundProcessingMode(D3D12_BACKGROUND_PROCESSING_MODE_DISABLE_BACKGROUND_WORK,
                                                         D3D12_MEASUREMENTS_ACTION_KEEP_ALL,nullptr,nullptr);
        std::fprintf(stderr,"D3D12 driver background work: disabled (hr=0x%08lx)\n",static_cast<unsigned long>(hr));
        d6->Release();
    }
}

class D3D12Presenter final : public Presenter {
public:
    explicit D3D12Presenter(const PresenterCreate& create):hwnd_(static_cast<HWND>(create.hwnd)),offscreen_(create.offscreen||!create.hwnd),
        offscreen_display_hdr_(create.offscreen_display_hdr||std::getenv("GDL_PRESENT_TEST_FORMAT")!=nullptr),options_(create.options),pending_width_(create.width),pending_height_(create.height) {
        context_=&shared_context();
        device_=context_->device;queue_=context_->queue;
        limit_driver_background_work(device_);
        // Tests (headless): GDL_PRESENT_TEST_FORMAT=hdr10|scrgb asks for that output format on the offscreen
        // presenter (simulated HDR display) or, with GDL_HDR_FORCE=1, on a hidden-window swap chain.
        if(const char* f=std::getenv("GDL_PRESENT_TEST_FORMAT")) {
            const std::string v=f;
            if(v=="hdr10")options_.format=OutputFormat::hdr10;else if(v=="scrgb")options_.format=OutputFormat::scrgb;
            if(const char* pw=std::getenv("GDL_HDR_PAPER_WHITE")){const float x=std::strtof(pw,nullptr);if(x>0)options_.hdr_paper_white=x;}
            if(const char* pk=std::getenv("GDL_HDR_PEAK")){const float x=std::strtof(pk,nullptr);if(x>0)options_.hdr_peak=x;}
        }
        // Tests: GDL_PRESENT_TEST_ADJUST=gamma,saturation,brightness,contrast,sharpness,scanlines sets the picture controls.
        if(const char* a=std::getenv("GDL_PRESENT_TEST_ADJUST")) {
            float v[6]={options_.gamma,options_.saturation,options_.brightness,options_.contrast,options_.sharpness,options_.scanline_strength};
            std::sscanf(a,"%f,%f,%f,%f,%f,%f",&v[0],&v[1],&v[2],&v[3],&v[4],&v[5]);
            options_.gamma=v[0];options_.saturation=v[1];options_.brightness=v[2];options_.contrast=v[3];options_.sharpness=v[4];options_.scanline_strength=v[5];
        }
        wake_.h=CreateEventW(nullptr,FALSE,FALSE,nullptr);
        fence_event_.h=CreateEventW(nullptr,FALSE,FALSE,nullptr);
        if(!wake_.h||!fence_event_.h)throw std::runtime_error("presenter: CreateEvent failed");
        ok(device_->CreateFence(0,D3D12_FENCE_FLAG_NONE,__uuidof(ID3D12Fence),out(fence_)),"CreateFence");
        for(auto& slot:slots_) {
            ok(device_->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT,__uuidof(ID3D12CommandAllocator),out(slot.allocator)),"CreateCommandAllocator");
        }
        ok(device_->CreateCommandList(0,D3D12_COMMAND_LIST_TYPE_DIRECT,slots_[0].allocator.get(),nullptr,__uuidof(ID3D12GraphicsCommandList),out(list_)),"CreateCommandList");
        ok(list_->Close(),"Close");
        D3D12_DESCRIPTOR_HEAP_DESC rtv{};rtv.Type=D3D12_DESCRIPTOR_HEAP_TYPE_RTV;rtv.NumDescriptors=back_buffers+6;   // + the composite target of the 2D layer, + the linear HDR10 picture, + UI layer and hud-free picture of a frame generator, + the ambient grid
        ok(device_->CreateDescriptorHeap(&rtv,__uuidof(ID3D12DescriptorHeap),out(rtv_heap_)),"RTV heap");
        D3D12_DESCRIPTOR_HEAP_DESC srv{};srv.Type=D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;srv.NumDescriptors=srv_hold_index+1;
        srv.Flags=D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
        ok(device_->CreateDescriptorHeap(&srv,__uuidof(ID3D12DescriptorHeap),out(srv_heap_)),"SRV heap");
        rtv_size_=device_->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
        srv_size_=device_->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
        const auto upload=heap_of(D3D12_HEAP_TYPE_UPLOAD);
        const auto cd=buffer_of(uint64_t(constant_stride)*frame_slots*constants_per_slot);
        ok(device_->CreateCommittedResource(&upload,D3D12_HEAP_FLAG_NONE,&cd,D3D12_RESOURCE_STATE_GENERIC_READ,nullptr,__uuidof(ID3D12Resource),out(constants_)),"constant buffer");
        ok(constants_->Map(0,nullptr,reinterpret_cast<void**>(&constants_map_)),"Map");
        create_pipelines();
        BOOL tearing=FALSE;
        if(SUCCEEDED(context_->factory->CheckFeatureSupport(DXGI_FEATURE_PRESENT_ALLOW_TEARING,&tearing,sizeof tearing)))tearing_=tearing!=FALSE;
        if(const char* fs=std::getenv("GDL_FULLSCREEN"))want_exclusive_=!offscreen_&&std::string(fs)=="exclusive";
        query_display();      // HDR capability of the display the window is on, before the swap chain format is chosen
        create_swap_chain();
        query_display();
        source_exchange().wake_event.store(wake_);
        source_exchange().consumer_attached.store(true);
        if(trace_path_&&*trace_path_)watch_thread_=std::thread([this]{watch_completions();});
        thread_=std::thread([this]{run();});
    }
    ~D3D12Presenter() override {
        {std::lock_guard lock(mutex_);stop_=true;}
        SetEvent(wake_);
        if(thread_.joinable())thread_.join();
        watch_stop_.store(true);
        if(watch_thread_.joinable())watch_thread_.join();
        source_exchange().consumer_attached.store(false);
        source_exchange().wake_event.store(nullptr);
        (void)source_exchange().waiting();   // takes the exchange lock: an end_write that already read the old handle has signalled it before wake_ closes
        try{wait_idle();}catch(...){}
        if(std::getenv("GDL_PRESENT_LOG"))std::fprintf(stderr,"PRESENTER: frames %llu, latency-object timeouts on the vsync-off path %llu%s\n",
            (unsigned long long)frame_index_,(unsigned long long)waitable_timeouts_total_,free_waitable_?"":" (path disabled)");
        release_swap_chain();
        if(dump_file_){std::fclose(dump_file_);dump_file_=nullptr;}   // GDL_PRESENT_DUMP file
    }

    // ------------------------------------------------------------ any thread
    void resize(uint32_t width,uint32_t height) override {
        {std::lock_guard lock(mutex_);pending_width_=width;pending_height_=height;resize_pending_=true;}
        SetEvent(wake_);
    }
    void set_minimised(bool minimised) override {if(minimised_.exchange(minimised)!=minimised)SetEvent(wake_);}
    void display_changed() override {{std::lock_guard lock(mutex_);display_pending_=true;resize_pending_=true;}SetEvent(wake_);}
    // A change of output format (SDR / HDR10 / scRGB) or sync/HDR metadata is applied on the
    // presenter thread by the resize path; pure picture/HUD slider tweaks only redraw. The frame-generation swap chain
    // (FSR frame generation on/off) is not part of PresentOptions: the presenter thread compares the provider's swap-chain
    // kind once per options change (options_dirty_), one virtual call instead of a resize per slider tick.
    void set_options(const PresentOptions& options) override {
        {
            std::lock_guard lock(mutex_);
            const bool need_resize=
                options.format!=options_.format||
                options.sync!=options_.sync||
                options.hdr_paper_white!=options_.hdr_paper_white||
                options.hdr_peak!=options_.hdr_peak||
                options.hdr_srgb_decode!=options_.hdr_srgb_decode;
            options_=options;
            redraw_=true;options_dirty_=true;
            if(need_resize)resize_pending_=true;
        }
        SetEvent(wake_);
    }
    void submit_cpu_image(const uint32_t* rgba,uint32_t width,uint32_t height,uint64_t sequence) override {
        if(!rgba||!width||!height)return;
        {
            std::lock_guard lock(mutex_);
            if(cpu_pending_&&cpu_sequence_!=sequence)++cpu_replaced_;
            cpu_pixels_.assign(rgba,rgba+size_t(width)*height);
            cpu_width_=width;cpu_height_=height;cpu_sequence_=sequence;cpu_pending_=true;++cpu_submitted_;
        }
        SetEvent(wake_);
    }
    void set_overlay(std::unique_ptr<OverlayFrame> frame) override {
        {
            std::lock_guard lock(mutex_);
            // Texture updates of a frame that was never drawn must not be lost.
            if(frame&&overlay_pending_&&overlay_next_)
                frame->textures.insert(frame->textures.begin(),std::make_move_iterator(overlay_next_->textures.begin()),std::make_move_iterator(overlay_next_->textures.end()));
            else if(!frame&&overlay_pending_&&overlay_next_)for(auto& t:overlay_next_->textures)orphan_textures_.push_back(std::move(t));
            overlay_next_=std::move(frame);overlay_pending_=true;
        }
        SetEvent(wake_);
    }
    bool gpu_source_active() const override {return source_exchange().published.load(std::memory_order_relaxed)!=0||picture::b_suppresses_a.load(std::memory_order_relaxed);}
    bool healthy() const override {return !failed_.load();}
    std::string error() const override {std::lock_guard lock(mutex_);return error_;}
    DisplayInfo display() const override {std::lock_guard lock(mutex_);return display_;}
    PresentStatistics statistics() const override {
        std::lock_guard lock(mutex_);
        PresentStatistics s=stats_;
        s.source_images=source_exchange().published.load()+cpu_submitted_;
        s.dropped_images=source_exchange().replaced_unseen.load()+cpu_replaced_;
        s.burst_images=source_exchange().burst_publishes.load();s.deepest_queue=source_exchange().deepest_queue.load();
        s.mean_interval_ms=interval_count_?interval_sum_ms_/double(interval_count_):0;
        return s;
    }
    bool capture_back_buffer(const std::string& path,unsigned timeout_ms) override {
        std::unique_lock lock(mutex_);
        capture_path_=path;capture_done_=false;redraw_=true;
        SetEvent(wake_);
        return capture_cv_.wait_for(lock,std::chrono::milliseconds(timeout_ms),[this]{return capture_done_;})&&capture_ok_;
    }

private:
    struct Slot {
        Ref<ID3D12CommandAllocator> allocator;
        uint64_t fence=0;
        Ref<ID3D12Resource> vertices,indices,upload;
        uint64_t vertex_bytes=0,index_bytes=0,upload_bytes=0;
        void* vertex_map=nullptr,*index_map=nullptr;   // overlay buffers stay mapped for the buffer's lifetime (upload heap)
        std::vector<Ref<ID3D12Resource>> garbage;     // released when the slot is reused
        uint64_t overlay_ids[overlay_texture_slots]{};
        unsigned overlay_count=0;
    };
    struct UiTexture { Ref<ID3D12Resource> texture; uint32_t width=0,height=0; };
    struct TraceRow { uint64_t frame; double wake,submit,done; uint32_t present_count,fs_present,fs_present_refresh,fs_sync_refresh; int32_t pixels; uint8_t fresh,from_b,vsync; uint64_t fence; double slot_wait_ms; double list_gpu_ms=-1;
        // GPU time of the parts of the list (timestamps after the source, after the upscaler) and CPU recording time
        // of the presentation part (upscale stage, post stage / built-in scaling, menu, HDR encode) without the source.
        double source_gpu_ms=-1,upscale_gpu_ms=-1,post_gpu_ms=-1,cpu_present_ms=-1; };
    struct Strip { Ref<ID3D12Resource> buffer; uint8_t* map=nullptr; uint32_t width=0,height=0; D3D12_PLACED_SUBRESOURCE_FOOTPRINT fp{}; int64_t row=-1; };
    static constexpr unsigned strip_rows=96;

    void create_pipelines() {
        D3D12_DESCRIPTOR_RANGE range{};range.RangeType=D3D12_DESCRIPTOR_RANGE_TYPE_SRV;range.NumDescriptors=1;
        D3D12_ROOT_PARAMETER params[2]{};
        params[0].ParameterType=D3D12_ROOT_PARAMETER_TYPE_CBV;params[0].ShaderVisibility=D3D12_SHADER_VISIBILITY_ALL;
        params[1].ParameterType=D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;params[1].DescriptorTable={1,&range};params[1].ShaderVisibility=D3D12_SHADER_VISIBILITY_PIXEL;
        D3D12_STATIC_SAMPLER_DESC samplers[2]{};
        for(unsigned i=0;i<2;++i) {
            samplers[i].Filter=i?D3D12_FILTER_MIN_MAG_MIP_LINEAR:D3D12_FILTER_MIN_MAG_MIP_POINT;
            samplers[i].AddressU=samplers[i].AddressV=samplers[i].AddressW=D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
            samplers[i].MaxLOD=D3D12_FLOAT32_MAX;samplers[i].ShaderRegister=i;samplers[i].ShaderVisibility=D3D12_SHADER_VISIBILITY_PIXEL;
        }
        D3D12_ROOT_SIGNATURE_DESC desc{};desc.NumParameters=2;desc.pParameters=params;desc.NumStaticSamplers=2;desc.pStaticSamplers=samplers;
        desc.Flags=D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT;
        Ref<ID3DBlob> blob,errors;
        ok(D3D12SerializeRootSignature(&desc,D3D_ROOT_SIGNATURE_VERSION_1,blob.put(),errors.put()),"root signature");
        ok(device_->CreateRootSignature(0,blob->GetBufferPointer(),blob->GetBufferSize(),__uuidof(ID3D12RootSignature),out(root_)),"CreateRootSignature");
        // Bytecode cache: <GDL_DATA_ROOT>/cache/presenter/presenter_<entry>_<fnv1a of source, entry, target>.cso
        // (about 40 ms of D3DCompile per start without it). Written atomically (shader_disk_cache.h).
        std::string cache_dir;
        if(const char* root=std::getenv("GDL_DATA_ROOT");root&&*root){
            std::error_code ec;const auto dir=std::filesystem::u8path(root)/"cache"/"presenter";
            std::filesystem::create_directories(dir,ec);if(!ec)cache_dir=dir.string();
        } else {
            // No data root (the program started by hand): the temporary folder, as the scene and Voodoo shaders do.
            std::error_code ec;const auto dir=std::filesystem::temp_directory_path(ec)/"gdl_presenter_shaders";
            if(!ec){std::filesystem::create_directories(dir,ec);if(!ec)cache_dir=dir.string();}
        }
        auto compile=[&](const char* entry,const char* target) {
            Ref<ID3DBlob> code,log;
            std::string cache;
            if(!cache_dir.empty()){
                uint64_t h=1469598103934665603ull;
                auto mix=[&](const char* p,size_t n){for(size_t i=0;i<n;++i){h^=static_cast<uint8_t>(p[i]);h*=1099511628211ull;}};
                mix(presenter_shader,sizeof presenter_shader-1);mix(entry,std::strlen(entry)+1);mix(target,std::strlen(target)+1);
                char name[96];std::snprintf(name,sizeof name,"/presenter_%s_%016llx.cso",entry,static_cast<unsigned long long>(h));
                cache=cache_dir+name;
                std::string bytes;
                if(gdl::shader_cache_read(cache,bytes)&&gdl::shader_cache_valid_dxbc(bytes)&&SUCCEEDED(D3DCreateBlob(bytes.size(),code.put()))){
                    std::memcpy(code->GetBufferPointer(),bytes.data(),bytes.size());return code;
                }
            }
            const HRESULT hr=D3DCompile(presenter_shader,sizeof presenter_shader-1,"presenter",nullptr,nullptr,entry,target,D3DCOMPILE_OPTIMIZATION_LEVEL3,0,code.put(),log.put());
            if(FAILED(hr))throw std::runtime_error(std::string("presenter shader: ")+(log?static_cast<const char*>(log->GetBufferPointer()):entry));
            if(!cache.empty())gdl::shader_cache_store(cache,code->GetBufferPointer(),code->GetBufferSize());
            return code;
        };
        vs_blit_=compile("vs_blit","vs_5_0");ps_blit_=compile("ps_blit","ps_5_0");ps_layer_=compile("ps_layer","ps_5_0");
        vs_ui_=compile("vs_ui","vs_5_0");ps_ui_=compile("ps_ui","ps_5_0");ps_encode_=compile("ps_encode_pq","ps_5_0");
        ps_ambient_sample_=compile("ps_ambient_sample","ps_5_0");ps_ambient_=compile("ps_ambient","ps_5_0");
        // Prewarm SDR8, HDR10 (R10G10B10A2 + FP16 draw target) and scRGB (FP16) pipelines at boot so HDR toggle has zero PSO stutter.
        gdl::pso::BuildScope build_scope;
        for(DXGI_FORMAT fmt : {DXGI_FORMAT_R8G8B8A8_UNORM,DXGI_FORMAT_R16G16B16A16_FLOAT,DXGI_FORMAT_R10G10B10A2_UNORM})
            create_format_pipelines(fmt);
    }
    struct FormatPipelines { Ref<ID3D12PipelineState> blit,ambient,layer,ui; };
    std::unordered_map<uint32_t,FormatPipelines> format_psos_;
    // Pipelines depend on the back-buffer format (SDR now; HDR10 / scRGB later).
    void create_format_pipelines(DXGI_FORMAT format) {
        if(format==pipeline_format_&&blit_pso_)return;
        auto cached=format_psos_.find(static_cast<uint32_t>(format));
        if(cached!=format_psos_.end()) {
            blit_pso_=cached->second.blit;ambient_pso_=cached->second.ambient;
            layer_pso_=cached->second.layer;ui_pso_=cached->second.ui;
            pipeline_format_=format;
            return;
        }
        D3D12_GRAPHICS_PIPELINE_STATE_DESC d{};
        d.pRootSignature=root_.get();
        d.VS={vs_blit_->GetBufferPointer(),vs_blit_->GetBufferSize()};d.PS={ps_blit_->GetBufferPointer(),ps_blit_->GetBufferSize()};
        d.BlendState.RenderTarget[0].RenderTargetWriteMask=D3D12_COLOR_WRITE_ENABLE_ALL;
        d.SampleMask=~0u;
        d.RasterizerState.FillMode=D3D12_FILL_MODE_SOLID;d.RasterizerState.CullMode=D3D12_CULL_MODE_NONE;d.RasterizerState.DepthClipEnable=TRUE;
        d.PrimitiveTopologyType=D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
        d.NumRenderTargets=1;d.RTVFormats[0]=format;d.SampleDesc.Count=1;
        FormatPipelines fp;
        ok(gdl::pso::create_graphics(device_,&d,GDL_PSO_SITE,out(fp.blit)),"blit pipeline");
        {
            D3D12_GRAPHICS_PIPELINE_STATE_DESC a=d;
            a.PS={ps_ambient_->GetBufferPointer(),ps_ambient_->GetBufferSize()};
            ok(gdl::pso::create_graphics(device_,&a,GDL_PSO_SITE,out(fp.ambient)),"ambient pipeline");
            if(!ambient_sample_pso_) {
                // the grid update blends the new sample over the previous grid (weight in alpha)
                a.PS={ps_ambient_sample_->GetBufferPointer(),ps_ambient_sample_->GetBufferSize()};a.RTVFormats[0]=DXGI_FORMAT_R16G16B16A16_FLOAT;
                auto& ab=a.BlendState.RenderTarget[0];
                ab.BlendEnable=TRUE;ab.SrcBlend=D3D12_BLEND_SRC_ALPHA;ab.DestBlend=D3D12_BLEND_INV_SRC_ALPHA;ab.BlendOp=D3D12_BLEND_OP_ADD;
                ab.SrcBlendAlpha=D3D12_BLEND_ONE;ab.DestBlendAlpha=D3D12_BLEND_ZERO;ab.BlendOpAlpha=D3D12_BLEND_OP_ADD;
                ok(gdl::pso::create_graphics(device_,&a,GDL_PSO_SITE,out(ambient_sample_pso_)),"ambient grid pipeline");
            }
        }
        if(!encode_pso_) {
            // HDR10 last pass: linear FP16 picture -> PQ into the R10G10B10A2 back buffer
            D3D12_GRAPHICS_PIPELINE_STATE_DESC e=d;
            e.PS={ps_encode_->GetBufferPointer(),ps_encode_->GetBufferSize()};e.RTVFormats[0]=DXGI_FORMAT_R10G10B10A2_UNORM;
            ok(gdl::pso::create_graphics(device_,&e,GDL_PSO_SITE,out(encode_pso_)),"PQ encode pipeline");
        }
        {
            D3D12_GRAPHICS_PIPELINE_STATE_DESC l=d;
            l.PS={ps_layer_->GetBufferPointer(),ps_layer_->GetBufferSize()};
            auto& lb=l.BlendState.RenderTarget[0];
            lb.BlendEnable=TRUE;lb.SrcBlend=D3D12_BLEND_ONE;lb.DestBlend=D3D12_BLEND_INV_SRC_ALPHA;lb.BlendOp=D3D12_BLEND_OP_ADD;
            lb.SrcBlendAlpha=D3D12_BLEND_ONE;lb.DestBlendAlpha=D3D12_BLEND_INV_SRC_ALPHA;lb.BlendOpAlpha=D3D12_BLEND_OP_ADD;
            ok(gdl::pso::create_graphics(device_,&l,GDL_PSO_SITE,out(fp.layer)),"layer pipeline");
            if(!composite_pso_) {
                // the same two pipelines for the composite target of the 2D layer (composite_layer)
                D3D12_GRAPHICS_PIPELINE_STATE_DESC c=d;c.RTVFormats[0]=DXGI_FORMAT_R16G16B16A16_FLOAT;
                ok(gdl::pso::create_graphics(device_,&c,GDL_PSO_SITE,out(composite_pso_)),"composite pipeline");
                l.RTVFormats[0]=DXGI_FORMAT_R16G16B16A16_FLOAT;
                ok(gdl::pso::create_graphics(device_,&l,GDL_PSO_SITE,out(composite_layer_pso_)),"composite layer pipeline");
                // the 2D layer drawn alone into the RGBA8 UI target of a frame generator (premultiplied, alpha accumulated)
                l.RTVFormats[0]=DXGI_FORMAT_R8G8B8A8_UNORM;
                ok(gdl::pso::create_graphics(device_,&l,GDL_PSO_SITE,out(ui_layer_pso_)),"UI layer pipeline");
            }
        }
        static const D3D12_INPUT_ELEMENT_DESC layout[]={
            {"POSITION",0,DXGI_FORMAT_R32G32_FLOAT,0,0,D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA,0},
            {"TEXCOORD",0,DXGI_FORMAT_R32G32_FLOAT,0,8,D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA,0},
            {"COLOR",0,DXGI_FORMAT_R8G8B8A8_UNORM,0,16,D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA,0}};
        d.VS={vs_ui_->GetBufferPointer(),vs_ui_->GetBufferSize()};d.PS={ps_ui_->GetBufferPointer(),ps_ui_->GetBufferSize()};
        d.InputLayout={layout,3};
        auto& blend=d.BlendState.RenderTarget[0];
        blend.BlendEnable=TRUE;blend.SrcBlend=D3D12_BLEND_SRC_ALPHA;blend.DestBlend=D3D12_BLEND_INV_SRC_ALPHA;blend.BlendOp=D3D12_BLEND_OP_ADD;
        blend.SrcBlendAlpha=D3D12_BLEND_ONE;blend.DestBlendAlpha=D3D12_BLEND_INV_SRC_ALPHA;blend.BlendOpAlpha=D3D12_BLEND_OP_ADD;
        ok(gdl::pso::create_graphics(device_,&d,GDL_PSO_SITE,out(fp.ui)),"overlay pipeline");
        blit_pso_=fp.blit;ambient_pso_=fp.ambient;layer_pso_=fp.layer;ui_pso_=fp.ui;
        format_psos_.emplace(static_cast<uint32_t>(format),std::move(fp));
        pipeline_format_=format;
    }
    static DXGI_FORMAT back_buffer_format(OutputFormat f) {
        switch(f){case OutputFormat::hdr10:return DXGI_FORMAT_R10G10B10A2_UNORM;case OutputFormat::scrgb:return DXGI_FORMAT_R16G16B16A16_FLOAT;default:return DXGI_FORMAT_R8G8B8A8_UNORM;}
    }
    static DXGI_COLOR_SPACE_TYPE color_space(OutputFormat f) {
        switch(f){case OutputFormat::hdr10:return DXGI_COLOR_SPACE_RGB_FULL_G2084_NONE_P2020;case OutputFormat::scrgb:return DXGI_COLOR_SPACE_RGB_FULL_G10_NONE_P709;default:return DXGI_COLOR_SPACE_RGB_FULL_G22_NONE_P709;}
    }
    static const char* format_name(OutputFormat f){return f==OutputFormat::hdr10?"hdr10":f==OutputFormat::scrgb?"scrgb":"sdr8";}
    // What is actually shown for a request: HDR only on a display that has Windows HDR switched on
    // (IDXGIOutput6::GetDesc1 colour space ST.2084). GDL_HDR_FORCE=1 skips the check (diagnosis).
    OutputFormat choose_output(OutputFormat wanted,std::string& note) const {
        note.clear();
        if(wanted==OutputFormat::sdr8)return wanted;
        static const bool force=[]{const char* v=std::getenv("GDL_HDR_FORCE");return v&&*v&&*v!='0';}();
        if(force)return wanted;
        std::lock_guard lock(mutex_);
        if(display_.hdr_active)return wanted;
        note=std::string("HDR requested (")+format_name(wanted)+") but "+(display_.output.empty()&&!offscreen_?"the display could not be identified":
            display_.hdr_supported?"Windows HDR is off on this display":"this display does not report HDR")+"; showing SDR";
        return OutputFormat::sdr8;
    }
    // Draw format of the frame: HDR10 frames are drawn in linear light (scRGB units) into an FP16 target
    // and encoded to PQ in a last pass, so that the 2D layer, the post stage and the menu blend in linear
    // light and the post stage sees an scRGB target (docs/gpu_live.md "Round 5").
    DXGI_FORMAT draw_format() const {return output_==OutputFormat::sdr8?format_:DXGI_FORMAT_R16G16B16A16_FLOAT;}
    void set_hdr_constants(Constants& c) const {
        if(output_==OutputFormat::sdr8)return;
        c.hdr[0]=1.0f;c.hdr[1]=std::max(hdr_paper_white_,1.0f)/80.0f;c.hdr[2]=std::max(hdr_peak_,1.0f)/80.0f;c.hdr[3]=hdr_srgb_?1.0f:0.0f;
    }
    void apply_color_space() {
        const DXGI_COLOR_SPACE_TYPE cs=color_space(output_);
        if(!swap_chain_)return;
        UINT support=0;
        if(SUCCEEDED(swap_chain_->CheckColorSpaceSupport(cs,&support))&&(support&DXGI_SWAP_CHAIN_COLOR_SPACE_SUPPORT_FLAG_PRESENT))swap_chain_->SetColorSpace1(cs);
        else if(output_!=OutputFormat::sdr8)output_note_="the swap chain refused the HDR colour space; colours will be wrong";
        if(output_==OutputFormat::hdr10) {
            // Static metadata: BT.2020 primaries, D65, peak / paper white as MaxCLL / MaxFALL.
            DXGI_HDR_METADATA_HDR10 md{};
            md.RedPrimary[0]=UINT16(0.708*50000);md.RedPrimary[1]=UINT16(0.292*50000);
            md.GreenPrimary[0]=UINT16(0.170*50000);md.GreenPrimary[1]=UINT16(0.797*50000);
            md.BluePrimary[0]=UINT16(0.131*50000);md.BluePrimary[1]=UINT16(0.046*50000);
            md.WhitePoint[0]=UINT16(0.3127*50000);md.WhitePoint[1]=UINT16(0.3290*50000);
            md.MaxMasteringLuminance=UINT(std::lround(hdr_peak_));md.MinMasteringLuminance=1;
            md.MaxContentLightLevel=UINT16(std::lround(std::min(hdr_peak_,65535.0f)));md.MaxFrameAverageLightLevel=UINT16(std::lround(std::min(hdr_paper_white_,65535.0f)));
            swap_chain_->SetHDRMetaData(DXGI_HDR_METADATA_TYPE_HDR10,sizeof md,&md);
        } else swap_chain_->SetHDRMetaData(DXGI_HDR_METADATA_TYPE_NONE,0,nullptr);
    }
    void publish_output_state() {
        std::lock_guard lock(mutex_);
        display_.output_mode=format_name(output_);display_.output_note=output_note_;display_.fullscreen=fullscreen_text_;
        stats_.back_buffer_width=width_;stats_.back_buffer_height=height_;
        stats_.swap_chain=offscreen_?std::string("offscreen textures, ")+std::to_string(buffer_count_)+" buffers":
            std::string(kind_==SwapChainKind::plain?"plain":kind_==SwapChainKind::streamline?"Streamline proxy":"FSR frame generation")+
            " flip-discard, "+std::to_string(buffer_count_)+" buffers"+(tearing_?", tearing allowed":"")+(exclusive_?", exclusive fullscreen":"");
        stats_.swap_chain+=std::string(", ")+format_name(output_);
    }
    void read_output_options() {
        std::lock_guard lock(mutex_);
        requested_output_=options_.format;hdr_paper_white_=options_.hdr_paper_white;hdr_peak_=options_.hdr_peak;hdr_srgb_=options_.hdr_srgb_decode;
    }
    bool wants_waitable() const {
        static const bool vblank=[]{const char* p=std::getenv("GDL_PRESENT_PACING");return p&&std::string(p)=="vblank";}();
        DeviceProvider& provider=device_provider();
        return provider.swap_chain_kind()!=SwapChainKind::fsr_frame_generation&&!provider.frame_generation_requested()&&!vblank;
    }
    // The current swap chain no longer fits: another provider kind, or DLSS-G switched since it was made. Off: the chain
    // has no waitable object, which would leave the session on the slow vertical-blank pacing. On again: the chain has one,
    // which Streamline forbids, and the provider arms DLSS-G only for a new swap chain (frame generation stayed off, with
    // Reflex holding the game at half the display rate, until the window was resized).
    bool swap_chain_outdated() const {
        if(offscreen_||!swap_chain_)return false;
        return device_provider().swap_chain_kind()!=kind_||
               bool(swap_flags_&DXGI_SWAP_CHAIN_FLAG_FRAME_LATENCY_WAITABLE_OBJECT)!=wants_waitable();
    }
    void create_swap_chain(uint32_t want_w=0,uint32_t want_h=0) {
        DeviceProvider& provider=device_provider();
        read_output_options();
        output_=choose_output(requested_output_,output_note_);
        format_=back_buffer_format(output_);
        if(!want_w||!want_h){std::lock_guard lock(mutex_);want_w=pending_width_;want_h=pending_height_;}   // resize() writes them from other threads
        width_=std::max<uint32_t>(want_w,8);height_=std::max<uint32_t>(want_h,8);
        if(offscreen_) {
            kind_=SwapChainKind::plain;
            create_offscreen_buffers();
        } else {
            DXGI_SWAP_CHAIN_DESC1 d{};
            d.Width=width_;d.Height=height_;
            d.Format=format_;d.SampleDesc.Count=1;d.BufferUsage=DXGI_USAGE_RENDER_TARGET_OUTPUT;d.BufferCount=back_buffers;
            d.Scaling=DXGI_SCALING_STRETCH;d.SwapEffect=DXGI_SWAP_EFFECT_FLIP_DISCARD;d.AlphaMode=DXGI_ALPHA_MODE_IGNORE;
            kind_=provider.swap_chain_kind();
            // Frame-latency waitable object, one frame deep, on the plain and the Streamline swap chains (without it
            // the Streamline proxy paced by WaitForVBlank ran the display at 93 Hz with DLSS Quality, docs/gpu_live.md
            // round 4). Not on the FSR frame-generation swap chain and not while DLSS-G is loaded (Streamline: no
            // waitable object with frame generation; the generator paces). It is what paces the every-refresh
            // path: see run(). GDL_PRESENT_PACING=vblank restores the WaitForVBlank loop for comparison.
            const bool waitable=wants_waitable();
            swap_flags_=(tearing_?DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING:0u)|(waitable?DXGI_SWAP_CHAIN_FLAG_FRAME_LATENCY_WAITABLE_OBJECT:0u);   // no ALLOW_MODE_SWITCH: exclusive keeps the desktop mode
            d.Flags=swap_flags_;
            ok(provider.create_swap_chain(context_->factory,queue_,hwnd_,d,kind_,swap_chain_.put()),"swap chain creation");
            if(waitable) {
                if(SUCCEEDED(swap_chain_->SetMaximumFrameLatency(1)))latency_waitable_=swap_chain_->GetFrameLatencyWaitableObject();
                free_waitable_=true;waitable_timeouts_=0;
            }
            context_->factory->MakeWindowAssociation(hwnd_,DXGI_MWA_NO_ALT_ENTER|DXGI_MWA_NO_WINDOW_CHANGES);
            apply_color_space();
            acquire_back_buffers();
            enter_exclusive();
        }
        provider.swap_chain_created(device_,width_,height_,format_);
        create_format_pipelines(draw_format());
        publish_output_state();
    }
    // GDL_FULLSCREEN=exclusive: DXGI exclusive fullscreen on the output the window is on, at the current
    // desktop mode (no ResizeTarget: the presenter never changes the display mode). Presents then tear
    // without the composition step (uncapped above the refresh rate with vsync off). Lost on Alt-Tab;
    // re-entered at the next resize or display change.
    void enter_exclusive() {
        exclusive_=false;
        if(!want_exclusive_||!swap_chain_){fullscreen_text_="borderless";return;}
        const HRESULT hr=swap_chain_->SetFullscreenState(TRUE,nullptr);
        if(SUCCEEDED(hr)) {
            exclusive_=true;fullscreen_text_="exclusive";
            // Flip-model swap chain: the buffers must be resized after the fullscreen transition and before the
            // next Present. Both callers have just acquired the back buffers, with the GPU idle and the provider
            // not yet told about them, so nothing else holds a reference.
            for(auto& b:back_)b.reset();
            ok(swap_chain_->ResizeBuffers(0,width_,height_,format_,swap_flags_),"ResizeBuffers (exclusive)");
            apply_color_space();
            acquire_back_buffers();
        } else {char t[96];std::snprintf(t,sizeof t,"exclusive (failed: 0x%08lx), borderless",(unsigned long)hr);fullscreen_text_=t;}
    }
    void leave_exclusive() {
        if(exclusive_&&swap_chain_)swap_chain_->SetFullscreenState(FALSE,nullptr);
        exclusive_=false;
    }
    bool still_exclusive() {
        if(!exclusive_||!swap_chain_)return false;
        BOOL state=FALSE;
        if(SUCCEEDED(swap_chain_->GetFullscreenState(&state,nullptr))&&!state){exclusive_=false;fullscreen_text_="exclusive (lost), borderless";publish_output_state();}
        return exclusive_;
    }
    void create_offscreen_buffers() {
        buffer_count_=back_buffers;
        D3D12_CPU_DESCRIPTOR_HANDLE rtv=rtv_heap_->GetCPUDescriptorHandleForHeapStart();
        for(unsigned i=0;i<buffer_count_;++i) {
            D3D12_RESOURCE_DESC d{};
            d.Dimension=D3D12_RESOURCE_DIMENSION_TEXTURE2D;d.Width=width_;d.Height=height_;d.DepthOrArraySize=1;d.MipLevels=1;
            d.Format=format_;d.SampleDesc.Count=1;d.Flags=D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
            const auto hp=heap_of(D3D12_HEAP_TYPE_DEFAULT);
            ok(device_->CreateCommittedResource(&hp,D3D12_HEAP_FLAG_NONE,&d,D3D12_RESOURCE_STATE_PRESENT,nullptr,__uuidof(ID3D12Resource),out(back_[i])),"offscreen back buffer");
            device_->CreateRenderTargetView(back_[i].get(),nullptr,rtv);
            rtv.ptr+=rtv_size_;
        }
    }
    void acquire_back_buffers() {
        DXGI_SWAP_CHAIN_DESC1 actual{};
        ok(swap_chain_->GetDesc1(&actual),"swap chain description");
        buffer_count_=std::min<unsigned>(actual.BufferCount,back_buffers);   // Streamline may reduce it
        D3D12_CPU_DESCRIPTOR_HANDLE rtv=rtv_heap_->GetCPUDescriptorHandleForHeapStart();
        for(unsigned i=0;i<buffer_count_;++i) {
            ok(swap_chain_->GetBuffer(i,__uuidof(ID3D12Resource),out(back_[i])),"GetBuffer");
            device_->CreateRenderTargetView(back_[i].get(),nullptr,rtv);
            rtv.ptr+=rtv_size_;
        }
    }
    void release_swap_chain() {
        for(auto& b:back_)b.reset();
        hdr_target_.reset();hdr_target_width_=hdr_target_height_=0;
        hudless_.reset();ui_.reset();hf_w_=hf_h_=0;hf_fmt_=DXGI_FORMAT_UNKNOWN;
        if(!swap_chain_)return;
        leave_exclusive();
        device_provider().swap_chain_releasing();
        if(latency_waitable_){CloseHandle(latency_waitable_);latency_waitable_=nullptr;}
        swap_chain_.reset();
        device_provider().swap_chain_released();
    }
    // The FP16 linear target of an HDR10 frame, back-buffer size, in PIXEL_SHADER_RESOURCE between frames.
    void ensure_hdr_target(Slot& slot) {
        if(hdr_target_&&hdr_target_width_==width_&&hdr_target_height_==height_)return;
        if(hdr_target_)slot.garbage.push_back(hdr_target_);
        D3D12_RESOURCE_DESC d{};
        d.Dimension=D3D12_RESOURCE_DIMENSION_TEXTURE2D;d.Width=width_;d.Height=height_;d.DepthOrArraySize=1;d.MipLevels=1;
        d.Format=DXGI_FORMAT_R16G16B16A16_FLOAT;d.SampleDesc.Count=1;d.Flags=D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
        D3D12_CLEAR_VALUE cv{};cv.Format=d.Format;cv.Color[3]=1;
        const auto hp=heap_of(D3D12_HEAP_TYPE_DEFAULT);
        ok(device_->CreateCommittedResource(&hp,D3D12_HEAP_FLAG_NONE,&d,D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE,&cv,__uuidof(ID3D12Resource),out(hdr_target_)),"HDR linear target");
        hdr_target_width_=width_;hdr_target_height_=height_;
        D3D12_CPU_DESCRIPTOR_HANDLE rtv=rtv_heap_->GetCPUDescriptorHandleForHeapStart();rtv.ptr+=size_t(rtv_hdr_index)*rtv_size_;
        device_->CreateRenderTargetView(hdr_target_.get(),nullptr,rtv);
        device_->CreateShaderResourceView(hdr_target_.get(),nullptr,srv_cpu(srv_hdr_index));
    }
    // ---- HUD-free inputs of a frame generator (docs/upscalers.md 13.1, docs/gpu_live.md "Round 11")
    // hudless_: the picture before the 2D layer, in the back buffer's format and colour space. ui_: the 2D layer alone,
    // RGBA8 premultiplied, SDR output only (an HDR layer would need the colour space of the back buffer). Both rest in
    // NON_PIXEL | PIXEL_SHADER_RESOURCE, where the frame generator reads them until the frame has been presented.
    static constexpr D3D12_RESOURCE_STATES read_state=D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE|D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
    void ensure_hud_free(Slot& slot) {
        const bool want_ui=output_==OutputFormat::sdr8;
        if(hudless_&&hf_w_==width_&&hf_h_==height_&&hf_fmt_==format_&&bool(ui_)==want_ui)return;
        if(hudless_)slot.garbage.push_back(hudless_);
        if(ui_)slot.garbage.push_back(ui_);
        hudless_={};ui_={};
        const auto hp=heap_of(D3D12_HEAP_TYPE_DEFAULT);
        D3D12_RESOURCE_DESC d{};
        d.Dimension=D3D12_RESOURCE_DIMENSION_TEXTURE2D;d.Width=width_;d.Height=height_;d.DepthOrArraySize=1;d.MipLevels=1;
        d.Format=format_;d.SampleDesc.Count=1;d.Flags=D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
        D3D12_CLEAR_VALUE cv{};cv.Format=d.Format;
        ok(device_->CreateCommittedResource(&hp,D3D12_HEAP_FLAG_NONE,&d,read_state,&cv,__uuidof(ID3D12Resource),out(hudless_)),"hud-free picture");
        hudless_->SetName(L"presenter hud-free picture");
        D3D12_CPU_DESCRIPTOR_HANDLE rtv=rtv_heap_->GetCPUDescriptorHandleForHeapStart();rtv.ptr+=size_t(rtv_hudless_index)*rtv_size_;
        device_->CreateRenderTargetView(hudless_.get(),nullptr,rtv);
        if(want_ui) {
            d.Format=DXGI_FORMAT_R8G8B8A8_UNORM;cv.Format=d.Format;
            ok(device_->CreateCommittedResource(&hp,D3D12_HEAP_FLAG_NONE,&d,read_state,&cv,__uuidof(ID3D12Resource),out(ui_)),"UI layer target");
            ui_->SetName(L"presenter UI layer");
            rtv=rtv_heap_->GetCPUDescriptorHandleForHeapStart();rtv.ptr+=size_t(rtv_ui_index)*rtv_size_;
            device_->CreateRenderTargetView(ui_.get(),nullptr,rtv);
        }
        hf_w_=width_;hf_h_=height_;hf_fmt_=format_;
    }
    // The picture just drawn into `draw` (RENDER_TARGET), before the 2D layer, into hudless_: a copy, or for HDR10 the
    // PQ encode of the linear picture. `draw` is left in RENDER_TARGET and bound again.
    void capture_hudless(const RenderTarget& draw,unsigned slot_index) {
        if(output_==OutputFormat::hdr10) {
            D3D12_RESOURCE_BARRIER b[2]={barrier(draw.resource,D3D12_RESOURCE_STATE_RENDER_TARGET,D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE),
                                         barrier(hudless_.get(),read_state,D3D12_RESOURCE_STATE_RENDER_TARGET)};
            list_->ResourceBarrier(2,b);
            RenderTarget h=draw;
            h.resource=hudless_.get();h.format=format_;
            h.rtv=rtv_heap_->GetCPUDescriptorHandleForHeapStart();h.rtv.ptr+=size_t(rtv_hudless_index)*rtv_size_;
            bind_common(h);
            const D3D12_VIEWPORT vp{0,0,float(width_),float(height_),0,1};
            const D3D12_RECT sc{0,0,LONG(width_),LONG(height_)};
            list_->RSSetViewports(1,&vp);list_->RSSetScissorRects(1,&sc);
            list_->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
            list_->SetPipelineState(encode_pso_.get());
            list_->SetGraphicsRootConstantBufferView(0,constants_->GetGPUVirtualAddress()+uint64_t(slot_index)*constants_per_slot*constant_stride);
            list_->SetGraphicsRootDescriptorTable(1,srv_gpu(srv_hdr_index));
            list_->DrawInstanced(3,1,0,0);
            for(auto& x:b)std::swap(x.Transition.StateBefore,x.Transition.StateAfter);
            list_->ResourceBarrier(2,b);
            bind_common(draw);
            return;
        }
        D3D12_RESOURCE_BARRIER b[2]={barrier(draw.resource,D3D12_RESOURCE_STATE_RENDER_TARGET,D3D12_RESOURCE_STATE_COPY_SOURCE),
                                     barrier(hudless_.get(),read_state,D3D12_RESOURCE_STATE_COPY_DEST)};
        list_->ResourceBarrier(2,b);
        list_->CopyResource(hudless_.get(),draw.resource);
        for(auto& x:b)std::swap(x.Transition.StateBefore,x.Transition.StateAfter);
        list_->ResourceBarrier(2,b);
    }
    // ---- Picture hold (presenter_picture.h): the picture just drawn into `draw` (RENDER_TARGET), before the menu
    // overlay, copied into hold_ when a transition asked for it. Same format as `draw` (the linear FP16 picture of an
    // HDR frame included), so the overlay shows it back 1:1 without a colour conversion.
    Ref<ID3D12Resource> hold_;
    const bool hold_test_=[]{const char* v=std::getenv("GDL_PRESENT_HOLD_TEST");return v&&*v=='1';}();
    uint64_t hold_test_id_=0;
    uint32_t hold_w_=0,hold_h_=0;DXGI_FORMAT hold_fmt_=DXGI_FORMAT_UNKNOWN;
    uint64_t hold_done_=0;
    void capture_hold(const RenderTarget& draw,Slot& slot) {
        const uint64_t want=picture::hold_request.load(std::memory_order_acquire);
        if(want==hold_done_)return;
        if(!hold_||hold_w_!=draw.width||hold_h_!=draw.height||hold_fmt_!=draw.format) {
            picture::hold_ready.store(0,std::memory_order_release);
            if(hold_)slot.garbage.push_back(hold_);
            hold_={};
            D3D12_RESOURCE_DESC d{};
            d.Dimension=D3D12_RESOURCE_DIMENSION_TEXTURE2D;d.Width=draw.width;d.Height=draw.height;d.DepthOrArraySize=1;d.MipLevels=1;
            d.Format=draw.format;d.SampleDesc.Count=1;
            const auto hp=heap_of(D3D12_HEAP_TYPE_DEFAULT);
            ok(device_->CreateCommittedResource(&hp,D3D12_HEAP_FLAG_NONE,&d,D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE,nullptr,__uuidof(ID3D12Resource),out(hold_)),"held picture");
            hold_->SetName(L"presenter held picture");
            // alpha reads as 1: a back buffer's alpha is not a coverage
            D3D12_SHADER_RESOURCE_VIEW_DESC sv{};
            sv.Format=draw.format;sv.ViewDimension=D3D12_SRV_DIMENSION_TEXTURE2D;sv.Texture2D.MipLevels=1;
            sv.Shader4ComponentMapping=D3D12_ENCODE_SHADER_4_COMPONENT_MAPPING(D3D12_SHADER_COMPONENT_MAPPING_FROM_MEMORY_COMPONENT_0,
                D3D12_SHADER_COMPONENT_MAPPING_FROM_MEMORY_COMPONENT_1,D3D12_SHADER_COMPONENT_MAPPING_FROM_MEMORY_COMPONENT_2,D3D12_SHADER_COMPONENT_MAPPING_FORCE_VALUE_1);
            device_->CreateShaderResourceView(hold_.get(),&sv,srv_cpu(srv_hold_index));
            hold_w_=draw.width;hold_h_=draw.height;hold_fmt_=draw.format;
        }
        D3D12_RESOURCE_BARRIER b[2]={barrier(draw.resource,D3D12_RESOURCE_STATE_RENDER_TARGET,D3D12_RESOURCE_STATE_COPY_SOURCE),
                                     barrier(hold_.get(),D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE,D3D12_RESOURCE_STATE_COPY_DEST)};
        list_->ResourceBarrier(2,b);
        list_->CopyResource(hold_.get(),draw.resource);
        for(auto& x:b)std::swap(x.Transition.StateBefore,x.Transition.StateAfter);
        list_->ResourceBarrier(2,b);
        hold_done_=want;
        picture::hold_ready.store(want,std::memory_order_release);
    }
    Ref<ID3D12Resource> hudless_,ui_;
    uint32_t hf_w_=0,hf_h_=0;DXGI_FORMAT hf_fmt_=DXGI_FORMAT_UNKNOWN;
    bool hud_free_now_=false,ui_now_=false;       // this frame made hudless_ (and filled ui_)
    Ref<ID3D12PipelineState> ui_layer_pso_;
    void wait_for(uint64_t value) {
        if(fence_->GetCompletedValue()>=value)return;
        ok(fence_->SetEventOnCompletion(value,fence_event_),"SetEventOnCompletion");
        // A wait that times out must not return as if the GPU had finished: the slot's allocator and upload memory
        // would be reused while the GPU still reads them. Device removed -> error; otherwise keep waiting (a long
        // shader compile or a TDR recovery), and give up with an error after a minute.
        for(int tries=0;WaitForSingleObject(fence_event_,10000)!=WAIT_OBJECT_0;++tries) {
            ok(device_->GetDeviceRemovedReason(),"GPU wait (device removed)");
            if(fence_->GetCompletedValue()>=value)return;
            if(tries>=5)throw std::runtime_error("presenter: GPU wait timed out (60 s without device removal)");
        }
    }
    void wait_idle(){ok(queue_->Signal(fence_.get(),++fence_value_),"Signal");wait_for(fence_value_);}
    void apply_resize() {
        uint32_t w,h;bool display;
        {std::lock_guard lock(mutex_);w=pending_width_;h=pending_height_;display=display_pending_;resize_pending_=false;display_pending_=false;}
        if(display)query_display();   // HDR on/off or another display: the output decision below needs it
        const float old_paper=hdr_paper_white_,old_peak=hdr_peak_;
        read_output_options();
        std::string note;
        const OutputFormat output=choose_output(requested_output_,note);
        DeviceProvider& provider=device_provider();
        const bool kind_change=swap_chain_outdated();
        const bool format_change=output!=output_;
        const bool size_change=w&&h&&(w!=width_||h!=height_);
        if(size_change||format_change||kind_change||(want_exclusive_&&!exclusive_&&display)) {
            wait_idle();
            if(!w||!h){w=width_;h=height_;}
            for(auto& b:back_)b.reset();
            if(offscreen_) {
                output_=output;output_note_=note;format_=back_buffer_format(output_);width_=w;height_=h;
                create_offscreen_buffers();
                create_format_pipelines(draw_format());
            } else {
                provider.swap_chain_releasing();
                if(kind_change) {
                    // A change of provider kind (frame generation setting) needs a new swap chain, not a resize.
                    leave_exclusive();
                    if(latency_waitable_){CloseHandle(latency_waitable_);latency_waitable_=nullptr;}
                    swap_chain_.reset();provider.swap_chain_released();
                    create_swap_chain(w,h);
                } else {
                    // Format changes (SDR <-> HDR10 <-> scRGB) are a ResizeBuffers with the new format, then SetColorSpace1.
                    output_=output;output_note_=note;format_=back_buffer_format(output_);
                    ok(swap_chain_->ResizeBuffers(0,w,h,format_,swap_flags_),"ResizeBuffers");
                    width_=w;height_=h;
                    apply_color_space();
                    acquire_back_buffers();
                    if(want_exclusive_&&!still_exclusive())enter_exclusive();
                    provider.swap_chain_created(device_,width_,height_,format_);
                    create_format_pipelines(draw_format());
                }
            }
            if(UpscaleStage* stage=upscale_stage.load())stage->resize(width_,height_);
            {std::lock_guard lock(mutex_);++stats_.resizes;}
            publish_output_state();
        } else {
            if(note!=output_note_) {output_note_=note;publish_output_state();}
            // HDR10 static metadata (MaxCLL / MaxFALL) follows a paper-white or peak change without a new format;
            // before, it kept the values of the last format change until the next one.
            if(output_==OutputFormat::hdr10&&swap_chain_&&(old_paper!=hdr_paper_white_||old_peak!=hdr_peak_))apply_color_space();
        }
        if(display||!vblank_output_)query_display();
    }
    // The output the window is on: the swap chain's containing output, or (before the swap chain exists)
    // the adapter output whose monitor holds the window.
    Ref<IDXGIOutput> find_output() {
        Ref<IDXGIOutput> output;
        // FSR's frame generation swap chain (1.1.3) answers S_OK without an output: the window's monitor is looked up then, or
        // the display counted as unknown (60 Hz, so half the frame rate on a 120 Hz screen, and no HDR).
        if(swap_chain_&&SUCCEEDED(swap_chain_->GetContainingOutput(output.put()))&&output)return output;
        output.reset();
        if(!hwnd_)return output;
        const HMONITOR monitor=MonitorFromWindow(hwnd_,MONITOR_DEFAULTTONEAREST);
        Ref<IDXGIAdapter1> adapter;
        for(UINT a=0;SUCCEEDED(context_->factory->EnumAdapters1(a,adapter.put()));++a) {
            Ref<IDXGIOutput> o;
            for(UINT i=0;SUCCEEDED(adapter->EnumOutputs(i,o.put()));++i) {
                DXGI_OUTPUT_DESC d{};
                if(SUCCEEDED(o->GetDesc(&d))&&d.Monitor==monitor)return o;
            }
        }
        return Ref<IDXGIOutput>();
    }
    // The display's true refresh rate: a display mode has whole Hz only (59 for 59.94, 143 for 143.86), and frames paced
    // by those (frame generation: two refreshes a frame) fall one refresh behind the display about once a second.
    static double exact_refresh(const WCHAR* device,double whole) {
        std::vector<DISPLAYCONFIG_PATH_INFO> paths;std::vector<DISPLAYCONFIG_MODE_INFO> modes;
        for(int attempt=0;attempt<3;++attempt) {
            UINT32 path_count=0,mode_count=0;
            if(GetDisplayConfigBufferSizes(QDC_ONLY_ACTIVE_PATHS,&path_count,&mode_count)!=ERROR_SUCCESS)return whole;
            paths.resize(path_count);modes.resize(mode_count);
            const LONG result=QueryDisplayConfig(QDC_ONLY_ACTIVE_PATHS,&path_count,paths.data(),&mode_count,modes.data(),nullptr);
            if(result==ERROR_INSUFFICIENT_BUFFER)continue;   // the displays changed in between
            if(result!=ERROR_SUCCESS)return whole;
            for(UINT32 i=0;i<path_count;++i) {
                DISPLAYCONFIG_SOURCE_DEVICE_NAME name{};
                name.header.type=DISPLAYCONFIG_DEVICE_INFO_GET_SOURCE_NAME;name.header.size=sizeof name;
                name.header.adapterId=paths[i].sourceInfo.adapterId;name.header.id=paths[i].sourceInfo.id;
                if(DisplayConfigGetDeviceInfo(&name.header)!=ERROR_SUCCESS||std::wcscmp(name.viewGdiDeviceName,device)!=0)continue;
                const DISPLAYCONFIG_RATIONAL& rate=paths[i].targetInfo.refreshRate;
                const double hz=rate.Denominator?double(rate.Numerator)/double(rate.Denominator):0.0;
                if(std::fabs(hz-whole)<=1.0)return hz;       // else interlaced, or another display of a mirrored pair
            }
            return whole;
        }
        return whole;
    }
    void query_display() {
        DisplayInfo info;
        {std::lock_guard lock(mutex_);info.output_mode=display_.output_mode;info.output_note=display_.output_note;info.fullscreen=display_.fullscreen;}
        info.adapter=context_->adapter_name;info.tearing_supported=tearing_;
        vblank_output_.reset();
        if(offscreen_) {
            // tests: a simulated 3840 x 2160, 60 Hz display, HDR as the caller says
            info.output="offscreen";info.width=3840;info.height=2160;info.refresh_hz=60;
            info.hdr_active=info.hdr_supported=offscreen_display_hdr_;info.max_luminance=info.hdr_active?1000.0f:270.0f;info.bits_per_color=info.hdr_active?10:8;
        } else if(Ref<IDXGIOutput> output=find_output()) {
            Ref<IDXGIOutput6> six;
            if(SUCCEEDED(output->QueryInterface(__uuidof(IDXGIOutput6),out(six)))) {
                DXGI_OUTPUT_DESC1 d{};
                if(SUCCEEDED(six->GetDesc1(&d))) {
                    char name[64];WideCharToMultiByte(CP_UTF8,0,d.DeviceName,-1,name,sizeof name,nullptr,nullptr);
                    info.output=name;
                    info.width=uint32_t(d.DesktopCoordinates.right-d.DesktopCoordinates.left);
                    info.height=uint32_t(d.DesktopCoordinates.bottom-d.DesktopCoordinates.top);
                    info.hdr_active=d.ColorSpace==DXGI_COLOR_SPACE_RGB_FULL_G2084_NONE_P2020;
                    info.max_luminance=d.MaxLuminance;info.min_luminance=d.MinLuminance;info.max_full_frame_luminance=d.MaxFullFrameLuminance;
                    info.bits_per_color=d.BitsPerColor;
                    // Windows reports an SDR colour space while HDR is switched off; a
                    // panel that can do HDR still reports its real peak luminance.
                    info.hdr_supported=info.hdr_active||d.MaxLuminance>400.0f;
                    DEVMODEW mode{};mode.dmSize=sizeof mode;
                    if(EnumDisplaySettingsW(d.DeviceName,ENUM_CURRENT_SETTINGS,&mode))info.refresh_hz=mode.dmDisplayFrequency>1?exact_refresh(d.DeviceName,double(mode.dmDisplayFrequency)):0.0;
                }
            }
            if(swap_chain_)vblank_output_=output;
        }
        if(info.refresh_hz<=1)info.refresh_hz=60;
        refresh_hz_=info.refresh_hz;
        device_provider().display_rate(refresh_hz_);
        std::lock_guard lock(mutex_);
        display_=info;
    }
    // ------------------------------------------------------------ presenter thread
    void run() {
        perf::name_thread("render");
        // Frame pacing: the presenter's short bursts of work must not wait behind background processes
        // for a scheduler quantum (measured 20-90 ms render stalls under full machine load, 2026-11-18).
        SetThreadPriority(GetCurrentThread(),THREAD_PRIORITY_ABOVE_NORMAL);
        try {
            Clock::time_point last_present{},last_fresh{};
            bool last_active=false;
            while(true) {
                PresentOptions options;
                bool resize,redraw,overlay_changed,capture,options_changed;
                {
                    std::lock_guard lock(mutex_);
                    if(stop_)break;
                    options=options_;resize=resize_pending_;redraw=redraw_;overlay_changed=overlay_pending_;capture=!capture_path_.empty()&&!capture_done_;
                    options_changed=options_dirty_;options_dirty_=false;
                }
                // An options change that switched FSR frame generation (its proxy swap chain) on or off: a new swap chain.
                if(!resize&&!offscreen_&&options_changed)resize=swap_chain_outdated();
                // Streamline came up in the background (deferred start): the next swap chain is its proxy.
                if(!resize&&!offscreen_) {
                    const uint32_t generation=device_provider().state_generation();
                    if(generation!=provider_generation_){provider_generation_=generation;resize=swap_chain_outdated();}
                }
                if(resize){apply_resize();redraw=true;}
                // Variable refresh without a frame cap (2026-11-18, perf_pacing): keep the frame rate just
                // inside the panel's range (the Reflex limiter formula, hz - hz^2/3600: 144 Hz -> 138,
                // 240 Hz -> 224) so that frames never arrive faster than the display can follow (tearing,
                // uneven frame times at the top of the range). GDL_VRR_AUTO_CAP=0 turns it off.
                // A cap chosen at or above the panel's rate needs it as much as no cap at all.
                if(options.sync==SyncMode::vrr&&!offscreen_&&refresh_hz_>30&&vrr_auto_cap_) {
                    const unsigned top=unsigned(std::floor(refresh_hz_-refresh_hz_*refresh_hz_/3600.0));
                    options.frame_cap=options.frame_cap?std::min(options.frame_cap,top):top;
                }
                const bool vsync=options.sync==SyncMode::vsync;
                // One displayed frame per refresh with vsync: wait for the vertical
                // blank first, then take the newest image, so at most one frame is
                // ever queued (no frame-latency waitable object is used).
                const bool every_refresh=continuous_||scene_source.load()!=nullptr||post_stage.load()!=nullptr;
                // With a scene source (or a post stage) every displayed frame is a new picture, with
                // vsync and without it: without vsync the loop runs as fast as the frame cap allows.
                if(!every_refresh&&!redraw&&!overlay_changed&&!capture&&!source_exchange().waiting()&&!cpu_ready()) {
                    WaitForSingleObject(wake_,100);
                    continue;
                }
                // Minimised: nothing is seen. The sources keep being drained a few times a second, so that nothing
                // piles up and the first frame after the restore is current; resize() on the restore wakes the loop.
                if(minimised_.load(std::memory_order_relaxed)&&!offscreen_&&!capture) {
                    WaitForSingleObject(wake_,100);
                    if(minimised_.load(std::memory_order_relaxed)&&Clock::now()-last_present<std::chrono::milliseconds(95))continue;
                }
                DeviceProvider& provider=device_provider();
                frame_generation_=provider.frame_generation_active();
                overlap_now_=false;
                vsync_interval_=vsync&&!frame_generation_?vsync_refreshes_per_frame(refresh_hz_,options.frame_cap):1;
                if(frame_generation_) {
                    // A frame generator doubles the rate (docs/upscalers.md 13): the port renders at half the
                    // display rate at evenly spaced display times and adds no vsync wait of its own. DLSS-G
                    // limits the rendered rate itself (Reflex frame limit from display_rate); otherwise the
                    // frames are spaced by two refreshes here.
                    if(!provider.generator_paces())sleeper_.until(last_present+std::chrono::duration_cast<Clock::duration>(std::chrono::duration<double>(2.0/refresh_hz_)));
                } else if(!vsync&&latency_waitable_&&(exclusive_||(every_refresh&&(free_waitable_||latency_recovered())))) {
                    // Vsync off (immediate, VRR), exclusive or borderless: one frame queued, then render the next as
                    // soon as it is taken (independent flip / tearing: right away; composed: at the compositor's
                    // refresh, where a faster frame would be discarded unseen anyway). Without this wait the borderless
                    // VRR / immediate path queued up to three frames behind a GPU-bound frame (begin_slot only waits
                    // for the slot's fence), adding up to two frames of input latency. A window whose presents are
                    // never retired (a hidden window can be one) times out: after three timeouts in a row this path
                    // goes back to the frame cap alone.
                    // The wait itself happens in render_and_present after the frame is recorded, right before it is
                    // submitted (benchmark 2026-12-05): recording the scene (~15 ms CPU at MAX) then overlaps the GPU
                    // work of the frame before, and the queue stays one frame deep. GDL_PRESENT_WAIT_EARLY=1: wait here.
                    if(wait_early_)latency_wait();else latency_wait_pending_=true;
                    if(options.frame_cap)wait_free_cap(options.frame_cap,last_present);
                } else if(vsync&&every_refresh&&latency_waitable_) {
                    // Every refresh gets a frame: wait until the swap chain has shown the frame queued
                    // before (one frame deep), then build the next one. The frame is then always
                    // waiting when the display finishes a scanout. WaitForVBlank is not used here: on
                    // a variable-refresh display the blank follows our own Present, so a loop that
                    // waits for the blank before it starts a frame makes every refresh one render
                    // time longer than the panel needs (measured: 12 to 17 ms periods for seconds
                    // after any stall, docs/gpu_live.md round 3).
                    // Heavy scenes: recording and GPU work one after the other can miss a refresh that each alone
                    // would make. The wait then moves to just before the submit, as without vsync (choose_overlap).
                    overlap_now_=choose_overlap(vsync_interval_/refresh_hz_);
                    if(!overlap_now_)WaitForSingleObject(latency_waitable_,100);
                } else if(vsync) {
                    if(!vblank_output_||FAILED(vblank_output_->WaitForVBlank()))sleeper_.until(last_present+std::chrono::duration_cast<Clock::duration>(std::chrono::duration<double>(1.0/refresh_hz_)));
                } else if(options.frame_cap) {
                    wait_free_cap(options.frame_cap,last_present);
                }
                // Measured at the vertical blank (not at the return of Present, which
                // is not aligned to the display), so intervals are whole refreshes.
                const auto now=Clock::now();
                // Even cadence for source A: the game delivers a scanout every 16.56 ms
                // with a few milliseconds of jitter. On a display faster than that
                // (120 Hz: two refreshes per scanout) showing each image at the first
                // blank after it arrives gives 8 / 16 / 25 ms steps. Hold a new image
                // until the previous one has had its share of refreshes, unless a
                // second one is already waiting.
                if(vsync&&!frame_generation_&&!every_refresh&&!redraw&&!overlay_changed&&!capture&&last_active) {   // never when every refresh is presented: a skipped present after the waitable wait stalls the loop 100 ms
                    const double share=std::floor(0.01656*refresh_hz_+0.5);
                    const unsigned waiting=source_exchange().waiting();
                    if(share>=2&&waiting==1&&std::chrono::duration<double>(now-last_fresh).count()<(share-0.5)/refresh_hz_)continue;
                }
                {std::lock_guard lock(mutex_);redraw_=false;}
                wake_time_=std::chrono::duration<double>(now.time_since_epoch()).count();
                const bool fresh=render_and_present(options,vsync);
                // Intervals are measured from one present of a new image to the
                // next, whatever was re-presented in between (menu, overlays).
                // A gap above 250 ms is a pause, not a presentation hitch.
                if(fresh) {
                    if(last_active) {
                        const double ms=std::chrono::duration<double,std::milli>(now-last_fresh).count();
                        if(ms<250.0)account_interval(ms,vsync,options.frame_cap);
                    }
                    last_fresh=now;last_active=true;
                }
                if(!vsync&&last_present!=Clock::time_point{}) {
                    // uncapped: the spacing of the frames themselves, smoothed, is the display interval
                    const double dt=std::chrono::duration<double>(now-last_present).count();
                    if(dt>0&&dt<0.1)free_interval_=free_interval_>0?free_interval_*0.9+dt*0.1:dt;
                }
                last_present=now;
            }
            wait_idle();
            write_trace();
        } catch(const std::exception& e) {
            {std::lock_guard lock(mutex_);error_=e.what();++stats_.device_errors;capture_done_=true;capture_ok_=false;}
            capture_cv_.notify_all();
            failed_.store(true);
        }
    }
    bool cpu_ready(){std::lock_guard lock(mutex_);return cpu_pending_;}
    // Frame cap on a fixed grid (2026-11-18, perf_pacing): each frame starts one period after the previous
    // frame's planned start, not after its actual wake-up, so wake-up latency does not add up (measured before:
    // cap 120 gave 117.0 frames per second, cap 240 gave 223). More than a period behind (a stall), the grid
    // restarts from now instead of catching up with a burst.
    Clock::time_point cap_next_{};
    void wait_frame_cap(unsigned cap) {
        const auto period=std::chrono::duration_cast<Clock::duration>(std::chrono::duration<double>(1.0/cap));
        const auto now=Clock::now();
        if(cap_next_==Clock::time_point{}||cap_next_+period<now)cap_next_=now;
        sleeper_.until(cap_next_);
        cap_next_+=period;
    }
    // Vsync off with a cap. 30 is the arcade's own picture rate (Original, no in-between frames): the game makes
    // 30.19 pictures a second, so a 30.00 Hz timer skipped one every five seconds and let the delay creep over a
    // whole picture. Each picture is presented when it arrives instead; anything else that must be shown
    // (menu, overlay, resize, the arcade picture while the scene source has none) ends the wait too.
    void wait_free_cap(unsigned cap,Clock::time_point last_present) {
        ImageSource* const source=scene_source.load();
        if(cap!=30||!source||!source->announces_images()) {wait_frame_cap(cap);return;}
        cap_next_={};
        const auto soonest=last_present+std::chrono::milliseconds(16),latest=last_present+std::chrono::milliseconds(45);
        sleeper_.until(soonest);
        for(;;) {
            if(source->image_waiting()||(!last_from_b_&&source_exchange().waiting()))return;
            {
                std::lock_guard lock(mutex_);
                if(stop_||resize_pending_||redraw_||overlay_pending_||options_dirty_||(!capture_path_.empty()&&!capture_done_))return;
            }
            const auto now=Clock::now();
            if(now>=latest)return;
            sleeper_.until(now+std::chrono::milliseconds(1));
        }
    }
    // The wait for the swap chain was given up after three timeouts in a row (a window that is hidden, a long stall).
    // Asked once a second without waiting, so that the queue is one frame deep again as soon as presents retire.
    bool latency_recovered() {
        const auto now=Clock::now();
        if(now<waitable_probe_)return false;
        waitable_probe_=now+std::chrono::seconds(1);
        if(WaitForSingleObject(latency_waitable_,0)!=WAIT_OBJECT_0)return false;
        latency_taken_=true;   // by the frame about to be made
        free_waitable_=true;waitable_timeouts_=0;
        return true;
    }
    void account_interval(double ms,bool vsync,unsigned cap) {
        static const double edges[PresentStatistics::buckets-1]={2,4,6,8.5,12.5,17.5,25,35,50};
        unsigned bucket=0;while(bucket<PresentStatistics::buckets-1&&ms>=edges[bucket])++bucket;
        // Expected spacing: the refresh with vsync; otherwise the source's own
        // cadence (one scanout, 16.56 ms) or the cap when that is slower.
        double expected=std::max(vsync?1000.0*vsync_interval_/refresh_hz_:0.0,16.56);
        if(cap)expected=std::max(expected,1000.0/cap);
        std::lock_guard lock(mutex_);
        ++stats_.histogram[bucket];
        interval_sum_ms_+=ms;++interval_count_;
        stats_.max_interval_ms=std::max(stats_.max_interval_ms,ms);
        if(ms>1.5*expected)++stats_.late_presents;
    }
    static double seconds_now(){return std::chrono::duration<double>(Clock::now().time_since_epoch()).count();}
    void copy_strips(unsigned slot_index,ID3D12Resource* back) {
        Strip& s=strips_[slot_index];
        if(!s.buffer||s.width!=width_||s.height!=height_||s.fp.Footprint.Format!=format_) {   // a format change (SDR <-> HDR) keeps the size
            D3D12_RESOURCE_DESC d{};
            d.Dimension=D3D12_RESOURCE_DIMENSION_TEXTURE2D;d.Width=width_;d.Height=strip_rows;d.DepthOrArraySize=1;d.MipLevels=1;d.Format=format_;d.SampleDesc.Count=1;
            UINT64 total=0;
            device_->GetCopyableFootprints(&d,0,1,0,&s.fp,nullptr,nullptr,&total);
            const auto rb=heap_of(D3D12_HEAP_TYPE_READBACK);const auto bd=buffer_of(total);
            s.map=nullptr;
            ok(device_->CreateCommittedResource(&rb,D3D12_HEAP_FLAG_NONE,&bd,D3D12_RESOURCE_STATE_COPY_DEST,nullptr,__uuidof(ID3D12Resource),out(s.buffer)),"strip buffer");
            ok(s.buffer->Map(0,nullptr,reinterpret_cast<void**>(&s.map)),"Map strip");
            s.width=width_;s.height=height_;
        }
        D3D12_TEXTURE_COPY_LOCATION dst{};dst.pResource=s.buffer.get();dst.Type=D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;dst.PlacedFootprint=s.fp;
        D3D12_TEXTURE_COPY_LOCATION src{};src.pResource=back;src.Type=D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        for(unsigned k=0;k<strip_rows;++k) {
            const UINT y=UINT((uint64_t(height_)*(2*k+1))/(2*strip_rows));
            const D3D12_BOX box{0,y,0,width_,y+1,1};
            list_->CopyTextureRegion(&dst,0,k,0,&src,&box);
        }
    }
    // Pixels of the strip that differ from the frame before by more than 6 levels in a channel.
    void finish_strip(Strip& s) {
        if(s.row<0||!s.map)return;
        const size_t bytes=size_t(s.width)*(s.fp.Footprint.Format==DXGI_FORMAT_R16G16B16A16_FLOAT?8:4);   // the strip's own format: format_ may have changed since it was copied
        const int64_t differing=strip_compare_update(s.map+s.fp.Offset,s.fp.Footprint.RowPitch,strip_rows,bytes,prev_strip_);
        if(differing>=0&&size_t(s.row)<trace_.size())trace_[size_t(s.row)].pixels=int32_t(differing);
        s.row=-1;
    }
    // Measurement: host time at which the GPU finished each frame (fence value), from a helper thread.
    void watch_completions() {
        HANDLE event=CreateEventW(nullptr,FALSE,FALSE,nullptr);
        for(uint64_t value=1;;++value) {
            for(;;) {
                if(fence_->GetCompletedValue()>=value)break;
                if(watch_stop_.load())break;
                if(SUCCEEDED(fence_->SetEventOnCompletion(value,event)))WaitForSingleObject(event,50);else Sleep(1);
            }
            if(fence_->GetCompletedValue()<value)break;
            const double t=seconds_now();
            std::lock_guard lock(watch_mutex_);
            if(completed_.size()<=value)completed_.resize(value+1,0.0);
            completed_[value]=t;
        }
        CloseHandle(event);
    }
    void write_trace() {
        for(unsigned k=0;k<frame_slots;++k)finish_strip(strips_[(frame_index_+k)%frame_slots]);
        watch_stop_.store(true);
        if(watch_thread_.joinable())watch_thread_.join();
        if(!trace_path_||!*trace_path_)return;
        if(std::FILE* f=std::fopen(trace_path_,"w")) {
            std::fprintf(f,"frame,wake,submit,done,present_count,fs_present,fs_present_refresh,fs_sync_refresh,pixels,fresh,from_b,vsync,gpu_done,slot_wait_ms,list_gpu_ms,source_gpu_ms,upscale_gpu_ms,post_gpu_ms,cpu_present_ms\n");
            for(const TraceRow& r:trace_)std::fprintf(f,"%llu,%.6f,%.6f,%.6f,%u,%u,%u,%u,%d,%u,%u,%u,%.6f,%.3f,%.4f,%.4f,%.4f,%.4f,%.4f\n",(unsigned long long)r.frame,r.wake,r.submit,r.done,
                r.present_count,r.fs_present,r.fs_present_refresh,r.fs_sync_refresh,r.pixels,unsigned(r.fresh),unsigned(r.from_b),unsigned(r.vsync),
                r.fence<completed_.size()?completed_[r.fence]:0.0,r.slot_wait_ms,r.list_gpu_ms,r.source_gpu_ms,r.upscale_gpu_ms,r.post_gpu_ms,r.cpu_present_ms);
            std::fclose(f);
        }
    }
    Slot& begin_slot() {
        Slot& slot=slots_[frame_index_%frame_slots];
        const bool tracing=measuring_=trace_path_||pixels_||perf::on();   // perf: the F8 diagnostic overlay
        const double wait_start=tracing?seconds_now():0;
        wait_for(slot.fence);
        if(tracing)slot_wait_ms_=(seconds_now()-wait_start)*1000.0;
        if(perf::on())perf::hub().cpu("wait_gpu",slot_wait_ms_);
        if(timing_rows_[frame_index_%frame_slots]>=0) {
            // the list of this slot has finished: its two timestamps
            const unsigned k=unsigned(frame_index_%frame_slots);
            uint64_t* ticks=nullptr;D3D12_RANGE r{size_t(k)*8*timing_points,size_t(k+1)*8*timing_points};
            if(timing_buffer_&&SUCCEEDED(timing_buffer_->Map(0,&r,reinterpret_cast<void**>(&ticks)))) {
                const int64_t row=timing_rows_[k];
                const uint64_t* t=ticks+size_t(k)*timing_points;
                auto ms=[&](unsigned a,unsigned b){return t[b]>=t[a]&&timing_frequency_?double(t[b]-t[a])*1000.0/double(timing_frequency_):-1.0;};
                if(const double g=ms(0,3)*0.001;g>0)gpu_smooth_=gpu_smooth_>0?gpu_smooth_*0.9+g*0.1:g;
                if(size_t(row)<trace_.size()&&t[3]>t[0]&&timing_frequency_) {
                    TraceRow& tr=trace_[size_t(row)];
                    tr.list_gpu_ms=ms(0,3);tr.source_gpu_ms=ms(0,1);tr.upscale_gpu_ms=ms(1,2);tr.post_gpu_ms=ms(2,3);
                }
                if(perf::on()&&t[3]>t[0]&&timing_frequency_) {
                    const perf::Item items[]={{"present_source",std::max(ms(0,1),0.0)},{"upscaler",std::max(ms(1,2),0.0)},{"post",std::max(ms(2,3),0.0)}};
                    perf::hub().gpu(items,3);
                }
                D3D12_RANGE none{0,0};timing_buffer_->Unmap(0,&none);
            }
            timing_rows_[k]=-1;
        }
        finish_strip(strips_[frame_index_%frame_slots]);
        slot.garbage.clear();
        slot.overlay_count=0;
        ok(slot.allocator->Reset(),"allocator Reset");
        ok(list_->Reset(slot.allocator.get(),nullptr),"list Reset");
        return slot;
    }
    void ensure_buffer(Ref<ID3D12Resource>& buffer,uint64_t& capacity,uint64_t bytes,Slot& slot) {
        if(buffer&&capacity>=bytes)return;
        if(buffer)slot.garbage.push_back(buffer);
        capacity=std::max<uint64_t>(bytes*3/2,65536);
        const auto upload=heap_of(D3D12_HEAP_TYPE_UPLOAD);const auto d=buffer_of(capacity);
        ok(device_->CreateCommittedResource(&upload,D3D12_HEAP_FLAG_NONE,&d,D3D12_RESOURCE_STATE_GENERIC_READ,nullptr,__uuidof(ID3D12Resource),out(buffer)),"upload buffer");
    }
    Ref<ID3D12Resource> create_texture(uint32_t width,uint32_t height) {
        D3D12_RESOURCE_DESC d{};
        d.Dimension=D3D12_RESOURCE_DIMENSION_TEXTURE2D;d.Width=width;d.Height=height;d.DepthOrArraySize=1;d.MipLevels=1;
        d.SampleDesc.Count=1;d.Format=DXGI_FORMAT_R8G8B8A8_UNORM;
        const auto props=heap_of(D3D12_HEAP_TYPE_DEFAULT);
        Ref<ID3D12Resource> texture;
        ok(device_->CreateCommittedResource(&props,D3D12_HEAP_FLAG_NONE,&d,D3D12_RESOURCE_STATE_COPY_DEST,nullptr,__uuidof(ID3D12Resource),out(texture)),"texture");
        return texture;
    }
    // Copy pixels into a texture through this frame's upload memory. fresh: the texture is still in COPY_DEST.
    void upload_pixels(Slot& slot,uint64_t& used,ID3D12Resource* texture,bool fresh,const uint32_t* rgba,uint32_t width,uint32_t height,uint8_t* mapped) {
        D3D12_RESOURCE_DESC d=texture->GetDesc();
        D3D12_PLACED_SUBRESOURCE_FOOTPRINT footprint{};UINT64 total=0;
        device_->GetCopyableFootprints(&d,0,1,used,&footprint,nullptr,nullptr,&total);
        for(uint32_t row=0;row<height;++row)std::memcpy(mapped+footprint.Offset+size_t(row)*footprint.Footprint.RowPitch,rgba+size_t(row)*width,size_t(width)*4);
        used=(footprint.Offset+total+511)&~uint64_t(511);
        if(!fresh){const auto b=barrier(texture,D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE,D3D12_RESOURCE_STATE_COPY_DEST);list_->ResourceBarrier(1,&b);}
        D3D12_TEXTURE_COPY_LOCATION dst{};dst.pResource=texture;dst.Type=D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        D3D12_TEXTURE_COPY_LOCATION src{};src.pResource=slot.upload.get();src.Type=D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;src.PlacedFootprint=footprint;
        list_->CopyTextureRegion(&dst,0,0,0,&src,nullptr);
        const auto b=barrier(texture,D3D12_RESOURCE_STATE_COPY_DEST,D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
        list_->ResourceBarrier(1,&b);
        (void)slot;
    }
    static uint64_t upload_size(uint32_t width,uint32_t height){return (uint64_t((width*4+255)&~255u)*height+1023)&~uint64_t(511);}

    // Built-in source A: the newest Voodoo-level image, from the GPU exchange or from the CPU (software mode).
    bool source_a(Slot& slot,uint64_t& upload_used,uint8_t*& upload_map,GpuImage& image) {
        bool fresh=false;
        if(SourceImage* s=source_exchange().acquire(&fresh)) {
            image.color=s->texture;image.width=s->image_width;image.height=s->image_height;
            image.texture_width=s->width;image.texture_height=s->height;image.fresh=fresh;image.sequence=s->sequence;
            image.source_time=double(s->sequence);
            base_width_=s->base_width;base_height_=s->base_height;
            image.base_width=s->base_width;image.base_height=s->base_height;   // the post stage's arcade grid (F10 stock view, CRT native source)
            {std::lock_guard lock(mutex_);cpu_pending_=false;}
            return true;
        }
        std::vector<uint32_t> pixels;uint32_t w=0,h=0;uint64_t sequence=0;
        {
            std::lock_guard lock(mutex_);
            if(cpu_pending_){pixels.swap(cpu_pixels_);w=cpu_width_;h=cpu_height_;sequence=cpu_sequence_;cpu_pending_=false;}
        }
        if(!pixels.empty()) {
            if(!slot.upload||slot.upload_bytes<upload_used+upload_size(w,h)) {
                // Submitted after this frame's upload memory was sized: show it in the next frame.
                std::lock_guard lock(mutex_);
                if(!cpu_pending_){cpu_pixels_.swap(pixels);cpu_width_=w;cpu_height_=h;cpu_sequence_=sequence;cpu_pending_=true;}
                redraw_=true;pixels.clear();
            }
        }
        if(!pixels.empty()) {
            const bool recreate=!cpu_texture_||w!=cpu_texture_width_||h!=cpu_texture_height_;
            if(recreate){if(cpu_texture_)slot.garbage.push_back(cpu_texture_);cpu_texture_=create_texture(w,h);cpu_texture_width_=w;cpu_texture_height_=h;}
            map_upload(slot,upload_used+upload_size(w,h),upload_map);
            upload_pixels(slot,upload_used,cpu_texture_.get(),recreate,pixels.data(),w,h,upload_map);
            cpu_shown_sequence_=sequence;fresh=true;
            {std::lock_guard lock(mutex_);++stats_.cpu_uploads;if(cpu_pixels_.empty())cpu_pixels_.swap(pixels);}
            // The software frame is 1x or the renderer's scale; integer scaling uses the arcade size.
            base_width_=w;base_height_=h;
        }
        if(!cpu_texture_)return false;
        image.color=cpu_texture_.get();image.width=image.texture_width=cpu_texture_width_;image.height=image.texture_height=cpu_texture_height_;
        image.fresh=fresh;image.sequence=cpu_shown_sequence_;image.source_time=double(cpu_shown_sequence_);
        return true;
    }
    // Upload memory for this frame. Must be called before anything is written; grows by replacement.
    void map_upload(Slot& slot,uint64_t bytes,uint8_t*& mapped) {
        if(slot.upload&&slot.upload_bytes>=bytes&&mapped)return;
        if(mapped&&slot.upload_bytes<bytes)throw std::runtime_error("presenter: upload memory for one frame was sized too small");
        ensure_buffer(slot.upload,slot.upload_bytes,bytes,slot);
        ok(slot.upload->Map(0,nullptr,reinterpret_cast<void**>(&mapped)),"Map upload");
    }
    D3D12_GPU_DESCRIPTOR_HANDLE srv_gpu(unsigned index){auto h=srv_heap_->GetGPUDescriptorHandleForHeapStart();h.ptr+=uint64_t(index)*srv_size_;return h;}
    D3D12_CPU_DESCRIPTOR_HANDLE srv_cpu(unsigned index){auto h=srv_heap_->GetCPUDescriptorHandleForHeapStart();h.ptr+=size_t(index)*srv_size_;return h;}

    // Ambient light (PresentOptions::ambient_light): `src_srv` (valid size sw x sh texels of a texture with inverse size itw,ith) is
    // the picture shown in `content` on the target; the target outside `content` gets the glow (ps_ambient). The grid keeps its
    // colours between frames; after a pause in use it restarts from the current picture instead of an old one.
    static constexpr uint32_t ambient_w=16,ambient_h=32;
    static constexpr float ambient_strength=0.9f;
    void ambient_light(unsigned src_srv,float sw,float sh,float itw,float ith,const hud_layout::Rect& content,const RenderTarget& target,
                       Slot& slot,unsigned slot_index,const Constants& picture) {
        if(!ambient_pso_||!ambient_sample_pso_||sw<1||sh<1)return;
        const LONG cx0=LONG(std::floor(std::max(content.x,0.0f))),cy0=LONG(std::floor(std::max(content.y,0.0f)));
        const LONG cx1=LONG(std::ceil(std::min(content.x+content.w,float(target.width)))),cy1=LONG(std::ceil(std::min(content.y+content.h,float(target.height))));
        if(cx0<=0&&cy0<=0&&cx1>=LONG(target.width)&&cy1>=LONG(target.height))return;   // no bars
        if(!ambient_) {
            D3D12_RESOURCE_DESC d{};
            d.Dimension=D3D12_RESOURCE_DIMENSION_TEXTURE2D;d.Width=ambient_w;d.Height=ambient_h;d.DepthOrArraySize=1;d.MipLevels=1;
            d.Format=DXGI_FORMAT_R16G16B16A16_FLOAT;d.SampleDesc.Count=1;d.Flags=D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
            D3D12_CLEAR_VALUE cv{};cv.Format=d.Format;cv.Color[3]=1.0f;
            const auto hp=heap_of(D3D12_HEAP_TYPE_DEFAULT);
            ok(device_->CreateCommittedResource(&hp,D3D12_HEAP_FLAG_NONE,&d,D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE,&cv,__uuidof(ID3D12Resource),out(ambient_)),"ambient grid");
            device_->CreateShaderResourceView(ambient_.get(),nullptr,srv_cpu(srv_ambient_index));
            D3D12_CPU_DESCRIPTOR_HANDLE rtv=rtv_heap_->GetCPUDescriptorHandleForHeapStart();rtv.ptr+=size_t(rtv_ambient_index)*rtv_size_;
            device_->CreateRenderTargetView(ambient_.get(),nullptr,rtv);
            ambient_time_=-1.0;
        }
        (void)slot;
        const double now=std::chrono::duration<double>(Clock::now().time_since_epoch()).count();
        const double dt=ambient_time_<0?1e9:now-ambient_time_;
        ambient_time_=now;
        const float weight=dt>0.5?1.0f:float(1.0-std::exp(-std::max(dt,0.0)/0.15));
        // 1) grid update
        Constants g{};
        g.uv_rect[0]=0;g.uv_rect[1]=0;g.uv_rect[2]=sw;g.uv_rect[3]=sh;
        g.sizes[0]=float(ambient_w);g.sizes[1]=float(ambient_h);g.sizes[2]=float(ambient_w);g.sizes[3]=float(ambient_h);
        g.effect[0]=weight;g.extra[1]=itw;g.extra[2]=ith;
        std::memcpy(constants_map_+(size_t(slot_index)*constants_per_slot+3)*constant_stride,&g,sizeof g);
        auto b=barrier(ambient_.get(),D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE,D3D12_RESOURCE_STATE_RENDER_TARGET);
        list_->ResourceBarrier(1,&b);
        D3D12_CPU_DESCRIPTOR_HANDLE rtv=rtv_heap_->GetCPUDescriptorHandleForHeapStart();rtv.ptr+=size_t(rtv_ambient_index)*rtv_size_;
        if(weight>=1.0f){const float zero[4]={0,0,0,1};list_->ClearRenderTargetView(rtv,zero,0,nullptr);}
        list_->OMSetRenderTargets(1,&rtv,FALSE,nullptr);
        const D3D12_VIEWPORT gv{0,0,float(ambient_w),float(ambient_h),0,1};
        const D3D12_RECT gs{0,0,LONG(ambient_w),LONG(ambient_h)};
        list_->RSSetViewports(1,&gv);list_->RSSetScissorRects(1,&gs);
        list_->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        list_->SetPipelineState(ambient_sample_pso_.get());
        list_->SetGraphicsRootConstantBufferView(0,constants_->GetGPUVirtualAddress()+(uint64_t(slot_index)*constants_per_slot+3)*constant_stride);
        list_->SetGraphicsRootDescriptorTable(1,srv_gpu(src_srv));
        list_->DrawInstanced(3,1,0,0);
        b=barrier(ambient_.get(),D3D12_RESOURCE_STATE_RENDER_TARGET,D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
        list_->ResourceBarrier(1,&b);
        // 2) the bars
        bind_common(target);
        Constants a{};
        a.uv_rect[0]=content.x;a.uv_rect[1]=content.y;a.uv_rect[2]=content.x+content.w;a.uv_rect[3]=content.y+content.h;
        a.sizes[0]=float(ambient_w);a.sizes[1]=float(ambient_h);a.sizes[2]=float(target.width);a.sizes[3]=float(target.height);
        a.effect[0]=ambient_strength;a.effect[1]=picture.effect[1];std::copy_n(picture.adjust,4,a.adjust);
        std::copy_n(picture.assist,12,a.assist);   // the colour-blind assist too: the light has the shown picture's colours
        set_hdr_constants(a);
        std::memcpy(constants_map_+(size_t(slot_index)*constants_per_slot+4)*constant_stride,&a,sizeof a);
        const D3D12_VIEWPORT tv{0,0,float(target.width),float(target.height),0,1};
        list_->RSSetViewports(1,&tv);
        list_->SetPipelineState(ambient_pso_.get());
        list_->SetGraphicsRootConstantBufferView(0,constants_->GetGPUVirtualAddress()+(uint64_t(slot_index)*constants_per_slot+4)*constant_stride);
        list_->SetGraphicsRootDescriptorTable(1,srv_gpu(srv_ambient_index));
        const LONG tw=LONG(target.width),th=LONG(target.height);
        const D3D12_RECT bars[4]={{0,0,cx0,th},{cx1,0,tw,th},{cx0,0,cx1,cy0},{cx0,cy1,cx1,th}};
        for(const D3D12_RECT& r:bars){if(r.right<=r.left||r.bottom<=r.top)continue;list_->RSSetScissorRects(1,&r);list_->DrawInstanced(3,1,0,0);}
        const D3D12_RECT full{0,0,tw,th};
        list_->RSSetScissorRects(1,&full);
    }
    Ref<ID3D12Resource> ambient_;
    double ambient_time_=-1.0;
    // The picture with the 2D layer over it, at the picture's size, for a registered post stage (which takes
    // one image). R16G16B16A16_FLOAT so that an upscaler's output keeps its precision.
    GpuImage composite_layer(const GpuImage& image,unsigned slot_index,float layer_opacity=1.0f) {
        if(!composite_pso_||!composite_layer_pso_||!image.color||!image.width||!image.height||!image.layer||!image.layer_width||!image.layer_height)return image;
        auto result=[&]{
            GpuImage out=image;
            out.color=composite_.get();out.texture_width=image.width;out.texture_height=image.height;out.format=DXGI_FORMAT_R16G16B16A16_FLOAT;
            out.layer=nullptr;out.layer_width=out.layer_height=0;out.layer_aspect=0.0f;
            return out;
        };
        // A picture already composited (not fresh: the same source image and layer as last time): the composite
        // still holds it; drawing it again each refresh only cost a full-size pass.
        if(!image.fresh&&composite_&&composite_width_==image.width&&composite_height_==image.height&&
           composite_src_==image.color&&composite_seq_==image.sequence&&composite_layer_src_==image.layer&&composite_opacity_==layer_opacity)return result();
        composite_src_=image.color;composite_seq_=image.sequence;composite_layer_src_=image.layer;composite_opacity_=layer_opacity;
        D3D12_CPU_DESCRIPTOR_HANDLE rtv=rtv_heap_->GetCPUDescriptorHandleForHeapStart();rtv.ptr+=size_t(back_buffers+1)*rtv_size_;
        bool composite_recreated=false;
        if(!composite_||composite_width_!=image.width||composite_height_!=image.height) {
            if(composite_)slots_[slot_index].garbage.push_back(composite_);   // still read by frames in flight
            const auto hp=heap_of(D3D12_HEAP_TYPE_DEFAULT);
            D3D12_RESOURCE_DESC d{};
            d.Dimension=D3D12_RESOURCE_DIMENSION_TEXTURE2D;d.Width=image.width;d.Height=image.height;d.DepthOrArraySize=1;d.MipLevels=1;
            d.Format=DXGI_FORMAT_R16G16B16A16_FLOAT;d.SampleDesc.Count=1;d.Flags=D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
            D3D12_CLEAR_VALUE cv{};cv.Format=d.Format;cv.Color[3]=1.0f;
            ok(device_->CreateCommittedResource(&hp,D3D12_HEAP_FLAG_NONE,&d,D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE,&cv,__uuidof(ID3D12Resource),out(composite_)),"composite target");
            composite_width_=image.width;composite_height_=image.height;
            device_->CreateRenderTargetView(composite_.get(),nullptr,rtv);
            composite_recreated=true;
        }
        auto b=barrier(composite_.get(),D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE,D3D12_RESOURCE_STATE_RENDER_TARGET);
        list_->ResourceBarrier(1,&b);
        ID3D12DescriptorHeap* heaps[]={srv_heap_.get()};
        list_->SetDescriptorHeaps(1,heaps);
        list_->SetGraphicsRootSignature(root_.get());
        list_->OMSetRenderTargets(1,&rtv,FALSE,nullptr);
        list_->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        const float w=float(image.width),h=float(image.height);
        // the layer's rectangle (as builtin_post places it), and a 2D screen (GpuImage::layer_backdrop): the game's own
        // 4:3 art is the whole picture, so nothing beside those columns is shown
        hud_layout::LayerInput li;li.layer_w=image.layer_width;li.layer_h=image.layer_height;li.layer_aspect=image.layer_aspect;
        li.image_aspect=image.aspect;li.integer=image.layer_integer;
        const hud_layout::Rect lrect=hud_layout::layer_rect(hud_layout::Rect{0,0,w,h},li);
        const bool bars=image.layer_backdrop&&li.layer_aspect>0.1f;
        if(bars||composite_recreated){const float black[4]={0,0,0,1};list_->ClearRenderTargetView(rtv,black,0,nullptr);}
        const D3D12_RECT scissor{0,0,LONG(image.width),LONG(image.height)};
        const D3D12_RECT cut{LONG(std::floor(lrect.x)),LONG(std::floor(lrect.y)),
                             LONG(std::ceil(lrect.x+lrect.w)),LONG(std::ceil(lrect.y+lrect.h))};
        list_->RSSetScissorRects(1,bars?&cut:&scissor);
        // the picture 1:1, no effects
        device_->CreateShaderResourceView(image.color,nullptr,srv_cpu(srv_source_base+slot_index));
        Constants c{};
        c.sizes[0]=w;c.sizes[1]=h;c.sizes[2]=w;c.sizes[3]=h;c.effect[0]=0;c.effect[1]=1;
        c.extra[0]=h;c.extra[1]=1.0f/float(image.texture_width?image.texture_width:image.width);c.extra[2]=1.0f/float(image.texture_height?image.texture_height:image.height);
        std::memcpy(constants_map_+size_t(slot_index)*constants_per_slot*constant_stride,&c,sizeof c);
        const D3D12_VIEWPORT vp{0,0,w,h,0,1};
        list_->RSSetViewports(1,&vp);
        list_->SetPipelineState(composite_pso_.get());
        list_->SetGraphicsRootConstantBufferView(0,constants_->GetGPUVirtualAddress()+uint64_t(slot_index)*constants_per_slot*constant_stride);
        list_->SetGraphicsRootDescriptorTable(1,srv_gpu(srv_source_base+slot_index));
        list_->DrawInstanced(3,1,0,0);
        // the layer over it, as builtin_post places it
        // widescreen, HUD in its 4:3 layout: the centred full-height part of the picture of the layer's aspect
        // (hud_layout.h, the same arithmetic as builtin_post), which the post chain shows where it shows a 4:3 picture
        const float lw=lrect.w,lh=lrect.h,lx=lrect.x,ly=lrect.y;
        device_->CreateShaderResourceView(image.layer,nullptr,srv_cpu(srv_layer_base+slot_index));
        Constants lc{};
        std::copy_n(image.layer_logo_rect,4,lc.uv_rect);
        lc.sizes[0]=float(image.layer_width);lc.sizes[1]=float(image.layer_height);lc.sizes[2]=lw;lc.sizes[3]=lh;
        lc.effect[0]=float(image.layer_filter);lc.effect[1]=1.0f;
        lc.extra[0]=float(image.layer_height);lc.extra[1]=1.0f/float(image.layer_width);lc.extra[2]=1.0f/float(image.layer_height);
        // HUD opacity only (the post chain applies the colour assist to the composited picture)
        lc.assist[7]=image.layer_over_scene&&layer_opacity>0.0f&&layer_opacity<1.0f?layer_opacity:0.0f;
        std::memcpy(constants_map_+(size_t(slot_index)*constants_per_slot+2)*constant_stride,&lc,sizeof lc);
        const D3D12_VIEWPORT lvp{lx,ly,lw,lh,0,1};
        const D3D12_RECT full_scissor{0,0,LONG(image.width),LONG(image.height)};
        list_->RSSetScissorRects(1,&full_scissor);
        list_->RSSetViewports(1,&lvp);
        list_->SetPipelineState(composite_layer_pso_.get());
        list_->SetGraphicsRootConstantBufferView(0,constants_->GetGPUVirtualAddress()+(uint64_t(slot_index)*constants_per_slot+2)*constant_stride);
        list_->SetGraphicsRootDescriptorTable(1,srv_gpu(srv_layer_base+slot_index));
        list_->DrawInstanced(3,1,0,0);
        b=barrier(composite_.get(),D3D12_RESOURCE_STATE_RENDER_TARGET,D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
        list_->ResourceBarrier(1,&b);
        return result();
    }
    ID3D12Resource* composite_src_=nullptr;ID3D12Resource* composite_layer_src_=nullptr;uint64_t composite_seq_=~0ull;float composite_opacity_=1.0f;
    // Built-in post stage: clear, then scale the image into the aspect rectangle.
    void builtin_post(const PresentOptions& options,const GpuImage& image,const RenderTarget& target,unsigned slot_index,bool hud_free=false) {
        const float black[4]={0,0,0,1};
        if(!image.color||!image.width||!image.height){list_->ClearRenderTargetView(target.rtv,black,0,nullptr);return;}
        const uint32_t bw=base_width_?base_width_:image.width,bh=base_height_?base_height_:image.height;
        // widescreen with the HUD in its 4:3 layout: the wide 3D picture fills its aspect rectangle (integer
        // scaling is for the arcade grid, which here is the 4:3 layer's business, see below). The geometry is
        // hud_layout.h's, which tests/hud_layout_tests.cpp checks over the whole mode matrix.
        const bool hud_4_3=image.layer&&image.layer_aspect>0.1f;
        hud_layout::PictureInput pin;
        pin.target_w=target.width;pin.target_h=target.height;pin.image_w=image.width;pin.image_h=image.height;
        pin.base_w=bw;pin.base_h=bh;pin.image_aspect=image.aspect;pin.integer_scaling=options.integer_scaling;
        pin.fit_shape=options.aspect==AspectMode::original_4_3;pin.hud_4_3=hud_4_3;
        const hud_layout::Rect pic=hud_layout::picture_rect(pin);
        const float w=pic.w,h=pic.h,x=pic.x,y=pic.y;
        // The 2D layer's rectangle inside the picture; a 2D screen (GpuImage::layer_backdrop: the game's own art covers
        // the whole 4:3 frame) is those columns alone: nothing of the picture outside them is shown (black bars, or the
        // ambient light glow).
        const bool bars=hud_4_3&&image.layer_backdrop;
        hud_layout::LayerInput lin;lin.layer_w=image.layer_width;lin.layer_h=image.layer_height;lin.layer_aspect=hud_4_3?image.layer_aspect:0.0f;
        lin.image_aspect=image.aspect;lin.integer=image.layer_integer;
        const hud_layout::Rect lrect=image.layer&&image.layer_width&&image.layer_height?hud_layout::layer_rect(pic,lin):pic;
        // Black beside the picture (bars). Where the picture's rectangle holds every pixel centre of the target and nothing is
        // cut off it (no 2D-screen columns), the blit below writes every pixel (one opaque triangle over the viewport, no
        // blending, full scissor, alpha 1 as the clear), so the clear's result would never be read: it is left out (a full
        // 4K clear per frame, perf pass 2026-12-11).
        const bool covered=!bars&&x<=0.0f&&y<=0.0f&&x+w>=float(target.width)&&y+h>=float(target.height);
        if(!covered)list_->ClearRenderTargetView(target.rtv,black,0,nullptr);
        device_->CreateShaderResourceView(image.color,nullptr,srv_cpu(srv_source_base+slot_index));
        Constants c{};
        c.sizes[0]=float(image.width);c.sizes[1]=float(image.height);c.sizes[2]=w;c.sizes[3]=h;
        // Integer scaling: whole-pixel nearest sampling when the image is the arcade grid (or a whole multiple of it)
        // shown enlarged. A high-resolution picture (source B, an upscaler's output) that does not match that grid
        // is resampled to the integer rectangle; point sampling it there dropped rows and columns (shimmering
        // edges), so it keeps the chosen filter.
        const bool grid=image.width%bw==0&&image.height%bh==0&&float(image.width)<=w+0.5f&&float(image.height)<=h+0.5f;
        c.effect[0]=options.integer_scaling&&grid?0.0f:float(unsigned(options.filter));
        // Sharpening: what the upscaler has already applied (FSR RCAS) is taken off, so the picture is not sharpened twice.
        c.effect[1]=options.gamma>0?1.0f/options.gamma:1.0f;c.effect[2]=options.scanline_strength;c.effect[3]=std::max(0.0f,options.sharpness-(sharpen_dedupe_?image.sharpened:0.0f));
        c.extra[0]=float(bh);c.extra[1]=1.0f/float(image.texture_width?image.texture_width:image.width);c.extra[2]=1.0f/float(image.texture_height?image.texture_height:image.height);
        if(options.saturation!=1.0f||options.brightness!=0.0f||options.contrast!=1.0f) {
            c.adjust[0]=options.contrast;c.adjust[1]=options.brightness;c.adjust[2]=options.saturation;c.adjust[3]=1.0f;
        }
        set_assist_constants(c,options,0.0f);
        set_hdr_constants(c);
        device_provider().picture_rect(uint32_t(std::max(x,0.0f)),uint32_t(std::max(y,0.0f)),uint32_t(std::lround(w)),uint32_t(std::lround(h)));
        std::memcpy(constants_map_+size_t(slot_index)*constants_per_slot*constant_stride,&c,sizeof c);
        const D3D12_VIEWPORT viewport{x,y,w,h,0,1};
        const D3D12_RECT scissor{0,0,LONG(target.width),LONG(target.height)};
        const D3D12_RECT cut{LONG(std::floor(lrect.x)),LONG(std::floor(lrect.y)),
                             LONG(std::ceil(lrect.x+lrect.w)),LONG(std::ceil(lrect.y+lrect.h))};
        list_->SetPipelineState(blit_pso_.get());
        list_->RSSetScissorRects(1,bars?&cut:&scissor);
        list_->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        list_->SetGraphicsRootDescriptorTable(1,srv_gpu(srv_source_base+slot_index));
        list_->SetGraphicsRootConstantBufferView(0,constants_->GetGPUVirtualAddress()+uint64_t(slot_index)*constants_per_slot*constant_stride);
        list_->RSSetViewports(1,&viewport);
        list_->DrawInstanced(3,1,0,0);
        if(bars)list_->RSSetScissorRects(1,&scissor);
        // Ambient light in the bars beside a 4:3 picture: the arcade picture (source A, or source B between two scenes), or a 4:3
        // 2D screen in widescreen (GpuImage::layer_backdrop: the wide picture is empty beside it). Picture art itself never goes there.
        if(options.ambient_light) {
            if(!hud_4_3&&image.aspect<=4.0f/3.0f+0.01f)
                ambient_light(srv_source_base+slot_index,float(image.width),float(image.height),c.extra[1],c.extra[2],pic,target,slots_[slot_index],slot_index,c);
            else if(bars) {
                device_->CreateShaderResourceView(image.layer,nullptr,srv_cpu(srv_layer_base+slot_index));
                ambient_light(srv_layer_base+slot_index,float(image.layer_width),float(image.layer_height),1.0f/float(image.layer_width),1.0f/float(image.layer_height),lrect,target,slots_[slot_index],slot_index,c);
            }
        }
        // A frame generator is loaded: keep the picture without the 2D layer (the back buffer gets the layer next)
        if(hud_free&&hudless_) {capture_hudless(target,slot_index);hud_free_now_=true;}
        if(image.layer&&image.layer_width&&image.layer_height) {
            // 2D layer over the picture (after the upscaler, before any post chain).
            // The layer's rectangle comes from the picture's: with the HUD in its 4:3 layout it is the centred
            // full-height 4:3 columns of the wide picture, where the scene renderer leaves the HUD band empty as at
            // 4:3 (whatever the window's shape and integer scaling do to the picture); hud_scale=integer
            // (layer_integer) takes whole multiples of the layer inside it.
            const float lw=lrect.w,lh=lrect.h,lx=lrect.x,ly=lrect.y;
            device_->CreateShaderResourceView(image.layer,nullptr,srv_cpu(srv_layer_base+slot_index));
            Constants lc{};
            std::copy_n(image.layer_logo_rect,4,lc.uv_rect);
            lc.sizes[0]=float(image.layer_width);lc.sizes[1]=float(image.layer_height);lc.sizes[2]=lw;lc.sizes[3]=lh;
            lc.effect[0]=float(image.layer_filter);lc.effect[1]=1.0f;
            lc.extra[0]=float(image.layer_height);lc.extra[1]=1.0f/float(image.layer_width);lc.extra[2]=1.0f/float(image.layer_height);
            // display-wide picture controls (gamma, saturation, brightness, contrast, scanlines): the layer takes the picture's mapping
            // (docs/pc_graphics_options.md "The HUD is never touched"); sharpening stays the picture's own
            std::copy_n(c.adjust,4,lc.adjust);lc.effect[1]=c.effect[1];lc.effect[2]=c.effect[2];lc.extra[0]=float(bh);
            set_assist_constants(lc,options,image.layer_over_scene?options.hud_opacity:1.0f);
            set_hdr_constants(lc);
            std::memcpy(constants_map_+(size_t(slot_index)*constants_per_slot+2)*constant_stride,&lc,sizeof lc);
            const D3D12_VIEWPORT layer_viewport{lx,ly,lw,lh,0,1};
            if(hud_free&&hudless_&&ui_) {
                // the same layer alone (transparent black behind it), for the generator to put over the generated frame
                auto to_rt=barrier(ui_.get(),read_state,D3D12_RESOURCE_STATE_RENDER_TARGET);
                list_->ResourceBarrier(1,&to_rt);
                D3D12_CPU_DESCRIPTOR_HANDLE ui_rtv=rtv_heap_->GetCPUDescriptorHandleForHeapStart();ui_rtv.ptr+=size_t(rtv_ui_index)*rtv_size_;
                const float clear[4]={0,0,0,0};
                list_->OMSetRenderTargets(1,&ui_rtv,FALSE,nullptr);
                list_->ClearRenderTargetView(ui_rtv,clear,0,nullptr);
                list_->SetPipelineState(ui_layer_pso_.get());
                list_->SetGraphicsRootConstantBufferView(0,constants_->GetGPUVirtualAddress()+(uint64_t(slot_index)*constants_per_slot+2)*constant_stride);
                list_->SetGraphicsRootDescriptorTable(1,srv_gpu(srv_layer_base+slot_index));
                list_->RSSetViewports(1,&layer_viewport);
                list_->DrawInstanced(3,1,0,0);
                to_rt=barrier(ui_.get(),D3D12_RESOURCE_STATE_RENDER_TARGET,read_state);
                list_->ResourceBarrier(1,&to_rt);
                list_->OMSetRenderTargets(1,&target.rtv,FALSE,nullptr);
                ui_now_=true;
            }
            list_->SetPipelineState(layer_pso_.get());
            list_->SetGraphicsRootConstantBufferView(0,constants_->GetGPUVirtualAddress()+(uint64_t(slot_index)*constants_per_slot+2)*constant_stride);
            list_->SetGraphicsRootDescriptorTable(1,srv_gpu(srv_layer_base+slot_index));
            list_->RSSetViewports(1,&layer_viewport);
            list_->DrawInstanced(3,1,0,0);
        }
        std::lock_guard lock(mutex_);
        stats_.image_width=image.width;stats_.image_height=image.height;
    }
    void bind_common(const RenderTarget& target) {
        ID3D12DescriptorHeap* heaps[]={srv_heap_.get()};
        list_->SetDescriptorHeaps(1,heaps);
        list_->SetGraphicsRootSignature(root_.get());
        list_->OMSetRenderTargets(1,&target.rtv,FALSE,nullptr);
    }
    void apply_overlay_textures(std::vector<OverlayTexture>& textures,Slot& slot,uint64_t& upload_used,uint8_t*& upload_map) {
        uint64_t need=upload_used;
        for(const auto& t:textures)if(t.width&&t.height)need+=upload_size(t.width,t.height);
        if(need>upload_used)map_upload(slot,need,upload_map);
        for(auto& t:textures) {
            auto found=ui_textures_.find(t.id);
            if(!t.width||!t.height) {
                if(found!=ui_textures_.end()){slot.garbage.push_back(found->second.texture);ui_textures_.erase(found);}
                continue;
            }
            if(t.rgba.size()<size_t(t.width)*t.height)continue;
            bool fresh=false;
            if(found==ui_textures_.end()||found->second.width!=t.width||found->second.height!=t.height) {
                UiTexture entry;
                if(found!=ui_textures_.end())slot.garbage.push_back(found->second.texture);
                else if(ui_textures_.size()>=overlay_texture_slots)continue;
                entry.texture=create_texture(t.width,t.height);entry.width=t.width;entry.height=t.height;
                ui_textures_[t.id]=entry;found=ui_textures_.find(t.id);fresh=true;
            }
            upload_pixels(slot,upload_used,found->second.texture.get(),fresh,t.rgba.data(),t.width,t.height,upload_map);
        }
        textures.clear();
    }
    // Each fenced list owns its descriptors. Replacing an ImGui texture can
    // otherwise change what a previous frame samples while it is in flight.
    bool overlay_srv(Slot& slot,unsigned slot_index,uint64_t id,unsigned& descriptor) {
        const unsigned base=srv_overlay_base+slot_index*overlay_texture_slots;
        for(unsigned i=0;i<slot.overlay_count;++i)if(slot.overlay_ids[i]==id){descriptor=base+i;return true;}
        if(slot.overlay_count>=overlay_texture_slots)return false;
        const auto texture=ui_textures_.find(id);
        ID3D12Resource* resource=nullptr;
        if(texture!=ui_textures_.end())resource=texture->second.texture.get();
        else {
            OverlayTextureSource* source=overlay_texture_source.load();
            resource=source?source->texture(id):nullptr;
            if(!resource)return false;
            // The source can rotate or release its own textures next frame.
            auto& keep=slot.garbage.emplace_back();
            resource->AddRef();
            *keep.put()=resource;
        }
        descriptor=base+slot.overlay_count;
        slot.overlay_ids[slot.overlay_count++]=id;
        device_->CreateShaderResourceView(resource,nullptr,srv_cpu(descriptor));
        return true;
    }
    void upload_overlay(const OverlayFrame& frame,Slot& slot,unsigned slot_index) {
        {
            ID3D12Resource* before=slot.vertices.get();
            ensure_buffer(slot.vertices,slot.vertex_bytes,frame.vertices.size(),slot);
            if(!slot.vertex_map||slot.vertices.get()!=before)ok(slot.vertices->Map(0,nullptr,&slot.vertex_map),"Map");
            before=slot.indices.get();
            ensure_buffer(slot.indices,slot.index_bytes,frame.indices.size()*2,slot);
            if(!slot.index_map||slot.indices.get()!=before)ok(slot.indices->Map(0,nullptr,&slot.index_map),"Map");
        }
        std::memcpy(slot.vertex_map,frame.vertices.data(),frame.vertices.size());
        std::memcpy(slot.index_map,frame.indices.data(),frame.indices.size()*2);
        Constants c{};
        const float l=frame.display_pos[0],r=l+frame.display_size[0],t=frame.display_pos[1],b=t+frame.display_size[1];
        // Column-major in memory (HLSL default packing), as the stock ImGui D3D12 backend lays it out.
        const float m[16]={2/(r-l),0,0,0, 0,2/(t-b),0,0, 0,0,0.5f,0, (r+l)/(l-r),(t+b)/(b-t),0.5f,1};
        std::memcpy(c.projection,m,sizeof m);
        // (the held picture is already in the target's own colour encoding: its constants carry no HDR conversion)
        std::memcpy(constants_map_+(size_t(slot_index)*constants_per_slot+5)*constant_stride,&c,sizeof c);
        set_hdr_constants(c);   // the menu in an HDR frame: SDR colours at paper white, blended in linear light
        std::memcpy(constants_map_+(size_t(slot_index)*constants_per_slot+1)*constant_stride,&c,sizeof c);
    }
    void draw_overlay(const OverlayFrame& frame,const RenderTarget& target,Slot& slot,unsigned slot_index,bool reuse_upload=false) {
        if(frame.commands.empty()||frame.vertices.empty()||frame.indices.empty()||frame.display_size[0]<=0||frame.display_size[1]<=0)return;
        if(!reuse_upload)upload_overlay(frame,slot,slot_index);
        const float l=frame.display_pos[0],t=frame.display_pos[1];
        // ImGui coordinates are in window points; the back buffer is in pixels.
        const float sx=float(target.width)/frame.display_size[0],sy=float(target.height)/frame.display_size[1];
        const D3D12_VIEWPORT viewport{0,0,float(target.width),float(target.height),0,1};
        const D3D12_VERTEX_BUFFER_VIEW vbv{slot.vertices->GetGPUVirtualAddress(),UINT(frame.vertices.size()),20};
        const D3D12_INDEX_BUFFER_VIEW ibv{slot.indices->GetGPUVirtualAddress(),UINT(frame.indices.size()*2),DXGI_FORMAT_R16_UINT};
        list_->SetPipelineState(ui_pso_.get());
        list_->SetGraphicsRootConstantBufferView(0,constants_->GetGPUVirtualAddress()+(uint64_t(slot_index)*constants_per_slot+1)*constant_stride);
        list_->RSSetViewports(1,&viewport);
        list_->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        list_->IASetVertexBuffers(0,1,&vbv);list_->IASetIndexBuffer(&ibv);
        for(const auto& command:frame.commands) {
            if(command.texture==picture::hold_texture_id) {
                // the held picture of a screen change (presenter_picture.h)
                if(!hold_||hold_fmt_!=target.format)continue;
                D3D12_RECT clip{LONG(std::floor((command.clip[0]-l)*sx)),LONG(std::floor((command.clip[1]-t)*sy)),LONG(std::ceil((command.clip[2]-l)*sx)),LONG(std::ceil((command.clip[3]-t)*sy))};
                clip.left=std::max<LONG>(clip.left,0);clip.top=std::max<LONG>(clip.top,0);
                clip.right=std::min<LONG>(clip.right,LONG(target.width));clip.bottom=std::min<LONG>(clip.bottom,LONG(target.height));
                if(clip.right<=clip.left||clip.bottom<=clip.top)continue;
                list_->RSSetScissorRects(1,&clip);
                list_->SetGraphicsRootConstantBufferView(0,constants_->GetGPUVirtualAddress()+(uint64_t(slot_index)*constants_per_slot+5)*constant_stride);
                list_->SetGraphicsRootDescriptorTable(1,srv_gpu(srv_hold_index));
                list_->DrawIndexedInstanced(command.index_count,1,command.index_offset,INT(command.vertex_offset),0);
                list_->SetGraphicsRootConstantBufferView(0,constants_->GetGPUVirtualAddress()+(uint64_t(slot_index)*constants_per_slot+1)*constant_stride);
                continue;
            }
            unsigned srv_slot=0;
            if(!overlay_srv(slot,slot_index,command.texture,srv_slot))continue;
            D3D12_RECT clip{LONG(std::floor((command.clip[0]-l)*sx)),LONG(std::floor((command.clip[1]-t)*sy)),LONG(std::ceil((command.clip[2]-l)*sx)),LONG(std::ceil((command.clip[3]-t)*sy))};
            clip.left=std::max<LONG>(clip.left,0);clip.top=std::max<LONG>(clip.top,0);
            clip.right=std::min<LONG>(clip.right,LONG(target.width));clip.bottom=std::min<LONG>(clip.bottom,LONG(target.height));
            if(clip.right<=clip.left||clip.bottom<=clip.top)continue;
            list_->RSSetScissorRects(1,&clip);
            list_->SetGraphicsRootDescriptorTable(1,srv_gpu(srv_slot));
            list_->DrawIndexedInstanced(command.index_count,1,command.index_offset,INT(command.vertex_offset),0);
        }
    }
    // An in-game HUD overlay also into ui_ (the frame generator's UI layer, RGBA8 premultiplied: ui_pso_ blends
    // SRC_ALPHA / INV_SRC_ALPHA with alpha ONE / INV_SRC_ALPHA, and the SDR back buffer it is built for is RGBA8 too),
    // over the 2D layer when this frame drew one; `draw` is bound again afterwards.
    void draw_overlay_ui(const OverlayFrame& frame,const RenderTarget& draw,Slot& slot,unsigned slot_index) {
        if(pipeline_format_!=DXGI_FORMAT_R8G8B8A8_UNORM)return;
        auto to_rt=barrier(ui_.get(),read_state,D3D12_RESOURCE_STATE_RENDER_TARGET);
        list_->ResourceBarrier(1,&to_rt);
        D3D12_CPU_DESCRIPTOR_HANDLE ui_rtv=rtv_heap_->GetCPUDescriptorHandleForHeapStart();ui_rtv.ptr+=size_t(rtv_ui_index)*rtv_size_;
        list_->OMSetRenderTargets(1,&ui_rtv,FALSE,nullptr);
        if(!ui_now_){const float clear[4]={0,0,0,0};list_->ClearRenderTargetView(ui_rtv,clear,0,nullptr);}
        // Same frame and slot as the just-recorded back-buffer draw. Rebind the
        // draw state, keeping its geometry and projection in upload memory.
        draw_overlay(frame,draw,slot,slot_index,true);
        to_rt=barrier(ui_.get(),D3D12_RESOURCE_STATE_RENDER_TARGET,read_state);
        list_->ResourceBarrier(1,&to_rt);
        list_->OMSetRenderTargets(1,&draw.rtv,FALSE,nullptr);
        ui_now_=true;
    }
    // Returns true when the presented frame showed an image not shown before.
    bool render_and_present(const PresentOptions& options,bool vsync) {
        if((!swap_chain_&&!offscreen_)||!width_||!height_)return false;
        DeviceProvider& provider=device_provider();
        // Overlay hand-over first: its texture updates need upload memory sized before anything is written.
        std::vector<OverlayTexture> textures;
        {
            std::lock_guard lock(mutex_);
            if(overlay_pending_) {
                overlay_=std::move(overlay_next_);overlay_pending_=false;
                for(auto& t:orphan_textures_)textures.push_back(std::move(t));
                orphan_textures_.clear();
                if(overlay_)for(auto& t:overlay_->textures)textures.push_back(std::move(t));
                if(overlay_)overlay_->textures.clear();
            }
        }
        // Suspend generation on the first menu frame, using the overlay
        // just acquired for this list. A HUD-only overlay can still run.
        provider.frame_conditions(overlay_!=nullptr&&!overlay_->hud_only);
        provider.begin_frame(uint32_t(frame_index_));
        FrameTime time;
        time.frame_index=frame_index_;time.display_hz=refresh_hz_;time.vsync_locked=vsync&&!frame_generation_;
        time.display_interval=frame_generation_?2.0/refresh_hz_:
            vsync?vsync_interval_/refresh_hz_:(options.frame_cap?1.0/options.frame_cap:(free_interval_>0?free_interval_:1.0/60.386));
        time.display_time=std::chrono::duration<double>(Clock::now().time_since_epoch()).count()+time.display_interval*(overlap_now_?2.0:1.0);
        const unsigned slot_index=unsigned(frame_index_%frame_slots);
        Slot& slot=begin_slot();
        const bool timed=(measuring_||(vsync&&latency_waitable_))&&ensure_timing();   // vsync: choose_overlap needs the GPU time
        if(timed)list_->EndQuery(timing_heap_.get(),D3D12_QUERY_TYPE_TIMESTAMP,UINT(timing_points*(frame_index_%frame_slots)));
        uint64_t upload_used=0;uint8_t* upload_map=nullptr;
        {
            // Size this frame's upload memory once: overlay textures plus a possible software frame.
            uint64_t need=0;
            for(const auto& t:textures)if(t.width&&t.height)need+=upload_size(t.width,t.height);
            {std::lock_guard lock(mutex_);if(cpu_pending_)need+=upload_size(cpu_width_,cpu_height_);}
            if(need)map_upload(slot,need,upload_map);
        }
        if(!textures.empty())apply_overlay_textures(textures,slot,upload_used,upload_map);

        // For display time T, ask the source for an image: source B first, source A otherwise.
        GpuImage image;
        bool have=false;
        ImageSource* const source_b=scene_source.load();
        bool from_b=false;
        if(source_b) {
            GpuImage b;
            b.target_width=width_;b.target_height=height_;b.upscale=upscale_stage.load();
            b.inputs_readable=kind_==SwapChainKind::fsr_frame_generation;
            if(source_b->image_for(time,list_.get(),b)){image=b;have=from_b=true;base_width_=b.base_width;base_height_=b.base_height;}
        }
        if(!have) {
            picture::b_suppresses_a.store(false,std::memory_order_relaxed);
            have=source_a(slot,upload_used,upload_map,image);
            if(!have&&last_from_b_) {
                // Source A rested while B was shown (F10 to the stock view, the scene renderer switched off): the screen
                // keeps the last picture until A has drawn a whole frame (live_renderer.cpp, about 0.1 s), not black. A
                // paused game draws none.
                const auto give_up=Clock::now()+std::chrono::milliseconds(500);
                while(!source_exchange().waiting()&&!cpu_ready()&&Clock::now()<give_up)WaitForSingleObject(wake_,10);
                have=source_a(slot,upload_used,upload_map,image);
            }
        } else if(picture::b_suppresses_a.load(std::memory_order_relaxed)) {
            // Source A rests: what it published last is not kept for the switch back to it. (Without the GPU Voodoo
            // renderer the software frame stays: the next one is a scanout away.)
            source_exchange().discard();
            if(cpu_texture_&&source_exchange().published.load(std::memory_order_relaxed)){slot.garbage.push_back(cpu_texture_);cpu_texture_={};cpu_texture_width_=cpu_texture_height_=0;}
            base_width_=image.base_width;base_height_=image.base_height;
        } else {
            // Source A keeps running under source B: its images are taken and
            // not shown, so the queue stays short for the moment B has nothing.
            GpuImage unused;source_a(slot,upload_used,upload_map,unused);
            base_width_=image.base_width;base_height_=image.base_height;
        }
        // front_end.cpp Start Game lift: what this present shows
        if(from_b&&!image.held)picture::note_shown_b(image.game_state,image.sequence,image.player_view);
        probe_image_=!have?0:(from_b&&!image.held)?2:1;
        provider.marker(FrameMarker::simulation_end);
        provider.marker(FrameMarker::render_submit_start);
        if(timed)list_->EndQuery(timing_heap_.get(),D3D12_QUERY_TYPE_TIMESTAMP,UINT(timing_points*slot_index+1));
        const double cpu_stage_start=measuring_?seconds_now():0;
        const unsigned index=swap_chain_?swap_chain_->GetCurrentBackBufferIndex():unsigned(frame_index_%buffer_count_);   // every frame (Streamline rule)
        if(index>=buffer_count_)throw std::runtime_error("presenter: back buffer index out of range");
        RenderTarget target;
        target.resource=back_[index].get();target.format=format_;target.width=width_;target.height=height_;target.color_space=color_space(output_);
        target.rtv=rtv_heap_->GetCPUDescriptorHandleForHeapStart();target.rtv.ptr+=size_t(index)*rtv_size_;
        // What the stages and the menu draw into: the back buffer, or for HDR10 the linear FP16 picture
        // (scRGB colour space for the post stage), encoded to PQ into the back buffer at the end.
        RenderTarget draw=target;
        const bool encode_pq=output_==OutputFormat::hdr10;
        if(encode_pq) {
            ensure_hdr_target(slot);
            draw.resource=hdr_target_.get();draw.format=DXGI_FORMAT_R16G16B16A16_FLOAT;draw.color_space=DXGI_COLOR_SPACE_RGB_FULL_G10_NONE_P709;
            draw.rtv=rtv_heap_->GetCPUDescriptorHandleForHeapStart();draw.rtv.ptr+=size_t(rtv_hdr_index)*rtv_size_;
            auto to_draw=barrier(draw.resource,D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE,D3D12_RESOURCE_STATE_RENDER_TARGET);
            list_->ResourceBarrier(1,&to_draw);
        } else {
            auto to_target=barrier(target.resource,D3D12_RESOURCE_STATE_PRESENT,D3D12_RESOURCE_STATE_RENDER_TARGET);
            list_->ResourceBarrier(1,&to_target);
        }
        if(have)if(UpscaleStage* stage=upscale_stage.load()) {
            // the 2D layer is not the upscaler's business: it is composited after it
            ID3D12Resource* const layer=image.layer;const uint32_t lw=image.layer_width,lh=image.layer_height;
            const uint8_t lf=image.layer_filter;const bool li=image.layer_integer;const float la=image.layer_aspect;const bool lb=image.layer_backdrop;const bool lo=image.layer_over_scene;
            float logo_rect[4];std::copy_n(image.layer_logo_rect,4,logo_rect);
            image=stage->evaluate(time,list_.get(),image);
            image.layer=layer;image.layer_width=lw;image.layer_height=lh;image.layer_filter=lf;image.layer_integer=li;image.layer_aspect=la;image.layer_backdrop=lb;image.layer_over_scene=lo;
            std::copy_n(logo_rect,4,image.layer_logo_rect);
        }
        if(timed)list_->EndQuery(timing_heap_.get(),D3D12_QUERY_TYPE_TIMESTAMP,UINT(timing_points*slot_index+2));
        const double cpu_post_start=measuring_?seconds_now():0;
        hud_free_now_=ui_now_=false;
        // Before the branch: the post stage gets the layer already composited, but fitted all the same.
        picture::fitted_hud.store(have&&image.layer&&image.layer_aspect>0.1f, std::memory_order_relaxed);
        if(PostStage* stage=post_stage.load()) {
            // The 2D layer goes into the picture before the post stage (the HUD goes through the CRT).
            if(have&&image.layer)image=composite_layer(image,slot_index,options.hud_opacity);
            // The settings' picture controls go with the target; the chain takes the upscaler's sharpening off.
            draw.adjust.gamma=options.gamma>0?options.gamma:1.0f;draw.adjust.saturation=options.saturation;
            draw.adjust.brightness=options.brightness;draw.adjust.contrast=options.contrast;draw.adjust.sharpen=options.sharpness;
            draw.adjust.colour_assist=options.colour_assist;draw.adjust.colour_matrix=options.colour_matrix;
            if(have&&image.width&&image.height) {
                // the chain's aspect rectangle (post_chain.cpp: display aspect, fitted, centred)
                const float shape=image.aspect>0.1f?image.aspect:4.0f/3.0f;
                const float scale=std::min(float(width_)/shape,float(height_));
                const float pw=std::min(float(width_),shape*scale),ph=std::min(float(height_),scale);
                device_provider().picture_rect(uint32_t((float(width_)-pw)*0.5f),uint32_t((float(height_)-ph)*0.5f),uint32_t(std::lround(pw)),uint32_t(std::lround(ph)));
            }
            // The registered chain leaves heaps, root signature and targets changed.
            stage->frame(time,list_.get(),have&&image.fresh?&image:nullptr,image,draw);
            bind_common(draw);
        } else {
            bind_common(draw);
            // HUD-free inputs for a frame generator that is loaded: the post stage path has none (the 2D layer is inside
            // the picture before the look is applied, docs/upscalers.md 13.1); a menu overlay suspends generation. An in-game
            // HUD overlay (hud_only) goes into the UI layer too (SDR only: the UI target is RGBA8).
            const bool hud_overlay=overlay_&&overlay_->hud_only;
            const bool hud_free=have&&from_b&&(!overlay_||(hud_overlay&&output_==OutputFormat::sdr8))&&(hud_free_test_||provider.frame_generation_requested());
            if(hud_free)ensure_hud_free(slot);
            builtin_post(options,image,draw,slot_index,hud_free);
        }
        // Picture hold: a screen change keeps this picture (before the overlay) to cross-fade from
        if(have)capture_hold(draw,slot);
        // select3d hook: host overlay renderers submit their textures' GPU work before the overlay is recorded
        // Preparation and retirement also need ticks before the first overlay
        // and after the last one. Only a visible overlay needs bindings restored.
        if(OverlayTextureSource* external=overlay_texture_source.load()){
            external->frame(width_,height_);
            if(overlay_)bind_common(draw);
        }
        if(overlay_) {
            draw_overlay(*overlay_,draw,slot,slot_index);
            if(overlay_->hud_only&&hud_free_now_&&ui_)draw_overlay_ui(*overlay_,draw,slot,slot_index);
        }
        else if(hold_test_&&have) {
            // measurement only (GDL_PRESENT_HOLD_TEST=1, headless checks): every 4 s hold the picture, then draw it back
            // for 2 s exactly as a screen change does (drifting, dissolving), so GDL_PRESENT_DUMP shows the whole path.
            const uint64_t phase=frame_index_%240;
            if(phase==0)hold_test_id_=picture::hold_request.fetch_add(1,std::memory_order_acq_rel)+1;
            if(phase>0&&phase<=120&&picture::hold_valid(hold_test_id_)) {
                const float u=float(phase)/120.0f,inset=0.5f*(1.0f-1.0f/(1.0f+0.035f*u));
                const uint32_t col=uint32_t(std::lround(255.0f*(u<0.5f?1.0f:2.0f-2.0f*u)))<<24|0x00E6E6E6u;
                OverlayFrame f;
                f.display_pos[0]=f.display_pos[1]=0;f.display_size[0]=float(width_);f.display_size[1]=float(height_);
                struct V{float x,y,u,v;uint32_t c;};
                const V v[4]={{0,0,inset,inset,col},{float(width_),0,1-inset,inset,col},{float(width_),float(height_),1-inset,1-inset,col},{0,float(height_),inset,1-inset,col}};
                f.vertices.resize(sizeof v);std::memcpy(f.vertices.data(),v,sizeof v);
                f.indices={0,1,2,0,2,3};
                OverlayCommand c;c.clip[0]=c.clip[1]=0;c.clip[2]=float(width_);c.clip[3]=float(height_);
                c.texture=picture::hold_texture_id;c.index_count=6;c.index_offset=0;c.vertex_offset=0;
                f.commands.push_back(c);
                draw_overlay(f,draw,slot,slot_index);
            }
        }
        if(encode_pq) {
            auto b=barrier(draw.resource,D3D12_RESOURCE_STATE_RENDER_TARGET,D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
            list_->ResourceBarrier(1,&b);
            b=barrier(target.resource,D3D12_RESOURCE_STATE_PRESENT,D3D12_RESOURCE_STATE_RENDER_TARGET);
            list_->ResourceBarrier(1,&b);
            bind_common(target);
            const D3D12_VIEWPORT vp{0,0,float(width_),float(height_),0,1};
            const D3D12_RECT sc{0,0,LONG(width_),LONG(height_)};
            list_->RSSetViewports(1,&vp);list_->RSSetScissorRects(1,&sc);
            list_->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
            list_->SetPipelineState(encode_pso_.get());
            list_->SetGraphicsRootConstantBufferView(0,constants_->GetGPUVirtualAddress()+uint64_t(slot_index)*constants_per_slot*constant_stride);
            list_->SetGraphicsRootDescriptorTable(1,srv_gpu(srv_hdr_index));
            list_->DrawInstanced(3,1,0,0);
        }
        std::string capture_path;
        {std::lock_guard lock(mutex_);if(!capture_done_)capture_path=capture_path_;}
        Ref<ID3D12Resource> readback,hf_readback,ui_readback;D3D12_PLACED_SUBRESOURCE_FOOTPRINT footprint{};
        if(!capture_path.empty()) {
            D3D12_RESOURCE_DESC d=target.resource->GetDesc();UINT64 total=0;
            device_->GetCopyableFootprints(&d,0,1,0,&footprint,nullptr,nullptr,&total);
            const auto rb_heap=heap_of(D3D12_HEAP_TYPE_READBACK);const auto bd=buffer_of(total);
            ok(device_->CreateCommittedResource(&rb_heap,D3D12_HEAP_FLAG_NONE,&bd,D3D12_RESOURCE_STATE_COPY_DEST,nullptr,__uuidof(ID3D12Resource),out(readback)),"capture buffer");
            auto b=barrier(target.resource,D3D12_RESOURCE_STATE_RENDER_TARGET,D3D12_RESOURCE_STATE_COPY_SOURCE);
            list_->ResourceBarrier(1,&b);
            D3D12_TEXTURE_COPY_LOCATION dst{};dst.pResource=readback.get();dst.Type=D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;dst.PlacedFootprint=footprint;
            D3D12_TEXTURE_COPY_LOCATION src{};src.pResource=target.resource;src.Type=D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
            list_->CopyTextureRegion(&dst,0,0,0,&src,nullptr);
            b=barrier(target.resource,D3D12_RESOURCE_STATE_COPY_SOURCE,D3D12_RESOURCE_STATE_PRESENT);
            list_->ResourceBarrier(1,&b);
            if(hud_free_test_&&hud_free_now_&&ui_now_&&hudless_&&ui_&&format_==DXGI_FORMAT_R8G8B8A8_UNORM) {
                // test only: the hud-free picture and the UI layer of this frame, for the check back buffer = hudless + ui over it
                for(int k=0;k<2;++k) {
                    ID3D12Resource* r=k?ui_.get():hudless_.get();
                    Ref<ID3D12Resource>& rb=k?ui_readback:hf_readback;
                    ok(device_->CreateCommittedResource(&rb_heap,D3D12_HEAP_FLAG_NONE,&bd,D3D12_RESOURCE_STATE_COPY_DEST,nullptr,__uuidof(ID3D12Resource),out(rb)),"hud-free capture buffer");
                    auto to_src=barrier(r,read_state,D3D12_RESOURCE_STATE_COPY_SOURCE);
                    list_->ResourceBarrier(1,&to_src);
                    D3D12_TEXTURE_COPY_LOCATION d2{};d2.pResource=rb.get();d2.Type=D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;d2.PlacedFootprint=footprint;
                    D3D12_TEXTURE_COPY_LOCATION s2{};s2.pResource=r;s2.Type=D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
                    list_->CopyTextureRegion(&d2,0,0,0,&s2,nullptr);
                    to_src=barrier(r,D3D12_RESOURCE_STATE_COPY_SOURCE,read_state);
                    list_->ResourceBarrier(1,&to_src);
                }
            }
        } else if(dump_file_&&format_==DXGI_FORMAT_R8G8B8A8_UNORM) {
            // measurement only (GDL_PRESENT_DUMP): the whole back buffer of every present, reduced in write_dump()
            D3D12_RESOURCE_DESC d=target.resource->GetDesc();UINT64 total=0;
            device_->GetCopyableFootprints(&d,0,1,0,&dump_fp_,nullptr,nullptr,&total);
            if(!dump_buffer_||dump_bytes_<total) {
                const auto rb_heap=heap_of(D3D12_HEAP_TYPE_READBACK);const auto bd=buffer_of(total);
                dump_buffer_.reset();
                ok(device_->CreateCommittedResource(&rb_heap,D3D12_HEAP_FLAG_NONE,&bd,D3D12_RESOURCE_STATE_COPY_DEST,nullptr,__uuidof(ID3D12Resource),out(dump_buffer_)),"dump buffer");
                dump_bytes_=total;
            }
            auto b=barrier(target.resource,D3D12_RESOURCE_STATE_RENDER_TARGET,D3D12_RESOURCE_STATE_COPY_SOURCE);
            list_->ResourceBarrier(1,&b);
            D3D12_TEXTURE_COPY_LOCATION dst{};dst.pResource=dump_buffer_.get();dst.Type=D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;dst.PlacedFootprint=dump_fp_;
            D3D12_TEXTURE_COPY_LOCATION src{};src.pResource=target.resource;src.Type=D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
            list_->CopyTextureRegion(&dst,0,0,0,&src,nullptr);
            b=barrier(target.resource,D3D12_RESOURCE_STATE_COPY_SOURCE,D3D12_RESOURCE_STATE_PRESENT);
            list_->ResourceBarrier(1,&b);
            dump_now_=true;
        } else if(pixels_) {
            auto b=barrier(target.resource,D3D12_RESOURCE_STATE_RENDER_TARGET,D3D12_RESOURCE_STATE_COPY_SOURCE);
            list_->ResourceBarrier(1,&b);
            copy_strips(slot_index,target.resource);
            strips_[slot_index].row=int64_t(trace_.size());
            b=barrier(target.resource,D3D12_RESOURCE_STATE_COPY_SOURCE,D3D12_RESOURCE_STATE_PRESENT);
            list_->ResourceBarrier(1,&b);
        } else {
            auto to_present=barrier(target.resource,D3D12_RESOURCE_STATE_RENDER_TARGET,D3D12_RESOURCE_STATE_PRESENT);
            list_->ResourceBarrier(1,&to_present);
        }
        if(source_b)source_b->end_frame(list_.get(),from_b);
        last_from_b_=from_b;
        if(upload_map)slot.upload->Unmap(0,nullptr);
        cpu_present_ms_=measuring_?(seconds_now()-cpu_stage_start)*1000.0:-1;
        if(measuring_&&perf::on()) {
            perf::hub().cpu("upscaler",(cpu_post_start-cpu_stage_start)*1000.0);
            perf::hub().cpu("post",cpu_present_ms_-(cpu_post_start-cpu_stage_start)*1000.0);
            perf::g_counters.out_width.store(width_,std::memory_order_relaxed);perf::g_counters.out_height.store(height_,std::memory_order_relaxed);
        }
        if(timed) {
            const UINT k=UINT(frame_index_%frame_slots);
            list_->EndQuery(timing_heap_.get(),D3D12_QUERY_TYPE_TIMESTAMP,timing_points*k+3);
            list_->ResolveQueryData(timing_heap_.get(),D3D12_QUERY_TYPE_TIMESTAMP,timing_points*k,timing_points,timing_buffer_.get(),uint64_t(k)*8*timing_points);
            timing_rows_[k]=int64_t(trace_.size());   // the row this frame will get
        }
        if(UpscaleStage* stage=upscale_stage.load()) {
            FrameUiInputs ui;
            if(hud_free_now_) {
                ui.hudless=hudless_.get();ui.hudless_format=format_;ui.hudless_state=read_state;
                ui.ui=ui_now_?ui_.get():nullptr;ui.ui_state=read_state;ui.frame_index=frame_index_;
            }
            ui.cmd=list_.get();
            stage->set_frame_ui(ui);
        }
        if(vsync) {
            const double cpu=seconds_now()-wake_time_;
            cpu_smooth_=cpu_smooth_>0?cpu_smooth_*0.9+cpu*0.1:cpu;
            if(overlap_now_)WaitForSingleObject(latency_waitable_,100);
        }
        if(latency_wait_pending_){latency_wait_pending_=false;latency_wait();}
        provider.before_execute(list_.get());
        ok(list_->Close(),"list Close");
        ID3D12CommandList* lists[]={list_.get()};
        queue_->ExecuteCommandLists(1,lists);
        ok(queue_->Signal(fence_.get(),++fence_value_),"Signal");
        slot.fence=fence_value_;
        provider.marker(FrameMarker::render_submit_end);
        provider.marker(FrameMarker::present_start);
        // exclusive fullscreen tears with plain Present(0); the tearing flag is for windows only
        const bool tear=!vsync&&tearing_&&!exclusive_;
        // DLSS-G presents its frames itself and wants the application's sync interval 0 (the frame limit is Reflex's)
        const UINT interval=(frame_generation_&&kind_==SwapChainKind::streamline)?0u:(vsync?vsync_interval_:0u);
        const double submit_time=measuring_?seconds_now():0;
        // GDL_PRESENT_BENCH=N (measurement, vsync off only): every frame is rendered and executed, only
        // every Nth is presented. Where something outside the program holds Present to the refresh rate
        // (driver vsync, a driver frame limit) this still shows how many pictures per second the sources produce.
        const bool skip_present=(bench_>1&&!vsync&&(frame_index_%bench_)!=0)||!swap_chain_;   // offscreen: no Present
        const HRESULT hr=skip_present?S_OK:swap_chain_->Present(interval,tear?DXGI_PRESENT_ALLOW_TEARING:0);
        // GDL_BOOT_PROBE: the first presents that carried a game picture (source A, then source B), for start-up timing.
        if(boot_probe_&&!skip_present&&probe_image_!=0&&!(probe_seen_&probe_image_)) {
            probe_seen_|=probe_image_;
            std::fprintf(stderr,"Timing: presenter showed the first %s image%c",probe_image_==2?"scene (source B)":"arcade (source A)",10);
        }
        const double done_time=measuring_?seconds_now():0;
        if(measuring_&&perf::on()){perf::hub().cpu("present_call",(done_time-submit_time)*1000.0);perf::hub().present(perf::now_seconds());}
        provider.marker(FrameMarker::present_end);
        if(hr==DXGI_ERROR_DEVICE_REMOVED||hr==DXGI_ERROR_DEVICE_RESET)throw HrError("Present (device removed)",FAILED(device_->GetDeviceRemovedReason())?device_->GetDeviceRemovedReason():hr);
        ok(hr,"Present");
        ++frame_index_;
        // On-glass spacing of new images, from the swap chain's own statistics.
        {
            UINT last=0;
            const bool fresh_now=have&&image.fresh;
            if(swap_chain_&&vsync&&fresh_now&&SUCCEEDED(swap_chain_->GetLastPresentCount(&last))) {
                fresh_presents_.push_back(last);
                if(fresh_presents_.size()>1024)fresh_presents_.pop_front();   // statistics unavailable for a long time: do not grow
            }
            DXGI_FRAME_STATISTICS fs{};
            if(swap_chain_&&vsync&&SUCCEEDED(swap_chain_->GetFrameStatistics(&fs))) {
                while(!fresh_presents_.empty()&&fresh_presents_.front()<=fs.PresentCount) {
                    // One refresh per later present is the closest estimate for a present the statistics skipped.
                    const uint64_t refresh=uint64_t(fs.SyncRefreshCount)-(fs.PresentCount-fresh_presents_.front());
                    if(have_fresh_refresh_&&refresh>last_fresh_refresh_&&refresh-last_fresh_refresh_<30) {
                        std::lock_guard lock(mutex_);
                        ++stats_.refresh_histogram[std::min<uint64_t>(refresh-last_fresh_refresh_,7)];
                    }
                    last_fresh_refresh_=refresh;have_fresh_refresh_=true;
                    fresh_presents_.pop_front();
                }
            } else if(!vsync){fresh_presents_.clear();have_fresh_refresh_=false;}
        }
        if(trace_path_||pixels_) {
            TraceRow row{};
            row.frame=frame_index_-1;row.wake=wake_time_;row.submit=submit_time;row.done=done_time;row.pixels=-1;
            row.fresh=have&&image.fresh;row.from_b=from_b;row.vsync=vsync;row.fence=fence_value_;row.slot_wait_ms=slot_wait_ms_;row.cpu_present_ms=cpu_present_ms_;
            DXGI_FRAME_STATISTICS fs{};
            if(swap_chain_)swap_chain_->GetLastPresentCount(&row.present_count);
            if(swap_chain_&&SUCCEEDED(swap_chain_->GetFrameStatistics(&fs))){row.fs_present=fs.PresentCount;row.fs_present_refresh=fs.PresentRefreshCount;row.fs_sync_refresh=fs.SyncRefreshCount;}
            trace_.push_back(row);
        }
        if(readback) {
            wait_for(fence_value_);
            bool written=false;
            uint8_t* mapped=nullptr;
            const bool raw=capture_path.size()>4&&capture_path.compare(capture_path.size()-4,4,".raw")==0;
            const unsigned bpp=format_==DXGI_FORMAT_R16G16B16A16_FLOAT?8u:4u;
            if(SUCCEEDED(readback->Map(0,nullptr,reinterpret_cast<void**>(&mapped)))&&raw) {
                if(std::FILE* file=std::fopen(capture_path.c_str(),"wb")) {
                    std::fprintf(file,"GDLBB %u %u %u %u\n",width_,height_,unsigned(format_),width_*bpp);
                    for(uint32_t y=0;y<height_;++y)std::fwrite(mapped+footprint.Offset+size_t(y)*footprint.Footprint.RowPitch,1,size_t(width_)*bpp,file);
                    written=std::fclose(file)==0;
                }
                readback->Unmap(0,nullptr);
            } else if(mapped) {
                if(std::FILE* file=std::fopen(capture_path.c_str(),"wb")) {
                    std::fprintf(file,"P6\n%u %u\n255\n",width_,height_);
                    std::vector<uint8_t> row(size_t(width_)*3);
                    // HDR back buffers (before: their bytes were written as if they were R8G8B8A8, a garbled picture):
                    // decoded to light, paper white shown as SDR white, gamma 2.2: the SDR view of the HDR output,
                    // comparable with an SDR capture. Highlights above paper white clip.
                    const bool pq=format_==DXGI_FORMAT_R10G10B10A2_UNORM&&output_==OutputFormat::hdr10,fp16=format_==DXGI_FORMAT_R16G16B16A16_FLOAT;
                    const float to_sdr=80.0f/std::max(hdr_paper_white_,1.0f);
                    auto encode=[](float v){v=std::clamp(v,0.0f,1.0f);return uint8_t(std::lround(std::pow(v,1.0f/2.2f)*255.0f));};
                    auto half=[](uint16_t h){const uint32_t e=(h>>10)&31u,m=h&1023u;float v=e==0?std::ldexp(float(m),-24):e==31?65504.0f:std::ldexp(float(m|1024u),int(e)-25);return (h&0x8000u)?-v:v;};
                    auto pq_nits=[](float e){const float m1=0.1593017578125f,m2=78.84375f,c1=0.8359375f,c2=18.8515625f,c3=18.6875f;
                        const float p=std::pow(std::max(e,0.0f),1.0f/m2);return 10000.0f*std::pow(std::max(p-c1,0.0f)/(c2-c3*p),1.0f/m1);};
                    for(uint32_t y=0;y<height_;++y) {
                        const uint8_t* p=mapped+footprint.Offset+size_t(y)*footprint.Footprint.RowPitch;
                        for(uint32_t x=0;x<width_;++x) {
                            if(fp16) {
                                const uint16_t* h=reinterpret_cast<const uint16_t*>(p)+size_t(x)*4;
                                for(int k=0;k<3;++k)row[x*3+k]=encode(half(h[k])*to_sdr);
                            } else if(pq) {
                                uint32_t v;std::memcpy(&v,p+size_t(x)*4,4);
                                const float r=pq_nits(float(v&1023u)/1023.0f),g=pq_nits(float((v>>10)&1023u)/1023.0f),b=pq_nits(float((v>>20)&1023u)/1023.0f);
                                // BT.2020 -> BT.709, nits -> SDR units
                                const float k=1.0f/std::max(hdr_paper_white_,1.0f);
                                row[x*3]=encode((1.660491f*r-0.587641f*g-0.072850f*b)*k);
                                row[x*3+1]=encode((-0.124550f*r+1.132900f*g-0.008349f*b)*k);
                                row[x*3+2]=encode((-0.018151f*r-0.100579f*g+1.118730f*b)*k);
                            } else {row[x*3]=p[x*4];row[x*3+1]=p[x*4+1];row[x*3+2]=p[x*4+2];}
                        }
                        std::fwrite(row.data(),1,row.size(),file);
                    }
                    written=std::fclose(file)==0;
                }
                readback->Unmap(0,nullptr);
            }
            if(hf_readback&&ui_readback) {
                // <path>.hudless.rgba / .ui.rgba: "GDLRGBA width height\n", then width * height * 4 bytes
                for(int k=0;k<3;++k) {
                    uint8_t* m2=nullptr;Ref<ID3D12Resource>& rb=k==2?readback:k?ui_readback:hf_readback;
                    if(SUCCEEDED(rb->Map(0,nullptr,reinterpret_cast<void**>(&m2)))&&m2) {
                        if(std::FILE* file=std::fopen((capture_path+"."+std::to_string(frame_index_)+(k==2?".back.rgba":k?".ui.rgba":".hudless.rgba")).c_str(),"wb")) {
                            std::fprintf(file,"GDLRGBA %u %u\n",width_,height_);
                            for(uint32_t y=0;y<height_;++y)std::fwrite(m2+footprint.Offset+size_t(y)*footprint.Footprint.RowPitch,1,size_t(width_)*4,file);
                            std::fclose(file);
                        }
                        rb->Unmap(0,nullptr);
                    }
                }
            }
            {std::lock_guard lock(mutex_);capture_done_=true;capture_ok_=written;capture_path_.clear();}
            capture_cv_.notify_all();
        }
        if(dump_now_) {
            dump_now_=false;
            wait_for(fence_value_);
            uint8_t* mapped=nullptr;
            if(SUCCEEDED(dump_buffer_->Map(0,nullptr,reinterpret_cast<void**>(&mapped)))&&mapped) {
                write_dump(mapped+dump_fp_.Offset,dump_fp_.Footprint.RowPitch,have&&image.fresh,have?image.sequence:0);
                dump_buffer_->Unmap(0,nullptr);
            }
        }
        const bool fresh=have&&image.fresh;
        std::lock_guard lock(mutex_);
        ++stats_.presents;
        if(fresh)++stats_.new_images;else ++stats_.repeats;
        return fresh;
    }

    HWND hwnd_=nullptr;
    const bool offscreen_=false,offscreen_display_hdr_=false;
    // output encoding (HDR): requested, shown, why not; the linear FP16 picture of HDR10 frames
    OutputFormat requested_output_=OutputFormat::sdr8,output_=OutputFormat::sdr8;
    std::string output_note_;
    float hdr_paper_white_=200.0f,hdr_peak_=1000.0f;
    bool hdr_srgb_=false;
    Ref<ID3D12Resource> hdr_target_;
    uint32_t hdr_target_width_=0,hdr_target_height_=0;
    Ref<ID3D12PipelineState> encode_pso_;
    // exclusive fullscreen (GDL_FULLSCREEN=exclusive) and frame generation state of the current frame
    bool want_exclusive_=false,exclusive_=false,frame_generation_=false;
    // Test (headless): GDL_PRESENT_TEST_HUDFREE=1 makes the hud-free picture and UI layer of every frame as if a frame
    // generator were loaded, and a capture_back_buffer then also writes <path>.<frame>.hudless.rgba, .ui.rgba and .back.rgba.
    const bool hud_free_test_=[]{const char* v=std::getenv("GDL_PRESENT_TEST_HUDFREE");return v&&*v&&*v!='0';}();
    std::string fullscreen_text_="borderless";
    GpuContext* context_=nullptr;
    ID3D12Device* device_=nullptr;
    ID3D12CommandQueue* queue_=nullptr;
    Ref<IDXGISwapChain4> swap_chain_;
    Ref<IDXGIOutput> vblank_output_;
    SwapChainKind kind_=SwapChainKind::plain;
    DXGI_FORMAT format_=DXGI_FORMAT_R8G8B8A8_UNORM,pipeline_format_=DXGI_FORMAT_UNKNOWN;
    UINT swap_flags_=0;
    bool tearing_=false;
    unsigned buffer_count_=0;
    uint32_t width_=0,height_=0,base_width_=0,base_height_=0;
    double refresh_hz_=60;
    Ref<ID3D12Resource> back_[back_buffers];
    Ref<ID3D12DescriptorHeap> rtv_heap_,srv_heap_;
    UINT rtv_size_=0,srv_size_=0;
    Ref<ID3D12RootSignature> root_;
    Ref<ID3DBlob> vs_blit_,ps_blit_,ps_layer_,vs_ui_,ps_ui_,ps_encode_,ps_ambient_sample_,ps_ambient_;
    Ref<ID3D12PipelineState> ambient_pso_,ambient_sample_pso_;
    Ref<ID3D12PipelineState> layer_pso_,composite_pso_,composite_layer_pso_;
    Ref<ID3D12Resource> composite_;
    uint32_t composite_width_=0,composite_height_=0;
    Ref<ID3D12PipelineState> blit_pso_,ui_pso_;
    Ref<ID3D12GraphicsCommandList> list_;
    Ref<ID3D12Fence> fence_;
    OwnedEvent fence_event_,wake_;
    uint64_t fence_value_=0,frame_index_=0,seen_published_=0;
    std::deque<UINT> fresh_presents_;
    uint64_t last_fresh_refresh_=0;
    bool have_fresh_refresh_=false;
    Slot slots_[frame_slots];
    Ref<ID3D12Resource> constants_;
    uint8_t* constants_map_=nullptr;
    Ref<ID3D12Resource> cpu_texture_;
    uint32_t cpu_texture_width_=0,cpu_texture_height_=0;
    uint64_t cpu_shown_sequence_=0;
    std::unordered_map<uint64_t,UiTexture> ui_textures_;
    std::unique_ptr<OverlayFrame> overlay_;
    Sleeper sleeper_;
    const bool continuous_=std::getenv("GDL_PRESENT_EVERY_REFRESH")!=nullptr;
    // ---- measurement only (GDL_PRESENT_TRACE=file, GDL_PRESENT_PIXELS=1): one row per Present; with
    // PIXELS, strip_rows lines of every presented back buffer are read back and compared with the
    // frame before (the only read-back on the window path, and only in this mode).
    // ---- measurement only (GDL_PRESENT_DUMP=file [GDL_PRESENT_DUMP_SCALE=k, default 4]): every presented SDR back
    // buffer, box-reduced by k, appended to one file (tools/transitions/frame_audit.py reads it). A record is
    // "GDLF" u32 present index, f64 steady-clock seconds, u32 game state, u32 field, u8 fresh, u8 repeat, u16 w, u16 h, u64 source
    // sequence, then w*h RGB bytes unless repeat (the same reduced picture as the record before).
    std::FILE* dump_file_=[]{const char* p=std::getenv("GDL_PRESENT_DUMP");return p&&*p?std::fopen(p,"wb"):nullptr;}();
    const unsigned dump_scale_=[]{const char* v=std::getenv("GDL_PRESENT_DUMP_SCALE");const unsigned k=v?unsigned(std::strtoul(v,nullptr,10)):4u;return std::clamp(k,1u,16u);}();
    Ref<ID3D12Resource> dump_buffer_;UINT64 dump_bytes_=0;D3D12_PLACED_SUBRESOURCE_FOOTPRINT dump_fp_{};bool dump_now_=false;
    std::vector<uint8_t> dump_prev_,dump_cur_;double dump_t0_=-1;
    void write_dump(const uint8_t* p,UINT pitch,bool fresh,uint64_t sequence) {
        const unsigned k=dump_scale_,w=width_/k,h=height_/k;
        dump_cur_.assign(size_t(w)*h*3,0);
        for(unsigned y=0;y<h;++y)for(unsigned x=0;x<w;++x) {
            unsigned s[3]={0,0,0};
            for(unsigned yy=0;yy<k;++yy){const uint8_t* q=p+size_t(y*k+yy)*pitch+size_t(x*k)*4;for(unsigned xx=0;xx<k;++xx,q+=4){s[0]+=q[0];s[1]+=q[1];s[2]+=q[2];}}
            for(int c=0;c<3;++c)dump_cur_[(size_t(y)*w+x)*3+c]=uint8_t((s[c]+k*k/2)/(k*k));
        }
        const double now=seconds_now();if(dump_t0_<0)dump_t0_=now;
        const uint32_t vbl=picture::field.load(std::memory_order_relaxed),state=picture::state.load(std::memory_order_relaxed);
        const uint8_t repeat=dump_prev_==dump_cur_;
        const uint32_t index=uint32_t(frame_index_-1);const double t=now;   // steady clock seconds (QueryPerformanceCounter base: Python time.perf_counter())
        (void)dump_t0_;const uint8_t f=fresh;const uint16_t ww=uint16_t(w),hh=uint16_t(h);
        std::fwrite("GDLF",1,4,dump_file_);std::fwrite(&index,4,1,dump_file_);std::fwrite(&t,8,1,dump_file_);std::fwrite(&state,4,1,dump_file_);
        std::fwrite(&vbl,4,1,dump_file_);std::fwrite(&f,1,1,dump_file_);std::fwrite(&repeat,1,1,dump_file_);std::fwrite(&ww,2,1,dump_file_);std::fwrite(&hh,2,1,dump_file_);
        std::fwrite(&sequence,8,1,dump_file_);
        if(!repeat)std::fwrite(dump_cur_.data(),1,dump_cur_.size(),dump_file_);
        std::fflush(dump_file_);
        dump_prev_.swap(dump_cur_);
    }
    std::vector<TraceRow> trace_;
    const char* const trace_path_=std::getenv("GDL_PRESENT_TRACE");
    const bool pixels_=std::getenv("GDL_PRESENT_PIXELS")!=nullptr;
    Strip strips_[frame_slots];
    std::vector<uint8_t> prev_strip_;
    double wake_time_=0,slot_wait_ms_=0,free_interval_=0;
    bool latency_wait_pending_=false;
    const bool wait_early_=[]{const char* v=std::getenv("GDL_PRESENT_WAIT_EARLY");return v&&*v=='1';}();
    std::atomic<bool> minimised_{false};
    unsigned vsync_interval_=1;          // refreshes each frame stays with vsync (frame cap below the display rate)
    bool last_from_b_=false;             // the last frame showed the scene source's picture
    Clock::time_point waitable_probe_{};
    bool latency_taken_=false;
    // Vsync: whether recording a frame overlaps the GPU work of the one before. One after the other has the lower
    // latency and is kept while a frame fits; overlapping is chosen only where it saves a whole refresh per frame, and
    // both changes need a second of steady evidence. GDL_PRESENT_VSYNC_OVERLAP: 0 never, 1 always.
    bool overlap_=false,overlap_now_=false;
    int overlap_votes_=0;
    double cpu_smooth_=0,gpu_smooth_=0;      // seconds
    const int overlap_env_=[]{const char* v=std::getenv("GDL_PRESENT_VSYNC_OVERLAP");return v&&*v?(*v=='0'?0:1):-1;}();
    bool choose_overlap(double interval) {
        if(overlap_env_>=0)return overlap_env_!=0;
        if(gpu_smooth_<=0||interval<=0)return false;
        auto refreshes=[&](double seconds){return std::max(1.0,std::ceil(seconds/interval));};
        const double serial=cpu_smooth_+gpu_smooth_,parallel=std::max(cpu_smooth_,gpu_smooth_);
        const bool want=overlap_?refreshes(serial*1.12)>refreshes(parallel)     // leave only with room to spare
                                :refreshes(serial)>refreshes(parallel*1.08);
        if(want==overlap_)overlap_votes_=0;
        else if(++overlap_votes_*interval>=1.0){overlap_=want;overlap_votes_=0;}
        return overlap_;
    }
    void latency_wait() {
        if(latency_taken_){latency_taken_=false;return;}
        const DWORD w=WaitForSingleObject(latency_waitable_,exclusive_?100:40);
        if(w==WAIT_TIMEOUT&&!exclusive_){if(++waitable_timeouts_>=3)free_waitable_=false;++waitable_timeouts_total_;}
        else waitable_timeouts_=0;
    }
    Ref<ID3D12QueryHeap> timing_heap_;
    Ref<ID3D12Resource> timing_buffer_;
    uint64_t timing_frequency_=0;
    static constexpr unsigned timing_points=4;   // list start, after the source, after the upscaler, list end
    int64_t timing_rows_[frame_slots]={-1,-1,-1};
    double cpu_present_ms_=-1;
    bool measuring_=false;      // this frame is timed (trace, pixel trace or the diagnostic overlay); set by begin_slot
    bool timing_failed_=false;
    bool ensure_timing() {
        if(timing_heap_)return true;
        if(timing_failed_)return false;
        D3D12_QUERY_HEAP_DESC q{};q.Type=D3D12_QUERY_HEAP_TYPE_TIMESTAMP;q.Count=timing_points*frame_slots;
        const auto rb=heap_of(D3D12_HEAP_TYPE_READBACK);const auto bd=buffer_of(8*timing_points*frame_slots);
        if(FAILED(device_->CreateQueryHeap(&q,__uuidof(ID3D12QueryHeap),out(timing_heap_)))||
           FAILED(device_->CreateCommittedResource(&rb,D3D12_HEAP_FLAG_NONE,&bd,D3D12_RESOURCE_STATE_COPY_DEST,nullptr,__uuidof(ID3D12Resource),out(timing_buffer_)))||
           FAILED(queue_->GetTimestampFrequency(&timing_frequency_))){timing_heap_.reset();timing_failed_=true;return false;}
        return true;
    }
    const unsigned bench_=[]{const char* v=std::getenv("GDL_PRESENT_BENCH");return v?unsigned(std::strtoul(v,nullptr,10)):0u;}();
    const bool vrr_auto_cap_=[]{const char* v=std::getenv("GDL_VRR_AUTO_CAP");return !(v&&*v=='0');}();
    HANDLE latency_waitable_=nullptr;
    // GDL_PRESENT_TEST_SHARPEN_TWICE=1 (comparison captures only): the old behaviour, upscaler sharpening not taken off
    const bool sharpen_dedupe_=std::getenv("GDL_PRESENT_TEST_SHARPEN_TWICE")==nullptr;
    bool free_waitable_=true;           // vsync-off borderless path waits on the latency object (see run())
    unsigned waitable_timeouts_=0;uint64_t waitable_timeouts_total_=0;
    std::thread watch_thread_;
    std::atomic<bool> watch_stop_{false};
    std::mutex watch_mutex_;
    std::vector<double> completed_;

    mutable std::mutex mutex_;
    std::condition_variable capture_cv_;
    PresentOptions options_;
    uint32_t pending_width_=0,pending_height_=0;
    bool resize_pending_=false,display_pending_=false,redraw_=true,stop_=false,options_dirty_=false;
    const bool boot_probe_=std::getenv("GDL_BOOT_PROBE")!=nullptr;
    unsigned probe_image_=0,probe_seen_=0;   // this frame's picture (1 source A, 2 fresh source B); kinds already reported
    uint32_t provider_generation_=0;   // DeviceProvider::state_generation() last seen by the presenter thread
    std::vector<uint32_t> cpu_pixels_;
    uint32_t cpu_width_=0,cpu_height_=0;
    uint64_t cpu_sequence_=0,cpu_submitted_=0,cpu_replaced_=0;
    bool cpu_pending_=false;
    std::unique_ptr<OverlayFrame> overlay_next_;
    std::vector<OverlayTexture> orphan_textures_;
    bool overlay_pending_=false;
    std::string capture_path_;
    bool capture_done_=true,capture_ok_=false;
    PresentStatistics stats_;
    DisplayInfo display_;
    double interval_sum_ms_=0;uint64_t interval_count_=0;
    std::string error_;
    std::atomic<bool> failed_{false};
    std::thread thread_;
};

std::unique_ptr<Presenter> create_presenter(const PresenterCreate& create,std::string* error) {
    try{return std::make_unique<D3D12Presenter>(create);}
    catch(const std::exception& e){if(error)*error=e.what();return nullptr;}
}
const PresenterApi d3d12_presenter_api{&create_presenter};
struct RegisterPresenter { RegisterPresenter(){presenter_api.store(&d3d12_presenter_api);} } register_presenter;
}
void set_scene_source(ImageSource* source){scene_source.store(source);}
void set_upscale_stage(UpscaleStage* stage){upscale_stage.store(stage);}
void set_post_stage(PostStage* stage){post_stage.store(stage);}
void set_overlay_texture_source(OverlayTextureSource* source){overlay_texture_source.store(source);}   // select3d hook
}
