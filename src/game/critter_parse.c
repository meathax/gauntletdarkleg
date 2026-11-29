/* Module "critter" (0x80092FA4 .. 0x8009C044), round 3, part 1: the critter header (the chunks of a critter file)
 * and the real-time movie header, which uses the same resource directory.  See critter.h. */
#include "gdl_fp.h"
#include "game/critter.h"
#include "math/gdl_math.h"

#define U32(a) GVAR(uint32_t, a)
#define I16(a) GVAR(int16_t, a)

/* 0x80092FA4  Bind the resource directory of the critter file `file` into the header (once: header +0 is the
 * "parsed" flag), take its chunks (count at +0x?0, table at +0x?4: TYPE +0x10, DESC +0x18, ADDA +0x20, MOVE +0x28,
 * PTRN +0x30, NODE +0x38, DAMG +0x40, SFXX +0x48), then (every call) clear the loaded-animation word of every
 * node description, the instance list of every type, and chain each ADDA entry (animation added to a type; its
 * type index is the first halfword) at the end of the list of its type.  A file without types is fatal; an
 * entry whose type index is above the type count is reported and skipped (the original compares signed). */
void CritterHeaderParse(gaddr header, gaddr file)
{
    GDL_SAVED_OWN(0x000F0000u); /* raw SW/LW: s0 s1 s2 s3 (saved_width_own.py) */
    int32_t i;

    if (U32(header + CHD_PARSED) == 0) {
        gaddr dir = header + CHD_DIR;

        ResDirBind(dir, file);
        U32(header + CHD_SFXX_PTR) = ResDirGet(dir, CHK_SFXX, header + CHD_SFXX_COUNT);
        U32(header + CHD_DAMG_PTR) = ResDirGet(dir, CHK_DAMG, header + CHD_DAMG_COUNT);
        U32(header + CHD_MOVE_PTR) = ResDirGet(dir, CHK_MOVE, header + CHD_MOVE_COUNT);
        U32(header + CHD_PTRN_PTR) = ResDirGet(dir, CHK_PTRN, header + CHD_PTRN_COUNT);
        U32(header + CHD_NODE_PTR) = ResDirGet(dir, CHK_NODE, header + CHD_NODE_COUNT);
        U32(header + CHD_DESC_PTR) = ResDirGet(dir, CHK_DESC, header + CHD_DESC_COUNT);
        U32(header + CHD_TYPE_PTR) = ResDirGet(dir, CHK_TYPE, header + CHD_TYPE_COUNT);
        U32(header + CHD_ADDA_PTR) = ResDirGet(dir, CHK_ADDA, header + CHD_ADDA_COUNT);
        if (U32(header + CHD_TYPE_PTR) == 0)
            gdl_call_i4(FN_FATAL_ERROR_CRT, STR_CRT_NO_TYPES, 0, 0, 0);
        U32(header + CHD_PARSED) = 1;
    }
    for (i = 0; i < (int32_t)U32(header + CHD_DESC_COUNT); i++)
        I16(U32(header + CHD_DESC_PTR) + (uint32_t)i * 0x24u + 0x1Au) = -1;
    for (i = 0; i < (int32_t)U32(header + CHD_TYPE_COUNT); i++)
        U32(U32(header + CHD_TYPE_PTR) + (uint32_t)i * CTY_SIZE + CTY_ADDA_HEAD) = 0;
    for (i = 0; i < (int32_t)U32(header + CHD_ADDA_COUNT); i++) {
        gaddr e = U32(header + CHD_ADDA_PTR) + (uint32_t)i * 0x28u;
        int32_t t = I16(e);

        if ((int32_t)U32(header + CHD_TYPE_COUNT) < t) {
            gdl_call_i4(FN_DEBUG_PRINTF_CRT, STR_CRT_ADDA_BAD, (uint32_t)t, U32(header + CHD_TYPE_COUNT), 0);
        } else {
            gaddr type = U32(header + CHD_TYPE_PTR) + (uint32_t)t * CTY_SIZE;
            gaddr cur = U32(type + CTY_ADDA_HEAD);

            if (cur == 0) {
                U32(type + CTY_ADDA_HEAD) = e;
            } else {
                while (U32(cur + 0x24u) != 0)
                    cur = U32(cur + 0x24u);
                U32(cur + 0x24u) = e;
            }
        }
    }
}

/* 0x8009BF88  The real-time movie header (RTMovie, see rt_movie.h): once, bind the directory of `data` at
 * movie +0xC and take the ANIM (+0x20 count, +0x24 table), PROP (+0x2C/+0x30), CAMS (+0x34/+0x38), WRLD
 * (+0x3C/+0x40) and TEXM (+0x44/+0x48) chunks; +0 = 1. */
void RTMovieParse(gaddr movie, gaddr data)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    if (U32(movie) == 0) {
        gaddr dir = movie + 0xCu;

        ResDirBind(dir, data);
        U32(movie + 0x24u) = ResDirGet(dir, CHK_ANIM, movie + 0x20u);
        U32(movie + 0x30u) = ResDirGet(dir, CHK_PROP, movie + 0x2Cu);
        U32(movie + 0x38u) = ResDirGet(dir, CHK_CAMS, movie + 0x34u);
        U32(movie + 0x40u) = ResDirGet(dir, CHK_WRLD, movie + 0x3Cu);
        U32(movie + 0x48u) = ResDirGet(dir, CHK_TEXM, movie + 0x44u);
        U32(movie) = 1;
    }
}
