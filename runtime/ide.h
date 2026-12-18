#include <stdexcept>
#pragma once
// ATA taskfile and PCI bus-master engine for the native GDL runtime.
// The image is opened read-only; completed writes live in a RAM sector overlay.
#include <array>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <functional>
#include <memory>
#include <string>
#include <unordered_map>

namespace gdl {

struct IdeGeometry {
    uint32_t cylinders = 6256, heads = 16, sectors = 63;
};

class IdeController {
public:
    explicit IdeController(uint64_t clock_hz = 100000000);
    ~IdeController();
    void attach(const std::filesystem::path& image, uint8_t* guest_ram,
                size_t guest_ram_size, IdeGeometry geometry = {});
    void detach();
    bool attached() const noexcept { return file_.is_open(); }
    // Hardware reset takes 4 ms; software SRST takes 2 ms after deassertion.
    // Resets preserve the RAM overlay. discard_overlay() is explicit.
    void reset();
    void advance(uint64_t bus_ticks);
    uint64_t quiet_bus_ticks() const noexcept {
        return event_==Event::None?UINT64_MAX:(event_ticks_?event_ticks_-1:0);
    }

    // Byte register indices 0..7. DATA register 0 accepts 1/2/4-byte access;
    // 4 bytes consume two ATA words. Other registers return their low byte,
    // as MAME's 32-bit IDE bridge does; accesses do not span adjacent registers.
    uint32_t taskfile_read(unsigned reg, unsigned width = 1);
    void taskfile_write(unsigned reg, unsigned width, uint32_t value);
    // CS1 register 6 = alternate status/device control; 7 = drive address.
    // PCI control BAR+2 maps to CS1 register 6; BAR+3 maps to 7.
    uint32_t control_read(unsigned reg, unsigned width = 1);
    void control_write(unsigned reg, unsigned width, uint32_t value);
    // Byte offsets 0..7: command 0, status 2 (W1C bits 1/2), PRD pointer 4..7.
    uint32_t busmaster_read(unsigned offset, unsigned width = 1) const;
    void busmaster_write(unsigned offset, unsigned width, uint32_t value);

    bool irq() const noexcept { return irq_output_; }
    void set_irq_callback(std::function<void(bool)> callback);
    // Called after each DMA write into guest RAM, with physical byte range.
    void set_dma_write_callback(std::function<void(uint32_t, size_t)> callback);
    /* Optional bulk form: when set it receives each contiguous run of 16-bit DMA words
     * (even length, at least 2) instead of one per-word call to the callback above. */
    void set_dma_write_range_callback(std::function<void(uint32_t, size_t)> callback);
    // Direct logical-disk access for the native file service. These bypass ATA
    // timing, IRQs and DMA, but observe and update the same persistent overlay.
    void read_bytes(uint64_t offset, void* output, size_t length) const;
    void write_bytes(uint64_t offset, const void* input, size_t length);
    uint64_t sector_count() const noexcept { return image_sectors_; }
    size_t overlay_sectors() const noexcept { return overlay_.size(); }
    void discard_overlay() { overlay_.clear(); ++overlay_generation_; }
    // True when the overlay differs from the file it was last loaded from or
    // saved to (a rewrite of a sector with identical bytes does not count).
    bool overlay_dirty() const noexcept {
        return !overlay_saved_valid_ || overlay_generation_ != overlay_saved_generation_ ||
               (overlay_write_failed_ && overlay_write_failed_->load(std::memory_order_relaxed));
    }
    // Persistent copy-on-write sectors; original image is never written.
    void save_overlay(const std::filesystem::path& path);
    void load_overlay(const std::filesystem::path& path);
    const std::string& last_error() const noexcept { return last_error_; }
    uint8_t last_command() const noexcept { return command_; }

