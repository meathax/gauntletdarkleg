// SPDX-License-Identifier: BSD-3-Clause
// Live Direct3D 12 Voodoo2 renderer: the clocked device appends the same
// records it would write to a GDL_VOODOO_DUMP file to a command ring; a
// renderer thread replays them through VoodooState and the D3D12 backend.
// Nothing here is visible to the guest, and the device thread never waits for
// the GPU: it blocks only if the ring is full or too many frames are queued.
#pragma once
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace gdl::gpu {
// Height in pixels of the primary display (GDL_RENDER_SCALE=match).
int primary_display_height();
class LiveRenderer {
public:
    struct FrameInfo {
        uint32_t width=0,height=0;      // 1x scanout size
        uint64_t sequence=0,bus_ticks=0,refresh_attoseconds=0;
        // false: no CPU image is wanted (the presenter shows the GPU image);
        // take_frame then returns the frame with an empty pixel vector.
        bool cpu_copy=true;
    };
    // scale: internal resolution multiple (1..16). exact: bit-exact RGB565 path.
    static std::unique_ptr<LiveRenderer> create(unsigned scale,bool exact);
    virtual ~LiveRenderer()=default;

    // ---- device thread only (single producer). Words go straight into the ring.
    // One complete record (dump_format.h tags).
    virtual void record(uint32_t tag,const uint32_t* words,size_t count)=0;
    // Coalescing appends: consecutive calls with the same tag share one record.
    virtual void append2(uint32_t tag,uint32_t a,uint32_t b)=0;
    virtual void append3(uint32_t tag,uint32_t a,uint32_t b,uint32_t c)=0;
    // Word run: [first byte offset, words...]; a new record starts when the offset is not contiguous.
    virtual void append_run(uint32_t tag,uint32_t byte_offset,uint32_t value)=0;
    // Close the open record and make everything written visible to the renderer.
    virtual void publish()=0;
    // Ask for the scanout image as it is after everything submitted so far. Does not wait
    // for the renderer unless max_queued_frames requests are already outstanding.
    virtual void request_frame(const FrameInfo& info)=0;
    // Completed frames come back in request order: width*scale by height*scale,
    // bytes R,G,B,A (A = 255). wait=false returns false when none is ready;
    // wait=true blocks until the next requested frame is ready and returns
    // false only when no request is outstanding. The caller's old buffer is recycled.
    virtual bool take_frame(FrameInfo& info,std::vector<uint32_t>& rgba,bool wait)=0;

    // True when a presenter shows the renderer's images straight from the GPU
    // (gpu_context.h SourceExchange); CPU copies are then only needed by capture.
    static bool presenter_attached();
    virtual unsigned scale() const=0;
    virtual std::string statistics()=0;
    static constexpr unsigned max_queued_frames=6;
};
}
