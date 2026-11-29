/* Module "demo_record" (0x8008F69C .. 0x80092FA4): the demo recorder.  See demo_record.h. */
#include "gdl_fp.h"
#include "gdl_guest.h"
#include "operator_stats.h" /* OpFileOpen / OpFileClose (0x8008F614 / 0x8008F66C) */
#include "demo_record.h"

#define U32(a) GVAR(uint32_t, (a))
#define I32(a) GVAR(int32_t, (a))
#define U16(a) GVAR(uint16_t, (a))
#define I16(a) GVAR(int16_t, (a))
#define U8(a) GVAR(uint8_t, (a))
#define F32(a) GVAR(float, (a))

#define FN_FPRINTF 0x8011940Cu   /* (file, format, ...) */
#define FN_FSCANF 0x80119494u    /* (file, format, ...) */
#define FN_FPUTC 0x80119434u     /* (character, file) */
#define FN_STRCMP 0x8011BDC4u
#define FN_STRCPY 0x8011BE04u
#define FN_SPRINTF 0x8011BA20u
#define FN_MEMSET 0x800CD8D0u    /* (dst, value, size) */
#define FN_PLAYER_COPY 0x8001D244u /* PlayerCopy(src, dst) */
#define FN_CAMERA_COPY 0x80054DD8u /* (dst, src) */
#define FN_TEXT_PRINTF 0x8004C1C4u /* (x, y, z?, colour; stack: format, argument) */
#define FN_SWITCHES 0x800E7DD4u
#define FN_DEMO_PLAYERS 0x80091CDCu /* the per-step player input recorder / player (not decompiled yet) */

#define MEGA 1000000.0f
#define G_PLAYERS 0x8021E3F0u
#define PLAYER_STRIDE 0x964u

/* fprintf / fscanf with up to 12 stack words */
static uint32_t callv(gaddr fn, uint32_t a, uint32_t b, uint32_t c, uint32_t d, const uint32_t *stack, uint32_t n)
{
    gdl_guest_regs r = { { a, b, c, d } };
    for (uint32_t i = 0; i < n; i++) r.stack[i] = stack[i];
    r.stack_words = n;
    gdl_guest_call(fn, &r);
    return r.v0;
}
static int32_t to_fixed(float v) { return (int32_t)(v * MEGA); }
static float from_fixed(int32_t v) { return (float)v / MEGA; }

/* 0x8008F69C
 * One vector as three fixed-point integers (x, y, then z as the third argument). */
void DemoPrintVec3(const float *v)
{
    float z, x, y;
    gdl_guest_frame(0x20);
    z = v[2] * MEGA; x = v[0] * MEGA; y = v[1] * MEGA;
    gdl_guest_regs r = { { U32(G_DEMO_FILE), 0x80132900u, (uint32_t)(int32_t)x, (uint32_t)(int32_t)y } };
    r.stack[0] = (uint32_t)(int32_t)z;
    r.stack_words = 1;
    gdl_guest_call(FN_FPRINTF, &r);
    gdl_guest_frame_release();
}

/* 0x8008F700
 * Read one vector back: three integers divided by 1,000,000. */
void DemoReadVec3(float *out)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    gaddr f = gdl_guest_frame(0x30);
    gaddr v = f + 0x18;
    gdl_guest_regs r = { { U32(G_DEMO_FILE), 0x8013290Cu, v, v + 4 } };
    r.stack[0] = v + 8;
    r.stack_words = 1;
    gdl_guest_call(FN_FSCANF, &r);
    I32(G_DEMO_SCAN_COUNT) = I32(G_DEMO_SCAN_COUNT) + 1;
    for (int i = 0; i < 3; i++) out[i] = from_fixed(I32(v + 4u * (uint32_t)i));
    gdl_guest_frame_release();
}

/* 0x8008F78C
 * Write a camera record (guest address `rec`): the first word, four rows of four fixed-point values, the scalar at +0x94,
 * three words and four values in turn, the integer blocks at +0xBC.., and the thirteen vectors of the record. */
