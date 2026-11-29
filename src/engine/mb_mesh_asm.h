/* MB renderer, mesh drawing: the hand-written assembly mesh path (0x800C1508 .. 0x800C3EDC).
 *
 * The three routines whose addresses 0x800B00AC stores at 0x80157E80 / 0x80157E7C / 0x80157E78 (see mb_psys README, "The
 * assembly mesh path"): the polygon clipper and the two stream walkers.  All three take the mesh context
 * (G_MESH_CTX, 0x80208770) in a0 and nothing else; the private register convention is between the fragments of one routine.
 * This header declares them for the callers in this tree (mb_draw_clip.c reaches the clipper through G_MESH_CLIPPER).
 * mb_mesh_asm_clip.c owns the clipper; mb_mesh_asm_walk.c owns the walkers. */
#ifndef GDL_MB_MESH_ASM_H
#define GDL_MB_MESH_ASM_H
#include "mb_draw.h"

typedef struct MBAsmClipFragmentRegs {
    uint64_t gpr[32];
    uint64_t fpr[32];
    uint32_t fcc;
    uint32_t fcr31;
} MBAsmClipFragmentRegs;
void MBMeshAsmClipBuildThenEdgeEntry(MBAsmClipFragmentRegs *regs); /* 0x800C1858 */
void MBMeshAsmClipEdgeDispatchEntry(MBAsmClipFragmentRegs *regs);   /* 0x800C18EC */
void MBMeshAsmClipFinishPendingEntry(MBAsmClipFragmentRegs *regs);  /* 0x800C1A18 */

typedef struct MBAsmFifoRoomEntryRegs {
    uint64_t gpr[32];
    uint64_t fpr[32];
    uint64_t hi, lo;
} MBAsmFifoRoomEntryRegs;
void MBMeshAsmFifoMakeRoomEntry(MBAsmFifoRoomEntryRegs *regs); /* 0x800C2970 */

/* mb_mesh_asm_clip.c */
void MBMeshAsmClipTri(MBMeshCtx *c);       /* 0x800C1AC0: clips the triangle of the last three ring vertices against the planes in c->outside and writes the packet */

/* The two registers the original clipper reads that nobody gives it (it is entered by jalr through G_MESH_CLIPPER): they decide
 * words that nothing reads again (a scratch vertex record's W, the near bit of a new vertex's outcode), so the game does not
 * depend on them; the equivalence test passes the original's values to check those words too. */
typedef struct MBAsmClipRegs {
    float f5;          /* FP register f5 at the entry: stored into ring+0x11C when no plane produced a vertex */
    uint32_t fcc3;     /* FP condition code 3 at the entry (0 or 1): outcode bit 0 of the new vertices */
} MBAsmClipRegs;
void MBMeshAsmClipTriRegs(MBMeshCtx *c, const MBAsmClipRegs *in);

/* mb_mesh_asm_walk.c (declared here for the walkers' callers; the addresses are those of the wave 1b findings) */
void MBMeshRunType7Asm(MBMeshCtx *c);      /* 0x800C2A08 */
void MBMeshRunType7AsmClip(MBMeshCtx *c);  /* 0x800C3718 */
void MBMeshRunType7AsmRegs(MBMeshCtx *c, uint32_t a1, uint32_t a2, uint32_t a3);      /* 0x800C2A08 with the registers its caller did not set */
void MBMeshRunType7AsmClipRegs(MBMeshCtx *c, uint32_t a1, uint32_t a2, uint32_t a3);  /* 0x800C3718 with a1 .. a3 */

#endif
