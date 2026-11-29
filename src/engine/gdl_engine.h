/* "MB" renderer (0x800A0C68 .. 0x800C4000): views, culling, draw submission.
 * Names follow docs/render_pipeline*.md. */
#ifndef GDL_ENGINE_H
#define GDL_ENGINE_H
#include <stdint.h>
#include "gdl_guest.h"
#include "gdl_structs.h"

/* Store to a write-only hardware register (KSEG1 address), e.g. the keep-alive byte 0xA4207000 that the
 * model loaders write.  Provided by the build that links this code: tools/decomp_verify models the
 * registers it knows (log of the stores) and treats any other address as a fault. */
void gdl_hw_write8(gaddr addr, uint8_t value);
void gdl_hw_write16(gaddr addr, uint16_t value);
void gdl_hw_write32(gaddr addr, uint32_t value);
void gdl_hw_write64(gaddr addr, uint64_t value);
uint8_t gdl_hw_read8(gaddr addr); /* a byte load from hardware memory (the NVRAM; decomp_verify models it, agent dc_passport) */
uint16_t gdl_hw_read16(gaddr addr);
uint32_t gdl_hw_read32(gaddr addr);

/* Globals (guest addresses). */
#define G_MB_CUR_VIEW 0x8021D1F4u   /* gaddr: MBView being set up or drawn */
#define G_MB_CLIP_FLAGS 0x80244F14u /* u32: clip planes the last culled sphere straddles */

/* Clip flag bits written to G_MB_CLIP_FLAGS. */
#define MB_CLIP_NEAR 0x01
#define MB_CLIP_LEFT 0x04
#define MB_CLIP_RIGHT 0x02
#define MB_CLIP_TOP 0x08
#define MB_CLIP_BOTTOM 0x10

/* Return codes of MBFrustumCullSphere: 0 = at least partly visible. */
#define MB_CULL_VISIBLE 0
#define MB_CULL_BEHIND 2
#define MB_CULL_LEFT 3
#define MB_CULL_RIGHT 4
#define MB_CULL_BOTTOM 5
#define MB_CULL_TOP 6

int32_t MBFrustumCullSphere(float x, float y, float z, float radius); /* 0x800A47F0 */
int32_t MBSphereInView(const float *world_pos, float radius);         /* 0x800A48F0 */
void MBProjectOffset(const float *pos, const float *offset, int16_t *out_xy); /* 0x800C8658 */
int32_t MBObjectCull(const MBObjectDef *object, const float *matrix); /* 0x800A4794 */
void MBViewComputeProjection(float hfov, float vfov);                 /* 0x800AA794 */
void MBSetFov(float fov);                                             /* 0x800AA938 */

#endif
