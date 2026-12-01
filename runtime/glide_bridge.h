// SPDX-License-Identifier: BSD-3-Clause
// Voodoo 2 command capture for the statically recompiled GDL program.
// Packet/register definitions follow MAME 0.289, copyright Aaron Giles.
// This interface decodes and records commands. It does not implement device
// timing, status readback, FIFO consumption, rasterization, or guest API returns.
#pragma once
#include <array>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <memory>
#include <string>
#include <variant>
#include <vector>

namespace gdl::glide {
// Dense identifier of RegisterInfo::handler, filled once when the register table is built so
// register dispatch switches on an integer instead of comparing handler names.
enum class RegisterHandler : uint8_t {
    invalid, unimplemented, passive, fpassive_4, fpassive_12,
    starts, startt, dsdx, dtdx, dsdy, dtdy, fstarts, fstartt, fdsdx, fdtdx, fdsdy, fdtdy,
    startw, dwdx, dwdy, fstartw, fdwdx, fdwdy,
    triangle, fastfill, begin_tri, draw_tri, texture, palette, fogtable, sargb, nop, swapbuffer,
    fbiinit, fbiinit5_7, intrctrl, userintr, video2, clut, dac, cmdfifo, cmdfifoptr, cmdfifodepth, cmdfifoholes,
    other
};
struct RegisterInfo {
    const char* name = "reserved";
    const char* handler = "invalid";
    uint32_t mask = 0;
    uint8_t chips = 0;
    bool writable = false;
    bool fifo = false;
    RegisterHandler id = RegisterHandler::invalid;
};
const RegisterInfo& register_info(uint16_t byte_offset);

struct RegisterWrite {
    uint16_t encoded_target = 0; // FIFO register number, including chip bits
    uint16_t byte_offset = 0;
    uint8_t chips = 0;          // available chips AND register's allowed chips
    uint32_t raw_value = 0;
    uint32_t value = 0;         // reference register mask applied
};
enum class MemorySpace : uint8_t { linear_framebuffer=0, lfb_pipeline=2, texture_port=3 };
struct MemoryWrite {
    MemorySpace space = MemorySpace::linear_framebuffer;
    uint32_t address = 0;       // byte address in selected Voodoo port
    std::vector<uint32_t> words;
};
// IEEE-754 bit patterns are retained, including NaNs and signed zero.
// This is Voodoo setup data, not the game's 60-byte GrVertex layout.
struct Vertex {
    enum Field : size_t { x,y,r,g,b,a,z,wb,w0,s0,t0,w1,s1,t1,count };
    std::array<uint32_t,count> bits{};
    uint16_t known = 0;
    float value(Field field) const;
};
struct VertexBatch {
    uint32_t setup_mode = 0;
    uint8_t command = 0;       // 0 independent triples, 1 start, 2 continue
    std::vector<Vertex> vertices;
};
struct Control {
    enum class Kind { nop, jump_local } kind = Kind::nop;
    uint32_t target = 0;
};
using Operation = std::variant<RegisterWrite, MemoryWrite, VertexBatch, Control>;
struct Packet {
    uint32_t address = 0;      // byte address of packet in FIFO address space
    uint32_t header = 0;
    std::vector<uint32_t> raw_words; // includes dummy words, retained for replay
    std::vector<Operation> operations;
};
struct Limits {
    size_t max_packet_words = 65536;
    uint8_t available_chips = 7; // FBI + two texture units
};
struct DecodeResult {
    enum class Status { complete, need_more, rejected } status = Status::need_more;
    size_t words_needed = 1;
    std::string error;
    std::shared_ptr<const Packet> packet;
};
struct DecodeStatus {
    DecodeResult::Status status = DecodeResult::Status::need_more;
    size_t words_needed = 1;
    std::string error;
};
class Decoder {
public:
    explicit Decoder(Limits limits = {});
    DecodeResult decode(const uint32_t* words, size_t count, uint32_t address=0) const;
    DecodeResult decode(const std::vector<uint32_t>& words, uint32_t address=0) const {
        return decode(words.data(),words.size(),address);
    }
    // Decode into caller-owned scratch storage. Only a complete status makes
    // the output valid; the next call may overwrite it. The ordinary decode
    // API above continues to return independent immutable shared snapshots.
    // Input words must not alias storage owned by the output Packet.
    DecodeStatus decode_into(Packet&, const uint32_t* words, size_t count, uint32_t address=0) const;
    // As decode_into, but a memory-write (type 5) packet records no payload copy in the
    // output (raw_words keeps only the header and destination words, the MemoryWrite word
    // list stays empty) and only words[0..1] of such a packet are read. Validation and
    // every error are identical. For callers that stream the payload from its source.
    DecodeStatus decode_into_header_only_payload(Packet&, const uint32_t* words, size_t count, uint32_t address=0) const;
    // Status, words_needed and error identical to decode_into, without building any
    // output. For packet types 0, 1, 2 and 4 only words[0] is read and for type 5 only
    // words[0..1] (register payload values are never validated); `count` is the
    // number of words available in the stream. Type 3 is decoded in full.
    DecodeStatus validate_without_payload(const uint32_t* words, size_t count, uint32_t address=0) const;
private:
    enum class Output { full, header_only_payload, validate_only };
    DecodeResult decode_impl(const uint32_t* words, size_t count, uint32_t address, Packet*, Output mode=Output::full) const;
    Limits limits_;
};

// Shadow of the masked input register writes, not an emulated readback image.
// Unknown initial state stays explicitly unknown. Side-effect transformations
// and texture address swizzling belong to the renderer/device implementation.
struct RegisterValue { uint32_t bits=0; bool known=false; };
struct StateSnapshot {
    std::array<std::array<RegisterValue,256>,3> chips{};
    uint64_t revision=0, texture_epoch=0;
};
struct DrawSnapshot {
    std::array<Vertex,3> vertices{};
    uint32_t setup_mode=0;
    uint64_t vertex_count=0; // preserves strip parity for culling
    std::shared_ptr<const StateSnapshot> state;
    size_t operation_index=0;
};
struct Record {
    uint64_t sequence=0, guest_cycles=0;
    uint32_t guest_pc=0;
    std::shared_ptr<const Packet> packet;
    std::vector<DrawSnapshot> draws;
    std::shared_ptr<const StateSnapshot> state_after;
};
struct FrameSnapshot {
    uint64_t index=0, guest_cycles=0;
    uint32_t swap_command=0;
    std::vector<std::shared_ptr<const Record>> records;
    std::shared_ptr<const StateSnapshot> state;
};
struct CaptureLimits {
    size_t max_records_per_frame=65536;
    size_t max_words_per_frame=4*1024*1024;
    size_t max_completed_frames=3;
};
class Capture {
public:
    explicit Capture(CaptureLimits limits = {});
    // Records complete decoded packets atomically with respect to bound errors.
    // No hardware queue is advanced and no backend completion is implied.
    bool record(const DecodeResult&, uint32_t guest_pc, uint64_t guest_cycles);
    const std::string& error() const { return error_; }
    std::shared_ptr<const FrameSnapshot> take_frame();
    std::shared_ptr<const StateSnapshot> state() const;
    size_t pending_records() const { return records_.size(); }
    size_t completed_frames() const { return frames_.size(); }
private:
    void write_shadow(const RegisterWrite&);
    Vertex register_vertex() const;
    void append_vertex(const Vertex&,bool start,uint32_t mode,size_t op,Record&);
    CaptureLimits limits_;
    StateSnapshot state_;
    mutable std::shared_ptr<const StateSnapshot> cached_state_;
    std::array<Vertex,3> strip_{};
    uint64_t strip_count_=0, sequence_=0, frame_index_=0;
    size_t words_in_frame_=0;
    std::vector<std::shared_ptr<const Record>> records_;
    std::deque<std::shared_ptr<const FrameSnapshot>> frames_;
    std::string error_;
};
} // namespace gdl::glide
