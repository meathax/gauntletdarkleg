#ifndef GDL_IMPORT_CHD_IMAGE_H
#define GDL_IMPORT_CHD_IMAGE_H
// A MAME hard-disk CHD opened through libchdr (third_party/libchdr), read hunk by hunk.
#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>
namespace gdl::import {
struct ChdInfo {
    unsigned version=0;
    uint64_t logical_bytes=0;
    uint32_t hunk_bytes=0,total_hunks=0;
    std::string sha1,raw_sha1,parent_sha1; // lower-case hex; parent empty when the CHD has no parent
    std::string codecs;                    // e.g. "lzma zlib huff flac"
};
// True when the file starts with the CHD signature "MComprHD".
bool is_chd_file(const std::filesystem::path &path);
class ChdImage {
public:
    explicit ChdImage(const std::filesystem::path &path); // throws std::runtime_error with libchdr's reason
    ~ChdImage();
    ChdImage(const ChdImage&)=delete;
    ChdImage &operator=(const ChdImage&)=delete;
    const ChdInfo &info() const {return info_;}
    // Decompresses hunk `index` into `out` (hunk_bytes). Throws on a codec or CRC error.
    void read_hunk(uint32_t index,void *out);
private:
    void *chd_=nullptr;void *file_=nullptr;ChdInfo info_;
};
}
#endif
