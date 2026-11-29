/* Module "demo_record", part 3 (0x8008FD60, 0x800906C8, 0x80091CDC): the player records of a demo.  See demo_record.h.
 *
 * DemoPrintPlayer writes one player record (the 0x964-byte record at 0x8021E3F0 + 0x964 * n) as text, DemoReadPlayer reads it
 * back, DemoRestorePlayers puts the four players saved by DemoSaveState back into the game.  The first two are long runs
 * of fprintf / fscanf calls: floats as integers (value * 1,000,000, converted with a truncation), words as they are, the
 * halfwords of the record as halfwords; the formats are the strings at 0x80132900.. (see the comments).  The record's
 * field names are not known (the game never calls them: DemoPrintPlayer / DemoReadPlayer have no callers). */
#include "gdl_fp.h"
#include "gdl_guest.h"
#include "demo_record.h"

#define U32(a) GVAR(uint32_t, (a))
#define I32(a) GVAR(int32_t, (a))
#define U16(a) GVAR(uint16_t, (a))
#define I16(a) GVAR(int16_t, (a))
#define U8(a) GVAR(uint8_t, (a))
#define I8(a) ((int8_t)GVAR(uint8_t, (a)))
#define F32(a) GVAR(float, (a))

#define FN_FPRINTF 0x8011940Cu
#define FN_FSCANF 0x80119494u
#define MEGA 1000000.0f
/* a float as a fixed-point integer (trunc.w.s of value * 1,000,000) and back */
#define FIX(a) ((uint32_t)(int32_t)(F32(a) * MEGA))
#define UNFIX(a) ((float)I32(a) / MEGA)

/* fprintf / fscanf (file, format, n variable arguments): the first two arguments travel in a2 / a3, the rest in the
 * stack words (the frame of the caller carries them) */
static void callv(gaddr fn, uint32_t fmt, uint32_t n, const uint32_t *args)
{
    gdl_guest_regs r = { { U32(G_DEMO_FILE), fmt, n > 0 ? args[0] : 0, n > 1 ? args[1] : 0 } };
    for (uint32_t i = 2; i < n; i++) r.stack[i - 2] = args[i];
    r.stack_words = n > 2 ? n - 2 : 0;
    gdl_guest_call(fn, &r);
}
#define PF(fmt, ...) do { const uint32_t a_[] = { __VA_ARGS__ }; callv(FN_FPRINTF, (fmt), (uint32_t)(sizeof a_ / 4), a_); } while (0)
#define SF(fmt, ...) do { const uint32_t a_[] = { __VA_ARGS__ }; callv(FN_FSCANF, (fmt), (uint32_t)(sizeof a_ / 4), a_); } while (0)
#define SCAN_INC() (I32(G_DEMO_SCAN_COUNT) = I32(G_DEMO_SCAN_COUNT) + 1)

/* 0x8008FD60
 * Write the player record at `p`.  The record is the one DemoSaveState copies; its first words are the player number
 * (+0), the character (+4, +8), the active flag (+0xC8). */