void DemoPrintCamera(gaddr rec)
{
    GDL_SAVED_OWN(0x003F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 (saved_width_own.py) */
    gdl_guest_frame(0x58);
    {
        uint32_t st[1] = { 0 };
        callv(FN_FPRINTF, U32(G_DEMO_FILE), 0x80132918u, U32(rec + 0), 0, st, 0);
    }
    for (int s1 = 0; s1 < 4; s1++) {
        int32_t b[4];
        uint32_t st[2];
        for (int a = 0; a < 4; a++) b[a] = to_fixed(F32(rec + 4u + 12u * (uint32_t)s1 + 4u * (uint32_t)a));
        st[0] = (uint32_t)b[2]; st[1] = (uint32_t)b[3];
        callv(FN_FPRINTF, U32(G_DEMO_FILE), 0x8013291Cu, (uint32_t)b[0], (uint32_t)b[1], st, 2);
    }
    {
        uint32_t st[1] = { 0 };
        callv(FN_FPRINTF, U32(G_DEMO_FILE), 0x80132918u, (uint32_t)to_fixed(F32(rec + 0x94)), 0, st, 0);
    }
    {
        uint32_t st[3] = { U32(rec + 0xA0), U32(rec + 0xA4), U32(rec + 0xA8) };
        callv(FN_FPRINTF, U32(G_DEMO_FILE), 0x8013292Cu, U32(rec + 0x98), U32(rec + 0x9C), st, 3);
    }
    {
        uint32_t st[2];
        st[0] = (uint32_t)to_fixed(F32(rec + 0xB4));
        st[1] = (uint32_t)to_fixed(F32(rec + 0xB8));
        callv(FN_FPRINTF, U32(G_DEMO_FILE), 0x8013291Cu, (uint32_t)to_fixed(F32(rec + 0xAC)), (uint32_t)to_fixed(F32(rec + 0xB0)), st, 2);
    }
    {
        uint32_t st[2] = { U32(rec + 0xC8), U32(rec + 0xCC) };
        callv(FN_FPRINTF, U32(G_DEMO_FILE), 0x8013291Cu, U32(rec + 0xBC), U32(rec + 0xC0), st, 2);
    }
    {
        uint32_t st[1] = { 0 };
        callv(FN_FPRINTF, U32(G_DEMO_FILE), 0x8013293Cu, U32(rec + 0xC4), U32(rec + 0xE8), st, 0);
    }
    {
        uint32_t st[4] = { U32(rec + 0xD8), U32(rec + 0xDC), U32(rec + 0xE0), U32(rec + 0xE4) };
        callv(FN_FPRINTF, U32(G_DEMO_FILE), 0x80132944u, U32(rec + 0xD0), U32(rec + 0xD4), st, 4);
    }
    {
        static const uint16_t at[13] = { 0x4C, 0x58, 0x64, 0x70, 0x7C, 0x88, 0xEC, 0xF8, 0x104, 0x110, 0x11C, 0x128, 0x134 };
        for (int i = 0; i < 13; i++) DemoPrintVec3(GPTR(float, rec + at[i]));
    }
    gdl_guest_frame_release();
}

/* 0x8008FA0C
 * Read a camera record back (the inverse of DemoPrintCamera). */
void DemoReadCamera(gaddr rec)
{
    GDL_SAVED_OWN(0x40FF0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 s7 fp (saved_width_own.py) */
    gaddr f = gdl_guest_frame(0x60);
    gaddr b = f + 0x20;
    {
        gdl_guest_regs r = { { U32(G_DEMO_FILE), 0x80132958u, b, 0 } };
        gdl_guest_call(FN_FSCANF, &r);
    }
    U32(rec) = U32(b);
    I32(G_DEMO_SCAN_COUNT) = I32(G_DEMO_SCAN_COUNT) + 1;
    for (int s1 = 0; s1 < 4; s1++) {
        uint32_t st[2] = { b + 8, b + 12 };
        callv(FN_FSCANF, U32(G_DEMO_FILE), 0x8013295Cu, b, b + 4, st, 2);
        I32(G_DEMO_SCAN_COUNT) = I32(G_DEMO_SCAN_COUNT) + 1;
        for (int a = 0; a < 4; a++) F32(rec + 4u + 12u * (uint32_t)s1 + 4u * (uint32_t)a) = from_fixed(I32(b + 4u * (uint32_t)a));
    }
    {
        gdl_guest_regs r = { { U32(G_DEMO_FILE), 0x80132958u, b, 0 } };
        gdl_guest_call(FN_FSCANF, &r);
    }
    F32(rec + 0x94) = from_fixed(I32(b));
    I32(G_DEMO_SCAN_COUNT) = I32(G_DEMO_SCAN_COUNT) + 1;
    {
        uint32_t st[3] = { rec + 0xA0, rec + 0xA4, rec + 0xA8 };
        callv(FN_FSCANF, U32(G_DEMO_FILE), 0x80132968u, rec + 0x98, rec + 0x9C, st, 3);
    }
    {
        uint32_t st[2] = { b + 8, b + 12 };
        I32(G_DEMO_SCAN_COUNT) = I32(G_DEMO_SCAN_COUNT) + 1;
        callv(FN_FSCANF, U32(G_DEMO_FILE), 0x8013295Cu, b, b + 4, st, 2);
    }
    F32(rec + 0xAC) = from_fixed(I32(b));
    F32(rec + 0xB0) = from_fixed(I32(b + 4));
    F32(rec + 0xB4) = from_fixed(I32(b + 8));
    F32(rec + 0xB8) = from_fixed(I32(b + 12));
    {
        uint32_t st[2] = { b + 8, b + 12 };
        I32(G_DEMO_SCAN_COUNT) = I32(G_DEMO_SCAN_COUNT) + 1;
        callv(FN_FSCANF, U32(G_DEMO_FILE), 0x8013295Cu, b, b + 4, st, 2);
    }
    U32(rec + 0xBC) = U32(b);
    U32(rec + 0xC0) = U32(b + 4);
    U32(rec + 0xC8) = U32(b + 8);
    U32(rec + 0xCC) = U32(b + 12);
    {
        uint32_t st[1] = { 0 };
        I32(G_DEMO_SCAN_COUNT) = I32(G_DEMO_SCAN_COUNT) + 1;
        callv(FN_FSCANF, U32(G_DEMO_FILE), 0x80132978u, b, b + 4, st, 0);
    }
    U32(rec + 0xC4) = U32(b);
    U32(rec + 0xE8) = U32(b + 4);
    {
        uint32_t st[4] = { rec + 0xD8, rec + 0xDC, rec + 0xE0, rec + 0xE4 };
        I32(G_DEMO_SCAN_COUNT) = I32(G_DEMO_SCAN_COUNT) + 1;
        callv(FN_FSCANF, U32(G_DEMO_FILE), 0x80132980u, rec + 0xD0, rec + 0xD4, st, 4);
    }
    I32(G_DEMO_SCAN_COUNT) = I32(G_DEMO_SCAN_COUNT) + 1;
    {
        static const uint16_t at[13] = { 0x4C, 0x58, 0x64, 0x70, 0x7C, 0x88, 0xEC, 0xF8, 0x104, 0x110, 0x11C, 0x128, 0x134 };
        for (int i = 0; i < 13; i++) DemoReadVec3(GPTR(float, rec + at[i]));
    }
    gdl_guest_frame_release();
}
