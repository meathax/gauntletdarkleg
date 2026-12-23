// gdl::upscale::PresenterStage: the upscaler module as the presenter's UpscaleStage
// (runtime/gpu/presenter_stages.h), and PresenterDeviceProvider: the DeviceProvider
// (runtime/gpu/gpu_context.h) that routes device and swap-chain creation through Streamline
// or FSR frame generation. docs/upscalers.md section 16 has the integration steps.
//
// Needs the additions to presenter_stages.h of docs/upscalers.md 16.2 (TemporalCamera, RenderRequest,
// GpuImage::particle_mask / *_state / reset_history / camera / upscale, UpscaleStage::render_request);
// tools/upscale/patch_presenter_stages.py applies them.
//
// Threads: every method of PresenterStage except set_config / config / status runs on the presenter
// thread, between two Presents, on the frame's open command list. set_config may be called from any
// thread; it takes effect at the next evaluate (the history is then dropped).
#pragma once

#include "gpu_context.h"
#include "motion_blur.h"
#include "presenter_stages.h"
#include "upscaler.h"

#include <cstdint>
#include <memory>
#include <mutex>
#include <string>

namespace gdl::upscale {

struct StageConfig {
    Technique technique = Technique::None;  // None: bilinear copy to the output size (no jitter requested)
    Quality quality = Quality::NativeAA;
    int dlssPreset = 0;                     // 0: module default (K for DLAA); 10 = J ... 13 = M
    float sharpness = -1.0f;                // <0: inputPolicy() suggestion (FSR only uses it)
    bool hdrColour = false;                 // colour input is scene-referred HDR
    // Motion blur from the scene's motion vectors (motion_blur.h): applied to the upscaled picture, before the 2D layer.
    // Needs a temporal frame (source B); changing it never recreates the upscaler.
    MotionBlurLevel motionBlur = MotionBlurLevel::Off;
};

struct StageStatus {
    Technique requested = Technique::None, active = Technique::None;
    Quality quality = Quality::NativeAA;
    uint32_t renderW = 0, renderH = 0, outW = 0, outH = 0;
    std::string description;                // of the running upscaler (technique, versions, preset)
    std::string fallbackReason;             // non-empty: the requested technique could not run, the copy runs instead
    uint64_t evaluations = 0, passThrough = 0, copies = 0, resets = 0, recreations = 0, failures = 0;
    uint64_t rayReconstruction = 0;         // evaluations that ran DLSS Ray Reconstruction (ray-traced lighting denoiser)
    // Motion blur (docs/post_chain.md "Motion blur"): level in use, frames blurred, frames left sharp because the
    // history was reset (cut, gap, restore), because the source held one picture (pause), or the module failed.
    MotionBlurLevel motionBlur = MotionBlurLevel::Off;
    uint64_t motionBlurFrames = 0, motionBlurReset = 0, motionBlurHeld = 0;
    std::string motionBlurError;
    // HUD-free frame generation inputs (docs/upscalers.md 13.1): frames handed to a generator with and without them.
    uint64_t hudFreeFrames = 0, hudFreeMissing = 0;
};

class PresenterStage final : public gdl::gpu::UpscaleStage {
public:
    // device / queue: the presenter's (shared_context()); for DLSS the device must have been created
    // through PresenterDeviceProvider (Streamline). luid / vendorId: of that device's adapter.
    PresenterStage(ID3D12Device* device, ID3D12CommandQueue* queue, const LUID& luid, uint32_t vendorId);
    ~PresenterStage() override;

    void set_config(const StageConfig& config);
    StageConfig config() const;
    StageStatus status() const;

    // presenter_stages.h
    gdl::gpu::RenderRequest render_request(uint32_t region_width, uint32_t region_height) override;
    void resize(uint32_t output_width, uint32_t output_height) override;
    gdl::gpu::GpuImage evaluate(const gdl::gpu::FrameTime& time, ID3D12GraphicsCommandList* cmd, const gdl::gpu::GpuImage& input) override;

    // The frame data of the newest temporal evaluate (frame generation needs the same data).
    // False when the frame being recorded had no temporal inputs (source A, menus).
    bool last_frame(FrameData& frame, gdl::gpu::GpuImage& inputs, uint64_t& frameIndex) const;
    // The presenter's HUD-free picture and UI layer of the frame being recorded (presenter_stages.h FrameUiInputs);
    // read back by the device provider when it tags the frame generator's inputs. False: none this frame.
    void set_frame_ui(const gdl::gpu::FrameUiInputs& ui) override;
    bool last_ui(gdl::gpu::FrameUiInputs& ui) const;
    // Counts a frame handed to a generator with (true) or without the HUD-free inputs (StageStatus::hudFreeFrames / Missing).
    void note_hud_free(bool have);
    // Presenter thread: everything submitted to the queue has executed (before a frame generation context is replaced).
    void wait_gpu_idle();

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

// Frame generation choice, read when the next swap chain is created (presenter resize / recreate).
enum class FrameGeneration { Off, Dlss, Fsr };

class PresenterDeviceProvider final : public gdl::gpu::DeviceProvider {
public:
    PresenterDeviceProvider();
    ~PresenterDeviceProvider() override;

    // Before set_device_provider: whether Streamline is to be tried (default yes) and with frame generation.
    // deferred: the device-first start (no DLSS-G): the plain device and swap chain come up at once, Streamline
    // (with Reflex when loadReflex) starts on a worker thread after device_created, and the next swap chain is a
    // Streamline one once it is active (the presenter sees state_generation change).
    void configure(bool useStreamline, bool loadFrameGeneration, bool deferred = false, bool loadReflex = false);
    bool streamline_active() const;
    std::string streamline_error() const;

    // The stage whose frame data feeds frame generation (may be null).
    void set_stage(PresenterStage* stage);
    void set_frame_generation(FrameGeneration mode);      // takes effect when the swap chain is next created
    FrameGeneration frame_generation() const;
    gdl::gpu::SwapChainKind current_swap_chain_kind() const;
    bool frame_generation_ready() const;
    // Per frame, from the presenter thread: false in menus, pause, movies (frame generation is suspended).
    void set_frame_generation_allowed(bool allowed);

    // gpu_context.h
    void startup() override;
    void device_created(ID3D12Device* device) override;
    uint32_t state_generation() override;
    HRESULT create_factory(UINT flags, REFIID riid, void** factory) override;
    HRESULT create_device(IUnknown* adapter, D3D_FEATURE_LEVEL level, REFIID riid, void** device) override;
    gdl::gpu::SwapChainKind swap_chain_kind() override;
    HRESULT create_swap_chain(IDXGIFactory2* factory, ID3D12CommandQueue* queue, HWND window, const DXGI_SWAP_CHAIN_DESC1& desc,
                              gdl::gpu::SwapChainKind kind, IDXGISwapChain4** chain) override;
    void swap_chain_created(ID3D12Device* device, uint32_t width, uint32_t height, DXGI_FORMAT format) override;
    void swap_chain_releasing() override;
    void swap_chain_released() override;
    void begin_frame(uint32_t frameIndex) override;
    void marker(gdl::gpu::FrameMarker marker) override;
    void before_execute(ID3D12GraphicsCommandList* cmd) override;
    void picture_rect(uint32_t x, uint32_t y, uint32_t width, uint32_t height) override;
    void shutdown() override;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace gdl::upscale
