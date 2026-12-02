#pragma once
// Recorded scene stream: every captured SceneFrame of a run, written by the live recorder
// (scene_record.cpp, GDL_SCENE_RECORD=<file>) and read by the offline player (gdl_scene_play).
//
// File layout (little endian, the host's struct layout; the header carries every struct size so a
// reader built from different sources refuses the file instead of misreading it):
//
//   header   char magic[8] = "GDLSCENE"; u32 version; u32 header_bytes; u32 guest_ram_bytes;
//            u32 size_count; u32 sizes[size_count]   (order: kStreamSizes below)
//   records  u32 tag; u32 reserved; u64 payload_bytes; payload
//     'FRAM' StreamFrameMeta; FrameState; ViewState; CameraState; CaptureStats; then eleven vectors,
//            each u32 count + count * element bytes, in the order objects, draw_order,
//            alpha_entries, other_nodes, sprites, polys, poly_vertices, psys, particles, lights, blits
//     'RAM ' u64 sequence of the capture it was taken at; guest_ram_bytes of guest RAM
//            (guest 0x80000000 at offset 0). Key frames of RAM for the offline renderer, which
//            reads models and texture records from RAM on first use.
//     'END ' StreamEnd (written when the recorder shuts down in order)
//
// Padding bytes inside the structs are written as they are in memory (not defined).

#include "scene_capture.h"

#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

namespace gdl::scene {

inline constexpr char kStreamMagic[8] = {'G', 'D', 'L', 'S', 'C', 'E', 'N', 'E'};
inline constexpr uint32_t kStreamVersion = 2;
inline constexpr uint32_t kTagFrame = 0x4D415246u;   // "FRAM"
inline constexpr uint32_t kTagRam = 0x204D4152u;     // "RAM "
inline constexpr uint32_t kTagEnd = 0x20444E45u;     // "END "

struct StreamFrameMeta {
    uint64_t sequence = 0;        // SceneLive::Published::sequence (1, 2, 3, ...)
    uint64_t serial = 0;          // SceneFrame::serial (consecutive captures have consecutive serials; a gap skips one)
    int64_t capture_time_ns = 0;  // host steady clock at the capture, relative to the recorder start
    uint32_t vbl_count = 0;       // 0x8021CC94 at the capture
    uint32_t gaps_before = 0;     // presented frames without a capture before this one (see scene_live.h)
    uint32_t capture_cost_ns = 0; // host time of the capture on the guest thread
    int32_t movie_frame = -1;
    uint32_t dropped_before = 0;  // captures the recorder had to drop (ring full) before this one
    uint32_t prev_present_vbl = 0;// field at which the previous capture was presented (0x800FB548 event), 0 = unknown
};

struct StreamEnd {
    uint64_t frames = 0, dropped = 0, ram_keyframes = 0, ram_skipped = 0;
};

struct StreamRecordHeader { uint32_t tag = 0, reserved = 0; uint64_t bytes = 0; };

// Struct sizes stored in the header, in this order.
std::vector<uint32_t> stream_struct_sizes();

bool stream_write_header(std::FILE* f);
bool stream_write_frame(std::FILE* f, const StreamFrameMeta& meta, const SceneFrame& frame);
bool stream_write_ram(std::FILE* f, uint64_t sequence, const uint8_t* ram);
bool stream_write_end(std::FILE* f, const StreamEnd& end);

class SceneStreamReader {
public:
    ~SceneStreamReader() { if (f_) std::fclose(f_); }
    // False with error() set when the file cannot be opened or was written with other struct layouts.
    bool open(const std::string& path);
    // Reads the header of the next record. False at the end of the file (or at a truncated record).
    bool next(StreamRecordHeader& h);
    // After next(): read the payload of a 'FRAM' / 'RAM ' / 'END ' record, or skip it.
    bool read_frame(StreamFrameMeta& meta, SceneFrame& frame);
    bool read_ram(uint64_t& sequence, std::vector<uint8_t>& ram);
    bool read_end(StreamEnd& end);
    bool skip();
    const std::string& error() const { return error_; }
private:
    std::FILE* f_ = nullptr;
    StreamRecordHeader cur_;
    std::string error_;
    uint32_t version_ = kStreamVersion;
    bool legacy_objects_ = false;      // SceneObject records of the size before the keyframe-morph fields
};

} // namespace gdl::scene
