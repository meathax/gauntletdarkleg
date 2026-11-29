#!/usr/bin/env python3
"""Applies the additions the upscale stage needs to runtime/gpu/presenter_stages.h
(docs/upscalers.md section 16.2) and writes the result to DST.

usage: python -I tools/upscale/patch_presenter_stages.py SRC DST

SRC and DST may be the same file (the owner of runtime/gpu applies it in place).
The script refuses to run when an anchor line is missing or the additions are already present,
so it never applies twice. Line ends of SRC are kept.
"""
import sys

BEFORE_GPUIMAGE = """class UpscaleStage;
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
"""

IN_GPUIMAGE_AFTER_TEMPORAL = """    ID3D12Resource* particle_mask=nullptr;    // optional, R8_UNORM, render size: particle alpha (FSR reactive mask)
    // States of depth / motion / particle_mask as handed over; a stage that changes them restores them.
    D3D12_RESOURCE_STATES depth_state=D3D12_RESOURCE_STATE_DEPTH_WRITE;
    D3D12_RESOURCE_STATES motion_state=D3D12_RESOURCE_STATE_RENDER_TARGET;
    D3D12_RESOURCE_STATES mask_state=D3D12_RESOURCE_STATE_RENDER_TARGET;
    bool reset_history=false;         // camera cut, level change: temporal history is unrelated to this frame
    TemporalCamera camera;            // source B only
"""

IN_GPUIMAGE_AFTER_TARGET = """    // In, set by the presenter before image_for: the registered upscale stage (null: none). A source
    // that can render at another size asks it render_request(region) and renders what it returns.
    UpscaleStage* upscale=nullptr;
"""

IN_UPSCALESTAGE = """    // Render size and jitter wanted for an output region of this size. Default: the region itself, no jitter.
    virtual RenderRequest render_request(uint32_t region_width,uint32_t region_height) {RenderRequest r;r.width=region_width;r.height=region_height;return r;}
"""


def main():
    src, dst = sys.argv[1], sys.argv[2]
    raw = open(src, "rb").read().decode("utf-8")
    nl = "\r\n" if "\r\n" in raw else "\n"
    text = raw.replace("\r\n", "\n")
    if "struct TemporalCamera" in text:
        sys.exit("already patched")

    def insert(after_anchor, block, before=False):
        nonlocal text
        i = text.find(after_anchor)
        if i < 0:
            sys.exit("anchor not found: " + after_anchor.strip())
        if before:
            text = text[:i] + block + text[i:]
        else:
            j = text.find("\n", i) + 1
            text = text[:j] + block + text[j:]

    insert("// A picture on the GPU.", BEFORE_GPUIMAGE, before=True)
    insert("    bool temporal_inputs_valid=false;", IN_GPUIMAGE_AFTER_TEMPORAL)
    insert("    uint32_t target_width=0,target_height=0;", IN_GPUIMAGE_AFTER_TARGET)
    insert("    virtual void resize(uint32_t output_width,uint32_t output_height)=0;", IN_UPSCALESTAGE)
    open(dst, "wb").write(text.replace("\n", nl).encode("utf-8"))


if __name__ == "__main__":
    main()
