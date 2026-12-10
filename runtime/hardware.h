#ifndef GDL_HARDWARE_H
#define GDL_HARDWARE_H
#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#include "native_audio_input.h"
#ifdef __cplusplus
extern "C" {
#endif
/* Bus ticks are 100 MHz Vegas system-bus ticks, never display frames. */
void gdl_hardware_reset(void);
/* Import a 512-byte LE Nile register capture. Restores routed pending sources
 * and timer counters; UART, PCI peripherals, and unrouted pending sources are
 * not captured. Rejected input leaves the existing register/timer state intact. */
bool gdl_hardware_load_nile_registers(const uint8_t *bytes, size_t length);
/* Only a source-verified idle capture is supported; active serial timer phase
 * is not present in this format. Import before the matching Nile IRQ state. */
bool gdl_hardware_load_uart_state(const uint8_t *bytes, size_t length);
void gdl_hardware_advance(uint64_t bus_ticks);
/* Checked form stops on a real device execution failure. Legacy void form
 * throws std::runtime_error on failure and must not be used by C-only callers
 * that cannot unwind. Native Machine uses this checked form. */
bool gdl_hardware_advance_checked(uint64_t bus_ticks);
/* Maximum additional ticks strictly before any possible device event. This is
 * relative to the logical current bus time, including deferred quiet ticks.
 * Zero means use the ordinary instruction/device interleave. */
uint64_t gdl_hardware_quiet_bus_ticks(void);
uint8_t gdl_hardware_irq_lines(void);
void gdl_hardware_pci_irq(unsigned pin, bool asserted);
bool gdl_hardware_read(uint32_t physical, unsigned size, uint64_t *value);
bool gdl_hardware_write(uint32_t physical, unsigned size, uint64_t value);
bool gdl_hardware_attach_disk(const char *path, uint8_t *ram, size_t ram_bytes);
/* Explicit CHS variant also permits small, non-game synthetic bus fixtures. */
bool gdl_hardware_attach_disk_geometry(const char *path, uint8_t *ram, size_t ram_bytes,
    uint32_t cylinders, uint32_t heads, uint32_t sectors);
bool gdl_hardware_load_disk_overlay(const char *path);
bool gdl_hardware_discard_disk_overlay(void); /* New Game: the disk as shipped (no saved heroes or high scores) */
bool gdl_hardware_save_disk_overlay(const char *path);
void gdl_hardware_detach_disk(void);
void gdl_hardware_finish_video(void);
void gdl_hardware_set_party_video(int on);
void gdl_hardware_set_dma_write_callback(void (*callback)(uint32_t,size_t,void*), void *opaque);
enum {
    GDL_RESET_IOASIC=0, GDL_RESET_AUDIO=1, GDL_RESET_ETHERNET=2,
    GDL_RESET_WATCHDOG_SYSTEM=3, GDL_NVRAM_SIZE=0x8000
};
/* CPU cycles charged by RTC register reads are separate from bus tick advance.
 * Callbacks persist across board/disk resets; clear before destroying opaque. */
void gdl_hardware_set_cpu_wait_callback(void (*callback)(uint32_t,void*), void *opaque);
/* Materialize derived main-CPU state before hardware can call back into its
 * owner. The observer must not advance time. Clear before destroying opaque. */
void gdl_hardware_set_cpu_observe_callback(void (*callback)(void*),void *opaque);
/* Reports asserted levels; registration reports the current four line levels. */
void gdl_hardware_set_reset_callback(void (*callback)(unsigned,bool,void*), void *opaque);
/* Explicit deterministic RTC, weekday 1=Sunday through 7=Saturday. Also seeds
 * PIC2's fixed base date; advancing hardware does not advance that PIC date. */
bool gdl_hardware_set_rtc(unsigned year, unsigned month, unsigned day,
    unsigned weekday, unsigned hour, unsigned minute, unsigned second);
/* Captured M48T37 counters, SRAM/latches and fractional second phase.
 * Import before guest execution; PIC2 retains its independent date seed. */
bool gdl_hardware_load_rtc_state(const uint8_t *bytes, size_t length);
/* Exactly 32768 bytes. Loading preserves the explicit RTC clock counters. */
bool gdl_hardware_load_nvram(const uint8_t *bytes, size_t length);
bool gdl_hardware_copy_nvram(uint8_t *bytes, size_t length);
/* Pre-execution PIC/IOASIC profile replacement resets protocol/register state.
 * Serial is exactly 16 encoded bytes; PIC NVRAM is a separate 256-byte image.
 * Default profile uses the captured pinned-MAME serial, not host randomness. */
bool gdl_hardware_load_pic_seed(const uint8_t *serial, size_t serial_length,
    const uint8_t *nvram, size_t nvram_length);
bool gdl_hardware_load_pic_nvram(const uint8_t *bytes, size_t length);
bool gdl_hardware_copy_pic_nvram(uint8_t *bytes, size_t length);
bool gdl_hardware_copy_pic_serial(uint8_t *bytes, size_t length);
/* Final bus values for DIPS/SYSTEM/IN1/IN2. Null restores documented GDL defaults.
 * Clear before destroying opaque. Joystick CUSTOM inversion belongs to caller. */
void gdl_hardware_set_ioasic_input_callback(uint32_t (*callback)(unsigned,void*), void *opaque);
/* Four raw active-high 8WAY_P1..P4 port words, including P2/P4 high-byte lanes.
 * Needed for SIO fight/magic/turbo fields alongside 49-way IOASIC axis ports. */
bool gdl_hardware_set_sio_8way_inputs(const uint16_t *ports, size_t count);
/* Optional read-time provider for the same four SIO words. Called only at an
 * actual SIO input read; must not advance time or access the board recursively.
 * Null retains the last latched ports. Clear before destroying opaque. */
void gdl_hardware_set_sio_input_callback(uint16_t (*callback)(unsigned,void*),void *opaque);
/* Explicit original 32768-byte vegassio.bin. Caller bytes are copied; failed
 * validation preserves an existing attachment. Load after disk/board reset. */
bool gdl_hardware_attach_dcs_rom(const uint8_t *bytes, size_t length);
// Boot EPROM image (gauntdl.bin, 512 KiB), readable at physical 0x1fc00000 as on
// the board. The game reads its version string from it in the operator menu.
bool gdl_hardware_attach_boot_rom(const uint8_t* bytes,size_t length);
void gdl_hardware_detach_dcs(void);
/* Original interleaved channel0/channel1 samples; Vegas swaps these to R/L.
 * Frequency is hz_numerator/hz_denominator. Samples live for the callback.
 * Null explicitly stops at the first real PCM buffer; it never fakes silence.
 * Clear before destroying opaque, independently of disk detachment. */
void gdl_hardware_set_dcs_pcm_callback(void (*callback)(const int16_t*,size_t,
    uint32_t hz_numerator,uint32_t hz_denominator,void*),void *opaque);
/* Music/voice stems (docs/audio/STEMS.md). roles: one byte per shadow board (gdl::StemRole values 1 = music, 2 = voice,
 * 0 = identity and 3 = rest are for self-tests); count 0 removes the shadows. Takes effect at the next DCS call and can be
 * changed at any time. While shadows exist the stem callback replaces the PCM callback: the unchanged mix (what the PCM
 * callback and audio.gdlpcm see) plus one block per stem, equal frame counts. Clear before destroying opaque. */
void gdl_hardware_set_dcs_stems(const uint8_t *roles,unsigned count);
void gdl_hardware_set_dcs_stem_callback(void (*callback)(const int16_t*,const int16_t* const*,unsigned,size_t,
    uint32_t hz_numerator,uint32_t hz_denominator,void*),void *opaque);
/* Shadow count now running and the lock-step failures so far (a failure removes the shadows). */
unsigned gdl_hardware_dcs_stem_state(uint64_t *blocks,uint64_t *desyncs,double *shadow_seconds,uint64_t *fifo_overflow);
/* Optional diagnostic instruction observer. Uses the DSP's existing trace
 * hook, which disables instruction folding while bound. It must not advance
 * time or mutate the board. Clear before destroying opaque. */
void gdl_hardware_set_dcs_instruction_callback(void (*callback)(uint16_t,uint32_t,void*),void *opaque);
/* Copy all 16384 mapped DSP program words in 32-bit containers. Unmapped
 * locations retain the actual open-bus value. Destination count is in words. */
bool gdl_hardware_copy_dcs_program(uint32_t *words,size_t count);
/* Only actual configured GPU scanout frames. Pixels are contiguous native
 * little-endian RGBA words, valid during the callback. Presentation must not
 * advance guest time. Clear the callback before destroying its opaque state. */
void gdl_hardware_set_frame_callback(void (*callback)(const uint32_t *rgba,
    uint32_t width,uint32_t height,uint64_t sequence,uint64_t bus_ticks,
    uint64_t refresh_attoseconds,void*),void *opaque);
/* Optional companion of the frame callback for frames the producer does not keep
 * (GPU renderer scanouts): called instead of it with rgba_vector pointing to the
 * frame's std::vector<uint32_t> (empty: GPU-resident, no pixels). The consumer may
 * swap that vector with one of its own (no copy); whatever it leaves there is
 * reused by the producer for a later frame. Other frames still use the frame
 * callback. Clear before destroying opaque. */
void gdl_hardware_set_frame_take_callback(void (*callback)(void *rgba_vector,
    uint32_t width,uint32_t height,uint64_t sequence,uint64_t bus_ticks,
    uint64_t refresh_attoseconds,void*),void *opaque);
/* Diagnostic-only direct GPU interrupt state. The pinned Vegas wiring leaves
 * this pin unconnected; vblank reaches Nile through the genuine SIO route. */
bool gdl_hardware_video_pci_irq(void);
/* Host graphics options; call only from the simulation owner. Pending pixels
 * finish before a new worker count or texture filter is applied. */
bool gdl_hardware_set_render_options(unsigned workers,unsigned anisotropy);
typedef struct {
    uint64_t bus_ticks,frames,draws,swaps,packets,refresh_attoseconds;
    uint64_t invalid_reads,invalid_writes,ignored_fifo_writes;
    uint32_t status,init_enable,width,height,fifo_pointer,fifo_depth,fifo_holes;
    uint32_t pci_words,memory_words,swaps_pending;
    bool busy,vblank,pci_irq,stalled,timing_configured;
} gdl_video_diagnostics;
bool gdl_hardware_video_diagnostics(gdl_video_diagnostics *state);
unsigned gdl_hardware_uart_read_output(char *buffer, unsigned capacity);
const char *gdl_hardware_last_error(void);
/* True when the last failed gdl_hardware_read/gdl_hardware_write addressed
 * physical space that no VRC5074 SDRAM, chip-select or PCI window and not the
 * boot ROM decodes. MAME 0.289 leaves that space unmapped: reads return 0 and
 * writes are ignored, no bus error. */
bool gdl_hardware_last_access_unmapped(void);
#ifdef __cplusplus
}
#endif
#endif

