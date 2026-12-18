// Independent fsys implementation; binary layout reference:
// MosesofEgypt/gdl_tools @ 47799f19ec85fa49af87eec4c64a27ee1fc87d7c,
// gdl/compilation/arcade_hdd/hdd_def.py. Validated against the project's raw image.
#include "fsys.h"

#include <algorithm>
#include <cstring>
#include <system_error>
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace gdl {
namespace {
constexpr uint32_t volume_magic = 0xfeedf00d;
constexpr uint32_t volume_marker = 0xfe1dfaed;
constexpr uint32_t table_magic = 0xf00dface;
constexpr uint32_t file_magic = 0xc0edbabe;
constexpr uint8_t directory_kind = 2, regular_kind = 4;
uint32_t u32(const uint8_t* p) {
    return uint32_t(p[0]) | (uint32_t(p[1]) << 8) | (uint32_t(p[2]) << 16) | (uint32_t(p[3]) << 24);
}
}

FsysDisk::MappedView::~MappedView() { unmap(); }

void FsysDisk::MappedView::map(const std::filesystem::path& image, uint64_t expected_size) {
    unmap();
    if (!expected_size) return;
#ifdef _WIN32
    HANDLE hfile = CreateFileW(image.c_str(), GENERIC_READ,
                               FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                               nullptr, OPEN_EXISTING,
                               FILE_ATTRIBUTE_NORMAL | FILE_FLAG_RANDOM_ACCESS, nullptr);
    if (hfile == INVALID_HANDLE_VALUE) return;
    LARGE_INTEGER size{};
    HANDLE mapping = nullptr;
    if (GetFileSizeEx(hfile, &size) && static_cast<uint64_t>(size.QuadPart) == expected_size)
        mapping = CreateFileMappingW(hfile, nullptr, PAGE_READONLY, 0, 0, nullptr);
    CloseHandle(hfile);
    if (!mapping) return;
    const void* view = MapViewOfFile(mapping, FILE_MAP_READ, 0, 0, 0);
    if (!view) { CloseHandle(mapping); return; }
    handle = mapping;
    data = static_cast<const uint8_t*>(view);
#else
    const int fd = ::open(image.c_str(), O_RDONLY | O_CLOEXEC);
    if (fd < 0) return;
    struct stat info{};
    void* view = MAP_FAILED;
    if (::fstat(fd, &info) == 0 && static_cast<uint64_t>(info.st_size) == expected_size &&
        expected_size <= static_cast<uint64_t>(std::numeric_limits<size_t>::max()))
        view = ::mmap(nullptr, static_cast<size_t>(expected_size), PROT_READ, MAP_PRIVATE, fd, 0);
    ::close(fd);
    if (view == MAP_FAILED) return;
    ::madvise(view, static_cast<size_t>(expected_size), MADV_RANDOM);
    data = static_cast<const uint8_t*>(view);
    handle = reinterpret_cast<void*>(static_cast<uintptr_t>(expected_size));
#endif
}

void FsysDisk::MappedView::unmap() noexcept {
#ifdef _WIN32
    if (data) UnmapViewOfFile(data);
    if (handle) CloseHandle(static_cast<HANDLE>(handle));
#else
    if (data) ::munmap(const_cast<uint8_t*>(data), static_cast<size_t>(reinterpret_cast<uintptr_t>(handle)));
#endif
    data = nullptr;
    handle = nullptr;
}

FsysDisk::~FsysDisk() = default;

std::shared_ptr<const FsysDisk> FsysDisk::open_shared(const std::string& path, unsigned copy) {
#if defined(__cpp_char8_t)
    return open_shared(std::filesystem::path(std::u8string(reinterpret_cast<const char8_t*>(path.data()), path.size())), copy);
#else
    return open_shared(std::filesystem::u8path(path), copy);
#endif
}

std::shared_ptr<const FsysDisk> FsysDisk::open_shared(const char* path, unsigned copy) {
    return open_shared(std::string(path ? path : ""), copy);
}

std::shared_ptr<const FsysDisk> FsysDisk::open_shared(const std::filesystem::path& image, unsigned copy) {
    struct CacheEntry {
        std::string canonical_path;
        unsigned copy = 0;
        uint64_t size = 0;
        int64_t mtime = 0;
        std::shared_ptr<const FsysDisk> disk;
    };
    static std::mutex cache_mutex;
    static std::vector<CacheEntry> cache;

    std::error_code ec_canon, ec_size, ec_time;
    const auto canon_path = std::filesystem::weakly_canonical(image, ec_canon);
    const auto u8_path = (ec_canon ? image.lexically_normal() : canon_path).u8string();
    const std::string key_path(reinterpret_cast<const char*>(u8_path.data()), u8_path.size());
    const uint64_t file_size = std::filesystem::file_size(image, ec_size);
    const auto ftime = std::filesystem::last_write_time(image, ec_time);
    if (ec_size || ec_time)
        return std::make_shared<const FsysDisk>(image, copy);
    const int64_t mtime = static_cast<int64_t>(ftime.time_since_epoch().count());

    std::lock_guard<std::mutex> lock(cache_mutex);
    for (const auto& entry : cache) {
        if (entry.copy == copy && entry.size == file_size && entry.mtime == mtime &&
            entry.canonical_path == key_path)
            return entry.disk;
    }
    auto disk = std::make_shared<const FsysDisk>(image, copy);
    cache.erase(std::remove_if(cache.begin(), cache.end(), [&](const CacheEntry& e) {
        return e.copy == copy && e.canonical_path == key_path;
    }), cache.end());
    if (cache.size() >= 8) cache.erase(cache.begin());
    cache.push_back({key_path, copy, file_size, mtime, disk});
    return disk;
}

void FsysDisk::read_raw(uint64_t offset, void* output, size_t length) const {
    if (offset > image_size_ || length > image_size_ - offset)
        throw FsysError("disk read outside image");
    if (!length) return;
    if (!output) throw FsysError("null disk read destination");
    if (raw_read_) { raw_read_(offset, output, length); return; }
    if (mapped_.data) {
        std::memcpy(output, mapped_.data + offset, length);
        return;
    }
    std::lock_guard<std::mutex> lock(file_mutex_);
    file_.clear();
    file_.seekg(static_cast<std::streamoff>(offset));
    file_.read(static_cast<char*>(output), static_cast<std::streamsize>(length));
    if (!file_ || static_cast<size_t>(file_.gcount()) != length)
        throw FsysError("short disk read at " + std::to_string(offset));
}

FsysHeader FsysDisk::parse_header(uint32_t sector, uint32_t inode) const {
    if (!sector) throw FsysError("missing inode header " + std::to_string(inode));
    std::array<uint8_t, sector_size> b{};
    read_raw(uint64_t(sector) * sector_size, b.data(), b.size());
    FsysHeader h;
    h.inode = inode; h.sector = sector; h.signature = u32(b.data());
    h.size = u32(b.data() + 4); h.allocated_sectors = u32(b.data() + 8);
    h.generation = b[12]; h.kind = b[13];
    h.creation_time = u32(b.data() + 16); h.modification_time = u32(b.data() + 20);
    h.metadata_words = {h.creation_time, h.modification_time};
    if (h.signature != (inode == 0 ? table_magic : file_magic))
        throw FsysError("invalid inode signature at sector " + std::to_string(sector));
    if (h.kind != directory_kind && h.kind != regular_kind)
        throw FsysError("unsupported inode type");
    bool any_chain = false;
    for (unsigned c = 0; c < 3; ++c) {
        bool ended = false;
        uint64_t capacity = 0;
        for (unsigned j = 0; j < 20; ++j) {
            const auto* p = b.data() + 24 + c * 160 + j * 8;
            FsysExtent e{u32(p), u32(p + 4)};
            if (!e.sector && !e.count) { ended = true; continue; }
            if (ended || !e.sector || !e.count)
                throw FsysError("malformed extent chain");
            if ((uint64_t(e.sector) + e.count) * sector_size > image_size_)
                throw FsysError("file extent outside image");
            capacity += uint64_t(e.count) * sector_size;
            h.copies[c].push_back(e);
        }
        if (!h.copies[c].empty()) {
            any_chain = true;
            if (capacity < h.size) throw FsysError("incomplete allocated data replica");
        }
    }
    if ((h.size && !any_chain) || uint64_t(h.allocated_sectors) * sector_size < h.size)
        throw FsysError("insufficient allocated inode storage");
    return h;
}

unsigned FsysDisk::data_copy(const FsysHeader& h) const noexcept {
    if (!h.copies[copy_].empty()) return copy_;
    // Optional data replicas are absent for most assets. This is intentional
    // allocation, not recovery from a corrupt/read-failing allocated replica.
    for (unsigned c = 0; c < 3; ++c) if (!h.copies[c].empty()) return c;
    return 0;
}

size_t FsysDisk::read_header_with(const FsysHeader& h, uint64_t offset,
    void* output, size_t length, const RawRead* reader) const {
    if (offset >= h.size || !length) return 0;
    size_t remaining = static_cast<size_t>(std::min<uint64_t>(length, uint64_t(h.size) - offset));
    const size_t total = remaining;
    auto* dst = static_cast<uint8_t*>(output);
    if (!dst) throw FsysError("null file read destination");
    for (const auto& e : h.copies[data_copy(h)]) {
        const uint64_t capacity = uint64_t(e.count) * sector_size;
        if (offset >= capacity) { offset -= capacity; continue; }
        const size_t take = static_cast<size_t>(std::min<uint64_t>(remaining, capacity - offset));
        const uint64_t pos = uint64_t(e.sector) * sector_size + offset;
        if (reader && *reader) {
            if (pos > image_size_ || take > image_size_ - pos)
                throw FsysError("disk read outside image");
            (*reader)(pos, dst, take);
        } else {
            read_raw(pos, dst, take);
        }
        dst += take; remaining -= take; offset = 0;
        if (!remaining) return total;
    }
    throw FsysError("incomplete extent chain for inode " + std::to_string(h.inode));
}

size_t FsysDisk::read_header(const FsysHeader& h, uint64_t offset,
    void* output, size_t length) const {
    return read_header_with(h, offset, output, length, nullptr);
}

FsysDisk::FsysDisk(const std::filesystem::path& image, unsigned copy,
                   RawRead raw_read, RawWrite raw_write)
    : raw_read_(std::move(raw_read)), raw_write_(std::move(raw_write)), copy_(copy) {
    if (copy > 2) throw FsysError("copy must be 0, 1 or 2");
    file_.open(image, std::ios::binary);
    if (!file_) throw FsysError("could not open disk image");
    file_.seekg(0, std::ios::end);
    const auto end = file_.tellg();
    if (end < 0) throw FsysError("could not determine disk size");
    image_size_ = static_cast<uint64_t>(end);
    if (image_size_ % sector_size) throw FsysError("raw disk is not sector aligned");
    if (!raw_read_) {
        mapped_.map(image, image_size_);
        if (mapped_.data) file_.close();
    }
    std::array<uint8_t, sector_size> b{};
    read_raw(0, b.data(), 4);
    if (std::memcmp(b.data(), "TRAP", 4)) throw FsysError("missing TRAP signature; raw .img required");
    read_raw(sector_size, b.data(), b.size());
    if (u32(b.data()) != volume_magic || u32(b.data() + 56) != volume_marker)
        throw FsysError("unsupported fsys volume header");
    for (unsigned c = 0; c < 3; ++c) {
        table_sectors_[c] = u32(b.data() + 68 + c * 4);
        executable_sectors_[c] = u32(b.data() + 80 + c * 4);
    }
    const FsysHeader table = parse_header(table_sectors_[copy_], 0);
    if (table.size < 36 || table.size > 12 * 65536 || table.size % 12)
        throw FsysError("invalid file table size");
    std::vector<uint8_t> raw_table(table.size);
    read_header(table, 0, raw_table.data(), raw_table.size());
    for (size_t offset = 0; offset < raw_table.size(); offset += 12) {
        const auto* p = raw_table.data() + offset;
        records_.push_back({u32(p), u32(p + 4), u32(p + 8)});
    }
    if (records_.front() != table_sectors_)
        throw FsysError("file table self-reference mismatch");
    headers_.reserve(records_.size());
    for (uint32_t i = 0; i < records_.size(); ++i)
        headers_.push_back(parse_header(records_[i][copy_], i));
    if (header(2).kind != directory_kind) throw FsysError("root inode is not a directory");
    std::unordered_set<uint32_t> ancestors;
    index_tree(2, "/", ancestors);
    std::sort(entries_.begin(), entries_.end(), [](const auto& a, const auto& b) { return a.path < b.path; });
    path_indices_.clear();
    for (size_t i = 0; i < entries_.size(); ++i) path_indices_.emplace(entries_[i].path, i);
}

const FsysHeader& FsysDisk::header(uint32_t inode) const {
    if (inode >= headers_.size()) throw FsysError("inode outside file table");
    return headers_[inode];
}

void FsysDisk::index_tree(uint32_t inode, const std::string& path,
    std::unordered_set<uint32_t>& ancestors) {
    const auto& h = header(inode);
    // A crafted directory DAG (shared subdirectories) can expand exponentially; a valid volume is far smaller.
    if (entries_.size() >= (size_t(1) << 20)) throw FsysError("directory tree has too many entries");
    if (path_indices_.find(path) != path_indices_.end()) throw FsysError("duplicate path " + path);
    path_indices_.emplace(path, entries_.size());
    entries_.push_back({path, inode, h.size, h.kind == directory_kind, h.generation});
    if (h.kind != directory_kind) return;
    if (ancestors.size() > 64 || !ancestors.insert(inode).second)
        throw FsysError("cyclic or excessively deep directory");
    if (h.size > 16 * 1024 * 1024) throw FsysError("unreasonably large directory");
    std::vector<uint8_t> data(h.size);
    read_header(h, 0, data.data(), data.size());
    size_t offset = 0;
    while (offset < data.size()) {
        if (data.size() - offset < 4) throw FsysError("truncated directory entry");
        const uint32_t fid = u32(data.data() + offset);
        if (!fid) {
            if (std::any_of(data.begin() + offset, data.end(), [](uint8_t x) { return x != 0; }))
                throw FsysError("nonzero data after directory terminator");
            break;
        }
        if (data.size() - offset < 5) throw FsysError("truncated directory name length");
        const size_t length = data[offset + 4];
        offset += 5;
        if (!length || length > data.size() - offset) throw FsysError("invalid directory name length");
        const auto* p = data.data() + offset;
        if (p[length - 1] || std::find(p, p + length - 1, uint8_t{0}) != p + length - 1)
            throw FsysError("invalid name terminator");
        std::string name(reinterpret_cast<const char*>(p), length - 1);
        offset += length;
        if (name.empty() || name.find_first_of("/\\") != std::string::npos)
            throw FsysError("invalid directory path component");
        const uint32_t child = fid & 0x00ffffff;
        if ((fid >> 24) != header(child).generation) throw FsysError("stale directory entry generation");
        if (name == "." || name == "..") continue;
        index_tree(child, (path == "/" ? "" : path) + "/" + name, ancestors);
    }
    ancestors.erase(inode);
}

std::string FsysDisk::normalize_path(std::string_view path) {
    if (path.find('\0') != std::string_view::npos) throw FsysError("NUL in path");
    std::vector<std::string> parts;
    size_t offset = 0;
    bool first = true;
    while (offset < path.size()) {
        if (path[offset] == '/' || path[offset] == '\\') { ++offset; continue; }
        const size_t start = offset;
        while (offset < path.size() && path[offset] != '/' && path[offset] != '\\') ++offset;
        const auto part = path.substr(start, offset - start);
        if (first && part == "d0") { first = false; continue; }
        first = false;
        if (part == ".") continue;
        if (part == "..") {
            if (parts.empty()) throw FsysError("path traverses above volume root");
            parts.pop_back();
        } else parts.emplace_back(part);
    }
    std::string result;
    for (const auto& part : parts) { result += '/'; result += part; }
    return result.empty() ? "/" : result;
}

const FsysEntry& FsysDisk::find(std::string_view path) const {
    const std::string normalized = normalize_path(path);
    const auto found = path_indices_.find(normalized);
    if (found == path_indices_.end()) throw FsysError("file not found: " + normalized);
    return entries_[found->second];
}

size_t FsysDisk::pread(std::string_view path, uint64_t offset, void* output, size_t length) const {
    const auto& e = find(path);
    if (e.is_directory) throw FsysError("file read requested on directory");
    return read_header(header(e.inode), offset, output, length);
}

size_t FsysDisk::pread_with(std::string_view path, uint64_t offset, void* output, size_t length,
                            const RawRead& reader) const {
    const auto& e = find(path);
    if (e.is_directory) throw FsysError("file read requested on directory");
    if (!reader) throw FsysError("null disk reader");
    return read_header_with(header(e.inode), offset, output, length, &reader);
}

size_t FsysDisk::pwrite_with(std::string_view path, uint64_t offset,
                             const void* input, size_t length,
                             const RawWrite& writer) const {
    const auto& e = find(path);
    if (e.is_directory) throw FsysError("file write requested on directory");
    if (!writer) throw FsysError("disk is read-only");
    if (offset > e.size || length > uint64_t(e.size) - offset)
        throw FsysError("file write outside allocated file");
    if (!length) return 0;
    if (!input) throw FsysError("null file write source");
    const auto& h = header(e.inode);
    const auto& extents = h.copies[data_copy(h)];
    size_t remaining = length;
    const auto* src = static_cast<const uint8_t*>(input);
    uint64_t relative = offset;
    for (const auto& extent : extents) {
        const uint64_t capacity = uint64_t(extent.count) * sector_size;
        if (relative >= capacity) { relative -= capacity; continue; }
        const size_t take = static_cast<size_t>(
            std::min<uint64_t>(remaining, capacity - relative));
        writer(uint64_t(extent.sector) * sector_size + relative, src, take);
        src += take; remaining -= take; relative = 0;
        if (!remaining) return length;
    }
    throw FsysError("incomplete extent chain for inode " + std::to_string(h.inode));
}

size_t FsysDisk::pwrite(std::string_view path, uint64_t offset,
                        const void* input, size_t length) {
    return pwrite_with(path, offset, input, length, raw_write_);
}

std::vector<uint8_t> FsysDisk::read_file(std::string_view path, uint64_t offset, size_t length) const {
    const auto& e = find(path);
    if (e.is_directory) throw FsysError("file read requested on directory");
    const uint64_t available = offset >= e.size ? 0 : uint64_t(e.size) - offset;
    const auto count = static_cast<size_t>(std::min<uint64_t>(available, length));
    if (count > 256 * 1024 * 1024) throw FsysError("read limit exceeded; use pread in chunks");
    std::vector<uint8_t> result(count);
    read_header(header(e.inode), offset, result.data(), result.size());
    return result;
}

size_t FsysDisk::file_count() const noexcept {
    return std::count_if(entries_.begin(), entries_.end(), [](const auto& e) { return !e.is_directory; });
}
size_t FsysDisk::directory_count() const noexcept { return entries_.size() - file_count(); }
uint64_t FsysDisk::file_bytes() const noexcept {
    uint64_t total = 0;
    for (const auto& e : entries_) if (!e.is_directory) total += e.size;
    return total;
}
} // namespace gdl
