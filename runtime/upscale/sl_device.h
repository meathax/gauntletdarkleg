// gdl::upscale::streamline: what the presenter has to do for NVIDIA Streamline (DLSS, DLSS Frame
// Generation, Reflex). No Streamline header is needed by the caller.
//
// Order of calls (docs/upscalers.md section 12 has the full interface note):
//
//   start-up, before the first DXGI / D3D12 call of the process
//       streamline::init(params)              false = Streamline absent: use plain DXGI / D3D12, nothing else changes
//   device creation
//       streamline::createFactory(...)        instead of CreateDXGIFactory2
//       streamline::createDevice(...)         instead of D3D12CreateDevice (tells Streamline about the device at once)
//       create the command queue, then the swap chain, from that factory and that device as usual;
//       the swap chain obtained this way is Streamline's proxy, which is what frame generation needs
//   every displayed frame
//       streamline::beginFrame(index)         first thing: frame token, Reflex sleep, "simulation start" marker
//       ... choose interpolation time, build the frame's transforms ...
//       streamline::marker(SimulationEnd)
//       streamline::marker(RenderSubmitStart)
//       ... record the frame; Upscaler::evaluate (DLSS) inside ...
//       streamline::setConstants(frame, renderW, renderH)     (done by the DLSS upscaler if it runs; needed for frame generation in any case)
//       streamline::tagFrameGenerationInputs(...)             (only while frame generation is on)
//       ExecuteCommandLists
//       streamline::marker(RenderSubmitEnd)
//       streamline::marker(PresentStart);  swapChain->Present(...);  streamline::marker(PresentEnd)
//   shutdown
//       setFrameGeneration(false), release the swap chain, destroy upscalers, streamline::shutdown(),
//       then release device and factory
//
// All functions are safe to call when Streamline is not active: they do nothing (or fall back to the
// plain DXGI / D3D12 call), so the presenter needs no second code path.
#pragma once

#include <windows.h>
#include <d3d12.h>
#include <dxgi1_6.h>

#include <string>

#include "upscaler.h"

