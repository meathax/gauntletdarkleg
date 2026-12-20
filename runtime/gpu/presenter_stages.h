// SPDX-License-Identifier: BSD-3-Clause
// Direct3D side of the Presenter: what an image source and the stages after
// it look like. Source A (the Voodoo-level renderer) and pass-through stages
// are built in; source B (runtime/scene_render SceneDriver), the upscaler
// module (runtime/upscale) and the post chain (runtime/post) replace them by
// registering their own object. All calls come from the presenter thread,
// between two Presents, with one open direct command list on the shared
// device (gpu_context.h). Nothing here may execute, wait or read back.
#pragma once
#include "gpu_context.h"
#include <array>

namespace gdl::gpu {
// One displayed frame. The loop is "for display time T, ask the source".
struct FrameTime {
    uint64_t frame_index=0;           // displayed frames since the presenter started
    double display_time=0;            // seconds: when this frame is expected on screen (host clock)
    double display_interval=0;        // seconds between displayed frames (1/refresh with vsync; measured otherwise)
    double display_hz=0;              // refresh rate of the display the window is on
    bool vsync_locked=false;          // every refresh is presented exactly once (beam simulation needs this)
    // Simulation clock at display_time in emulated scanouts (docs/post_chain.md); negative = not known
    // (the CRT stage then keeps its own clock). Not filled by the presenter yet.
    double source_clock=-1;
};
class UpscaleStage;
// Source B: camera of the displayed frame for temporal stages, in the scene renderer's
// convention (runtime/scene_render/scene_renderer.h FrameInfo, docs/scene_render.md 6).
struct TemporalCamera {
    bool valid=false;
    float view[12]={},prev_view[12]={};               // world -> view, 3 rows x 4 columns, row-major
    float projection[16]={},prev_projection[16]={};   // 4x4 row-major for column vectors, unjittered, reverse-Z, infinite far plane
    float camera_position[3]={};                      // world space
    float near_plane=1.0f;                            // depth = near_plane / view z
};
// What the upscale stage wants a source to render for an output region (docs/upscalers.md 16).
struct RenderRequest {
    uint32_t width=0,height=0;        // render size; the region itself when nothing is upscaled
    bool jitter=false;                // a temporal technique is active: Halton (2,3) sub-pixel jitter on
    uint32_t jitter_phases=0;         // length of the jitter cycle (0 when jitter is off)
    float mip_bias=0.0f;              // texture LOD bias for the render, log2(render width / output width)
};
// A picture on the GPU. The texture is in PIXEL_SHADER_RESOURCE state, stays
// alive and unchanged until the frame's command list has executed.
struct GpuImage {
    ID3D12Resource* color=nullptr;    // R8G8B8A8_UNORM (source A) or what the source documents
    uint32_t width=0,height=0;        // valid region, top-left of the texture
    uint32_t texture_width=0,texture_height=0;
    DXGI_FORMAT format=DXGI_FORMAT_R8G8B8A8_UNORM;
    float aspect=4.0f/3.0f;           // shape the picture is meant to be shown at
    bool fresh=false;                 // not shown before
    bool held=false;                  // source B only: the last picture again while the source has nothing new (no scanout fallback)
    uint32_t game_state=0;
    bool player_view=false;
    uint64_t sequence=0;              // source frame number (scanout number for source A)
    // Position of this image on the source's own clock, in emulated scanouts
    // (16.56 ms of game time each): integer part advances once per scanout.
    double source_time=0;
    // Source B only (null for source A): single-sample, render resolution.
    ID3D12Resource* depth=nullptr;
    ID3D12Resource* motion=nullptr;
    float jitter[2]={0,0};
    bool temporal_inputs_valid=false; // false: upscalers and frame generation must be bypassed for this frame
    ID3D12Resource* particle_mask=nullptr;    // optional, R8_UNORM, render size: particle alpha (FSR reactive mask)
    // States of depth / motion / particle_mask as handed over; a stage that changes them restores them.
    D3D12_RESOURCE_STATES depth_state=D3D12_RESOURCE_STATE_DEPTH_WRITE;
    D3D12_RESOURCE_STATES motion_state=D3D12_RESOURCE_STATE_RENDER_TARGET;
    D3D12_RESOURCE_STATES mask_state=D3D12_RESOURCE_STATE_RENDER_TARGET;
    bool reset_history=false;         // camera cut, level change: temporal history is unrelated to this frame
    TemporalCamera camera;            // source B only
    uint32_t base_width=0,base_height=0;      // arcade size of the picture (integer scaling); 0 = width, height
    // 2D layer of the picture (HUD, text, blits), composited over it after the upscaler and before
    // the post chain: premultiplied colour with coverage in alpha, PIXEL_SHADER_RESOURCE state.
    // Null: the 2D draws are already in `color`. The layer covers the same rectangle as the picture
    // (layer_integer: the largest whole multiple of its own size that fits, centred in that rectangle).
    ID3D12Resource* layer=nullptr;
    uint32_t layer_width=0,layer_height=0;
    uint8_t layer_filter=1;                   // 0 nearest, 1 linear, 2 sharp bilinear
    bool layer_integer=false;
    // Widescreen with the HUD kept in its 4:3 layout (0: off, the layer covers the picture rectangle): the layer
    // has this aspect and covers the centred full-height part of the picture of this aspect (the 4:3 arcade
    // rectangle a fitted 4:3 picture gets); the wide picture fills its own aspect rectangle, ignoring integer
    // scaling. In a post chain the layer is that same part of the picture.
    float layer_aspect=0.0f;
    // Widescreen (layer_aspect > 0) and the presented picture is the game's own 2D screen: no 3D scene drawn, or its 2D art
    // covers the whole 4:3 frame (character select, tally / join / shop, credits, map, movies) with the world still behind it.
    // Nothing is shown beside the layer's 4:3 rectangle: black bars, or the ambient light glow of the layer's edge colours.
    bool layer_backdrop=false;
    // The layer is drawn over a 3D scene in play (the renderer drew objects): the HUD, which settings hud_opacity may thin.
    bool layer_over_scene=false;
    float layer_logo_rect[4]={};              // point-sampled region in layer texels
    // In, set by the presenter before image_for: the back buffer size in pixels.
    uint32_t target_width=0,target_height=0;
    // In, set by the presenter before image_for: the registered upscale stage (null: none). A source
    // that can render at another size asks it render_request(region) and renders what it returns.
    UpscaleStage* upscale=nullptr;
    // In, set by the presenter before image_for: a frame generator (FSR 3.1) reads depth and motion
    // after the frame's last draw. A source that can, hands them over in NON_PIXEL|PIXEL_SHADER_RESOURCE
    // (depth_state / motion_state say so) and leaves them in that state until its next image_for.
    bool inputs_readable=false;
    // Out, set by an upscale stage: strength (0..1) of the sharpening it already applied to `color` (FSR RCAS).
    // Later stages lower their own sharpening by this much so that the picture is not sharpened twice.
    float sharpened=0.0f;
};
// The picture controls of the settings (gamma, saturation, brightness, contrast, sharpening), handed to the post
// stage with each frame so that they act the same with a CRT look as with the built-in scaling. Neutral values
// change nothing. Order: sharpen, contrast around mid grey, + brightness, saturation (Rec.709 luma), gamma.
struct PictureAdjust {
    float gamma=1.0f,saturation=1.0f,brightness=0.0f,contrast=1.0f;
    float sharpen=0.0f;               // what the user asked for, before any upscaler sharpening is taken off
    // Colour-blind assist (PresentOptions colour_assist): row-major matrix in linear light after the controls above.
    bool colour_assist=false;
    std::array<float,9> colour_matrix{{1,0,0,0,1,0,0,0,1}};
    bool neutral() const {return gamma==1.0f&&saturation==1.0f&&brightness==0.0f&&contrast==1.0f&&sharpen<=0.0f&&!colour_assist;}
};
struct RenderTarget {
    ID3D12Resource* resource=nullptr; // RENDER_TARGET state, left in that state
    D3D12_CPU_DESCRIPTOR_HANDLE rtv{};
    DXGI_FORMAT format=DXGI_FORMAT_R8G8B8A8_UNORM;
    DXGI_COLOR_SPACE_TYPE color_space=DXGI_COLOR_SPACE_RGB_FULL_G22_NONE_P709; // as given to SetColorSpace1
    uint32_t width=0,height=0;
    PictureAdjust adjust;             // the settings' picture controls (in, for the post stage)
};

class ImageSource {
public:
    virtual ~ImageSource()=default;
    // The image to show at time.display_time, or false when the source has
    // nothing (yet): the presenter then asks the next source (source A).
    // May record into cmd (source B renders here).
    virtual bool image_for(const FrameTime& time,ID3D12GraphicsCommandList* cmd,GpuImage& image)=0;
    // After the last use of the image in this frame's command list (shown: the
    // image returned by image_for was used). The source restores resource states here.
    virtual void end_frame(ID3D12GraphicsCommandList* cmd,bool shown) {(void)cmd;(void)shown;}
    // A source that can tell whether a new game picture is ready (announces_images) lets the presenter show each one
    // when it arrives (frame rate Original with vsync off) instead of on a timer. Presenter thread.
    virtual bool announces_images() {return false;}
    virtual bool image_waiting() {return true;}
};
// What a frame generator (DLSS-G, FSR frame generation) needs to leave the 2D layer out of the generated frames
// (docs/upscalers.md 13.1): the picture without the HUD, and the HUD alone. Both are back-buffer sized, stay
// untouched in the stated states until the frame has been presented, and satisfy
//   back buffer = hudless + ui over it  (premultiplied: ui.rgb + hudless.rgb * (1 - ui.a)).
struct FrameUiInputs {
    ID3D12Resource* hudless=nullptr;      // back-buffer format and colour space (R8G8B8A8, R10G10B10A2 PQ or R16G16B16A16 scRGB)
    ID3D12Resource* ui=nullptr;           // R8G8B8A8_UNORM premultiplied colour and coverage, in the colour space of the back buffer; null: none
    DXGI_FORMAT hudless_format=DXGI_FORMAT_UNKNOWN;
    D3D12_RESOURCE_STATES hudless_state=D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE|D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
    D3D12_RESOURCE_STATES ui_state=D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE|D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
    uint64_t frame_index=0;               // FrameTime::frame_index of the frame they belong to
    ID3D12GraphicsCommandList* cmd=nullptr;   // the list being recorded (a stage may record test read-backs of them)
};
// Upscaler / temporal AA: image at render resolution in, image at output
// resolution out (may return the input unchanged). The built-in stage does that.
class UpscaleStage {
public:
    virtual ~UpscaleStage()=default;
    virtual void resize(uint32_t output_width,uint32_t output_height)=0;
    // Render size and jitter wanted for an output region of this size. Default: the region itself, no jitter.
    virtual RenderRequest render_request(uint32_t region_width,uint32_t region_height) {RenderRequest r;r.width=region_width;r.height=region_height;return r;}
    virtual GpuImage evaluate(const FrameTime& time,ID3D12GraphicsCommandList* cmd,const GpuImage& input)=0;
    // Called by the presenter once per recorded frame, after the stages, just before the list is closed: the HUD-free
    // picture and the 2D layer when it made them (a frame generator is loaded and the frame is generated from), else
    // an empty FrameUiInputs. A stage that feeds a frame generator keeps them for the device provider.
    virtual void set_frame_ui(const FrameUiInputs& ui) {(void)ui;}
};
// Post chain: writes the whole target (bars included). image is null when the
// source produced nothing new since the last call (PostChain::frame takes
// nullptr then). The built-in stage scales with the PresentOptions filter.
class PostStage {
public:
    virtual ~PostStage()=default;
    virtual void frame(const FrameTime& time,ID3D12GraphicsCommandList* cmd,const GpuImage* new_image,const GpuImage& current,const RenderTarget& target)=0;
};
// Register before the presenter is created, or at any time from the presenter
// thread's own callbacks; null restores the built-in object. The presenter
// does not own registered objects.
void set_scene_source(ImageSource* source_b);
void set_upscale_stage(UpscaleStage* stage);
void set_post_stage(PostStage* stage);
// ---- select3d hook: textures of host renderers drawn by overlay commands (runtime/select3d, 3D heroes on the select
// screen). Presenter thread. frame() runs once per presented frame that has an overlay, before the overlay is recorded;
// unlike the stages above it may submit (never wait for) its own command lists on the shared queue, which then execute
// before the presenter's list. Textures it hands out are in PIXEL_SHADER_RESOURCE state when frame() returns.
// texture() resolves an overlay command's texture id that is not an ImGui texture; null = not one of its ids.
class OverlayTextureSource {
public:
    virtual ~OverlayTextureSource()=default;
    virtual void frame(uint32_t width,uint32_t height)=0;
    virtual ID3D12Resource* texture(uint64_t id)=0;
};
void set_overlay_texture_source(OverlayTextureSource* source);
}
