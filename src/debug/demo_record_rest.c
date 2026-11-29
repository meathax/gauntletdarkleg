/* Module "demo_record", part 2 (0x80091458 .. 0x80092FA4): the demo name list, the record / playback switches, the
 * per-step recording of a camera frame, and the playback bookkeeping.  See demo_record.h. */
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

#define FN_FPRINTF 0x8011940Cu
#define FN_FPUTC 0x80119434u
#define FN_FSCANF 0x80119494u
#define FN_STRCMP 0x8011BDC4u
#define FN_STRCPY 0x8011BE04u
#define FN_SPRINTF 0x8011BA20u
#define FN_MEMSET 0x800CD8D0u
#define FN_PLAYER_COPY 0x8001D244u
#define FN_CAMERA_COPY 0x80054DD8u
#define FN_TEXT_PRINTF 0x8004C1C4u
#define FN_SWITCHES 0x800E7DD4u
#define FN_DEMO_PLAYERS 0x80091CDCu /* the per-step player recorder / player (not decompiled yet) */
#define FN_SOUND_STOP 0x8004EC34u
#define FN_OBJECT_STOP 0x800AC748u
#define FN_DEMO_RESET_HOOK 0x8009D470u

#define G_PLAYERS 0x8021E3F0u
#define PLAYER_STRIDE 0x964u
#define G_DEMO_PLAYER 0x8021D128u
#define G_DEMO_LAST_SLOT 0x8021CBE8u  /* int32: the level number */
#define G_DEMO_FLAG_CBCC 0x8021CBCCu

static uint32_t call4(gaddr fn, uint32_t a, uint32_t b, uint32_t c, uint32_t d)
{
    return gdl_call_i4(fn, a, b, c, d);
}

/* 0x80091458
 * Cut a string at its first control character (a byte below 0x20, signed: also the bytes 0x80..). */
void DemoTrimAtControl(gaddr s)
{
    int32_t c = (int8_t)U8(s);
    if (c == 0) return;
    for (;;) {
        if (c < 0x20) {
            U8(s) = 0;
            return;
        }
        s++;
        c = (int8_t)U8(s);
        if (c == 0) return;
    }
}

/* 0x80091488
 * Empty the list of demo names (30 names of 32 bytes).  Returns 0. */
uint32_t DemoNamesClear(void)
{
    for (uint32_t i = 0; i < 30; i++)
        for (uint32_t j = 0; j < 32; j++) U8(G_DEMO_NAMES + i * 32u + j) = 0;
    return 0;
}

/* 0x800914D0
 * Add a name to the list unless it is there: returns the copy's destination when it was added, else 0. */
uint32_t DemoNameAdd(gaddr name)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    gaddr p = G_DEMO_NAMES;
    int32_t i = 0;
    for (;;) {
        if ((int8_t)U8(p) == 0) return call4(FN_STRCPY, p, name, 0, 0);
        if (call4(FN_STRCMP, p, name, 0, 0) == 0) return 0;
        i++;
        if (!(i < 0x1E)) return 0;
        p += 0x20;
    }
}

/* 0x80091544
 * Clears 32 bytes of its own frame; returns 0.  (The frame is dead stack below the caller's SP once it
 * returns: the verifier does not compare it, so only the return value is checked.) */
uint32_t DemoZeroFrame(void)
{
    const gaddr frame = gdl_guest_frame(0x20);
    for (int32_t i = 0x1F; i >= 0; i--) U8(frame + (uint32_t)i) = 0;
    gdl_guest_frame_release();
    return 0;
}

/* 0x8009156C
 * Clear the 32-byte demo name; returns 0. */
uint32_t DemoNameBufClear(void)
{
    for (int32_t i = 0x1F; i >= 0; i--) U8(G_DEMO_NAME_BUF + (uint32_t)i) = 0;
    return 0;
}

/* 0x80091594
 * Does nothing; returns 0. */
uint32_t DemoNop(void)
{
    return 0;
}

/* 0x800915A4
 * End of the recording: the end-of-data lines and the end-of-file character, close the file, rebuild the name list,
 * add the new name, rewrite the list file ("demo/list": one name per line) and count the names. */
