#pragma once
// Read-only Atari/Midway fsys disk interface. No guest ABI is assumed here.

#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <functional>
#include <limits>
#include <memory>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace gdl {

class FsysError : public std::runtime_error {
public:
    using std::runtime_error::runtime_error;
};

struct FsysExtent {
    uint32_t sector = 0;
    uint32_t count = 0;
};

struct FsysHeader {
    uint32_t inode = 0, sector = 0, signature = 0, size = 0;
    uint32_t allocated_sectors = 0;
    uint8_t generation = 0, kind = 0;
    uint32_t creation_time = 0, modification_time = 0; // Header +0x10/+0x14.
    std::array<uint32_t, 2> metadata_words{}; // Compatibility alias for timestamps.
    std::array<std::vector<FsysExtent>, 3> copies;
};

struct FsysEntry {
    std::string path;
    uint32_t inode = 0, size = 0;
    bool is_directory = false;
    uint8_t generation = 0;
};

class FsysDisk {
public:
    static constexpr uint32_t sector_size = 512;
    using RawRead = std::function<void(uint64_t, void*, size_t)>;
    using RawWrite = std::function<void(uint64_t, const void*, size_t)>;
    explicit FsysDisk(const std::filesystem::path& image, unsigned copy = 0,
                      RawRead raw_read = {}, RawWrite raw_write = {});
    ~FsysDisk();
    FsysDisk(const FsysDisk&) = delete;
    FsysDisk& operator=(const FsysDisk&) = delete;

    // Process-wide shared read-only cache keyed by canonical path + size/mtime (thread-safe).
    static std::shared_ptr<const FsysDisk> open_shared(const std::string& path, unsigned copy = 0);
    static std::shared_ptr<const FsysDisk> open_shared(const char* path, unsigned copy = 0);
    static std::shared_ptr<const FsysDisk> open_shared(const std::filesystem::path& image, unsigned copy = 0);

    const std::vector<FsysEntry>& entries() const noexcept { return entries_; }
    const FsysEntry& find(std::string_view path) const;
    const FsysHeader& header(uint32_t inode) const;
    unsigned data_copy(const FsysHeader& header) const noexcept;

    // Reads stop at EOF. Negative offsets cannot be represented by this API.
    size_t pread(std::string_view path, uint64_t offset, void* output, size_t length) const;
    size_t pwrite(std::string_view path, uint64_t offset, const void* input, size_t length);
    size_t pread_with(std::string_view path, uint64_t offset, void* output, size_t length,
                      const RawRead& reader) const;
    size_t pwrite_with(std::string_view path, uint64_t offset, const void* input, size_t length,
                       const RawWrite& writer) const;
    std::vector<uint8_t> read_file(std::string_view path, uint64_t offset = 0,
        size_t length = std::numeric_limits<size_t>::max()) const;

    // Raw disk reads for a future IDE adapter; the original image is always read-only.
    void read_raw(uint64_t offset, void* output, size_t length) const;
    uint64_t image_size() const noexcept { return image_size_; }
    // Reads come from a mapping of the image: concurrent readers never wait for each other.
    bool mapped() const noexcept { return mapped_.data != nullptr; }
    uint64_t image_bytes() const noexcept { return image_size_; }
    size_t record_count() const noexcept { return records_.size(); }
    size_t file_count() const noexcept;
    size_t directory_count() const noexcept;
    uint64_t file_bytes() const noexcept;
    unsigned copy() const noexcept { return copy_; }
    const std::array<uint32_t, 3>& table_header_sectors() const noexcept { return table_sectors_; }
    const std::array<uint32_t, 3>& executable_header_sectors() const noexcept { return executable_sectors_; }
    static std::string normalize_path(std::string_view path);

private:
    struct MappedView {
        const uint8_t* data = nullptr;
        void* handle = nullptr;
        MappedView() = default;
        ~MappedView();
        MappedView(const MappedView&) = delete;
        MappedView& operator=(const MappedView&) = delete;
        void map(const std::filesystem::path& image, uint64_t expected_size);
        void unmap() noexcept;
    };
    MappedView mapped_;
    mutable std::ifstream file_;
    mutable std::mutex file_mutex_;
    RawRead raw_read_;
    RawWrite raw_write_;
    uint64_t image_size_ = 0;
    unsigned copy_ = 0;
    std::array<uint32_t, 3> table_sectors_{}, executable_sectors_{};
    std::vector<std::array<uint32_t, 3>> records_;
    std::vector<FsysHeader> headers_;
    std::vector<FsysEntry> entries_;
    std::unordered_map<std::string, size_t> path_indices_;

    FsysHeader parse_header(uint32_t sector, uint32_t inode) const;
    size_t read_header(const FsysHeader& h, uint64_t offset, void* output, size_t length) const;
    size_t read_header_with(const FsysHeader& h, uint64_t offset, void* output, size_t length,
                            const RawRead* reader) const;
    void index_tree(uint32_t inode, const std::string& path,
        std::unordered_set<uint32_t>& ancestors);
};

} // namespace gdl
