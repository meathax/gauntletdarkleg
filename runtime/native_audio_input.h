#ifndef GDL_NATIVE_AUDIO_INPUT_H
#define GDL_NATIVE_AUDIO_INPUT_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif

/* Called after the native DCS consumes the matching mailbox reply. Status is
 * the driver's completed-command status (1), and the mailbox reply is
 * acknowledged before the callback, preserving the original host order. */
typedef void (*gdl_native_dcs_completion)(uint16_t status, uint16_t reply,
                                          void *opaque);

/* Submit original 16-bit command words to the real DCS mailbox.
 * There is deliberately no guest-code fallback. */
bool gdl_native_dcs_submit(const uint16_t *words, size_t count,
                           gdl_native_dcs_completion completion, void *opaque);
bool gdl_native_dcs_control(uint16_t *value);
bool gdl_native_dcs_reset(bool asserted);

/* Read a final, active-high MAME IOASIC input port. Each call is a distinct
 * observable host-input event; callers that sample three times retain three
 * snapshots, including callback side effects. */
bool gdl_native_ioasic_input(unsigned port, uint32_t *value);

#ifdef __cplusplus
}
#endif

#endif