void DemoRecordEnd(void)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    gdl_guest_frame(0x20);
    call4(FN_FPRINTF, U32(G_DEMO_FILE), 0x801329B0u, 0, 0);
    call4(FN_FPRINTF, U32(G_DEMO_FILE), 0x801329C8u, 0, 0);
    call4(FN_FPUTC, 0x1A, U32(G_DEMO_FILE), 0, 0);
    OpFileClose();
    DemoNamesClear();
    DemoNameAdd(G_DEMO_NAME_BUF);
    if (OpFileOpen(0x80157020u, 0x801329D8u) != 0) {
        if ((int8_t)U8(G_DEMO_NAMES) != 0) {
            gaddr p = G_DEMO_NAMES;
            do {
                gaddr name = p;
                p += 0x20;
                call4(FN_FPRINTF, U32(G_DEMO_FILE), 0x801329DCu, name, 0);
            } while ((int8_t)U8(p) != 0);
        }
        OpFileClose();
    }
    DemoNamesCount();
    gdl_guest_frame_release();
}

/* 0x8009167C
 * Calls DemoNop; returns 0. */
uint32_t DemoNop2(void)
{
    gdl_guest_frame(0x28);
    DemoNop();
    gdl_guest_frame_release();
    return 0;
}

/* 0x80091698
 * Clear the name list and the two counters next to the playback state, then count the names (the list was just
 * emptied, so the count loop never runs). */
void DemoNamesCount(void)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    gdl_guest_frame(0x18);
    I32(G_DEMO_NAME_COUNT) = 0;
    I32(G_DEMO_NAME_COUNT - 4u) = 0;
    DemoNamesClear();
    if ((int8_t)U8(G_DEMO_NAMES) != 0) {
        gaddr p = G_DEMO_NAMES + 0x20;
        int32_t c;
        do {
            I32(G_DEMO_NAME_COUNT) = I32(G_DEMO_NAME_COUNT) + 1;
            c = (int8_t)U8(p);
            p += 0x20;
        } while (c != 0);
    }
    gdl_guest_frame_release();
}

/* 0x800916F8 */
uint32_t DemoMinus1a(void)
{
    return (uint32_t)-1;
}

/* 0x80091708 */
uint32_t DemoMinus1b(void)
{
    return (uint32_t)-1;
}

/* 0x80091710
 * Save the state a demo starts from: the four player records, the camera record, seven vectors and a handful of
 * words of the camera and the game state. */
void DemoSaveState(void)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    gdl_guest_frame(0x20);
    for (uint32_t i = 0; i < 4; i++) call4(FN_PLAYER_COPY, G_PLAYERS + i * PLAYER_STRIDE, 0x802019C8u + i * PLAYER_STRIDE, 0, 0);
    call4(FN_CAMERA_COPY, 0x8022C290u, 0x80203F58u, 0, 0);
    for (uint32_t i = 0; i < 7; i++) {
        U32(0x802040C8u + 12u * i) = U32(0x8022C210u + 12u * i);
        U32(0x802040C8u + 12u * i + 4u) = U32(0x8022C210u + 12u * i + 4u);
        U32(0x802040C8u + 12u * i + 8u) = U32(0x8022C210u + 12u * i + 8u);
        U32(0x80204120u + 4u * i) = U32(0x8022C1F0u + 4u * i);
    }
    U32(0x8020413Cu) = U32(0x8021CEA8u);
    U32(0x80204098u) = U32(0x8021CEDCu);
    U32(0x8020409Cu) = U32(0x8021CEACu);
    U32(0x802040A0u) = U32(0x8021CEC8u);
    U32(0x802040A4u) = U32(0x8021CEE4u);
    U32(0x802040A8u) = U32(0x8021CF2Cu);
    U32(0x802040B0u) = U32(0x8022CA10u);
    U32(0x802040B4u) = U32(0x8022CA14u);
    U32(0x802040B8u) = U32(0x8022CA18u);
    U32(0x802040BCu) = U32(0x8021CEB4u);
    U32(0x802040C0u) = U32(0x8021CF3Cu);
    U32(0x802040C4u) = U32(0x8021CEF4u);
    gdl_guest_frame_release();
}

/* 0x8009189C
 * Start recording: sets the flag, saves the state, clears the step counter and the name; DemoNameBufClear returns 0,
 * which clears the flag again (the recording cannot start in the shipped build). */
