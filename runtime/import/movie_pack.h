#ifndef GDL_IMPORT_MOVIE_PACK_H
#define GDL_IMPORT_MOVIE_PACK_H
// HD movies pack (docs/HD_MOVIES.md): one pack per movie in the optional hd_movies folder beside the program
// (GDL_MOVIE_DIR overrides), <folder>/<name>.gdlmv, made offline by tools/movies/make_movie_pack.py from the
// SeedVR2-upscaled frames (derived art only; the game still reads the player's own disk image), read at playback.
//
// Pack: 64-byte header, then (frames + 1) little-endian u64 file offsets, then one WebP image per frame
// (square, anamorphic like the 256 x 256 source; shown as 4:3).
//   0  "GDLMOVP1"           8  u32 version (1)     12 u32 frames      16 u32 width     20 u32 height
//   24 u32 source width     28 u32 source height   32 u32 quality     36 f32 sigma     40 u32 flags (0)
//   44..63 reserved (0)
// Manifest <folder>/enhanced.ini, written last: format=1, model, quality, then one line per movie:
//   movie.<name>=<frames>,<bytes>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <map>
#include <mutex>
#include <string>
#include <vector>
namespace gdl::movies {

struct PackHeader {
    char magic[8];uint32_t version,frames,width,height,source_width,source_height,quality;float sigma;uint32_t flags;uint32_t reserved[5];
};
static_assert(sizeof(PackHeader)==64,"pack header is 64 bytes");

// GDL_MOVIE_DIR, else <program folder>/hd_movies.
std::filesystem::path enhanced_folder();
constexpr char kManifestName[]="enhanced.ini";

struct EnhancedSet {
    std::filesystem::path folder;
    std::map<std::string,unsigned> frames;   // movie name (as on the disk, e.g. "movie_garm") -> frames
    std::map<std::string,std::string> values; // the manifest
};
// Reads the manifest of `folder` and checks that every pack is there with its recorded size (no decoding).
bool load_enhanced(const std::filesystem::path &folder,EnhancedSet &out,std::string *why=nullptr);

// GDLMOVP1: one WebP image per frame. GDLMOVP2 (version 2, tools/hd_movies/make_movie_pack.py --codec av1): one AV1
// temporal unit per frame (10-bit 4:2:0, full-range BT.709; header quality = crf, sigma = fps, flags = key frame interval,
// reserved[0] = "AV01"), then after the offsets one u32 per frame (bit 0: key frame). AV1 frames are decoded in order with
// dav1d; another frame than the next one restarts at the key frame at or before it.
class PackReader {
public:
    PackReader();
    ~PackReader();
    PackReader(const PackReader&)=delete;
    PackReader &operator=(const PackReader&)=delete;
    bool open(const std::filesystem::path &path,std::string *why=nullptr);
    bool av1() const {return header_.version==2;}
    // Before the first decode: a reader for one frame only (no frame threading: one decoder thread instead of up to 12).
    void single_frame() {single_=true;}
    bool is_open() const {return open_;}
    unsigned frames() const {return header_.frames;}
    unsigned width() const {return header_.width;}
    unsigned height() const {return header_.height;}
    // The compressed image of a frame.
    bool read(unsigned index,std::vector<uint8_t> &webp);
    // Decodes a frame as RGBA (alpha 255), `stride` bytes per row. False for a bad index or image.
    bool decode_rgba(unsigned index,uint8_t *rgba,size_t stride);
    // Decodes as RGB (3 bytes per pixel, rows packed): for checks.
    bool decode_rgb(unsigned index,std::vector<uint8_t> &rgb);
private:
    std::ifstream file_;PackHeader header_{};std::vector<uint64_t> offsets_;bool open_=false;
    std::vector<uint8_t> scratch_;
    bool single_=false;
    // AV1 (version 2)
    std::vector<uint32_t> frame_flags_;
    void *dav1d_=nullptr;     // Dav1dContext
    int next_=-1;             // the frame the decoder outputs next (-1: none, start at a key frame)
    unsigned sent_=0;         // the next frame whose data goes to the decoder
    void *pending_=nullptr;   // Dav1dData of a frame not yet fully taken by the decoder
    bool decode_av1(unsigned index,uint8_t *rgba,size_t stride);
};
}
#endif
