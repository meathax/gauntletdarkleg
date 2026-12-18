// gdl::upscale: one interface over DLAA / DLSS Super Resolution, FSR 3.1, XeSS-SR and a plain copy.
//
// No SDK header is needed by the caller. Every vendor DLL is loaded at run time from a folder
// (default: "runtime_dlls" beside the executable) after its Authenticode signature has been checked;
// a missing or unsigned DLL only makes that technique unavailable.
//
// Conventions of the inputs (identical to docs/scene_render.md section 10 and docs/upscalers.md section 3):
//   colour   render resolution, 3D layer only, display-referred 0..1 before the output gamma, no dither
//   depth    render resolution, reversed Z with infinite far plane: depth = near / view z, 0 = nothing
//   motion   render resolution, R16G16_FLOAT, render-target pixels, previous minus current position,
//            +x right, +y down, from unjittered positions, every pixel (background: camera reprojection).
//            Blended surfaces (water, glass) write their vectors; particles (smoke) do NOT.
//   reactiveMask         optional: R8_UNORM, alpha of blended particles (only FSR uses it)
//   jitter   render-target pixels in [-0.5, 0.5): the rendered picture is shifted by (+x right, +y down)
//   output   output resolution, UAV-capable, same value range as the colour input
// The module applies the per-technique rules itself (FSR gets the mask, DLSS and XeSS do not), so the
// renderer supplies the same set every frame whatever technique is active.
//
// After evaluate() the command list state (descriptor heaps, root signatures, pipeline, targets) is
// undefined: re-bind everything.
#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

struct ID3D12Device;
struct ID3D12CommandQueue;
struct ID3D12GraphicsCommandList;
struct ID3D12Resource;
struct _LUID;