void DemoRecordStart(void)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    gdl_guest_frame(0x18);
    if (I16(G_DEMO_ACTIVE) == 0) {
        I16(G_DEMO_ACTIVE) = 1;
        I32(G_DEMO_SLOT) = -1;
        DemoSaveState();
        I32(G_DEMO_STEP) = 0;
        if (DemoNameBufClear() == 0) I16(G_DEMO_ACTIVE) = 0;
    }
    gdl_guest_frame_release();
}

/* 0x800918F0
 * One step of the recording: a line with the step's fields (the video-field count, the camera scalars, the four
 * player switch words), the four player vectors, and with bit 3 of the debug word the "RECORDING (n)" text. */
void DemoRecordStep(void)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    gaddr f = gdl_guest_frame(0x38);
    if (I32(G_PAUSED) == 0 && I16(G_DEMO_ACTIVE) != 0) {
        gdl_guest_regs r;
        uint32_t step = U32(G_DEMO_STEP) + 1;
        uint32_t sw0 = U16(0x8021D720u), sw1 = U16(0x8021D720u + 0x1C), sw2 = U16(0x8021D720u + 0x38), sw3 = U16(0x8021D720u + 0x54);
        float f1 = F32(0x8021CF50u) * 1000000.0f;
        float f0 = F32(0x8021CF5Cu) * 1000000.0f;
        U32(G_DEMO_STEP) = step;
        r = (gdl_guest_regs){ { U32(G_DEMO_FILE), 0x801329E0u, (uint32_t)I32(0x8021CC98u), (uint32_t)(int32_t)f0 } };
        r.stack[0] = (uint32_t)(int32_t)f1;
        r.stack[1] = sw0;
        r.stack[2] = sw1;
        r.stack[3] = sw2;
        r.stack[4] = sw3;
        r.stack[5] = U32(0x8021CC24u);
        r.stack_words = 6;
        gdl_guest_call(FN_FPRINTF, &r);
        for (uint32_t i = 0; i < 4; i++) DemoPrintVec3(GPTR(float, 0x8021E3FCu + i * PLAYER_STRIDE + 0x28));
        if (I32(0x8021CC18u) & 8) {
            r = (gdl_guest_regs){ { (uint32_t)-0x100, 0, 0, 0x00FFFFFFu } };
            r.stack[0] = 0x801329FCu;
            r.stack[1] = U32(G_DEMO_STEP);
            r.stack_words = 2;
            gdl_guest_call(FN_TEXT_PRINTF, &r);
        }
    }
    (void)f;
    gdl_guest_frame_release();
}

/* 0x80091A24
 * Stop the recording: clear the flag, keep the level number, write the end of the data. */
void DemoRecordStop(void)
{
    gdl_guest_frame(0x18);
    if (I16(G_DEMO_ACTIVE) != 0) {
        I16(G_DEMO_ACTIVE) = 0;
        I32(G_DEMO_SLOT) = I32(G_DEMO_LAST_SLOT);
        DemoRecordEnd();
    }
    gdl_guest_frame_release();
}

/* 0x80091A5C
 * Open the camera data of the demo for playback: flag, state, step counter, the name "demo/camdata" and fopen. */
void DemoCamDataOpen(void)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    gdl_guest_frame(0x20);
    if (I16(G_DEMO_ACTIVE) == 0) {
        I16(G_DEMO_ACTIVE) = 1;
        I32(G_DEMO_SLOT) = -1;
        DemoSaveState();
        I32(G_DEMO_STEP) = 0;
        call4(FN_SPRINTF, G_DEMO_NAME_BUF, 0x80132A0Cu, 0, 0);
        if (OpFileOpen(G_DEMO_NAME_BUF, 0x801329D8u) == 0) I16(G_DEMO_ACTIVE) = 0;
    }
    gdl_guest_frame_release();
}

/* 0x80091ADC
 * Record the placement of the camera (called by the camera code with 16 arguments: four in registers and 12 on the
 * stack): while recording in mode 1 it writes one line of the arguments, the two vectors the stack arguments point to,
 * the stack floats and three words of the first player and the game state.  `stack` holds the 12 stack words. */
