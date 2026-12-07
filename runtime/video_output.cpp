#include "video_output.h"
#include "protected_outputs.h"
#include <atomic>
#include <fstream>
#include <iomanip>
#include <mutex>
#include <random>
#include <sstream>
#include <stdexcept>
#include <system_error>
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#endif

namespace gdl {
namespace {
namespace fs=std::filesystem;
void write_frame(const VideoFrame &frame,const fs::path &path) {
    std::ofstream image(path,std::ios::binary|std::ios::trunc);
    if(!image)throw std::runtime_error("cannot create actual frame capture");
    image<<"P6\n"<<frame.width<<' '<<frame.height<<"\n255\n";
    std::vector<char> rgb;rgb.reserve(frame.rgba.size()*3);
    for(uint32_t rgba:frame.rgba){rgb.push_back(char(rgba));rgb.push_back(char(rgba>>8));rgb.push_back(char(rgba>>16));}
    image.write(rgb.data(),std::streamsize(rgb.size()));
    image.close();if(!image)throw std::runtime_error("frame capture write failed");
    std::ofstream metadata(path.string()+".json",std::ios::trunc);
    if(!metadata)throw std::runtime_error("cannot create frame capture metadata");
    metadata<<"{\n  \"format\": \"PPM P6 RGB, actual Voodoo scanout\",\n  \"width\": "<<frame.width
        <<",\n  \"height\": "<<frame.height<<",\n  \"sequence\": "<<frame.sequence
        <<",\n  \"bus_ticks\": "<<frame.bus_ticks<<",\n  \"refresh_attoseconds\": "<<frame.refresh_attoseconds
        <<",\n  \"source_alpha\": 255\n}\n";
    metadata.close();if(!metadata)throw std::runtime_error("frame metadata write failed");
}
fs::path gallery_path(const fs::path &directory,size_t index) {
    std::ostringstream name;name<<"frame_"<<std::setfill('0')<<std::setw(3)<<(index+1)<<".ppm";
    return directory/name.str();
}
void require_absent(const fs::path &path) {
    std::error_code ec;const auto status=fs::symlink_status(path,ec);
    if(ec&&ec!=std::errc::no_such_file_or_directory)
        throw std::runtime_error("cannot inspect frame gallery output: "+path.string()+" ("+ec.message()+")");
    if(fs::exists(status)||fs::is_symlink(status))
        throw std::runtime_error("frame gallery output already exists: "+path.string());
}
// A private directory on the target filesystem prevents stale/linked temp
// files being truncated. Only files created here are removed on a failed save.
struct StagedGallery {
    fs::path directory;
    explicit StagedGallery(const fs::path &parent) {
        std::random_device random;
        for(unsigned attempt=0;attempt<32;++attempt) {
            const auto candidate=parent/(".gdl-frames-"+std::to_string(random())+"-"+std::to_string(random()));
            std::error_code ec;
            if(fs::create_directory(candidate,ec)){directory=candidate;return;}
            if(ec&&ec!=std::errc::file_exists)
                throw std::runtime_error("cannot stage frame gallery: "+ec.message());
        }
        throw std::runtime_error("cannot reserve frame gallery staging directory");
    }
    ~StagedGallery(){std::error_code ec;if(!directory.empty())fs::remove_all(directory,ec);}
};
void publish_new_file(const fs::path &source,const fs::path &target) {
#ifdef _WIN32
    // No REPLACE_EXISTING or COPY_ALLOWED: complete files, no clobber or copy.
    if(!MoveFileExW(source.c_str(),target.c_str(),MOVEFILE_WRITE_THROUGH))
        throw std::runtime_error("cannot publish frame gallery output: "+target.string()+
            " ("+std::error_code(GetLastError(),std::system_category()).message()+")");
#else
    // Creating a hard link is atomic and refuses an existing destination.
    // Staging is in the same directory/filesystem and removed by its owner.
    std::error_code ec;fs::create_hard_link(source,target,ec);
    if(ec)throw std::runtime_error("cannot publish frame gallery output: "+target.string()+" ("+ec.message()+")");
#endif
}
}
void FrameStore::publish(const uint32_t *pixels,uint32_t width,uint32_t height,
    uint64_t sequence,uint64_t ticks,uint64_t period) {
    // pixels == nullptr: a GPU-resident frame (shown by the presenter without a CPU copy).
    auto frame=make_frame(width,height,sequence,ticks,period);
    if(pixels) {
        frame->rgba.swap(spare_);   // reuse a retired frame's storage when there is one
        frame->rgba.assign(pixels,pixels+uint64_t(width)*height);
    }
    replace(std::move(frame));
}
struct FrameStore::BufferPool {
    std::mutex mu;
    std::vector<std::vector<uint32_t>> buffers;
    void recycle(std::vector<uint32_t> &&buf) {
        if(!buf.capacity())return;
        std::lock_guard<std::mutex> lk(mu);
        if(buffers.size()<4)buffers.push_back(std::move(buf));
    }
    bool take(std::vector<uint32_t> &out) {
        std::lock_guard<std::mutex> lk(mu);
        if(buffers.empty())return false;
        out.swap(buffers.back());
        buffers.pop_back();
        return true;
    }
};
FrameStore::FrameStore():pool_(std::make_shared<BufferPool>()) {}
FrameStore::~FrameStore()=default;

void FrameStore::publish_swap(std::vector<uint32_t> &rgba,uint32_t width,uint32_t height,
    uint64_t sequence,uint64_t ticks,uint64_t period) {
    auto frame=make_frame(width,height,sequence,ticks,period);
    const size_t count=size_t(width)*height;
    if(!rgba.empty()) {
        if(rgba.size()<count)throw std::runtime_error("GPU frame handoff holds fewer pixels than its dimensions");
        frame->rgba.swap(rgba);
        frame->rgba.resize(count);   // no-op for an exact frame; never reallocates
    }
    replace(std::move(frame));
    if(spare_.capacity()>rgba.capacity())rgba.swap(spare_);
    if(!rgba.capacity()&&pool_)pool_->take(rgba);
    // Keep rgba.size() intact so read_scanout's resize(count) is a no-op instead of zero-filling the whole frame.
}
std::shared_ptr<VideoFrame> FrameStore::make_frame(uint32_t width,uint32_t height,uint64_t sequence,uint64_t ticks,uint64_t period) const {
    const uint64_t count=uint64_t(width)*height;
    if(!width||!height||width>16384||height>16384||count>16777216)
        throw std::runtime_error("GPU frame exceeds bounded host handoff dimensions");
    auto pool=pool_;
    std::shared_ptr<VideoFrame> frame(new VideoFrame(),[pool=std::move(pool)](VideoFrame *f){
        if(f&&pool&&f->rgba.capacity())pool->recycle(std::move(f->rgba));
        delete f;
    });
    frame->width=width;frame->height=height;frame->sequence=sequence;
    frame->bus_ticks=ticks;frame->refresh_attoseconds=period;
    return frame;
}
void FrameStore::replace(std::shared_ptr<VideoFrame> frame) {
    std::shared_ptr<const VideoFrame> old=std::atomic_exchange_explicit(&latest_,std::shared_ptr<const VideoFrame>(std::move(frame)),std::memory_order_acq_rel);
    // After the exchange no consumer can obtain the old frame from latest_. If this is the last
    // reference, its pixel storage is reused (the object was created non-const by make_frame).
    // The acquire fence orders after any consumer's release of its reference.
    if(old&&old.use_count()==1&&!old->rgba.empty()&&old->rgba.capacity()>spare_.capacity()) {
        std::atomic_thread_fence(std::memory_order_acquire);
        spare_.swap(const_cast<VideoFrame&>(*old).rgba);
    }
}
std::shared_ptr<const VideoFrame> FrameStore::latest() const {
    return std::atomic_load_explicit(&latest_,std::memory_order_acquire);
}
bool FrameStore::save_last(const std::string &path,const OutputPathGuard *plan) const {
    // The drain delivers the last scanout with pixels when a request is held.
    {CpuFrameRequest last_frame;drain_pending_frames();}
    if(path.empty())throw std::invalid_argument("empty frame capture path");
    auto guard=plan?*plan:make_output_path_guard();
    guard.add_output(path,"frame capture");guard.add_output(path+".json","frame metadata");guard.validate();
    const auto frame=latest();if(!frame||frame->rgba.empty())return false;
    write_frame(*frame,path);
    return true;
}
FrameGallery::FrameGallery(uint64_t byte_limit):retained_bytes_(sizeof(FrameGallery)),byte_limit_(byte_limit) {
    if(byte_limit<sizeof(FrameGallery)||byte_limit>max_bytes)
        throw std::invalid_argument("frame gallery retention limit is outside its bounded range");
}
void FrameGallery::observe(const std::shared_ptr<const VideoFrame> &frame) {
    if(!frame)return;
    if(seen_!=UINT64_MAX)++seen_;
    if(++phase_==every_frames)phase_=0;
    if(seen_!=1&&phase_!=0)return;
    if(byte_limit_==max_bytes&&uint64_t(frame->rgba.size())*sizeof(uint32_t)>large_frame_bytes)byte_limit_=large_frame_max_bytes;
    const uint64_t available=byte_limit_-retained_bytes_;
    if(count_==max_frames||available<sizeof(VideoFrame)||
        frame->rgba.capacity()>(available-sizeof(VideoFrame))/sizeof(uint32_t)) {
        if(skipped_!=UINT64_MAX)++skipped_;
        return;
    }
    // Read the host clock only for a retained diagnostic sample. This clock
    // never drives guest execution; its separate report includes host pauses.
    const auto now=std::chrono::steady_clock::now();
    if(!count_)first_retained_time_=now;
    observations_[count_]=seen_;
    host_nanoseconds_[count_]=uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(now-first_retained_time_).count());
    frames_[count_++]=frame;
    retained_bytes_+=sizeof(VideoFrame)+uint64_t(frame->rgba.capacity())*sizeof(uint32_t);
}
const std::shared_ptr<const VideoFrame> &FrameGallery::frame(size_t index) const {
    if(index>=count_)throw std::out_of_range("frame gallery index");
    return frames_[index];
}
void FrameGallery::plan_outputs(const std::string &directory,OutputPathGuard &plan) const {
    if(directory.empty())throw std::invalid_argument("empty frame gallery directory");
    const fs::path root(directory);
    std::error_code ec;const auto status=fs::symlink_status(root,ec);
    if(ec&&ec!=std::errc::no_such_file_or_directory)
        throw std::runtime_error("cannot inspect frame gallery directory: "+ec.message());
    if(fs::is_symlink(status)||(fs::exists(status)&&!fs::is_directory(status)))
        throw std::runtime_error("frame gallery target must be a real directory");
    // Reserve directory identities as immutable paths in the shared plan.
    // Otherwise an absent DIR (or parent) could also be a regular-file output,
    // pass child-file checks, and become unusable only after guest execution.
    auto ancestor=fs::absolute(root).lexically_normal();
    for(;;) {
        plan.add_input(ancestor,"frame gallery directory");
        if(fs::exists(ancestor)) {
            if(!fs::is_directory(ancestor))
                throw std::runtime_error("frame gallery parent must be a directory");
            break;
        }
        const auto parent=ancestor.parent_path();
        if(parent.empty()||parent==ancestor)break;
        ancestor=parent;
    }
    plan.validate();
    const auto timings=root/"timing.json";
    plan.add_output(timings,"frame gallery timings");
    plan.validate_output(timings,"frame gallery timings");require_absent(timings);
    for(size_t i=0;i<max_frames;++i) {
        const auto image=gallery_path(root,i),metadata=fs::path(image.string()+".json");
        plan.add_output(image,"frame gallery image");plan.add_output(metadata,"frame gallery metadata");
        plan.validate_output(image,"frame gallery image");plan.validate_output(metadata,"frame gallery metadata");
        require_absent(image);require_absent(metadata);
    }
}
std::vector<std::string> FrameGallery::save(const std::string &directory,const OutputPathGuard *plan) const {
    drain_pending_frames();
    auto guard=plan?*plan:make_output_path_guard();
    plan_outputs(directory,guard);guard.validate();
    std::vector<std::string> images;
    if(!count_)return images;
    const fs::path root(directory);
    fs::create_directories(root);
    StagedGallery staging(root);
    std::vector<fs::path> sources,targets;
    images.reserve(count_);sources.reserve(count_*2+1);targets.reserve(count_*2+1);
    for(size_t i=0;i<count_;++i) {
        const auto source=gallery_path(staging.directory,i),target=gallery_path(root,i);
        write_frame(*frames_[i],source);
        images.push_back(target.string());
        sources.push_back(source);sources.emplace_back(source.string()+".json");
        targets.push_back(target);targets.emplace_back(target.string()+".json");
    }
    const auto timing_source=staging.directory/"timing.json";
    std::ofstream timing(timing_source,std::ios::trunc);
    if(!timing)throw std::runtime_error("cannot stage frame gallery timings");
    timing<<"{\n  \"schema\": \"GDL_FRAME_GALLERY_TIMING_V1\",\n"
          <<"  \"clock\": \"steady_clock nanoseconds since first retained scanout; includes host pauses; never used for guest timing\",\n"
          <<"  \"observed_scanouts\": "<<seen_<<",\n  \"samples\": [\n";
    for(size_t i=0;i<count_;++i) {
        const auto &frame=*frames_[i];
        timing<<"    {\"image\": \""<<gallery_path({},i).filename().string()
              <<"\", \"observation\": "<<observations_[i]<<", \"sequence\": "<<frame.sequence
              <<", \"bus_ticks\": "<<frame.bus_ticks<<", \"host_nanoseconds\": "<<host_nanoseconds_[i]<<'}';
        timing<<(i+1<count_?",\n":"\n");
    }
    timing<<"  ]\n}\n";timing.close();
    if(!timing)throw std::runtime_error("frame gallery timing write failed");
    sources.push_back(timing_source);targets.push_back(root/"timing.json");
    size_t published=0;
    try {
        for(size_t i=0;i<targets.size();++i) {
            guard.validate_output(targets[i],i==count_*2?"frame gallery timings":(i%2?"frame gallery metadata":"frame gallery image"));
            require_absent(targets[i]);
            publish_new_file(sources[i],targets[i]);++published;
        }
    }catch(...) {
        // A failed pair/gallery does not leave images without their metadata.
        for(size_t i=0;i<published;++i){std::error_code ec;fs::remove(targets[i],ec);}
        throw;
    }
    return images;
}
}