void DemoPrintPlayer(gaddr p)
{
    GDL_SAVED_OWN(0x007F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 (saved_width_own.py) */
    gaddr f = gdl_guest_frame(0x58);
    PF(0x80132900u, U32(p + 0x4), U32(p), U32(p + 0xC8));  /* "%d %d %d\n" */
    PF(0x80132918u, U32(p + 0x8));  /* "%d\n" */
    for (uint32_t i = 0; i < 4; i++) { /* four rows of four values (rows 12 bytes apart) */
        for (uint32_t j = 0; j < 4; j++) I32(f + 0x20 + 4u * j) = (int32_t)(F32(p + 0x10 + 12u * i + 4u * j) * MEGA);
        PF(0x8013291Cu, U32(f + 0x20), U32(f + 0x24), U32(f + 0x28), U32(f + 0x2C));  /* "%d %d %d %d
" */
    }
    PF(0x80132918u, U32(p + 0x40));  /* "%d\n" */
    DemoPrintVec3(GPTR(float, p + 0x44));
    DemoPrintVec3(GPTR(float, p + 0x50));
    DemoPrintVec3(GPTR(float, p + 0xA4));
    DemoPrintVec3(GPTR(float, p + 0xB0));
    PF(0x8013292Cu, U32(p + 0xCC), U32(p + 0x1A8), U32(p + 0x228), U32(p + 0x22C), U32(p + 0x74C));  /* "%d %d %d %d %d\n" */
    PF(0x8013293Cu, FIX(p + 0x754), U32(p + 0x730));  /* "%d %d\n" */
    PF(0x8013291Cu, FIX(p + 0xD4), FIX(p + 0xD8), FIX(p + 0xDC), FIX(p + 0xE0));  /* "%d %d %d %d\n" */
    PF(0x8013291Cu, FIX(p + 0xE4), FIX(p + 0xE8), FIX(p + 0xEC), FIX(p + 0xF0));  /* "%d %d %d %d\n" */
    PF(0x8013292Cu, U32(p + 0xF4), U32(p + 0xF8), U32(p + 0xFC), U32(p + 0x100), U32(p + 0x104));  /* "%d %d %d %d %d\n" */
    for (uint32_t k = 0; k < 10; k++) /* ten records of 16 bytes */
        PF(0x8013291Cu, FIX(p + 0x108 + 16u * k), U32(p + 0x10C + 16u * k), FIX(p + 0x110 + 16u * k), U32(p + 0x114 + 16u * k));  /* "%d %d %d %d
" */
    PF(0x8013291Cu, (uint32_t)I16(p + 0x1AC), (uint32_t)I16(p + 0x1AE), (uint32_t)I16(p + 0x1B0), (uint32_t)I16(p + 0x1B2));  /* "%d %d %d %d\n" */
    PF(0x80132900u, U32(p + 0x1BC), U32(p + 0x1C0), U32(p + 0x1C4));  /* "%d %d %d\n" */
    PF(0x80132944u, FIX(p + 0x1C8), U32(p + 0x1CC), U32(p + 0x1D0), U32(p + 0x1D4), U32(p + 0x1D8), U32(p + 0x1DC));  /* "%d %d %d %d %d %d\n" */
    PF(0x8013291Cu, (uint32_t)I8(p + 0x1F4), (uint32_t)I16(p + 0x1FE), (uint32_t)I16(p + 0x200), (uint32_t)I16(p + 0x202));  /* "%d %d %d %d\n" */
    PF(0x8013293Cu, (uint32_t)I16(p + 0x204), (uint32_t)I16(p + 0x206));  /* "%d %d\n" */
    for (uint32_t k = 0; k < 4; k++) PF(0x80132918u, (uint32_t)I16(p + 0x1F6 + 2u * k));  /* "%d
" */
    PF(0x80132944u, FIX(p + 0x734), FIX(p + 0x738), FIX(p + 0x73C), U32(p + 0x740), U32(p + 0x744), FIX(p + 0x748));  /* "%d %d %d %d %d %d\n" */
    PF(0x80132944u, FIX(p + 0x758), FIX(p + 0x75C), FIX(p + 0x760), U32(p + 0x764), U32(p + 0x768), U32(p + 0x76C));  /* "%d %d %d %d %d %d\n" */
    PF(0x8013293Cu, U32(p + 0x774), U32(p + 0x778));  /* "%d %d\n" */
    for (uint32_t k = 0; k < 9; k++) PF(0x80132918u, U32(p + 0x77C + 4u * k));  /* "%d
" */
    PF(0x80132944u, U32(p + 0x7A0), U32(p + 0x7A4), U32(p + 0x7A8), U32(p + 0x7AC), U32(p + 0x7B0), U32(p + 0x7B4));  /* "%d %d %d %d %d %d\n" */
    PF(0x80132994u, U32(p + 0x7B8));  /* "%08X\n" */
    DemoPrintVec3(GPTR(float, p + 0x7C8));
    DemoPrintVec3(GPTR(float, p + 0x7D4));
    DemoPrintVec3(GPTR(float, p + 0x7E8));
    DemoPrintVec3(GPTR(float, p + 0x7F4));
    DemoPrintVec3(GPTR(float, p + 0x800));
    DemoPrintVec3(GPTR(float, p + 0x80C));
    PF(0x8013292Cu, FIX(p + 0x7E0), FIX(p + 0x7E4), FIX(p + 0x824), FIX(p + 0x828), FIX(p + 0x82C));  /* "%d %d %d %d %d\n" */
    PF(0x8013293Cu, FIX(p + 0x830), FIX(p + 0x834));  /* "%d %d\n" */
    PF(0x8013292Cu, FIX(p + 0x840), FIX(p + 0x844), FIX(p + 0x848), U32(p + 0x84C), FIX(p + 0x858));  /* "%d %d %d %d %d\n" */
    PF(0x80132900u, FIX(p + 0x85C), U32(p + 0x860), U32(p + 0x864));  /* "%d %d %d\n" */
    DemoPrintVec3(GPTR(float, p + 0x868));
    PF(0x8013291Cu, FIX(p + 0x874), U32(p + 0x87C), U32(p + 0x880), U32(p + 0x88C));  /* "%d %d %d %d\n" */
    PF(0x8013293Cu, FIX(p + 0x890), FIX(p + 0x894));  /* "%d %d\n" */
    PF(0x8013291Cu, U32(p + 0x89C), U32(p + 0x8A0), U32(p + 0x8A4), FIX(p + 0x8A8));  /* "%d %d %d %d\n" */
    PF(0x8013291Cu, U32(p + 0x8AC), U32(p + 0x8B0), FIX(p + 0x8B4), FIX(p + 0x8B8));  /* "%d %d %d %d\n" */
    PF(0x8013293Cu, FIX(p + 0x8BC), FIX(p + 0x8C0));  /* "%d %d\n" */
    PF(0x80132900u, U32(p + 0x8C4), U32(p + 0x8C8), U32(p + 0x8CC));  /* "%d %d %d\n" */
    PF(0x8013293Cu, U32(p + 0x8D4), U32(p + 0x8D8));  /* "%d %d\n" */
    DemoPrintVec3(GPTR(float, p + 0x8DC));
    PF(0x8013291Cu, (uint32_t)I16(p + 0x8E8), (uint32_t)I16(p + 0x8EA), (uint32_t)I16(p + 0x8EC), (uint32_t)I16(p + 0x8EE));  /* "%d %d %d %d\n" */
    PF(0x80132944u, (uint32_t)I16(p + 0x8F2), U16(p + 0x8F0), (uint32_t)I16(p + 0x8F4), (uint32_t)I16(p + 0x8F6), (uint32_t)I16(p + 0x8F8), (uint32_t)I16(p + 0x8FA));  /* "%d %d %d %d %d %d\n" */
    PF(0x8013291Cu, U32(p + 0x900), FIX(p + 0x904), U32(p + 0x908), U32(p + 0x90C));  /* "%d %d %d %d\n" */
    for (uint32_t k = 0; k < 5; k++) PF(0x80132918u, U32(p + 0x910 + 4u * k));  /* "%d
" */
    PF(0x8013292Cu, FIX(p + 0x924), FIX(p + 0x928), FIX(p + 0x92C), FIX(p + 0x930), FIX(p + 0x934));  /* "%d %d %d %d %d\n" */
    PF(0x80132918u, U32(p + 0x938));  /* "%d\n" */
    PF(0x8013293Cu, U32(p + 0x940), U32(p + 0x948));  /* "%d %d\n" */
    PF(0x80132900u, U32(p + 0x94C), U32(p + 0x950), U32(p + 0x954));  /* "%d %d %d\n" */
    PF(0x80132900u, U32(p + 0x958), U32(p + 0x95C), U32(p + 0x960));  /* "%d %d %d\n" */
    gdl_guest_frame_release();
}

/* 0x800906C8
 * Read the player record at `p` back (the inverse of DemoPrintPlayer; each fscanf counts once in G_DEMO_SCAN_COUNT, as
 * DemoReadVec3 does).  A demo whose format version (G_DEMO_FORMAT_VER) is below 1100 has no second character number (the
 * second one copies the first) and below 1000 lacks the three numbers at +0x1BC. */
void DemoReadPlayer(gaddr p)
{
    GDL_SAVED_OWN(0x40FF0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 s7 fp (saved_width_own.py) */
    gaddr f = gdl_guest_frame(0x70);
    SF(0x8013290Cu, f + 0x20, p, f + 0x24);  /* "%d %d %d" */
    U32(p + 0x4) = U32(f + 0x20);
    SCAN_INC();
    U32(p + 0xC8) = U32(f + 0x24);
    if (I32(G_DEMO_FORMAT_VER) < 1100) {
        U32(p + 0x8) = U32(p + 0x4);
    } else {
        SF(0x80132958u, f + 0x20);  /* "%d" */
        U32(p + 0x8) = U32(f + 0x20);
    }
    for (uint32_t i = 0; i < 4; i++) { /* four rows of four values */
        SF(0x8013295Cu, f + 0x20, f + 0x24, f + 0x28, f + 0x2C);  /* "%d %d %d %d" */
        SCAN_INC();
        for (uint32_t j = 0; j < 4; j++) F32(p + 0x10 + 12u * i + 4u * j) = UNFIX(f + 0x20 + 4u * j);
    }
    SF(0x80132958u, p + 0x40);  /* "%d" */
    SCAN_INC();
    DemoReadVec3(GPTR(float, p + 0x44));
    DemoReadVec3(GPTR(float, p + 0x50));
    DemoReadVec3(GPTR(float, p + 0xA4));
    DemoReadVec3(GPTR(float, p + 0xB0));
    SF(0x80132968u, f + 0x20, p + 0x1A8, f + 0x24, f + 0x28, p + 0x74C);  /* "%d %d %d %d %d" */
    U32(p + 0xCC) = U32(f + 0x20);
    U32(p + 0x228) = U32(f + 0x24);
    SCAN_INC();
    U32(p + 0x22C) = U32(f + 0x28);
    SF(0x80132978u, f + 0x20, p + 0x730);  /* "%d %d" */
    SCAN_INC();
    F32(p + 0x754) = UNFIX(f + 0x20);
    SF(0x8013295Cu, f + 0x20, f + 0x24, f + 0x28, f + 0x2C);  /* "%d %d %d %d" */
    F32(p + 0xD4) = UNFIX(f + 0x20);
    F32(p + 0xD8) = UNFIX(f + 0x24);
    F32(p + 0xDC) = UNFIX(f + 0x28);
    SCAN_INC();
    F32(p + 0xE0) = UNFIX(f + 0x2C);
    SF(0x8013295Cu, f + 0x20, f + 0x24, f + 0x28, f + 0x2C);  /* "%d %d %d %d" */
    F32(p + 0xE4) = UNFIX(f + 0x20);
    F32(p + 0xE8) = UNFIX(f + 0x24);
    F32(p + 0xEC) = UNFIX(f + 0x28);
    SCAN_INC();
    F32(p + 0xF0) = UNFIX(f + 0x2C);
    SF(0x80132968u, f + 0x20, f + 0x24, f + 0x28, f + 0x2C, f + 0x30);  /* "%d %d %d %d %d" */
    U32(p + 0xF4) = U32(f + 0x20);
    U32(p + 0xF8) = U32(f + 0x24);
    U32(p + 0xFC) = U32(f + 0x28);
    U32(p + 0x100) = U32(f + 0x2C);
    SCAN_INC();
    U32(p + 0x104) = U32(f + 0x30);
    for (uint32_t k = 0; k < 10; k++) { /* ten records of 16 bytes */
        SF(0x8013295Cu, f + 0x20, p + 0x10C + 16u * k, f + 0x24, f + 0x28);  /* "%d %d %d %d" */
        F32(p + 0x108 + 16u * k) = UNFIX(f + 0x20);
        SCAN_INC();
        F32(p + 0x110 + 16u * k) = UNFIX(f + 0x24);
        U32(p + 0x114 + 16u * k) = U32(f + 0x28);
    }
    SF(0x8013299Cu, p + 0x1AC, p + 0x1AE, p + 0x1B0, p + 0x1B2);  /* "%hd %hd %hd %hd" */
    SCAN_INC();
    if (I32(G_DEMO_FORMAT_VER) >= 1000) {
        SF(0x8013290Cu, p + 0x1BC, p + 0x1C0, p + 0x1C4);  /* "%d %d %d" */
        SCAN_INC();
    }
    SF(0x80132980u, f + 0x20, p + 0x1CC, p + 0x1D0, p + 0x1D4, p + 0x1D8, p + 0x1DC);  /* "%d %d %d %d %d %d" */
    SCAN_INC();
    F32(p + 0x1C8) = UNFIX(f + 0x20);
    SF(0x8013295Cu, f + 0x20, f + 0x24, f + 0x28, f + 0x2C);  /* "%d %d %d %d" */
    U8(p + 0x1F4) = (U8(f + 0x20));
    U16(p + 0x1FE) = (U16(f + 0x24));
    U16(p + 0x200) = (U16(f + 0x28));
    SCAN_INC();
    U16(p + 0x202) = (U16(f + 0x2C));
    SF(0x80132978u, f + 0x20, f + 0x24);  /* "%d %d" */
    U16(p + 0x204) = (U16(f + 0x20));
    SCAN_INC();
    U16(p + 0x206) = (U16(f + 0x24));
    for (uint32_t k = 0; k < 4; k++) {
        SF(0x80132958u, f + 0x20);  /* "%d" */
        U16(p + 0x1F6 + 2u * k) = U16(f + 0x20);
        SCAN_INC();
    }
    SF(0x80132980u, f + 0x20, f + 0x24, f + 0x28, f + 0x2C, f + 0x30, f + 0x34);  /* "%d %d %d %d %d %d" */
    F32(p + 0x734) = UNFIX(f + 0x20);
    F32(p + 0x738) = UNFIX(f + 0x24);
    F32(p + 0x73C) = UNFIX(f + 0x28);
    U32(p + 0x740) = U32(f + 0x2C);
    U32(p + 0x744) = U32(f + 0x30);
    SCAN_INC();
    F32(p + 0x748) = UNFIX(f + 0x34);
    SF(0x80132980u, f + 0x20, f + 0x24, f + 0x28, p + 0x764, p + 0x768, p + 0x76C);  /* "%d %d %d %d %d %d" */
    F32(p + 0x758) = UNFIX(f + 0x20);
    F32(p + 0x75C) = UNFIX(f + 0x24);
    SCAN_INC();
    F32(p + 0x760) = UNFIX(f + 0x28);
    SF(0x80132978u, p + 0x774, p + 0x778);  /* "%d %d" */
    SCAN_INC();
    for (uint32_t k = 0; k < 9; k++) {
        SF(0x80132958u, p + 0x77C + 4u * k);  /* "%d" */
        SCAN_INC();
    }
    SF(0x80132980u, p + 0x7A0, p + 0x7A4, p + 0x7A8, p + 0x7AC, p + 0x7B0, p + 0x7B4);  /* "%d %d %d %d %d %d" */
    SCAN_INC();
    SF(0x801329ACu, f + 0x20);  /* "%X" */
    U32(p + 0x7B8) = U32(f + 0x20);
    SCAN_INC();
    DemoReadVec3(GPTR(float, p + 0x7C8));
    DemoReadVec3(GPTR(float, p + 0x7D4));
    DemoReadVec3(GPTR(float, p + 0x7E8));
    DemoReadVec3(GPTR(float, p + 0x7F4));
    DemoReadVec3(GPTR(float, p + 0x800));
    DemoReadVec3(GPTR(float, p + 0x80C));
    SF(0x80132968u, f + 0x20, f + 0x24, f + 0x28, f + 0x2C, f + 0x30);  /* "%d %d %d %d %d" */
    F32(p + 0x7E0) = UNFIX(f + 0x20);
    F32(p + 0x7E4) = UNFIX(f + 0x24);
    F32(p + 0x824) = UNFIX(f + 0x28);
    F32(p + 0x828) = UNFIX(f + 0x2C);
    SCAN_INC();
    F32(p + 0x82C) = UNFIX(f + 0x30);
    SF(0x80132978u, f + 0x20, f + 0x24);  /* "%d %d" */
    F32(p + 0x830) = UNFIX(f + 0x20);
    SCAN_INC();
    F32(p + 0x834) = UNFIX(f + 0x24);
    SF(0x80132968u, f + 0x20, f + 0x24, f + 0x28, p + 0x84C, f + 0x2C);  /* "%d %d %d %d %d" */
    F32(p + 0x840) = UNFIX(f + 0x20);
    F32(p + 0x844) = UNFIX(f + 0x24);
    F32(p + 0x848) = UNFIX(f + 0x28);
    SCAN_INC();
    F32(p + 0x858) = UNFIX(f + 0x2C);
    SF(0x8013290Cu, f + 0x20, p + 0x860, p + 0x864);  /* "%d %d %d" */
    SCAN_INC();
    F32(p + 0x85C) = UNFIX(f + 0x20);
    DemoReadVec3(GPTR(float, p + 0x868));
    SF(0x8013295Cu, f + 0x20, p + 0x87C, p + 0x880, p + 0x88C);  /* "%d %d %d %d" */
    SCAN_INC();
    F32(p + 0x874) = UNFIX(f + 0x20);
    SF(0x80132978u, f + 0x20, f + 0x24);  /* "%d %d" */
    F32(p + 0x890) = UNFIX(f + 0x20);
    SCAN_INC();
    F32(p + 0x894) = UNFIX(f + 0x24);
    SF(0x8013295Cu, p + 0x89C, p + 0x8A0, p + 0x8A4, f + 0x20);  /* "%d %d %d %d" */
    SCAN_INC();
    F32(p + 0x8A8) = UNFIX(f + 0x20);
    SF(0x8013295Cu, p + 0x8AC, p + 0x8B0, f + 0x20, f + 0x24);  /* "%d %d %d %d" */
    F32(p + 0x8B4) = UNFIX(f + 0x20);
    SCAN_INC();
    F32(p + 0x8B8) = UNFIX(f + 0x24);
    SF(0x80132978u, f + 0x20, f + 0x24);  /* "%d %d" */
    F32(p + 0x8BC) = UNFIX(f + 0x20);
    SCAN_INC();
    F32(p + 0x8C0) = UNFIX(f + 0x24);
    SF(0x8013290Cu, p + 0x8C4, p + 0x8C8, p + 0x8CC);  /* "%d %d %d" */
    SCAN_INC();
    SF(0x80132978u, p + 0x8D4, p + 0x8D8);  /* "%d %d" */
    SCAN_INC();
    DemoReadVec3(GPTR(float, p + 0x8DC));
    SF(0x8013295Cu, f + 0x20, f + 0x24, f + 0x28, f + 0x2C);  /* "%d %d %d %d" */
    U16(p + 0x8E8) = (U16(f + 0x20));
    U16(p + 0x8EA) = (U16(f + 0x24));
    U16(p + 0x8EC) = (U16(f + 0x28));
    U16(p + 0x8EE) = (U16(f + 0x2C));
    SCAN_INC();
    SF(0x80132980u, f + 0x20, f + 0x24, f + 0x28, f + 0x2C, f + 0x30, f + 0x34);  /* "%d %d %d %d %d %d" */
    U16(p + 0x8F2) = (U16(f + 0x20));
    U16(p + 0x8F0) = (U16(f + 0x24));
    U16(p + 0x8F4) = (U16(f + 0x28));
    U16(p + 0x8F6) = (U16(f + 0x2C));
    U16(p + 0x8F8) = (U16(f + 0x30));
    SCAN_INC();
    U16(p + 0x8FA) = (U16(f + 0x34));
    SF(0x8013295Cu, p + 0x900, f + 0x20, p + 0x908, p + 0x90C);  /* "%d %d %d %d" */
    SCAN_INC();
    F32(p + 0x904) = UNFIX(f + 0x20);
    for (uint32_t k = 0; k < 5; k++) {
        SF(0x80132958u, p + 0x910 + 4u * k);  /* "%d" */
        SCAN_INC();
    }
    SF(0x80132968u, f + 0x20, f + 0x24, f + 0x28, f + 0x2C, f + 0x30);  /* "%d %d %d %d %d" */
    F32(p + 0x924) = UNFIX(f + 0x20);
    F32(p + 0x928) = UNFIX(f + 0x24);
    F32(p + 0x92C) = UNFIX(f + 0x28);
    F32(p + 0x930) = UNFIX(f + 0x2C);
    SCAN_INC();
    F32(p + 0x934) = UNFIX(f + 0x30);
    SF(0x80132958u, p + 0x938);  /* "%d" */
    SCAN_INC();
    SF(0x80132978u, p + 0x940, p + 0x948);  /* "%d %d" */
    SCAN_INC();
    SF(0x8013290Cu, p + 0x94C, p + 0x950, p + 0x954);  /* "%d %d %d" */
    SCAN_INC();
    SF(0x8013290Cu, p + 0x958, p + 0x95C, p + 0x960);  /* "%d %d %d" */
    SCAN_INC();
    gdl_guest_frame_release();
}

/* One word / halfword of the saved player record copied to the same place of the player (DemoRestorePlayers) */
#define CPW(off) (U32(P + (off)) = U32(S + (off)))
#define CPH(off) (U16(P + (off)) = U16(S + (off)))
static void cpw_run(gaddr P, gaddr S, uint32_t first, uint32_t last)
{
    for (uint32_t off = first; off <= last; off += 4) CPW(off);
}

/* 0x80091CDC
 * Put the four players saved by DemoSaveState back into the game.  `playback` 0 (DemoStopAll: the demo ended) copies every
 * saved record whose active word (+0xC8) is 1 almost completely, `playback` 1 (DemoPlaybackFrame: a step of the playback)
 * only part of it (the words that the demo itself does not reproduce are left alone, +0x730 becomes -1).  A player without
 * a saved record is stopped (0x80021FE0); a player of the demo (0x8021D128) keeps its state.  Afterwards the camera, the
 * camera vectors and the game words DemoSaveState saved are copied back.
 *
 * The callees: 0x80021F94 (the player's state), 0x80021FE0 (stop / start by that state), 0x8001E094 PlayerStart, 0x80056888
 * CameraTrackAdd, 0x800C61B8 (copy of four rows of three floats), 0x80019B90 PlayerFloorAttach, 0x8008F5C4 (the demo's
 * next name), 0x800384B8, 0x8005D0B8, 0x80024794, 0x80054DD8 (the camera record copy). */
void DemoRestorePlayers(int32_t playback)
{
    GDL_SAVED_OWN(0x007F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 (saved_width_own.py) */
    gaddr f = gdl_guest_frame(0x40);
    for (int32_t i = 0; i < 4; i++) {
        gaddr P = G_PLAYERS_BASE + (uint32_t)i * DEMO_PLAYER_STRIDE;
        gaddr S = G_SAVED_PLAYERS + (uint32_t)i * DEMO_PLAYER_STRIDE;
        uint32_t sv;
        U16(0x80204140u + 2u * (uint32_t)i) = 0xFFFF;
        U16(0x80204150u + 2u * (uint32_t)i) = 0;
        U16(0x80204158u + 2u * (uint32_t)i) = 0;
        U16(0x80204148u + 2u * (uint32_t)i) = 0;
        if (playback != 0 && U32(P + 0xC8) - 2u < 4u) {
            uint32_t st = gdl_call_i4(0x80021F94u, (uint32_t)i, 0, 0, 0);
            gdl_call_i4(0x80021FE0u, (uint32_t)i, st, 0, 0);
            continue;
        }
        sv = U32(S + 0xC8);
        if (sv != 1 || playback != 0) {
            if (U32(P + 0xC8) != 1 || playback == 0) {
                gdl_call_i4(0x80021FE0u, (uint32_t)i, 0, 0, 0);
                goto tail;
            }
            sv = U32(S + 0xC8);
        }
        if (sv != 1) {
            /* no saved record: the player is started again and takes the position of the first other saved player */
            gdl_call_i4(0x8001E094u, (uint32_t)i, 0, 0, 0);
            gdl_call_i4(0x80056888u, P + 0xC, 0, 0, 0);
            for (int32_t k = 0; k < 4; k++) {
                gaddr SK = G_SAVED_PLAYERS + (uint32_t)k * DEMO_PLAYER_STRIDE;
                if (i == k) continue;
                if (U32(SK + 0xC8) == 1) {
                    U32(P + 0x34) = U32(SK + 0x34);
                    U32(P + 0x38) = U32(SK + 0x38);
                    U32(P + 0x3C) = U32(SK + 0x3C);
                    gdl_call_i4(0x80019B90u, P, 1, 0, 0);
                    break;
                }
            }
            continue;
        }
        U32(P + 0xC8) = sv;
        U32(P + 4) = U32(S + 4);
        U32(P + 8) = U32(S + 8);
        U32(P) = U32(S);
        gdl_call_i4(0x8001E094u, (uint32_t)i, 0, 0, 0);
        gdl_call_i4(0x80056888u, P + 0xC, 0, 0, 0);
        gdl_call_i4(0x800C61B8u, S + 0x10, P + 0x10, 0, 0);
        cpw_run(P, S, 0x40, 0x58);
        cpw_run(P, S, 0xA4, 0xB8);
        CPW(0xCC);
        U32(P + 0x228) = 0;
        U32(P + 0x22C) = 0;
        CPW(0x1A8);
        CPW(0x74C);
        CPW(0x754);
        U32(P + 0x730) = playback != 0 ? 0xFFFFFFFFu : U32(S + 0x730);
        if (playback == 0) {
            cpw_run(P, S, 0xD4, 0x104);
            cpw_run(P, S, 0x108, 0x1A4);
            cpw_run(P, S, 0x1AC, 0x1B8);
            cpw_run(P, S, 0x1BC, 0x1E0);
            cpw_run(P, S, 0x1F4, 0x200);
            CPW(0x204);
            CPW(0x208);
        }
        cpw_run(P, S, 0x734, 0x748);
        if (playback == 0) {
            cpw_run(P, S, 0x758, 0x760);
            CPW(0x764);
            CPW(0x76C);
            CPW(0x774);
            CPW(0x778);
            cpw_run(P, S, 0x77C, 0x79C);
            cpw_run(P, S, 0x7A0, 0x7B0);
            CPW(0x7B8);
        }
        CPW(0x7B4);
        CPW(0x768);
        cpw_run(P, S, 0x7C8, 0x7D0);
        cpw_run(P, S, 0x7E0, 0x814);
        CPW(0x824);
        if (playback == 0) CPW(0x828);
        else U32(P + 0x828) = 0;
        CPW(0x82C);
        CPW(0x830);
        U32(P + 0x83C) = 0;
        U32(P + 0x838) = 0;
        U32(P + 0x850) = 0;
        CPW(0x834);
        cpw_run(P, S, 0x840, 0x84C);
        cpw_run(P, S, 0x858, 0x870);
        CPW(0x874);
        if (playback != 0) U32(P + 0x874) = 0;
        cpw_run(P, S, 0x87C, 0x88C);
        CPW(0x890);
        if (playback == 0) {
            CPW(0x894);
            cpw_run(P, S, 0x89C, 0x8B8);
        }
        cpw_run(P, S, 0x8BC, 0x8CC);
        CPW(0x8D4);
        CPW(0x8D8);
        cpw_run(P, S, 0x8DC, 0x8E4);
        CPH(0x8E8);
        CPH(0x8EA);
        CPH(0x8EC);
        CPH(0x8EE);
        CPH(0x8F2);
        CPH(0x8F0);
        CPH(0x8F4);
        CPH(0x8F6);
        CPH(0x8F8);
        CPH(0x8FA);
        cpw_run(P, S, 0x900, 0x90C);
        cpw_run(P, S, 0x910, 0x920);
        cpw_run(P, S, 0x924, 0x938);
        CPW(0x940);
        CPW(0x948);
        cpw_run(P, S, 0x94C, 0x960);
tail:
        if (playback == 0) gdl_call_i4(0x8008F5C4u, P, 0, 0, 0);
    }
    if (playback != 0) {
        for (int32_t i = 0; i < 4; i++) {
            gaddr P = G_PLAYERS_BASE + (uint32_t)i * DEMO_PLAYER_STRIDE;
            U32(f + 0x10 + 4u * (uint32_t)i) = U32(P + 0xC8) == 1;
            if (i != I32(0x8021D128u) && U32(P + 0xC8) - 2u >= 4u) U32(P + 0xC8) = 0;
        }
        for (int32_t i = 0; i < 4; i++) {
            gaddr P = G_PLAYERS_BASE + (uint32_t)i * DEMO_PLAYER_STRIDE;
            if (U32(f + 0x10 + 4u * (uint32_t)i) != 0 && U32(P + 0xC8) == 0) {
                U32(P + 0xC8) = 1;
                gdl_call_i4(0x800384B8u, (uint32_t)i, 0, 0, 0);
                gdl_call_i4(0x80019B90u, P, 1, 0, 0);
            }
        }
    }
    gdl_call_i4(0x8005D0B8u, 1, 0, 0, 0);
    U32(0x8021CBC0u) = 0;
    gdl_call_i4(0x80024794u, 0, 0, 0, 0);
    gdl_call_i4(0x80054DD8u, 0x80203F58u, 0x8022C290u, 0, 0);
    for (uint32_t i = 0; i < 7; i++) {
        U32(0x8022C210u + 12u * i) = U32(0x802040C8u + 12u * i);
        U32(0x8022C210u + 12u * i + 4u) = U32(0x802040C8u + 12u * i + 4u);
        U32(0x8022C210u + 12u * i + 8u) = U32(0x802040C8u + 12u * i + 8u);
        U32(0x8022C1F0u + 4u * i) = U32(0x80204120u + 4u * i);
    }
    U32(0x8021CEA8u) = U32(0x8020413Cu);
    U32(0x8021CEDCu) = U32(0x80204098u);
    U32(0x8021CEACu) = U32(0x8020409Cu);
    U32(0x8021CEC8u) = U32(0x802040A0u);
    U32(0x8021CEE4u) = U32(0x802040A4u);
    U32(0x8021CF2Cu) = U32(0x802040A8u);
    U32(0x8022CA10u) = U32(0x802040B0u);
    U32(0x8022CA14u) = U32(0x802040B4u);
    U32(0x8022CA18u) = U32(0x802040B8u);
    U32(0x8021CEB4u) = U32(0x802040BCu);
    U32(0x8021CF3Cu) = U32(0x802040C0u);
    U32(0x8021CEF4u) = U32(0x802040C4u);
    gdl_guest_frame_release();
}