void DemoRecordCamera(uint32_t a0, uint32_t a1, uint32_t a2, uint32_t a3, const uint32_t *stack)
{
    gaddr f = gdl_guest_frame(0x70);
    if (I16(G_DEMO_ACTIVE) != 0 && I32(0x8021D494u) == 1) {
        uint32_t step = U32(G_DEMO_STEP) + 1;
        gaddr v0p = stack[0], v1p = stack[1];
        gdl_guest_regs r;
        uint32_t f1 = U32(0x8021CEC4u);
        U32(G_DEMO_STEP) = step;
        U32(f + 0x10) = a1;
        U32(f + 0x14) = a2;
        U32(f + 0x18) = a3;
        U32(f + 0x1C) = U32(v0p);
        U32(f + 0x20) = U32(v0p + 4);
        U32(f + 0x24) = U32(v0p + 8);
        U32(f + 0x28) = U32(v1p);
        U32(f + 0x2C) = U32(v1p + 4);
        U32(f + 0x30) = U32(v1p + 8);
        U32(f + 0x34) = stack[2];
        U32(f + 0x38) = stack[3];
        U32(f + 0x3C) = stack[4];
        U32(f + 0x40) = stack[5];
        U32(f + 0x44) = stack[6];
        U32(f + 0x48) = stack[7];
        U32(f + 0x4C) = stack[8];
        U32(f + 0x50) = stack[9];
        U32(f + 0x54) = stack[10];
        U32(f + 0x58) = stack[11];
        U32(f + 0x5C) = f1;
        U32(f + 0x60) = U32(G_PLAYERS + 0x938);
        U32(f + 0x64) = U32(G_PLAYERS + 0x129C);
        r = (gdl_guest_regs){ { U32(G_DEMO_FILE), 0x80132A1Cu, step, a0 } };
        r.stack_words = 0; /* the stack words were written into the frame above */
        gdl_guest_call(FN_FPRINTF, &r);
    }
    gdl_guest_frame_release();
}

/* 0x80091BF4
 * Close the demo file and clear the flag. */
void DemoPlaybackClose(void)
{
    gdl_guest_frame(0x18);
    if (I16(G_DEMO_ACTIVE) != 0) {
        I16(G_DEMO_ACTIVE) = 0;
        OpFileClose();
    }
    gdl_guest_frame_release();
}

/* 0x80091C1C
 * The debug switches of the demo recorder: with G_RECORD_MODE 2, bit 23 of the switch word starts and bit 24 stops the
 * recording, and a step is written; with mode 1, bit 23 opens the playback file and bit 24 closes it. */
void DemoToggle(void)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    uint32_t sw;
    int32_t mode;
    gdl_guest_frame(0x18);
    mode = I32(G_RECORD_MODE);
    if (mode == 2) {
        sw = call4(FN_SWITCHES, 0, 0, 0, 0);
        if (sw & 0x800000u) DemoRecordStart();
        if (sw & 0x1000000u) DemoRecordStop();
        DemoRecordStep();
    } else if (mode == 1) {
        sw = call4(FN_SWITCHES, 0, 0, 0, 0);
        if (sw & 0x800000u) DemoCamDataOpen();
        if (sw & 0x1000000u) DemoPlaybackClose();
    }
    gdl_guest_frame_release();
}

/* 0x80092664
 * Stop everything of the demo state: the player recorder is told to stop (argument 0). */
void DemoStopAll(void)
{
    gdl_guest_frame(0x18);
    DemoNop2();
    I32(G_DEMO_FLAG_CBCC) = -1;
    call4(FN_DEMO_PLAYERS, 0, 0, 0, 0);
    gdl_guest_frame_release();
}

/* 0x80092694
 * The vector of an item (12 bytes per item at 0x80235840) copied to `out`. */
void DemoItemPos(uint32_t item, float *out)
{
    gaddr p = 0x80235840u + item * 12u;
    uint32_t a = U32(p), b = U32(p + 4), c = U32(p + 8);
    ((uint32_t *)out)[0] = a;
    ((uint32_t *)out)[1] = b;
    ((uint32_t *)out)[2] = c;
}

/* 0x80092B0C
 * Begin a demo around item `item` of player `player` at `pos`: the position and the player are stored, the state is
 * saved, the 500 slots of the first object list (a halfword and a type word each, -1 and 1 for the item itself, null
 * entries and types 2 with a positive counter) and up to 150 bytes pairs of the second list are copied. */