namespace gdl::upscale::streamline {

// Project identity handed to Streamline (custom engine, no NVIDIA-issued application id).
// Generated for this port on 2026-11-11; keep it stable across releases.
inline constexpr const char* kPortProjectId = "754abb53-63e1-4cba-9c0a-3f4e44b18da9";

struct InitParams {
    bool frameGeneration = true;        // also load DLSS-G, Reflex and PCL (needed for frame generation and Reflex)
    bool verboseLog = false;
    const char* projectId = kPortProjectId;
    const char* engineVersion = "1";
    const wchar_t* logFolder = nullptr; // null = no log file
    // Device-first start (Streamline manual hooking, docs/upscalers.md "Background start"): slInit runs after
    // the plain D3D12 device exists, attachDevice() then makes Streamline active, and only swap chains made
    // with createSwapChainManual() go through it. Never with frameGeneration (DLSS-G needs the queue hook).
    bool manualHooking = false;
    bool reflex = false;                // without frameGeneration: also load Reflex and PCL
};

// Loads sl.interposer.dll from the DLL folder (signature checked) and calls slInit. Call before any
// DXGI or D3D12 object exists (with manualHooking: at any time, then attachDevice). Over-the-air updates
// are switched off.
bool init(const InitParams& params, std::string* error);
bool active();
// Manual hooking: slSetD3DDevice on the plain device (NGX starts here, the slow part); active() afterwards.
// Any thread, while the device is in use; no other Streamline call runs before active() is true.
bool attachDevice(ID3D12Device* device, std::string* error);
// Counts the times Streamline became active (0 = never): upscalers and swap chains made before compare it.
uint32_t generation();
// A device-first start is under way (set by the device provider, cleared when it ends either way): callers that
// will change behaviour once DLSS exists can prepare for it (PresenterStage::render_request).
void setStartPending(bool pending);
bool startPending();
// Manual hooking: a swap chain through Streamline's factory proxy (presentCommon, Reflex present markers).
HRESULT createSwapChainManual(IDXGIFactory2* factory, ID3D12CommandQueue* queue, HWND window,
                              const DXGI_SWAP_CHAIN_DESC1& desc, IDXGISwapChain1** chain);

HRESULT createFactory(UINT flags, REFIID riid, void** factory);
HRESULT createDevice(IUnknown* adapter, D3D_FEATURE_LEVEL level, REFIID riid, void** device);

struct Support {
    bool dlss = false, frameGeneration = false, reflex = false;
    std::string dlssReason, frameGenerationReason, reflexReason;    // why not
    uint32_t maxGeneratedFrames = 0;                                // filled once frame generation has been switched on
};
Support support(const LUID& adapterLuid);

void beginFrame(uint32_t frameIndex);

enum class Marker { SimulationStart = 0, SimulationEnd = 1, RenderSubmitStart = 2, RenderSubmitEnd = 3, PresentStart = 4, PresentEnd = 5 };
void marker(Marker m);

// Camera constants of the displayed frame. Idempotent per frame index.
void setConstants(const FrameData& frame, uint32_t renderW, uint32_t renderH);

// mode: 0 off (markers still sent), 1 low latency, 2 low latency with boost. frameLimitUs: 0 = no cap.
bool setReflex(int mode, uint32_t frameLimitUs = 0);

struct FrameGenerationParams {
    uint32_t outW = 0, outH = 0, renderW = 0, renderH = 0;
    DXGI_FORMAT backBufferFormat = DXGI_FORMAT_R8G8B8A8_UNORM;
    DXGI_FORMAT depthFormat = DXGI_FORMAT_D32_FLOAT;
    DXGI_FORMAT motionFormat = DXGI_FORMAT_R16G16_FLOAT;
    DXGI_FORMAT hudlessFormat = DXGI_FORMAT_R8G8B8A8_UNORM;
    DXGI_FORMAT uiFormat = DXGI_FORMAT_R8G8B8A8_UNORM;
    uint32_t backBufferCount = 3;
};
// Switches DLSS Frame Generation on or off (switching on also puts Reflex into low-latency mode,
// which DLSS-G requires). The window must have the focus for frames to be generated.
bool setFrameGeneration(bool on, const FrameGenerationParams& params);

struct FrameGenerationInputs {
    ID3D12Resource* depth = nullptr;            // render resolution
    ID3D12Resource* motion = nullptr;           // render resolution
    ID3D12Resource* hudless = nullptr;          // output resolution, the image before the 2D layer, back-buffer format and colour space
    ID3D12Resource* ui = nullptr;               // output resolution, premultiplied RGBA 2D layer (may be null)
    D3D12_RESOURCE_STATES depthMotionState = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE | D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
    D3D12_RESOURCE_STATES motionState = static_cast<D3D12_RESOURCE_STATES>(~0u);   // ~0: same as depthMotionState
    D3D12_RESOURCE_STATES hudlessState = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE | D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
    D3D12_RESOURCE_STATES uiState = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE | D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
    uint32_t renderW = 0, renderH = 0, outW = 0, outH = 0;
    // Part of the back buffer the picture covers (pillarbox / letterbox bars outside); 0 x 0 = the whole back buffer.
    // Tagged as the DLSS-G backbuffer subrect: generation runs on the picture only and the bars are copied.
    uint32_t pictureX = 0, pictureY = 0, pictureW = 0, pictureH = 0;
};
// The resources must stay unchanged, in the given states, until Present has returned.
void tagFrameGenerationInputs(ID3D12GraphicsCommandList* cmd, const FrameGenerationInputs& in);

struct FrameGenerationState {
    uint32_t framesPresented = 0;   // per rendered frame since the last call (2 = one generated frame)
    uint32_t status = 0;            // 0 = fine; bits: 1 resolution too low, 2 Reflex not detected, 4 HDR format, 8 constants invalid, 16 GetCurrentBackBufferIndex not called
    uint32_t maxGeneratedFrames = 0;
};
bool frameGenerationState(FrameGenerationState& state);

struct ReflexReport {
    bool lowLatencyAvailable = false, reportAvailable = false;
    int frames = 0;
    double simulationToPresentMs = 0, simulationToGpuEndMs = 0, gpuActiveMs = 0;   // averages over the report window
};
bool reflexReport(ReflexReport& report);

void shutdown();

} // namespace gdl::upscale::streamline
