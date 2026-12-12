#include "ide.h"
#include "file_service.h"
#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <stdexcept>
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

// Independently implemented from the ATA register behavior in MAME 0.289
// devices/machine/{atahle,atastorage,idectrl}.cpp (BSD-3-Clause, smf),
// pci-ide.cpp (BSD-3-Clause, Ted Green), and mame/williams/vegas.cpp.
// See docs/ide_backend.md for scope, timing, error policy, and validation.
namespace gdl {
namespace {
uint32_t le32(const uint8_t* p) {
    return uint32_t(p[0]) | (uint32_t(p[1]) << 8) |
           (uint32_t(p[2]) << 16) | (uint32_t(p[3]) << 24);
}
void ata_string(std::array<uint16_t, 256>& id, size_t word, size_t words,
                const std::string& text) {
    for (size_t i = 0; i < words; ++i) {
        const auto a = i * 2 < text.size() ? uint8_t(text[i * 2]) : uint8_t(' ');
        const auto b = i * 2 + 1 < text.size() ? uint8_t(text[i * 2 + 1]) : uint8_t(' ');
        id[word + i] = uint16_t((uint16_t(a) << 8) | b);
    }
}
}

IdeController::IdeController(uint64_t clock_hz) : clock_hz_(clock_hz) {
    if (!clock_hz || clock_hz > 1000000000)
        throw std::invalid_argument("IDE bus clock must be 1..1000000000 Hz");
}
IdeController::~IdeController() { gdl::file_service_detach(this); unmap_image(); }
void IdeController::map_image(const std::filesystem::path& image) {
    unmap_image();
#ifdef _WIN32
    if (const char* v = std::getenv("GDL_IDE_NO_MAP"); v && *v && *v != '0') return;
    HANDLE file = CreateFileW(image.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                              FILE_ATTRIBUTE_NORMAL | FILE_FLAG_RANDOM_ACCESS, nullptr);
    if (file == INVALID_HANDLE_VALUE) return;
    LARGE_INTEGER size{};
    HANDLE mapping = nullptr;
    if (GetFileSizeEx(file, &size) && uint64_t(size.QuadPart) == image_sectors_ * 512)
        mapping = CreateFileMappingW(file, nullptr, PAGE_READONLY, 0, 0, nullptr);
    CloseHandle(file); // the mapping keeps the file open
    if (!mapping) return;
    const void* view = MapViewOfFile(mapping, FILE_MAP_READ, 0, 0, 0);
    if (!view) { CloseHandle(mapping); return; }
    mapping_ = mapping; mapped_ = static_cast<const uint8_t*>(view);
#else
    // Linux/macOS: the same read-only mapping. Without it every sector read was an lseek plus a read on the
    // simulation thread (a stall source on slow storage such as an SD card).
    if (const char* v = std::getenv("GDL_IDE_NO_MAP"); v && *v && *v != '0') return;
    const int fd = ::open(image.c_str(), O_RDONLY | O_CLOEXEC);
    if (fd < 0) return;
    struct stat info{};
    const uint64_t length = image_sectors_ * 512;
    void* view = MAP_FAILED;
    if (::fstat(fd, &info) == 0 && uint64_t(info.st_size) == length && length &&
        length <= uint64_t(std::numeric_limits<size_t>::max()))
        view = ::mmap(nullptr, size_t(length), PROT_READ, MAP_PRIVATE, fd, 0);
    ::close(fd); // the mapping keeps the file open
    if (view == MAP_FAILED) return;
    ::madvise(view, size_t(length), MADV_RANDOM);
    mapped_ = static_cast<const uint8_t*>(view);
    mapping_ = reinterpret_cast<void*>(uintptr_t(length)); // POSIX: the mapped length, for munmap
#endif
}
void IdeController::unmap_image() noexcept {
#ifdef _WIN32
    if (mapped_) UnmapViewOfFile(mapped_);
    if (mapping_) CloseHandle(static_cast<HANDLE>(mapping_));
#else
    if (mapped_) ::munmap(const_cast<uint8_t*>(mapped_), size_t(reinterpret_cast<uintptr_t>(mapping_)));
#endif
    mapped_ = nullptr; mapping_ = nullptr;
}
void IdeController::valid_width(unsigned width) {
    if (width != 1 && width != 2 && width != 4)
        throw std::invalid_argument("IDE access width must be 1, 2, or 4 bytes");
}
uint32_t IdeController::width_mask(unsigned width) {
    return width == 4 ? 0xffffffffu : (1u << (width * 8)) - 1;
}
uint64_t IdeController::ticks_for_ns(uint64_t ns) const {
    return (clock_hz_ * ns + 999999999) / 1000000000;
}
void IdeController::attach(const std::filesystem::path& image, uint8_t* guest_ram,
                           size_t guest_ram_size, IdeGeometry geometry) {
    if (!guest_ram || !guest_ram_size || guest_ram_size > uint64_t(UINT32_MAX) + 1)
        throw std::invalid_argument("IDE requires a bounded guest RAM mapping");
    if (!geometry.cylinders || geometry.cylinders > 65535 || !geometry.heads ||
        geometry.heads > 16 || !geometry.sectors || geometry.sectors > 255)
        throw std::invalid_argument("invalid ATA CHS geometry");
    std::ifstream next(image, std::ios::binary | std::ios::ate);
    if (!next) throw std::runtime_error("cannot open IDE image read-only");
    const auto bytes = next.tellg();
    if (bytes <= 0 || uint64_t(bytes) % 512 || uint64_t(bytes) / 512 > 0x10000000)
        throw std::runtime_error("IDE image must contain 1..2^28 complete 512-byte sectors");
    if (uint64_t(geometry.cylinders) * geometry.heads * geometry.sectors != uint64_t(bytes) / 512)
        throw std::runtime_error("IDE geometry does not match raw disk size");
    file_ = std::move(next);
    image_path_ = std::filesystem::absolute(image);
    overlay_disk_crc_valid_ = false; sampled_identity_valid_ = false;
    overlay_saved_valid_ = false; overlay_saved_path_.clear(); ++overlay_generation_;
    image_sectors_ = uint64_t(bytes) / 512;
    map_image(image);
    ram_ = guest_ram; ram_size_ = guest_ram_size; geometry_ = geometry;
    overlay_.clear();
    build_identify();
    reset();
    gdl::file_service_attach(image, this);
}
void IdeController::detach() {
    gdl::file_service_detach(this);
    unmap_image(); file_.close(); ram_ = nullptr; ram_size_ = 0; image_sectors_ = 0;
    image_path_.clear(); overlay_disk_crc_valid_ = false; sampled_identity_valid_ = false;
    overlay_saved_valid_ = false; overlay_saved_path_.clear(); ++overlay_generation_;
    overlay_.clear(); reset();
}
void IdeController::build_identify() {
    identify_.fill(0);
    identify_[0] = 0x045a;
    identify_[1] = uint16_t(geometry_.cylinders);
    identify_[3] = uint16_t(geometry_.heads);
    identify_[6] = uint16_t(geometry_.sectors);
    ata_string(identify_, 10, 10, "00000000000000000000");
    identify_[22] = 4;
    ata_string(identify_, 23, 4, "1.0");
    ata_string(identify_, 27, 20, "MAME Compressed Hard Disk");
    identify_[47] = 0x8010; identify_[49] = 0x0f03;
    identify_[51] = 2; identify_[52] = 2; identify_[53] = 3;
    identify_[54] = uint16_t(geometry_.cylinders);
    identify_[55] = uint16_t(geometry_.heads);
    identify_[56] = uint16_t(geometry_.sectors);
    identify_[57] = uint16_t(image_sectors_); identify_[58] = uint16_t(image_sectors_ >> 16);
    identify_[60] = uint16_t(image_sectors_); identify_[61] = uint16_t(image_sectors_ >> 16);
    identify_[62] = 7; identify_[63] = 0x0407; identify_[64] = 3;
    identify_[65] = 0x78; identify_[66] = 0x78;
    identify_[67] = 0x014d; identify_[68] = 0x78;
    identify_[100] = uint16_t(image_sectors_); identify_[101] = uint16_t(image_sectors_ >> 16);
}
void IdeController::signature() {
    count_ = 1; sector_ = 1; cylinder_low_ = cylinder_high_ = head_ = 0;
    error_ = 1; status_ = ready | dsc; phase_ = Phase::Idle;
    current_lba_ = 0; buffer_offset_ = 0; update_irq();
}
void IdeController::reset() {
    event_ = Event::None; phase_ = Phase::Idle;
    buffer_offset_ = 0; current_lba_ = 0; block_count_ = 0;
    feature_ = command_ = control_ = head_ = 0;
    bm_command_ = bm_status_ = 0; bm_prd_ = dma_prd_ = dma_address_ = dma_left_ = 0;
    dma_last_ = pumping_ = false; eight_bit_ = false; revert_defaults_ = true;
    count_ = 1; sector_ = 1; cylinder_low_ = cylinder_high_ = 0; error_ = 1;
    now_ = last_index_ = 0; last_error_.clear();
    set_irq(false);
    if (attached()) {
        build_identify();
        status_ = busy;
        schedule(Event::DetectDevice, ticks_for_ns(2000000));
    } else status_ = 0;
}
void IdeController::set_irq_callback(std::function<void(bool)> callback) {
    irq_callback_ = std::move(callback);
    if (irq_callback_) irq_callback_(irq_output_);
}
void IdeController::set_dma_write_range_callback(std::function<void(uint32_t, size_t)> callback) {
    dma_write_range_callback_ = std::move(callback);
}
void IdeController::set_dma_write_callback(std::function<void(uint32_t, size_t)> callback) {
    dma_write_callback_ = std::move(callback);
}
void IdeController::set_irq(bool state) { irq_pending_ = state; update_irq(); }
void IdeController::update_irq() {
    const bool line = attached() && selected() && !(control_ & 2) && irq_pending_;
    if (line && !irq_output_) bm_status_ |= 4;
    if (line != irq_output_) {
        irq_output_ = line;
        if (irq_callback_) irq_callback_(line);
    }
}
uint8_t IdeController::status_value() {
    if (!attached()) return 0;
    status_ |= ready; // MAME exposes readiness even while reset/commands are busy.
    if (!selected()) return 0;
    uint8_t result = status_;
    if (now_ - last_index_ > clock_hz_ / 90) {
        result |= 2; last_index_ = now_;
    }
    return result;
}
void IdeController::schedule(Event event, uint64_t ticks) {
    event_ = event; event_ticks_ = ticks; status_ |= busy;
}
void IdeController::advance(uint64_t ticks) {
    while (event_ != Event::None && event_ticks_ <= ticks) {
        const auto step = event_ticks_;
        now_ += step; ticks -= step; event_ticks_ = 0;
        const auto pending = event_;
        event_ = Event::None; status_ &= uint8_t(~busy);
        if (pending == Event::DetectDevice) {
            status_ = ready | dsc;
            schedule(Event::ResetDone, ticks_for_ns(2000000));
        } else if (pending == Event::ResetDone) signature();
        else if (pending == Event::ReadSector) finish_read();
        else if (pending == Event::WriteSector) finish_write();
        else if (pending == Event::Simple) finish_simple();
    }
    if (event_ != Event::None) event_ticks_ -= ticks;
    now_ += ticks;
}
uint32_t IdeController::lba() const {
    if (head_ & 0x40)
        return (uint32_t(head_ & 15) << 24) | (uint32_t(cylinder_high_) << 16) |
               (uint32_t(cylinder_low_) << 8) | sector_;
    if (!sector_ || sector_ > geometry_.sectors || (head_ & 15) >= geometry_.heads)
        return UINT32_MAX;
    return (((uint32_t(cylinder_high_) << 8) | cylinder_low_) * geometry_.heads +
            (head_ & 15)) * geometry_.sectors + sector_ - 1;
}
void IdeController::next_sector() {
    uint8_t head = head_ & 15;
    if (head_ & 0x40) {
        if (!++sector_ && !++cylinder_low_ && !++cylinder_high_) ++head;
    } else if (++sector_ > geometry_.sectors) {
        sector_ = 1;
        if (++head >= geometry_.heads) {
            head = 0; if (!++cylinder_low_) ++cylinder_high_;
        }
    }
    head_ = uint8_t((head_ & 0xf0) | (head & 15));
    current_lba_ = lba();
}
uint64_t IdeController::seek_ticks() {
    const uint32_t per_cylinder = geometry_.heads * geometry_.sectors;
    const uint32_t destination = lba();
    if (destination >= image_sectors_) return ticks_for_ns(400);
    const uint32_t a = current_lba_ / per_cylinder, b = destination / per_cylinder;
    const uint32_t distance = a > b ? a - b : b - a;
    current_lba_ = destination;
    if (!distance) return ticks_for_ns(400);
    const uint64_t denominator = uint64_t(1000000) * geometry_.cylinders;
    return ticks_for_ns(1300000) +
           (clock_hz_ * 13000 * distance + denominator - 1) / denominator;
}
void IdeController::fail(uint8_t code, const std::string& reason, bool dma_error) {
    error_ = code; status_ = ready | dsc | err;
    phase_ = Phase::Idle; event_ = Event::None;
    last_error_ = reason;
    if (dma_error) { bm_status_ = uint8_t((bm_status_ & ~1) | 2); }
    set_irq(true);
}
bool IdeController::read_sector(uint32_t sector) {
    return read_sector_into(sector, buffer_);
}
bool IdeController::read_sector_into(uint32_t sector, std::array<uint8_t, 512>& bytes) const {
    if (!attached() || sector >= image_sectors_) return false;
    const auto found = overlay_.find(sector);
    if (found != overlay_.end()) { bytes = found->second; return true; }
    if (mapped_) { std::memcpy(bytes.data(), mapped_ + uint64_t(sector) * 512, 512); return true; }
    file_.clear(); file_.seekg(std::streamoff(uint64_t(sector) * 512));
    file_.read(reinterpret_cast<char*>(bytes.data()), 512);
    return bool(file_) && file_.gcount() == 512;
}
void IdeController::read_bytes(uint64_t offset, void* output, size_t length) const {
    const uint64_t disk_size = image_sectors_ * UINT64_C(512);
    if (!attached() || offset > disk_size || length > disk_size - offset)
        throw std::runtime_error("IDE direct read outside attached image");
    if (!length) return;
    if (!output) throw std::invalid_argument("null IDE direct read destination");
    // FSYS issues contiguous file reads. Reading the base image one sector at
    // a time caused a host seek/read pair for every 512 bytes. Keep ATA timing
    // untouched: this is the host file-service path, with overlay bytes applied
    // after the single base read just as in read_sector_into().
    if (mapped_) std::memcpy(output, mapped_ + offset, length);
    else {
        file_.clear(); file_.seekg(std::streamoff(offset));
        file_.read(static_cast<char*>(output),std::streamsize(length));
        if(!file_ || file_.gcount()!=std::streamsize(length))
            throw std::runtime_error("IDE direct read failed");
    }
    auto* dst = static_cast<uint8_t*>(output);
    if (overlay_.empty()) return;
    // Large FSYS reads often span thousands of untouched sectors. When
    // changes are sparse, visit the changed sectors and clip both ends.
    if (overlay_.size() < length / (4 * 512)) {
        const uint64_t end = offset + length;
        for (const auto& [sector, data] : overlay_) {
            const uint64_t start = uint64_t(sector) * 512;
            if (start >= end || start + 512 <= offset) continue;
            const auto lo = std::max(start, offset), hi = std::min(start + 512, end);
            std::memcpy(dst + (lo - offset), data.data() + (lo - start), hi - lo);
        }
        return;
    }
    while (length) {
        const uint32_t sector = static_cast<uint32_t>(offset / 512);
        const size_t within = static_cast<size_t>(offset % 512);
        const size_t take = std::min(length, size_t(512) - within);
        const auto found=overlay_.find(sector);
        if(found!=overlay_.end())std::memcpy(dst,found->second.data()+within,take);
        dst += take; offset += take; length -= take;
    }
}
void IdeController::write_bytes(uint64_t offset, const void* input, size_t length) {
    const uint64_t disk_size = image_sectors_ * UINT64_C(512);
    if (!attached() || offset > disk_size || length > disk_size - offset)
        throw std::runtime_error("IDE direct write outside attached image");
    if (!length) return;
    if (!input) throw std::invalid_argument("null IDE direct write source");
    const auto* src = static_cast<const uint8_t*>(input);
    while (length) {
        const uint32_t sector = static_cast<uint32_t>(offset / 512);
        const size_t within = static_cast<size_t>(offset % 512);
        const size_t take = std::min(length, size_t(512) - within);
        std::array<uint8_t, 512> bytes{};
        if (!read_sector_into(sector, bytes))
            throw std::runtime_error("IDE direct write base read failed");
        const auto previous = overlay_.find(sector);
        const auto original = previous != overlay_.end() ? previous->second : bytes;
        std::memcpy(bytes.data() + within, src, take);
        if (bytes != original) {
            if (previous != overlay_.end()) previous->second = bytes;
            else overlay_.emplace(sector, bytes);
            ++overlay_generation_;
        }
        src += take; offset += take; length -= take;
    }
}
void IdeController::start_command(uint8_t command) {
    command_ = command; error_ = 0; status_ &= uint8_t(~(err | drq));
    buffer_offset_ = 0; event_ = Event::None; phase_ = Phase::Idle;
    last_error_.clear(); set_irq(false);
    switch (command) {
    case 0x20: case 0x21: case 0xc4: case 0xc8: case 0x40: case 0x41:
        if (command == 0xc4 && !block_count_) { fail(4, "READ MULTIPLE without block count"); break; }
        phase_ = command == 0x40 || command == 0x41 ? Phase::Verify : Phase::Read;
        sectors_until_irq_ = command == 0xc8 || phase_ == Phase::Verify ? count_ : 1;
        schedule(Event::ReadSector, seek_ticks());
        break;
    case 0x30: case 0x31: case 0xc5: case 0xca:
        if (command == 0xc5 && !block_count_) { fail(4, "WRITE MULTIPLE without block count"); break; }
        phase_ = Phase::Write;
        sectors_until_irq_ = command == 0xca ? count_ : command == 0xc5 ? block_count_ : 1;
        status_ |= drq;
        pump_dma();
        break;
    case 0xe4:
        phase_ = Phase::ReadBuffer; sectors_until_irq_ = 1;
        schedule(Event::ReadSector, ticks_for_ns(400)); break;
    case 0xe8:
        phase_ = Phase::WriteBuffer; status_ |= drq; break;
    case 0xec:
        phase_ = Phase::Identify; schedule(Event::Simple, ticks_for_ns(10000)); break;
    case 0x10: case 0x91: case 0xef: case 0xe7:
        schedule(Event::Simple, ticks_for_ns(10000)); break;
    case 0x90:
        schedule(Event::Simple, ticks_for_ns(2000000)); break;
    case 0xc6:
        if (count_ > 16 || (count_ & (count_ - 1))) fail(4, "unsupported multiple-sector block count");
        else { block_count_ = count_; set_irq(true); }
        break;
    case 0x70: case 0xe3:
        set_irq(true); break;
    default:
        fail(4, "unsupported ATA command " + std::to_string(command)); break;
    }
}
bool IdeController::set_features() {
    if (feature_ == 1) { eight_bit_ = true; return true; }
    if (feature_ == 0x81) { eight_bit_ = false; return true; }
    if (feature_ == 0x66) { revert_defaults_ = false; return true; }
    if (feature_ == 0xcc) { revert_defaults_ = true; return true; }
    // The reference device models neither read faults nor speculative caching.
    if (feature_ == 0x88 || feature_ == 0x99 || feature_ == 0xaa) return true;
    if (feature_ != 3) return false;
    const unsigned type = count_ & 0xf8, mode = count_ & 7;
    if (type == 0) return mode <= 1;
    if (type == 8) {
        if (mode > 4) return false;
        if (mode >= 3) for (unsigned w : {62u, 63u, 88u}) identify_[w] &= 0x00ff;
        return true;
    }
    const unsigned word = type == 0x10 ? 62 : type == 0x20 ? 63 : type == 0x40 ? 88 : 0;
    if (!word || !(identify_[word] & (1u << mode))) return false;
    for (unsigned w : {62u, 63u, 88u}) identify_[w] &= 0x00ff;
    identify_[word] |= uint16_t(0x100u << mode);
    return true;
}
void IdeController::finish_simple() {
    switch (command_) {
    case 0xec:
        for (size_t i = 0; i < identify_.size(); ++i) {
            buffer_[i * 2] = uint8_t(identify_[i]); buffer_[i * 2 + 1] = uint8_t(identify_[i] >> 8);
        }
        status_ |= drq; set_irq(true); break;
    case 0x90:
        signature(); set_irq(true); break;
    case 0x91: {
        const auto heads = uint32_t(head_ & 15) + 1;
        if (!count_ || count_ > 255) { fail(4, "invalid ATA track geometry"); break; }
        geometry_.heads = heads; geometry_.sectors = count_;
        set_irq(true); break;
    }
    case 0xef:
        if (!set_features()) fail(4, "unsupported ATA feature or transfer mode");
        else set_irq(true);
        break;
    case 0xe7:
        // All completed writes already reside in the overlay; reference MAME
        // flush only restores DRDY and does not assert a completion interrupt.
        status_ |= ready; break;
    default: set_irq(true); break;
    }
}
void IdeController::finish_read() {
    if (phase_ != Phase::ReadBuffer && !read_sector(lba())) {
        fail(0x80, "ATA read outside image or short host read", dma_command()); return;
    }
    buffer_offset_ = 0;
    // GDL explicitly checks that the final taskfile address is the last sector.
    if (phase_ != Phase::ReadBuffer && count_ != 1) next_sector();
    if (sectors_until_irq_ && !--sectors_until_irq_) {
        sectors_until_irq_ = command_ == 0xc4 ? block_count_ : 1; set_irq(true);
    } else if (count_ == 1 && command_ != 0xc4) set_irq(true);
    if (phase_ == Phase::Verify) read_buffer_empty();
    else { status_ |= drq; pump_dma(); }
}
void IdeController::read_buffer_empty() {
    status_ &= uint8_t(~drq); buffer_offset_ = 0;
    if (phase_ == Phase::Identify || phase_ == Phase::ReadBuffer) {
        if (phase_ == Phase::ReadBuffer) set_irq(true);
        phase_ = Phase::Idle; return;
    }
    if (count_) --count_;
    if (!count_) { phase_ = Phase::Idle; return; }
    if (command_ == 0xc4) finish_read();
    else {
        set_irq(false);
        // Vegas hdd_config adds 15 us per DMA sector after the first.
        schedule(Event::ReadSector, ticks_for_ns(command_ == 0xc8 ? 15400 : 400));
    }
}
void IdeController::write_buffer_full() {
    status_ &= uint8_t(~drq); buffer_offset_ = 0;
    if (phase_ == Phase::WriteBuffer) { phase_ = Phase::Idle; set_irq(true); return; }
    if (command_ == 0xc5 && sectors_until_irq_ != 1) finish_write();
    else schedule(Event::WriteSector, ticks_for_ns(100000));
}
void IdeController::finish_write() {
    const auto address = lba();
    if (address >= image_sectors_) {
        fail(0x80, "ATA write outside image", dma_command()); return;
    }
    {
        // Persistence bookkeeping only: rewriting a sector the overlay already
        // holds with the same bytes leaves the saved file up to date.
        const auto existing = overlay_.find(address);
        if (existing == overlay_.end() || existing->second != buffer_) ++overlay_generation_;
    }
    overlay_[address] = buffer_;
    if (count_ != 1) next_sector();
    if ((sectors_until_irq_ && !--sectors_until_irq_) || count_ == 1) {
        sectors_until_irq_ = command_ == 0xc5 ? block_count_ : 1; set_irq(true);
    }
    if (count_) --count_;
    if (count_) { status_ |= drq; pump_dma(); }
    else phase_ = Phase::Idle;
}
uint16_t IdeController::read_data() {
    if (!attached() || !selected() || (status_ & busy) || !(status_ & drq) ||
        (phase_ != Phase::Read && phase_ != Phase::Identify && phase_ != Phase::ReadBuffer)) return 0xffff;
    uint16_t value = buffer_[buffer_offset_++];
    if (!eight_bit_) value |= uint16_t(buffer_[buffer_offset_++]) << 8;
    if (buffer_offset_ == buffer_.size()) read_buffer_empty();
    return value;
}
void IdeController::write_data(uint16_t value) {
    if (!attached() || !selected() || (status_ & busy) || !(status_ & drq) ||
        (phase_ != Phase::Write && phase_ != Phase::WriteBuffer)) return;
    buffer_[buffer_offset_++] = uint8_t(value);
    if (!eight_bit_) buffer_[buffer_offset_++] = uint8_t(value >> 8);
    if (buffer_offset_ == buffer_.size()) write_buffer_full();
}
uint32_t IdeController::taskfile_read(unsigned reg, unsigned width) {
    valid_width(width);
    if (reg > 7) throw std::out_of_range("ATA taskfile register");
    if (!attached()) return width_mask(width);
    if (reg == 0) {
        uint32_t value = read_data();
        if (width == 4) value |= uint32_t(read_data()) << 16;
        return value & width_mask(width);
    }
    if (status_ & busy) return status_value();
    switch (reg) {
    case 1: return error_;
    case 2: return count_ & 0xff;
    case 3: return sector_;
    case 4: return cylinder_low_;
    case 5: return cylinder_high_;
    case 6: return head_;
    case 7: { const auto value = status_value(); if (selected()) set_irq(false); return value; }
    }
    return 0;
}
void IdeController::taskfile_write(unsigned reg, unsigned width, uint32_t value) {
    valid_width(width);
    if (reg > 7) throw std::out_of_range("ATA taskfile register");
    if (!attached() || (control_ & 4)) return;
    if ((status_ & drq) && reg != 0 && (reg != 6 || uint8_t(value) != head_)) {
        status_ &= uint8_t(~(drq | busy)); phase_ = Phase::Idle; event_ = Event::None;
        error_ = 4; status_ |= err;
    }
    if (status_ & busy) return;
    if (reg == 0) {
        write_data(uint16_t(value));
        if (width == 4) write_data(uint16_t(value >> 16));
        return;
    }
    switch (reg) {
    case 1: feature_ = uint8_t(value); break;
    case 2: count_ = uint8_t(value) ? uint8_t(value) : 256; break;
    case 3: sector_ = uint8_t(value); break;
    case 4: cylinder_low_ = uint8_t(value); break;
    case 5: cylinder_high_ = uint8_t(value); break;
    case 6: head_ = uint8_t(value); update_irq(); break;
    case 7: if (selected() || uint8_t(value) == 0x90) start_command(uint8_t(value)); break;
    }
}
uint32_t IdeController::control_read(unsigned reg, unsigned width) {
    valid_width(width);
    if (!attached()) return 0xffffu & width_mask(width);
    if (reg == 6) return status_value();
    if (reg == 7) return selected() ? 1u : 0u;
    return 0xffffu & width_mask(width);
}
void IdeController::control_write(unsigned reg, unsigned width, uint32_t value) {
    valid_width(width);
    if (!attached() || reg != 6) return;
    const auto old = control_;
    control_ = uint8_t(value);
    update_irq();
    if ((old ^ control_) & 4) {
        if (control_ & 4) {
            event_ = Event::None; phase_ = Phase::Idle;
            status_ |= busy; buffer_offset_ = 0; set_irq(false);
        } else {
            if (revert_defaults_) { eight_bit_ = false; build_identify(); }
            block_count_ = 0;
            status_ = ready | dsc;
            schedule(Event::ResetDone, ticks_for_ns(2000000));
        }
    }
}
bool IdeController::ram_range(uint32_t address, uint64_t length) const {
    return ram_ && uint64_t(address) <= ram_size_ && length <= ram_size_ - uint64_t(address);
}
bool IdeController::load_prd() {
    if (!ram_range(dma_prd_, 8)) { fail(4, "IDE PRD table outside guest RAM", true); return false; }
    const uint32_t address = le32(ram_ + dma_prd_) & ~1u;
    const uint32_t descriptor = le32(ram_ + dma_prd_ + 4);
    uint32_t length = descriptor & 0xfffe;
    if (!length) length = 65536;
    if (!ram_range(address, length)) { fail(4, "IDE PRD buffer outside guest RAM", true); return false; }
    if ((address & 0xffff) + length > 65536) {
        fail(4, "IDE PRD buffer crosses a 64 KiB boundary", true); return false;
    }
    if (dma_prd_ > UINT32_MAX - 8) { fail(4, "IDE PRD pointer overflows", true); return false; }
    dma_prd_ += 8; dma_address_ = address; dma_left_ = length;
    dma_last_ = (descriptor & 0x80000000) != 0;
    return true;
}
void IdeController::pump_dma() {
    if (pumping_ || !dma_command() || !(bm_status_ & 1) || !(status_ & drq) || (status_ & busy)) return;
    if (eight_bit_) { fail(4, "8-bit ATA DMA mode is not supported", true); return; }
    const bool to_ram = (bm_command_ & 8) != 0;
    if (to_ram != (command_ == 0xc8)) { fail(4, "IDE DMA direction does not match ATA command", true); return; }
    pumping_ = true;
    // A command transfers at most 256 sectors. Each iteration consumes a word;
    // PRDs are linear, bounded RAM entries rather than host pointers.
    while ((bm_status_ & 1) && (status_ & drq) && !(status_ & busy) && dma_command()) {
        if (!dma_left_ && !load_prd()) break;
        const uint32_t address = dma_address_;
        if (to_ram) {
            // Bulk the words that cannot change device state: read_data() only
            // acts on the buffer end, so everything before the last word of
            // the 512-byte buffer is a plain copy. That last word (and every
            // case where read_data() would not deliver buffer bytes) keeps the
            // word-at-a-time path and its exact ordering.
            if (!eight_bit_ && attached() && selected() &&
                (phase_ == Phase::Read || phase_ == Phase::Identify || phase_ == Phase::ReadBuffer) &&
                !(buffer_offset_ & 1)) {
                size_t bytes = std::min<size_t>(dma_left_, buffer_.size() - buffer_offset_) & ~size_t(1);
                if (buffer_offset_ + bytes == buffer_.size()) bytes -= 2;
                if (bytes >= 2) {
                    std::memcpy(ram_ + address, buffer_.data() + buffer_offset_, bytes);
                    buffer_offset_ += bytes;
                    if (dma_write_range_callback_) dma_write_range_callback_(address, bytes);
                    else if (dma_write_callback_)
                        for (size_t at = 0; at < bytes; at += 2) dma_write_callback_(address + uint32_t(at), 2);
                    dma_address_ += uint32_t(bytes); dma_left_ -= uint32_t(bytes);
                    if (!dma_left_ && dma_last_) bm_status_ &= uint8_t(~1);
                    continue;
                }
            }
            const auto word = read_data();
            ram_[address] = uint8_t(word); ram_[address + 1] = uint8_t(word >> 8);
            if (dma_write_callback_) dma_write_callback_(address, 2);
        } else write_data(uint16_t(ram_[address]) | (uint16_t(ram_[address + 1]) << 8));
        dma_address_ += 2; dma_left_ -= 2;
        if (!dma_left_ && dma_last_) bm_status_ &= uint8_t(~1);
    }
    pumping_ = false;
}
uint32_t IdeController::busmaster_read(unsigned offset, unsigned width) const {
    valid_width(width);
    if (offset >= 8 || width > 8 - offset) throw std::out_of_range("IDE bus-master register range");
    uint32_t value = 0;
    for (unsigned i = 0; i < width; ++i) {
        const auto at = offset + i;
        const uint8_t byte = at == 0 ? bm_command_ : at == 2 ? bm_status_ :
                             at >= 4 ? uint8_t(bm_prd_ >> ((at - 4) * 8)) : 0;
        value |= uint32_t(byte) << (i * 8);
    }
    return value;
}
void IdeController::busmaster_write(unsigned offset, unsigned width, uint32_t value) {
    valid_width(width);
    if (offset >= 8 || width > 8 - offset) throw std::out_of_range("IDE bus-master register range");
    for (unsigned i = 0; i < width; ++i) {
        const unsigned at = offset + i;
        const uint8_t byte = uint8_t(value >> (i * 8));
        if (at == 0) {
            const auto old = bm_command_;
            bm_command_ = byte & 9;
            if ((old ^ bm_command_) & 1) {
                if (bm_command_ & 1) {
                    bm_status_ |= 1; dma_left_ = 0; dma_last_ = false; dma_prd_ = bm_prd_;
                    pump_dma();
                } else bm_status_ &= uint8_t(~1);
            }
        } else if (at == 2) {
            bm_status_ = uint8_t((bm_status_ & 0x9f) | (byte & 0x60));
            bm_status_ &= uint8_t(~(byte & 6));
        } else if (at >= 4) {
            const unsigned shift = (at - 4) * 8;
            bm_prd_ = ((bm_prd_ & ~(0xffu << shift)) | (uint32_t(byte) << shift)) & ~3u;
        }
    }
}
} // namespace gdl