void DemoBegin(uint32_t item, uint32_t player, const float *pos)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    int32_t n, i;
    gaddr list;
    gdl_guest_frame(0x18);
    I32(G_DEMO_PLAYER) = (int32_t)player;
    U32(0x80235870u) = ((const uint32_t *)pos)[0];
    U32(0x80235874u) = ((const uint32_t *)pos)[1];
    I32(G_DEMO_SLOT) = I32(G_DEMO_LAST_SLOT);
    U32(0x80235878u) = ((const uint32_t *)pos)[2];
    DemoSaveState();
    n = I32(0x8021CDA0u);
    list = U32(0x8021CDA8u);
    if (n >= 0) {
        n = (500 < n) ? 500 : n;
    } else {
        n = 0;
    }
    i = 0;
    if (n > 0) {
        gaddr ent = list;
        for (i = 0; i < n; i++, ent += 0xD8) {
            gaddr tab16 = 0x80235450u + 2u * (uint32_t)i;
            if ((uint32_t)i == item) { I16(tab16) = -1; continue; }
            if (U32(ent) == 0) { I16(tab16) = -1; continue; }
            if (U32(U32(ent)) == 2 && (int8_t)U8(ent + 0xAC + 4) > 0) { I16(tab16) = -1; continue; }
            U16(tab16) = U16(ent + 0xAC);
            U32(0x80235CE0u + 4u * (uint32_t)i) = U32(U32(ent));
        }
    }
    for (; i < 0x1F4; i++) {
        I16(0x80235450u + 2u * (uint32_t)i) = -1;
        U32(0x80235CE0u + 4u * (uint32_t)i) = 1;
    }
    {
        int32_t m = I32(0x8021CD60u);
        I32(0x8021D110u) = n;
        if (m >= 0) m = (150 < m) ? 150 : m;
        else m = 0;
        if (m > 0) {
            for (int32_t k = 0; k < m; k++) {
                gaddr p = U32(0x8022AFA0u + 4u * (uint32_t)k);
                U8(0x802364B0u + (uint32_t)k) = U8(p + 0x16);
                U8(0x80235880u + (uint32_t)k) = U8(p + 0x17);
            }
        }
        I32(0x8021D11Cu) = m;
    }
    gdl_guest_frame_release();
}

/* 0x80092CE4
 * Playback of a step: restores, for every slot of the first object list, the halfword saved by DemoBegin when the slot's
 * type word still matches (otherwise -1 and the object is told to stop), then writes the saved bytes of the second
 * list back. */
