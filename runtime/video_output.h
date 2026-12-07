#pragma once
#include "output_paths.h"
#include <array>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <memory>
#include <string>
#include <vector>
namespace gdl {
struct VideoFrame {
    uint32_t width=0,height=0;
    uint64_t sequence=0,bus_ticks=0,refresh_attoseconds=0;
    std::vector<uint32_t> rgba;
};
// A frame producer that delivers through the frame callback asynchronously
// (the GPU renderer hands frames over about one scanout late) registers a
// drain function here. FrameStore::save_last and FrameGallery::save call it
// first, so the saved frame/gallery always contains every frame produced.
// Contract (the same as for those two calls): the simulation thread has
// stopped; the drain runs the remaining frame callbacks on the calling thread.
inline std::atomic<void(*)()> pending_frame_drain{nullptr};
inline void drain_pending_frames(){if(auto drain=pending_frame_drain.load())drain();}
// With the GPU presenter (runtime/gpu/presenter.h) the picture goes from the
// renderer to the swap chain without a CPU copy, and the frame callback
// delivers frames whose pixel vector is empty (width, height and timing are
// still valid). A consumer that needs pixels of every scanout holds a
// CpuFrameRequest for as long as it does (FrameGallery does; GDL_CPU_FRAMES=1
// and GDL_SOAK_DIR do the same for the whole run). FrameStore::save_last asks
// for the last scanout's pixels once, through the drain hook.
inline std::atomic<int> cpu_frame_requests{0};
struct CpuFrameRequest {
    CpuFrameRequest(){cpu_frame_requests.fetch_add(1);}
    ~CpuFrameRequest(){cpu_frame_requests.fetch_sub(1);}
    CpuFrameRequest(const CpuFrameRequest&)=delete;
    CpuFrameRequest& operator=(const CpuFrameRequest&)=delete;
};
inline bool cpu_frames_requested() {
    static const bool forced=[]{const char* all=std::getenv("GDL_CPU_FRAMES");return (all&&*all&&*all!='0')||std::getenv("GDL_SOAK_DIR")!=nullptr;}();
    return forced||cpu_frame_requests.load(std::memory_order_relaxed)>0;
}
// Single latest immutable frame, never an unbounded producer/consumer queue.
class FrameStore {
public:
    // Copies width*height pixels (rgba == nullptr: a GPU-resident frame without pixels).
    // Single producer thread for publish and publish_swap.
    void publish(const uint32_t *rgba,uint32_t width,uint32_t height,
        uint64_t sequence,uint64_t bus_ticks,uint64_t refresh_attoseconds);
    // The same frame as publish(rgba.empty()?nullptr:rgba.data(),...), without the copy: the pixels are
    // taken by swapping vectors. On return rgba holds a buffer for the producer to reuse (the pixels of a
    // retired frame no consumer holds any more, or an empty vector); its contents are unspecified.
    // A non-empty rgba must hold at least width*height pixels; only the first width*height are kept.
    void publish_swap(std::vector<uint32_t> &rgba,uint32_t width,uint32_t height,
        uint64_t sequence,uint64_t bus_ticks,uint64_t refresh_attoseconds);
    std::shared_ptr<const VideoFrame> latest() const;
    bool save_last(const std::string &ppm_path,const OutputPathGuard *plan=nullptr) const;
private:
    std::shared_ptr<VideoFrame> make_frame(uint32_t width,uint32_t height,uint64_t sequence,uint64_t bus_ticks,uint64_t refresh_attoseconds) const;
    void replace(std::shared_ptr<VideoFrame> frame);
    std::shared_ptr<const VideoFrame> latest_;
    struct BufferPool;
    std::shared_ptr<BufferPool> pool_;
    // Pixel storage of a retired frame nobody references (producer thread only): reused by the next
    // publish, so a frame per scanout does not allocate (and page-fault) a new buffer every time.
    std::vector<uint32_t> spare_;
public:
    FrameStore();
    ~FrameStore();
};
// Optional diagnostic, owned by the simulation producer until it has stopped.
// Keeps the first and each 300th observed scanout, without copying its pixels.
// Retention counts vector capacity, frame objects and this fixed-size holder;
// allocator bookkeeping is not part of the retained-frame data budget.
class FrameGallery {
public:
    static constexpr uint64_t every_frames=300;
    static constexpr size_t max_frames=64;
    static constexpr uint64_t max_bytes=128ull*1024*1024;
    // Frames from the GPU renderer at an internal resolution above 1x are much
    // larger (2044x1536 is 12.5 MB, 3066x2304 is 28 MB). A gallery created with
    // the default limit raises it to this value when the first such frame
    // arrives, so the same 32+ scanouts are retained; an explicit smaller
    // limit is always honoured.
    static constexpr uint64_t large_frame_bytes=4ull*1024*1024;
    static constexpr uint64_t large_frame_max_bytes=2048ull*1024*1024;
    explicit FrameGallery(uint64_t byte_limit=max_bytes);
    void observe(const std::shared_ptr<const VideoFrame> &frame);
    size_t size() const {return count_;}
    uint64_t seen() const {return seen_;}
    uint64_t skipped() const {return skipped_;}
    uint64_t retained_bytes() const {return retained_bytes_;}
    uint64_t byte_limit() const {return byte_limit_;}
    const std::shared_ptr<const VideoFrame> &frame(size_t index) const;
    // Predeclare every possible output before execution; this creates no files.
    void plan_outputs(const std::string &directory,OutputPathGuard &plan) const;
    // Call only after the producer stops. Existing output files are never replaced.
    std::vector<std::string> save(const std::string &directory,const OutputPathGuard *plan=nullptr) const;
private:
    std::array<std::shared_ptr<const VideoFrame>,max_frames> frames_{};
    std::array<uint64_t,max_frames> observations_{},host_nanoseconds_{};
    std::chrono::steady_clock::time_point first_retained_time_{};
    size_t count_=0;
    uint64_t seen_=0,skipped_=0,phase_=0,retained_bytes_,byte_limit_;
    CpuFrameRequest cpu_frames_;
};
}
