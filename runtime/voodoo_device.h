#include "state_archive.h"
// SPDX-License-Identifier: BSD-3-Clause
// Clocked Voodoo2 boundary for the original Vegas program. Device operations
// derive from MAME 0.289 (Aaron Giles); host presentation never advances time.
#pragma once
#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <vector>

namespace gdl::graphics {
// Set by the host while the simulation runs ahead of real time (fast boot, fast loading: main.cpp host_poll). The GPU
// renderer is then asked for one scanout image in four: at that speed nobody can follow every image, and the simulation
// otherwise waits for the renderer's frame queue (two thirds of a fast-forwarded level load). No effect on the machine.
inline std::atomic<bool> scanout_run_ahead{false};
class VoodooRaster;
class VoodooDevice {
public:
    struct Frame {
        uint32_t width=0,height=0;
        uint64_t sequence=0,bus_ticks=0,refresh_attoseconds=0;
        // Little-endian host bytes R,G,B,A, contiguous rows, alpha always255.
        std::vector<uint32_t> rgba;
    };
    struct Callbacks {
        std::function<void(uint32_t)> cpu_wait;
        std::function<void(bool)> vblank;
        std::function<void(bool)> pci_irq;
        std::function<void(const Frame&)> frame;
        // Optional, called instead of frame for frames whose pixels the device does not keep (GPU
        // renderer frames): the callee may swap rgba with a buffer of its own, which the device then
        // reuses for a later frame. frame must still be set (it enables frame delivery).
        std::function<void(Frame&)> frame_owned;
    };
    struct Diagnostics {
        uint64_t bus_ticks=0,frames=0,draws=0,swaps=0,packets=0;
        uint64_t invalid_reads=0,invalid_writes=0,ignored_fifo_writes=0;
        uint64_t ignored_initialization_writes=0;
        uint64_t refresh_attoseconds=0;
        uint32_t status=0,init_enable=0,width=0,height=0;
        uint32_t fifo_pointer=0,fifo_depth=0,fifo_holes=0;
        uint32_t pci_words=0,memory_words=0,swaps_pending=0;
        bool busy=false,vblank=false,pci_irq=false,stalled=false,timing_configured=false;
    };

    explicit VoodooDevice(Callbacks callbacks={});
    ~VoodooDevice();
    VoodooDevice(const VoodooDevice&)=delete;
    VoodooDevice& operator=(const VoodooDevice&)=delete;
    void set_callbacks(Callbacks callbacks);
    // Complete board power-on reset; source fbiInit0 software resets are
    // narrower and are handled by write(). Callback registrations persist.
    void reset();
    // 100MHz Vegas bus ticks. GPU operations use the pinned90MHz clock;
    // blanking and scanout use the original programmed screen timings.
    void advance(uint64_t bus_ticks);
    uint64_t quiet_bus_ticks() const noexcept;
    // Increments whenever any input to quiet_bus_ticks()/next_event() changes.
    uint32_t event_generation() const noexcept;
    // Isolated reference harness only: observe exact sub-bus GPU deadlines.
    // The production Vegas integration always uses advance(bus_ticks).
    void advance_attoseconds(uint64_t attoseconds);
    // Aligned little-endian32-bit accesses relative to the16MiB PCI BAR.
    // Halfword lane masks are honored by LFB; register/texture behavior is
    // the source device's behavior, including its ignored lane masks.
    uint32_t read(uint32_t byte_offset,uint32_t mask=0xffffffffu);
    void write(uint32_t byte_offset,uint32_t value,uint32_t mask=0xffffffffu);
    void set_init_enable(uint32_t value,uint32_t mask=0xffffffffu);
    uint32_t init_enable() const;
    bool stalled() const;
    // Called by the owner after a PCI write stalls. Advance every board
    // device through the existing CPU wait callback, then recheck stalled().
    uint32_t cpu_cycles_until_progress() const;
    Diagnostics diagnostic_state() const;
    // Diagnostic pixel/state access only; this does not advance device time.
    VoodooRaster& raster();
    const VoodooRaster& raster() const;
    void state(gdl::StateArchive& ar);
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
public:
    // Drains and joins the live GPU renderer thread. main() calls it before returning: the renderer is owned
    // by a function-local static, and draining it from static destruction raced already-destroyed statics and
    // the CRT exit lock (heap corruption, access violations, a 20 s hang). No device operation may follow.
    static void stop_live_renderer();
    // Online party: the pixel statistics registers the game reads must hold the same values on every PC, whatever
    // renderer each one chose. A GPU renderer then keeps the exact (software depth/alpha test) counts even when
    // its setting is "fast"; the software renderer always has them. Off: the configured mode again.
    void set_party_statistics(bool on);
};
} // namespace gdl::graphics
