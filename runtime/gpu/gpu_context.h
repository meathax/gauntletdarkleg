// SPDX-License-Identifier: BSD-3-Clause
// One Direct3D 12 device, one command queue and one DXGI factory for the whole
// port (docs/integration_plan.md). Everything that creates a factory, device
// or swap chain goes through the DeviceProvider below, so NVIDIA Streamline
// (proxy factory/device/swap chain) and FSR frame generation (replacement
// swap chain) slot in by installing another provider; nothing else changes.
// Internal header: Direct3D types. The UI side includes presenter.h instead.
#pragma once
#ifndef WIDL_EXPLICIT_AGGREGATE_RETURNS
#define WIDL_EXPLICIT_AGGREGATE_RETURNS
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <d3d12.h>
#include <dxgi1_6.h>
#undef DrawState
#include <atomic>
#include <cstdint>
#include <mutex>
#include <string>

namespace gdl::gpu {
// Which object the swap chain is. Chosen when it is created; changing between
// plain/streamline and fsr_frame_generation recreates the swap chain, never
// the device (docs/upscalers.md 12.4).
enum class SwapChainKind { plain,streamline,fsr_frame_generation };
enum class FrameMarker { simulation_start,simulation_end,render_submit_start,render_submit_end,present_start,present_end };

class DeviceProvider {
public:
    virtual ~DeviceProvider()=default;
    // Before the first DXGI or D3D12 call of the process (streamline::init).
    virtual void startup() {}
    // The shared context's device and queue exist (a deferred Streamline start begins here).
    virtual void device_created(ID3D12Device*) {}
    // Changes when swap_chain_kind() may have changed without a settings change (Streamline came up in the
    // background): the presenter then recreates the swap chain at its next frame.
    virtual uint32_t state_generation() {return 0;}
    virtual HRESULT create_factory(UINT flags,REFIID riid,void** factory) {return CreateDXGIFactory2(flags,riid,factory);}
    virtual HRESULT create_device(IUnknown* adapter,D3D_FEATURE_LEVEL level,REFIID riid,void** device) {return D3D12CreateDevice(adapter,level,riid,device);}
    // The kind actually wanted for the next swap chain (settings: frame generation off/DLSS/FSR).
    virtual SwapChainKind swap_chain_kind() {return SwapChainKind::plain;}
    virtual HRESULT create_swap_chain(IDXGIFactory2* factory,ID3D12CommandQueue* queue,HWND window,
        const DXGI_SWAP_CHAIN_DESC1& desc,SwapChainKind,IDXGISwapChain4** chain) {
        IDXGISwapChain1* first=nullptr;
        HRESULT hr=factory->CreateSwapChainForHwnd(queue,window,&desc,nullptr,nullptr,&first);
        if(FAILED(hr))return hr;
        hr=first->QueryInterface(__uuidof(IDXGISwapChain4),reinterpret_cast<void**>(chain));
        first->Release();
        return hr;
    }
    // After the swap chain (and its size) exists / before it is resized or released (fsrfg context).
    virtual void swap_chain_created(ID3D12Device*,uint32_t,uint32_t,DXGI_FORMAT) {}
    virtual void swap_chain_releasing() {}
    virtual void swap_chain_released() {}
    // Per displayed frame on the presenter thread, in this order:
    // begin_frame, marker(simulation_end), marker(render_submit_start), [record],
    // before_execute(cmd), ExecuteCommandLists, marker(render_submit_end),
    // marker(present_start), Present, marker(present_end).
    virtual void begin_frame(uint32_t) {}
    virtual void marker(FrameMarker) {}
    virtual void before_execute(ID3D12GraphicsCommandList*) {}
    // After the last swap chain is gone, before device and factory are released.
    virtual void shutdown() {}
    // Frame generation (docs/upscalers.md 13, docs/gpu_live.md "Round 5"), presenter thread:
    //   frame_generation_requested(): a generator is loaded for the current swap chain (no frame-latency
    //       waitable object then: the generator paces).
    //   frame_generation_active(): the last frame was generated from (temporal inputs, no menu): the
    //       presenter renders at half the display rate and adds no vsync wait of its own.
    //   generator_paces(): the generator also limits the rendered rate itself (DLSS-G through the Reflex
    //       frame limit set from display_rate); otherwise the presenter spaces frames by 2 refreshes.
    //   frame_conditions(): per frame, before begin_frame: the PC menu / an overlay is visible.
    virtual bool frame_generation_requested() {return false;}
    virtual bool frame_generation_active() {return false;}
    virtual bool generator_paces() {return false;}
    virtual void display_rate(double hz) {(void)hz;}
    virtual void frame_conditions(bool overlay_visible) {(void)overlay_visible;}
    // Per frame, after the picture is placed: the rectangle of the back buffer the picture covers (pillarbox /
    // letterbox bars outside). Frame generators run on it only (DLSS-G backbuffer subrect, FSR generationRect),
    // so their motion vectors, which cover the picture, line up with it.
    virtual void picture_rect(uint32_t x,uint32_t y,uint32_t width,uint32_t height) {(void)x;(void)y;(void)width;(void)height;}
    virtual std::string status_text() {return {};}
};
// Install before the first use of shared_context(); null restores the plain provider.
void set_device_provider(DeviceProvider* provider);
DeviceProvider& device_provider();

struct HardwareInfo {
    std::string adapter_name;
    uint32_t vendor_id=0,device_id=0;
    uint64_t dedicated_vram_mb=0,shared_sys_mb=0;
    bool is_uma=false,is_software=false,dxr_supported=false;
    bool valid=false;
};
// Lightweight GPU hardware query (reads cached shared_context() info if already created,
// otherwise enumerates DXGI + D3D12 feature support without touching the DeviceProvider).
HardwareInfo query_hardware_info();
bool query_hardware_info_raw(std::string &adapter_name,uint32_t &vendor_id,uint32_t &device_id,
                             uint64_t &dedicated_vram_mb,uint64_t &shared_sys_mb,
                             bool &is_uma,bool &is_software,bool &dxr_supported);

struct GpuContext {
    IDXGIFactory6* factory=nullptr;
    IDXGIAdapter1* adapter=nullptr;
    ID3D12Device* device=nullptr;
    ID3D12CommandQueue* queue=nullptr;
    std::string adapter_name;
    LUID adapter_luid{};
    uint32_t vendor_id=0,device_id=0;
    uint64_t dedicated_vram_mb=0,shared_sys_mb=0;
    bool is_uma=false,is_software=false,dxr_supported=false;
};
// Created on first use (any thread); lives until the process ends. Throws std::runtime_error.
GpuContext& shared_context();
// Makes the shared context on a worker thread (start-up overlap); call after the device provider is installed.
void prewarm_shared_context();
// A private device on the WARP adapter for the offline tool (never shared).
GpuContext create_private_context(bool warp);

// Source A hand-over: the Voodoo renderer thread copies each finished scanout
// into one of three textures; the presenter thread shows the newest. No CPU
// copy, no wait: both sides submit on the same queue, so the copy is executed
// before any later draw that samples the texture.
struct SourceImage {
    ID3D12Resource* texture=nullptr;      // R8G8B8A8_UNORM
    uint32_t width=0,height=0;            // of the texture
    uint32_t image_width=0,image_height=0;// valid region (top-left)
    uint32_t base_width=0,base_height=0;  // 1x scanout size
    uint64_t sequence=0,bus_ticks=0,refresh_attoseconds=0;
    bool shader_resource=false;           // false: COPY_DEST (new texture); true: PIXEL_SHADER_RESOURCE
};
class SourceExchange {
public:
    // Presenter attached: the device may stop reading frames back.
    std::atomic<bool> consumer_attached{false};
    std::atomic<uint64_t> published{0},replaced_unseen{0};
    // Win32 event the consumer waits on; signalled by end_write.
    std::atomic<void*> wake_event{nullptr};
    // Producer. Returns a texture nobody else uses, of at least the given size.
    SourceImage* begin_write(uint32_t width,uint32_t height);
    void end_write(SourceImage* image);
    // A write that failed before end_write: forget it (nothing is published).
    void cancel_write();
    // Consumer, once per displayed frame. Finished images wait in a short
    // queue (the simulation delivers them in bursts when it catches up after
    // a stall; showing only the newest dropped up to 18% of them). Returns the
    // oldest waiting image (*fresh = true), or the one shown last, or null
    // when nothing has been published. When more than max_waiting images
    // wait, the oldest are skipped so the picture is never more than that
    // many scanouts late.
    SourceImage* acquire(bool* fresh);
    // Consumer: forget the waiting images and the one shown last. While source B is shown and the Voodoo renderer rests
    // (presenter_picture.h b_suppresses_a) they only get older: minutes later the switch to source A would show them.
    void discard();
    unsigned waiting();
    static constexpr unsigned slot_count=6,max_waiting=3;
    // Diagnostics: images published less than 8 ms after the previous one, deepest queue.
    std::atomic<uint64_t> burst_publishes{0},deepest_queue{0};
    // Release every texture (GPU idle). Called at shutdown.
    void clear();
private:
    std::mutex mutex_;
    SourceImage slots_[slot_count];
    int queue_[slot_count]={};      // waiting images, oldest first
    unsigned queued_=0;
    int current_=-1,writing_=-1;
    long long last_publish_ticks_=0;
};
SourceExchange& source_exchange();
// DAC output tables the Voodoo applies at scan-out (the gamma table the game programs, docs/gpu_live.md
// "Round 7"): red[32], green[64], blue[32], indexed by the 5-6-5 pixel. Published by the GPU Voodoo renderer
// thread when they change; read by source B so that its picture goes through the same table as source A.
// dac_tables() returns the number of publications so far (0: none yet, out untouched).
void publish_dac_tables(const uint8_t tables[128]);
uint64_t dac_tables(uint8_t out[128]);
// Blocks until everything submitted to the shared queue so far has executed.
void wait_for_queue_idle(GpuContext& context);
}
