// SPDX-License-Identifier: BSD-3-Clause
// Shared Direct3D 12 context and source-A exchange (gpu_context.h).
// Compiled as part of d3d12_backend.cpp until the root CMakeLists lists it.
#include "gpu_context.h"
#include "d3d_debug.h"
#include "../scene_render/pso_samplers.h"
#include <cstdio>
#include <cstring>
#include <stdexcept>
#include <thread>

namespace gdl::gpu {
namespace {
DeviceProvider plain_provider;
std::atomic<DeviceProvider*> installed_provider{nullptr};
[[noreturn]] void context_fail(const char* what,HRESULT hr) {
    char text[160];std::snprintf(text,sizeof text,"D3D12: %s failed (0x%08lx)",what,(unsigned long)hr);
    throw std::runtime_error(text);
}
void populate_device_features(ID3D12Device* device,bool& is_uma,bool& dxr_supported) {
    if(!device)return;
    D3D12_FEATURE_DATA_ARCHITECTURE1 arch{};
    arch.NodeIndex=0;
    if(SUCCEEDED(device->CheckFeatureSupport(D3D12_FEATURE_ARCHITECTURE1,&arch,sizeof arch)))
        is_uma=arch.UMA!=FALSE;
    D3D12_FEATURE_DATA_D3D12_OPTIONS5 o5{};
    if(SUCCEEDED(device->CheckFeatureSupport(D3D12_FEATURE_D3D12_OPTIONS5,&o5,sizeof o5)))
        dxr_supported=o5.RaytracingTier>=D3D12_RAYTRACING_TIER_1_1;
}
std::mutex g_hw_info_mutex;
HardwareInfo g_hw_info_cache;
bool g_hw_info_from_shared=false;
void cache_shared_hw_info(const GpuContext& c) {
    std::lock_guard lock(g_hw_info_mutex);
    g_hw_info_cache.adapter_name=c.adapter_name;
    g_hw_info_cache.vendor_id=c.vendor_id;
    g_hw_info_cache.device_id=c.device_id;
    g_hw_info_cache.dedicated_vram_mb=c.dedicated_vram_mb;
    g_hw_info_cache.shared_sys_mb=c.shared_sys_mb;
    g_hw_info_cache.is_uma=c.is_uma;
    g_hw_info_cache.is_software=c.is_software;
    g_hw_info_cache.dxr_supported=c.dxr_supported;
    g_hw_info_cache.valid=true;
    g_hw_info_from_shared=true;
}
GpuContext make_context(bool warp,bool through_provider) {
    if(through_provider)source_exchange();   // constructed before the shared context, so destroyed after it
    DeviceProvider plain;
    DeviceProvider& provider=through_provider?device_provider():plain;
    if(through_provider){provider.startup();d3d_debug::enable();}
    GpuContext c;
    // A failure below throws: release what was created so far (the raw pointers have no owner).
    struct Cleanup {
        GpuContext& c;bool armed=true;
        ~Cleanup() {
            if(!armed)return;
            if(c.queue)c.queue->Release();
            if(c.device)c.device->Release();
            if(c.adapter)c.adapter->Release();
            if(c.factory)c.factory->Release();
        }
    } cleanup{c};
    HRESULT hr=provider.create_factory(0,__uuidof(IDXGIFactory6),reinterpret_cast<void**>(&c.factory));
    if(FAILED(hr))context_fail("CreateDXGIFactory2",hr);
    if(warp)hr=c.factory->EnumWarpAdapter(__uuidof(IDXGIAdapter1),reinterpret_cast<void**>(&c.adapter));
    else hr=c.factory->EnumAdapterByGpuPreference(0,DXGI_GPU_PREFERENCE_HIGH_PERFORMANCE,__uuidof(IDXGIAdapter1),reinterpret_cast<void**>(&c.adapter));
    if(FAILED(hr))context_fail("adapter enumeration",hr);
    DXGI_ADAPTER_DESC1 desc{};c.adapter->GetDesc1(&desc);
    char name[256];WideCharToMultiByte(CP_UTF8,0,desc.Description,-1,name,sizeof name,nullptr,nullptr);
    c.adapter_name=name;c.adapter_luid=desc.AdapterLuid;
    c.vendor_id=desc.VendorId;c.device_id=desc.DeviceId;
    c.dedicated_vram_mb=static_cast<uint64_t>(desc.DedicatedVideoMemory)/(1024ull*1024ull);
    c.shared_sys_mb=static_cast<uint64_t>(desc.SharedSystemMemory)/(1024ull*1024ull);
    c.is_software=(desc.Flags&DXGI_ADAPTER_FLAG_SOFTWARE)!=0;
    hr=provider.create_device(c.adapter,D3D_FEATURE_LEVEL_11_0,__uuidof(ID3D12Device),reinterpret_cast<void**>(&c.device));
    if(FAILED(hr))context_fail("D3D12CreateDevice",hr);
    if(through_provider)d3d_debug::watch(c.device);
    if(through_provider)gdl::pso::prime_static_samplers(c.device);   // before anything else makes a root signature (Streamline's background start too)
    populate_device_features(c.device,c.is_uma,c.dxr_supported);
    D3D12_COMMAND_QUEUE_DESC queue{};queue.Type=D3D12_COMMAND_LIST_TYPE_DIRECT;
    hr=c.device->CreateCommandQueue(&queue,__uuidof(ID3D12CommandQueue),reinterpret_cast<void**>(&c.queue));
    if(FAILED(hr))context_fail("CreateCommandQueue",hr);
    if(through_provider)provider.device_created(c.device);
    cleanup.armed=false;
    return c;
}
}
void set_device_provider(DeviceProvider* provider){installed_provider.store(provider);}
DeviceProvider& device_provider(){DeviceProvider* p=installed_provider.load();return p?*p:plain_provider;}
namespace {
// Process exit, after the presenter (swap chain) and the renderers are gone in
// the normal order of main(): source textures, then the provider's shutdown
// (streamline::shutdown), then queue, device, adapter and factory
// (docs/upscalers.md 12.2). Objects that still hold a reference to the device
// keep it alive; releasing here never frees it under them.
struct SharedContext {
    GpuContext context=make_context(false,true);
    SharedContext(){cache_shared_hw_info(context);}
    ~SharedContext() {
        wait_for_queue_idle(context);
        d3d_debug::report(context.device,stderr);
        source_exchange().clear();
        device_provider().shutdown();
        if(context.queue)context.queue->Release();
        if(context.device)context.device->Release();
        if(context.adapter)context.adapter->Release();
        if(context.factory)context.factory->Release();
    }
};
}
GpuContext& shared_context() {
    static SharedContext shared;   // thread-safe, retried after an exception
    return shared.context;
}
HardwareInfo query_hardware_info() {
    {
        std::lock_guard lock(g_hw_info_mutex);
        if(g_hw_info_cache.valid)return g_hw_info_cache;
    }
    HardwareInfo info;
    IDXGIFactory6* factory=nullptr;
    IDXGIAdapter1* adapter=nullptr;
    ID3D12Device* device=nullptr;
    if(SUCCEEDED(CreateDXGIFactory2(0,__uuidof(IDXGIFactory6),reinterpret_cast<void**>(&factory)))&&factory) {
        HRESULT hr=factory->EnumAdapterByGpuPreference(0,DXGI_GPU_PREFERENCE_HIGH_PERFORMANCE,__uuidof(IDXGIAdapter1),reinterpret_cast<void**>(&adapter));
        if(FAILED(hr))hr=factory->EnumAdapters1(0,&adapter);
        if(SUCCEEDED(hr)&&adapter) {
            DXGI_ADAPTER_DESC1 desc{};
            if(SUCCEEDED(adapter->GetDesc1(&desc))) {
                char name[256];WideCharToMultiByte(CP_UTF8,0,desc.Description,-1,name,sizeof name,nullptr,nullptr);
                info.adapter_name=name;
                info.vendor_id=desc.VendorId;
                info.device_id=desc.DeviceId;
                info.dedicated_vram_mb=static_cast<uint64_t>(desc.DedicatedVideoMemory)/(1024ull*1024ull);
                info.shared_sys_mb=static_cast<uint64_t>(desc.SharedSystemMemory)/(1024ull*1024ull);
                info.is_software=(desc.Flags&DXGI_ADAPTER_FLAG_SOFTWARE)!=0;
                info.valid=true;
            }
            if(SUCCEEDED(D3D12CreateDevice(adapter,D3D_FEATURE_LEVEL_11_0,__uuidof(ID3D12Device),reinterpret_cast<void**>(&device)))&&device) {
                populate_device_features(device,info.is_uma,info.dxr_supported);
                device->Release();
            }
            adapter->Release();
        }
        factory->Release();
    }
    std::lock_guard lock(g_hw_info_mutex);
    if(g_hw_info_from_shared)return g_hw_info_cache;
    if(info.valid)g_hw_info_cache=info;
    return info;
}
bool query_hardware_info_raw(std::string &adapter_name,uint32_t &vendor_id,uint32_t &device_id,
                             uint64_t &dedicated_vram_mb,uint64_t &shared_sys_mb,
                             bool &is_uma,bool &is_software,bool &dxr_supported) {
    const HardwareInfo info=query_hardware_info();
    if(!info.valid)return false;
    adapter_name=info.adapter_name;
    vendor_id=info.vendor_id;
    device_id=info.device_id;
    dedicated_vram_mb=info.dedicated_vram_mb;
    shared_sys_mb=info.shared_sys_mb;
    is_uma=info.is_uma;
    is_software=info.is_software;
    dxr_supported=info.dxr_supported;
    return true;
}
GpuContext create_private_context(bool warp){return make_context(warp,false);}
// Start-up: factory, adapter and device (100-200 ms) are made on a worker while the program initialises SDL and
// opens its window; the presenter's shared_context() then finds them or waits for the rest. Call only after the
// device provider is installed. A failure is left to the first real caller (the static is retried).
void prewarm_shared_context() {
    std::thread([]{try{shared_context();}catch(...){}}).detach();
}

void wait_for_queue_idle(GpuContext& context) {
    ID3D12Fence* fence=nullptr;
    if(FAILED(context.device->CreateFence(0,D3D12_FENCE_FLAG_NONE,__uuidof(ID3D12Fence),reinterpret_cast<void**>(&fence))))return;
    HANDLE event=CreateEventW(nullptr,FALSE,FALSE,nullptr);
    if(!event){fence->Release();return;}
    if(SUCCEEDED(context.queue->Signal(fence,1))&&fence->GetCompletedValue()<1&&SUCCEEDED(fence->SetEventOnCompletion(1,event)))
        WaitForSingleObject(event,5000);
    CloseHandle(event);fence->Release();
}

SourceExchange& source_exchange(){static SourceExchange exchange;return exchange;}
namespace {
std::mutex g_dac_mutex;
uint8_t g_dac[128]={};
std::atomic<uint64_t> g_dac_version{0};
}
void publish_dac_tables(const uint8_t tables[128]) {
    std::lock_guard lock(g_dac_mutex);
    std::memcpy(g_dac,tables,128);
    g_dac_version.fetch_add(1,std::memory_order_release);
}
uint64_t dac_tables(uint8_t out[128]) {
    if(!g_dac_version.load(std::memory_order_acquire))return 0;
    std::lock_guard lock(g_dac_mutex);
    std::memcpy(out,g_dac,128);
    return g_dac_version.load(std::memory_order_relaxed);
}
SourceImage* SourceExchange::begin_write(uint32_t width,uint32_t height) {
    int slot=-1;
    {
        std::lock_guard lock(mutex_);
        auto busy=[&](int i){if(i==current_)return true;for(unsigned q=0;q<queued_;++q)if(queue_[q]==i)return true;return false;};
        for(int i=0;i<int(slot_count);++i)if(!busy(i)){slot=i;break;}
        if(slot<0) {
            // Every texture waits or is shown: give up the oldest waiting image.
            slot=queue_[0];
            for(unsigned q=1;q<queued_;++q)queue_[q-1]=queue_[q];
            --queued_;
            replaced_unseen.fetch_add(1,std::memory_order_relaxed);
        }
        writing_=slot;
    }
    SourceImage& image=slots_[slot];
    if(!image.texture||image.width<width||image.height<height) {
        GpuContext& context=shared_context();
        if(image.texture){wait_for_queue_idle(context);image.texture->Release();image.texture=nullptr;}
        D3D12_RESOURCE_DESC d{};
        d.Dimension=D3D12_RESOURCE_DIMENSION_TEXTURE2D;d.Width=width;d.Height=height;d.DepthOrArraySize=1;d.MipLevels=1;
        d.SampleDesc.Count=1;d.Format=DXGI_FORMAT_R8G8B8A8_UNORM;
        D3D12_HEAP_PROPERTIES props{};props.Type=D3D12_HEAP_TYPE_DEFAULT;
        const HRESULT hr=context.device->CreateCommittedResource(&props,D3D12_HEAP_FLAG_NONE,&d,D3D12_RESOURCE_STATE_COPY_DEST,nullptr,
            __uuidof(ID3D12Resource),reinterpret_cast<void**>(&image.texture));
        if(FAILED(hr))context_fail("source image texture",hr);
        image.width=width;image.height=height;image.shader_resource=false;
    }
    return &image;
}
void SourceExchange::end_write(SourceImage* image) {
    LARGE_INTEGER now,frequency;QueryPerformanceCounter(&now);QueryPerformanceFrequency(&frequency);
    std::lock_guard lock(mutex_);
    if(last_publish_ticks_&&(now.QuadPart-last_publish_ticks_)*1000<frequency.QuadPart*8)burst_publishes.fetch_add(1,std::memory_order_relaxed);
    last_publish_ticks_=now.QuadPart;
    queue_[queued_++]=int(image-slots_);writing_=-1;
    if(queued_>deepest_queue.load(std::memory_order_relaxed))deepest_queue.store(queued_,std::memory_order_relaxed);
    published.fetch_add(1,std::memory_order_relaxed);
    if(void* event=wake_event.load())SetEvent(static_cast<HANDLE>(event));
}
void SourceExchange::cancel_write(){std::lock_guard lock(mutex_);writing_=-1;}
unsigned SourceExchange::waiting(){std::lock_guard lock(mutex_);return queued_;}
SourceImage* SourceExchange::acquire(bool* fresh) {
    std::lock_guard lock(mutex_);
    if(fresh)*fresh=false;
    while(queued_>max_waiting) {
        for(unsigned q=1;q<queued_;++q)queue_[q-1]=queue_[q];
        --queued_;
        replaced_unseen.fetch_add(1,std::memory_order_relaxed);
    }
    if(queued_) {
        current_=queue_[0];
        for(unsigned q=1;q<queued_;++q)queue_[q-1]=queue_[q];
        --queued_;
        if(fresh)*fresh=true;
    }
    return current_<0?nullptr:&slots_[current_];
}
void SourceExchange::discard(){std::lock_guard lock(mutex_);queued_=0;current_=-1;}
void SourceExchange::clear() {
    std::lock_guard lock(mutex_);
    for(auto& slot:slots_){if(slot.texture)slot.texture->Release();slot=SourceImage{};}
    queued_=0;current_=writing_=-1;
}
}