namespace gdl::upscale {

enum class Technique { None, Dlss, Fsr, Xess };

// NativeAA = DLAA / FSR native AA / XeSS AA. UltraQuality exists for XeSS only (1.5x); for the others it
// is treated as Quality. Ratios per axis: DLSS 1.5 / 1.724 / 2 / 3, FSR 1.5 / 1.7 / 2 / 3,
// XeSS 1.5 (ultra quality) / 1.7 / 2 / 2.3 / 3.
enum class Quality { NativeAA, UltraQuality, Quality, Balanced, Performance, UltraPerformance };

const char* techniqueName(Technique t);
const char* qualityName(Quality q);

struct Availability {
    Technique technique = Technique::None;
    bool available = false;
    std::string reason;     // why not, in plain words; empty when available
    std::string version;    // file version of the main DLL, when present
};

// Folder the vendor DLLs are loaded from. Default: <folder of the executable>\runtime_dlls.
void setDllFolder(const std::wstring& folder);
std::wstring dllFolder();   // a copy: setDllFolder() may run on another thread

// Development switch: accept DLLs whose signature cannot be verified (never set in a release build).
void setAllowUnsignedDlls(bool allow);

// level: 0 info, 1 warning, 2 error.
using LogCallback = void (*)(int level, const char* message);
void setLogCallback(LogCallback cb);

// What can run on the given adapter (LUID and PCI vendor id from DXGI_ADAPTER_DESC1). DLSS additionally
// needs the Streamline session of sl_device.h to have been started before the device was created.
std::vector<Availability> enumerate(const _LUID& adapterLuid, uint32_t vendorId);

// Render size for an output size without an SDK call (for menus and pre-allocation; within one pixel of
// the SDK answer). Upscaler::create with render size 0 uses the SDK's own answer: read renderWidth() after.
void recommendedRenderSize(Technique t, Quality q, uint32_t outW, uint32_t outH, uint32_t& renderW, uint32_t& renderH);
int jitterPhaseCount(uint32_t renderW, uint32_t outW);          // 8 * (outW / renderW)^2, at least 8
float recommendedMipBias(uint32_t renderW, uint32_t outW);      // log2(renderW / outW)

// Which inputs a technique uses. The renderer does not have to act on this (see the header comment).
struct InputPolicy {
    bool particleMotionVectors = false;   // false for every technique at present: particles must not write vectors
    bool reactiveMask = false;            // true: uses the mask
    float suggestedSharpness = 0.0f;      // post-upscale sharpening that restores reference edge contrast
};
InputPolicy inputPolicy(Technique t, Quality q);

enum CreateFlags : uint32_t {
    kFlagNone = 0,
    kFlagHdrColour = 1u << 0,       // colour is scene-referred HDR (default: display-referred 0..1)
    // DLSS: also prepare DLSS Ray Reconstruction (Streamline sl.dlss_d). It runs on the frames whose Resources carry
    // the guide buffers (normals, diffuseAlbedo, specularAlbedo) and replaces the renderer's ray-tracing denoiser
    // there; the other frames use DLSS Super Resolution / DLAA as before. Ignored by the other techniques.
    kFlagRayReconstruction = 1u << 1,
};

// Whether DLSS Ray Reconstruction can run (Streamline started with it, its DLLs present, the GPU supports it).
bool rayReconstructionAvailable(const _LUID& adapterLuid, std::string* reason);

struct CreateParams {
    ID3D12Device* device = nullptr;         // for DLSS: the device created through sl_device.h
    ID3D12CommandQueue* queue = nullptr;
    const _LUID* adapterLuid = nullptr;
    uint32_t vendorId = 0;
    Technique technique = Technique::None;
    Quality quality = Quality::NativeAA;
    uint32_t renderW = 0, renderH = 0;      // 0: use recommendedRenderSize
    uint32_t outW = 0, outH = 0;
    uint32_t flags = kFlagNone;
    int dlssPreset = 0;                     // 0: module default (M for native AA, SDK default otherwise); 10 = J, 11 = K, 12 = L, 13 = M
};

struct Resources {
    ID3D12Resource* colour = nullptr;
    ID3D12Resource* depth = nullptr;
    ID3D12Resource* motion = nullptr;
    ID3D12Resource* reactiveMask = nullptr;         // optional
    ID3D12Resource* output = nullptr;
    uint32_t inputState = 0xC0;                     // D3D12_RESOURCE_STATES of all inputs (default NON_PIXEL | PIXEL shader resource)
    uint32_t outputState = 0x8;                     // D3D12_RESOURCE_STATE_UNORDERED_ACCESS
    // DLSS Ray Reconstruction guides (render resolution; all three or none). normals: RGB = world-space shading
    // normal, A = linear roughness. Each with its own current state (Streamline transitions them itself).
    ID3D12Resource* normals = nullptr;
    ID3D12Resource* diffuseAlbedo = nullptr;
    ID3D12Resource* specularAlbedo = nullptr;
    uint32_t normalsState = 0x8, diffuseAlbedoState = 0x4, specularAlbedoState = 0x8;
};

// Matrices: row-major storage, column-vector convention (clip = M * view), no jitter in them.
struct FrameData {
    uint32_t frameIndex = 0;            // increases by one per displayed frame
    float jitterX = 0, jitterY = 0;
    float viewToClip[16] = {};
    float clipToPrevClip[16] = {};
    float cameraPos[3] = {}, cameraRight[3] = {}, cameraUp[3] = {}, cameraForward[3] = {};
    float nearPlane = 1.0f;
    float fovY = 1.0f;                  // radians
    float aspect = 1.0f;
    float frameTimeMs = 16.6f;
    float preExposure = 1.0f;           // 1 for the display-referred game image
    float sharpness = 0.0f;             // FSR only (its built-in RCAS); 0 = off
    bool reset = false;                 // history is unrelated to this frame (cut, level load)
    float worldToView[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};   // Ray Reconstruction: the view matrix (row-major, view = M * world)
};

class Upscaler {
public:
    // Returns null and fills error when the technique cannot be created.
    static std::unique_ptr<Upscaler> create(const CreateParams& params, std::string* error);
    virtual ~Upscaler() = default;

    virtual bool evaluate(ID3D12GraphicsCommandList* cmd, const Resources& res, const FrameData& frame) = 0;
    // New sizes; history is dropped. renderW / renderH 0 = recommended size for the stored quality.
    virtual bool resize(uint32_t renderW, uint32_t renderH, uint32_t outW, uint32_t outH) = 0;

    Technique technique() const { return technique_; }
    Quality quality() const { return quality_; }
    uint32_t renderWidth() const { return renderW_; }
    uint32_t renderHeight() const { return renderH_; }
    uint32_t outputWidth() const { return outW_; }
    // DLSS: whether the last evaluate() ran Ray Reconstruction
    virtual bool rayReconstructionLast() const { return false; }
    uint32_t outputHeight() const { return outH_; }
    const std::string& description() const { return description_; }    // technique and versions, for logs and the menu

protected:
    Technique technique_ = Technique::None;
    Quality quality_ = Quality::NativeAA;
    uint32_t renderW_ = 0, renderH_ = 0, outW_ = 0, outH_ = 0;
    std::string description_;
};

} // namespace gdl::upscale