    template<class Archive> void state(Archive& ar) {
        const auto expected_disk=sampled_disk_identity();auto disk=expected_disk;ar(disk);
        if(disk!=expected_disk)throw std::runtime_error("checkpoint disk identity mismatch");
        const uint64_t expected_sectors=image_sectors_,expected_clock=clock_hz_;
        ar(overlay_generation_,overlay_saved_generation_,overlay_saved_valid_,image_sectors_,clock_hz_,now_,last_index_,geometry_,buffer_,identify_,overlay_,feature_,error_,sector_,cylinder_low_,cylinder_high_,head_,status_,command_,control_,count_,block_count_,sectors_until_irq_,current_lba_,buffer_offset_,phase_,event_,event_ticks_,irq_pending_,irq_output_,eight_bit_,revert_defaults_,bm_command_,bm_status_,bm_prd_,dma_prd_,dma_address_,dma_left_,dma_last_);
        // A restored state indexes buffer_ (512 bytes, two per 16-bit access),
        // the host disk mapping (image_sectors_), guest RAM (pending DMA) and
        // divides by the geometry. Accept only values a running controller holds:
        // the buffer is rewound on reaching 512, odd offsets exist only in 8-bit
        // mode, and an active PRD stays inside the RAM range load_prd checked.
        if(buffer_offset_>=buffer_.size()||(!eight_bit_&&(buffer_offset_&1))||
           image_sectors_!=expected_sectors||clock_hz_!=expected_clock||
           !geometry_.cylinders||geometry_.cylinders>65535||!geometry_.heads||geometry_.heads>16||
           !geometry_.sectors||geometry_.sectors>255||
           (dma_left_&&((dma_address_|dma_left_)&1||!ram_range(dma_address_,dma_left_))))
            throw std::runtime_error("invalid IDE checkpoint");
        if(ar.reading()){pumping_=false;overlay_saved_valid_=false;}
    }
private:
    enum class Phase { Idle, Read, Write, Verify, Identify, ReadBuffer, WriteBuffer };
    enum class Event { None, DetectDevice, ResetDone, ReadSector, WriteSector, Simple };
    static constexpr uint8_t err = 0x01, drq = 0x08, dsc = 0x10, ready = 0x40, busy = 0x80;
    mutable std::ifstream file_;
    // Read-only view of the whole base image (Windows). Sector and file-service reads copy from it:
    // the image never changes while attached (writes go to the overlay), and a seek+read pair of the
    // stream per access cost a host system call or two on the simulation thread. Null elsewhere or if
    // mapping fails; the stream path is then used. Same bytes either way.
    const uint8_t* mapped_ = nullptr;
    void* mapping_ = nullptr;
    void map_image(const std::filesystem::path& image);
    void unmap_image() noexcept;
    std::filesystem::path image_path_;
    uint64_t overlay_disk_crc_ = 0;
    bool overlay_disk_crc_valid_ = false;
    // sampled_disk_identity() of the attached image (it never changes while attached).
    uint64_t sampled_identity_ = 0;
    bool sampled_identity_valid_ = false;
    // Overlay persistence bookkeeping (ide_overlay.cpp).
    uint64_t overlay_generation_ = 0, overlay_saved_generation_ = 0;
    bool overlay_saved_valid_ = false;
    std::filesystem::path overlay_saved_path_;
    // Only the most recently submitted snapshot can change this controller's dirty
    // state. Storage shared with the worker can outlive the controller itself.
    std::shared_ptr<std::atomic<bool>> overlay_write_failed_;
    std::chrono::steady_clock::time_point overlay_next_verify_{};
    uint64_t sampled_disk_identity();
    uint8_t* ram_ = nullptr;
    size_t ram_size_ = 0;
    uint64_t image_sectors_ = 0, clock_hz_, now_ = 0, last_index_ = 0;
    IdeGeometry geometry_{};
    std::array<uint8_t, 512> buffer_{};
    std::array<uint16_t, 256> identify_{};
    std::unordered_map<uint32_t, std::array<uint8_t, 512>> overlay_;
    uint8_t feature_ = 0, error_ = 1, sector_ = 1, cylinder_low_ = 0, cylinder_high_ = 0;
    uint8_t head_ = 0, status_ = 0, command_ = 0, control_ = 0;
    uint16_t count_ = 1, block_count_ = 0, sectors_until_irq_ = 0;
    uint32_t current_lba_ = 0;
    size_t buffer_offset_ = 0;
    Phase phase_ = Phase::Idle;
    Event event_ = Event::None;
    uint64_t event_ticks_ = 0;
    bool irq_pending_ = false, irq_output_ = false, eight_bit_ = false;
    bool revert_defaults_ = true, pumping_ = false;
    uint8_t bm_command_ = 0, bm_status_ = 0;
    uint32_t bm_prd_ = 0, dma_prd_ = 0, dma_address_ = 0, dma_left_ = 0;
    bool dma_last_ = false;
    std::function<void(bool)> irq_callback_;
    std::function<void(uint32_t, size_t)> dma_write_callback_;
    std::function<void(uint32_t, size_t)> dma_write_range_callback_;
    std::string last_error_;

    static void valid_width(unsigned width);
    static uint32_t width_mask(unsigned width);
    bool selected() const noexcept { return !(head_ & 0x10); }
    bool dma_command() const noexcept { return command_ == 0xc8 || command_ == 0xca; }
    uint64_t ticks_for_ns(uint64_t ns) const;
    uint64_t seek_ticks();
    void schedule(Event event, uint64_t ticks);
    void set_irq(bool state);
    void update_irq();
    uint8_t status_value();
    void signature();
    void build_identify();
    void start_command(uint8_t command);
    void finish_simple();
    bool set_features();
    uint32_t lba() const;
    void next_sector();
    bool read_sector(uint32_t sector);
    bool read_sector_into(uint32_t sector, std::array<uint8_t, 512>& bytes) const;
    void finish_read();
    void finish_write();
    uint16_t read_data();
    void write_data(uint16_t value);
    void read_buffer_empty();
    void write_buffer_full();
    void fail(uint8_t code, const std::string& reason, bool dma_error = false);
    void pump_dma();
    bool load_prd();
    bool ram_range(uint32_t address, uint64_t length) const;
    uint64_t original_disk_crc64();
};
} // namespace gdl