void DemoPlaybackFrame(void)
{
    GDL_SAVED_OWN(0x003F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 (saved_width_own.py) */
    int32_t i;
    gaddr ent, s0, tab16, tab32;
    int32_t n;
    gdl_guest_frame(0x30);
    call4(FN_SOUND_STOP, U32(G_DEMO_SLOT), 0, 0, 0);
    call4(FN_DEMO_PLAYERS, 1, 0, 0, 0);
    n = I32(0x8021CDA0u);
    ent = U32(0x8021CDA8u);
    if (n > 0) {
        s0 = ent + 4;
        tab16 = 0x80235450u;
        tab32 = 0x80235CE0u;
        i = 0;
        do {
            uint32_t a0 = 0;
            int stop = 0;
            if (U32(tab32) != U32(U32(ent))) {
                a0 = U32(s0);
                I16(s0 + 0xA8) = -1;
                stop = 1;
            } else {
                U16(s0 + 0xA8) = U16(tab16);
                if ((int16_t)U16(s0 + 0xA8) == -1) {
                    if (U32(s0) != 0) call4(FN_OBJECT_STOP, U32(s0), 2, 0, 0);
                }
                if (U32(U32(ent)) == 3 && (U16(s0 + 0xA8) & 1u) == 0) {
                    a0 = U32(s0);
                    U8(s0 + 0xB3) = 0xFF;
                    U8(s0 + 0xC6) = 0;
                    I16(s0 + 0xA8) = -1;
                    stop = 1;
                }
            }
            if (stop && a0 != 0) call4(FN_OBJECT_STOP, a0, 2, 0, 0);
            tab16 += 2;
            tab32 += 4;
            i++;
            s0 += 0xD8;
            ent += 0xD8;
        } while (i < I32(0x8021CDA0u));
    }
    n = I32(0x8021CD60u);
    if (n > 0) {
        i = 0;
        do {
            gaddr p = U32(0x8022AFA0u + 4u * (uint32_t)i);
            U8(p + 0x16) = U8(0x802364B0u + (uint32_t)i);
            p = U32(0x8022AFA0u + 4u * (uint32_t)i);
            U8(p + 0x17) = U8(0x80235880u + (uint32_t)i);
            i++;
        } while (i < I32(0x8021CD60u));
    }
    gdl_guest_frame_release();
}

/* 0x80092E80
 * Reset the demo state: the 7 x 6 word table, the three work areas (0xA20, 0x54 bytes), the counters and flags, and
 * the two lists of four words; then 0x8009D470. */
void DemoReset(void)
{
    gdl_guest_frame(0x18);
    for (uint32_t row = 0; row < 7; row++)
        for (uint32_t k = 0; k < 6; k++) U32(0x802373B0u + row * 0x18u + 4u * k) = 0;
    I32(0x8021D15Cu) = 0;
    call4(FN_MEMSET, 0x80236990u, 0, 0xA20, 0);
    I32(0x8021D12Cu) = 0;
    call4(FN_MEMSET, 0x80237460u, 0, 0x54, 0);
    I16(0x8021D134u) = 0;
    I32(0x802374C0u) = 0;
    I32(0x8021D158u) = 0;
    I32(0x8021D144u) = 0;
    I32(0x8021D13Cu) = 0;
    I32(0x8021D140u) = 0;
    I32(0x8021D150u) = 0;
    I32(0x8021D130u) = 0;
    I32(0x8021D14Cu) = 0;
    I32(0x8021D138u) = -1;
    I32(0x8021D148u) = 0;
    for (uint32_t k = 0; k < 4; k++) {
        U32(0x80237AB0u + 4u * k) = 0;
        U32(0x802375A0u + 4u * k) = 0;
    }
    I32(0x8021D154u) = 0;
    call4(FN_DEMO_RESET_HOOK, 0, 0, 0, 0);
    gdl_guest_frame_release();
}

/* 0x800926C8
 * One step of the attract demo's playback.  `mode` 0: read the step's eight numbers with fscanf (a step with a negative
 * first number ends the demo: the close, and 7200 in a counter), the four switch halfwords with their edge words and the
 * four vectors of the item table; with the eighth number >= 0 the player (number & 3, set-up from number >> 2) is
 * started at the item's position.  `mode` 1: save the switch words (the state the player code reads next frame).  `mode`
 * 2: put the first three numbers back.  Nothing happens while the game is paused or while 0x8021D0C4 / 0x8021D048 are set.
 *
 * The four switch words at 0x8021D6F0 / 0x8021D790: the high halfword is kept, the low one becomes the new halfword
 * (0x8021D6F0) or the bits that changed from the previous step (0x8021D790). */
void DemoPlaybackStep(int32_t mode)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    gaddr f = gdl_guest_frame(0x60);
    if ((U32(0x8021CBB4u) | U32(0x8021D0C4u)) != 0 || U32(0x8021D048u) != 0) {
        gdl_guest_frame_release();
        return;
    }
    if (mode == 0) {
        gdl_guest_regs r = { { U32(G_DEMO_FILE), 0x80132AA4u, f + 0x28, f + 0x2C } };
        for (uint32_t k = 0; k < 6; k++) r.stack[k] = f + 0x30 + 4u * k;
        r.stack_words = 6;
        gdl_guest_call(FN_FSCANF, &r);
        I32(G_DEMO_SCAN_COUNT) = I32(G_DEMO_SCAN_COUNT) + 1;
        int32_t first = I32(f + 0x28);
        if (first < 0) {
            I32(0x8021CCACu) = 7200;
            OpFileClose();
            gdl_guest_frame_release();
            return;
        }
        float f1 = (float)I32(f + 0x2C) / 1000000.0f;
        float f0 = (float)I32(f + 0x30) / 1000000.0f;
        U32(0x802041ACu) = (uint32_t)first;
        F32(0x802041B0u) = f1;
        F32(0x802041B4u) = f0;
        for (uint32_t i = 0; i < 4; i++) {
            U16(0x80204148u + 2u * i) = U16(f + 0x28 + 12u + 4u * i);
            U32(0x80204160u + 4u * i) = U32(0x8021D6F0u + 4u * i);
            U32(0x80204170u + 4u * i) = U32(0x8021D790u + 4u * i);
            U32(0x8021D6F0u + 4u * i) = (U32(0x8021D6F0u + 4u * i) & 0xFFFF0000u) + U16(0x80204148u + 2u * i);
            U32(0x8021D790u + 4u * i) = (U32(0x8021D790u + 4u * i) & 0xFFFF0000u)
                + ((uint32_t)U16(0x80204148u + 2u * i) & ((uint32_t)U16(0x80204150u + 2u * i) ^ (uint32_t)U16(0x80204148u + 2u * i)));
        }
        for (uint32_t i = 0; i < 4; i++) DemoReadVec3(GPTR(float, 0x80235840u + 12u * i));
        int32_t who = I32(f + 0x44);
        if (who < 0) {
            gdl_guest_frame_release();
            return;
        }
        {
            uint32_t idx = (uint32_t)who & 3u;
            gaddr p = G_PLAYERS + idx * PLAYER_STRIDE;
            int32_t setup = who >> 2;
            gdl_guest_regs hr = { { 0 } };
            U32(p + 4) = (uint32_t)setup;
            U32(p) = idx;
            U32(p + 0xC8) = 1;
            U32(p + 8) = (uint32_t)setup;
            gdl_guest_call(0x80016888u, &hr); /* HealthPerCreditGet(): the value goes to three float fields */
            U32(p + 0x758) = hr.f0;
            U32(p + 0x1C8) = hr.f0;
            U32(p + 0x8B4) = hr.f0;
            U32(p + 0x76C) = 0;
            U32(p + 0x7B4) = 0;
            U32(p + 0x960) = 0;
            U32(p + 0x774) = 0;
            U32(p + 0x778) = 0;
            U32(p + 0x8BC) = 0;
            U32(p + 0x8B8) = 0;
            U32(p + 0x760) = 0;
            U32(p + 0x75C) = 0;
            U32(p + 0x768) = call4(0x80083860u, idx, 0, 0, 0); /* PlayerSharedExitDest */
            call4(0x8001E094u, idx, 1, 0, 0);                  /* PlayerStart(index, 1) */
            {
                gdl_guest_regs pr = { { p, 9, 0, 4 } };
                pr.stack[0] = 0x40A00000u; /* 5.0f */
                pr.stack_words = 1;
                gdl_guest_call(0x8001A6C4u, &pr); /* PlayerPowerAdd(player, 9, 0.0f, 4, 5.0f) */
            }
            {
                int32_t n = I32(0x8021CD28u);
                for (int32_t k = 0; k < n; k++) U32(0x80220BB0u + 0x368u * (uint32_t)k + 0x30Cu) = 0;
            }
            call4(0x80056888u, p + 0xC, 0, 0, 0); /* CameraTrackAdd(&player + 12) */
            {
                gaddr v = 0x80235840u + idx * 12u;
                U32(p + 0x34) = U32(v);
                U32(p + 0x38) = U32(v + 4);
                U32(p + 0x3C) = U32(v + 8);
                U32(p + 0x840) = U32(p + 0x38);
                U32(p + 0x810) = U32(p + 0x38);
                U32(p + 0x80C) = U32(p + 0x34);
                U32(p + 0x814) = U32(p + 0x3C);
            }
            call4(0x80019B90u, p, 1, 0, 0); /* PlayerFloorAttach(player, 1) */
            U32(U32(p + 0x620) + 0x60) = U32(U32(p + 0xC) + 0x60);
            U32(U32(p + 0x620) + 0x64) = U32(U32(p + 0xC) + 0x64);
            U32(U32(p + 0x620) + 0x68) = U32(U32(p + 0xC) + 0x68); /* (the delay slot of the call below) */
            call4(0x80023F04u, idx, 0, 0, 0); /* HudUpdatePlayers(index) */
            I16(p + 0x1B4) = 0xF0;
        }
    } else if (mode == 1) {
        for (uint32_t i = 0; i < 4; i++) {
            U32(0x8021D6F0u + 4u * i) = U32(0x80204160u + 4u * i);
            U32(0x8021D790u + 4u * i) = U32(0x80204170u + 4u * i);
            U16(0x80204150u + 2u * i) = U16(0x80204148u + 2u * i);
        }
    } else if (mode == 2) {
        U32(0x8021CC98u) = U32(0x802041ACu);
        U32(0x8021CF5Cu) = U32(0x802041B0u);
        U32(0x8021CF50u) = U32(0x802041B4u);
    }
    gdl_guest_frame_release();
}
