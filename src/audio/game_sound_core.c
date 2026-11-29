/* Module game_sound, part 1: the cue table, the voice table, the delayed cue queues and the play commands.
 * Every sound of the game ends in AudioPlaySound (0x800461A8), which sends a three-halfword command to the DCS
 * board driver (FN_DCS_PLAY) and records the cue in the cue table; the voice commands (stop, volume, pan) are
 * two-halfword packets (FN_DCS_SEND). */
#include "audio/game_sound.h"
#include "engine/gdl_engine.h"
#include "game/frame_misc.h"
#include "game/item_effects.h"
#ifdef GDL_NATIVE_AUDIO_INPUT
#include "native_audio_input.h"
#include "native_save_kernel.h"
#endif

#define I32(a) GVAR(int32_t, (a))
#define U32(a) GVAR(uint32_t, (a))
#define F32(a) GVAR(float, (a))
#define U16(a) GVAR(uint16_t, (a))
#define S16(a) GVAR(int16_t, (a))

#define STR_GS_BANK_NOT_LOADED 0x80129654u /* "AUDIO: Sound in bank that wasn't loaded: %s %s" */

/* ---- the sound log and the cue table ---- */

/* 0x8004474C
 * Append (index, sound, game time) to the 0x400-entry sound log ring. */
void SoundLogPush(int32_t sound, int32_t index)
{
    int32_t pos = I32(G_GS_LOG_POS);
    gaddr e = G_GS_LOG + (uint32_t)pos * 12u;
    float now = F32(G_GS_GAME_TIME);

    I32(G_GS_LOG_POS) = pos + 1;
    I32(e) = index;
    I32(e + 4u) = sound;
    F32(e + 8u) = now;
    if (pos + 1 >= GS_LOG_ENTRIES)
        I32(G_GS_LOG_POS) = 0;
}

/* 0x800460CC
 * First free cue slot (use word 0), or -1 when all 32 are in use (counted). */
int32_t AudioCueFree(void)
{
    int32_t i;

    for (i = 0; i < GS_CUE_COUNT; i++)
        if (I32(GS_CUES + (uint32_t)i * GS_CUE_STRIDE + 4u) == 0)
            return i;
    I32(G_GS_CUE_FULL) = I32(G_GS_CUE_FULL) + 1;
    return -1;
}

/* 0x80046110
 * Fill cue `slot`: the sound, volume, position (0 = none), the pan (computed from the position when there is
 * one, else a4), the use word (the priority) and the callback the DCS driver calls when the sound has started. */
void AudioCueSet(int32_t slot, int32_t sound, int32_t vol, gaddr pos, int32_t a4, int32_t prio)
{
    GDL_SAVED_OWN(0x000F0000u); /* raw SW/LW: s0 s1 s2 s3 (saved_width_own.py) */
    gaddr c = GS_CUES + (uint32_t)slot * GS_CUE_STRIDE;
    int32_t pan = a4;

    if (pos != 0)
        pan = AudioPan(pos);
    I32(c + 0x30u) = (int32_t)FN_GS_CUE_STARTED;
    I32(c + 0x34u) = (int32_t)c;
    I32(c) = sound;
    I32(c + 8u) = vol;
    I32(c + 0xCu) = (int32_t)pos;
    I32(c + 0x10u) = pan;
    I32(c + 4u) = prio;
}

/* 0x80045F04
 * The DCS driver's "started" callback for a cue (called with the driver record, +0x18 the voice mask in its high
 * byte, +0x20 the cue): every voice the DCS gave the sound takes (sound, state, end time, position) in the voice
 * table, the sound's last-play time is set, and the sound slot of the emitter code is started per voice; with no
 * voice the slot is started with -1.  The cue is then free. */
void AudioCueStarted(gaddr rec)
{
    GDL_SAVED_OWN(0x00FF0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 s7 (saved_width_own.py) */
    gaddr cue = (gaddr)I32(rec + 0x20u);
    uint32_t mask = (uint32_t)U16(rec + 0x18u) >> 8;
    int32_t sound = I32(cue);
    gaddr bank = (gaddr)I32((gaddr)I32(G_GS_SOUNDS) + 0x10u) + (uint32_t)(sound >> 16) * 0x2Cu;
    gaddr snd = (gaddr)I32((gaddr)I32(G_GS_SOUNDS) + 0x14u) + (uint32_t)((int32_t)S16(bank + 0x26u) + (sound & 0xFFF)) * 0x1Cu;
    int32_t vbl = I32(G_GS_VBL);
    int started = 0;
    int32_t v;

    /* the unsigned conversion of the vertical blank count goes through a double */
    F32(snd + 0x18u) = (float)(double)(uint32_t)vbl;
    for (v = 0; v < GS_VOICE_COUNT; v++) {
        gaddr vo = GS_VOICES + (uint32_t)v * 0x10u;

        if (!((mask >> (uint32_t)v) & 1u))
            continue;
        vbl = I32(G_GS_VBL);
        I32(vo) = sound;
        I32(vo + 4u) = I32(cue + 4u);
        F32(vo + 8u) = F32(snd + 0x14u) * 60.0f + (float)(double)(uint32_t)vbl;
        I32(vo + 0xCu) = I32(cue + 0xCu);
        SoundSlotStart(v, sound, I32(cue + 8u), I32(cue + 0x10u), I32(cue + 4u));
        started = 1;
    }
    if (!started)
        SoundSlotStart(-1, sound, I32(cue + 8u), I32(cue + 0x10u), I32(cue + 4u));
    I32(cue + 4u) = 0;
}

/* 0x800463C0
 * Forget every voice, every cue and every bank's loaded sound slot (the DCS has been reset). */
void AudioCuesReset(void)
{
    int32_t i;

    for (i = 5; i >= 0; i--)
        I32(GS_VOICES + (uint32_t)i * 0x10u + 4u) = 0;
    for (i = 0x1F; i >= 0; i--)
        I32(GS_CUES + (uint32_t)i * GS_CUE_STRIDE + 4u) = 0;
    for (i = 3; i >= 0; i--)
        I32(GS_STREAMS + (uint32_t)i * 0x34u) = -1;
    SoundSlotsReset();
}

/* 0x80046440
 * A five-iteration empty delay loop (a leftover). */
void AudioNop5Loop(void)
{
}

/* ---- pan ---- */

/* 0x80045AC4
 * Pan (0..255) of a sound at world position `pos` seen from the listener's view: the screen x scaled by the pan
 * scale, clamped; 127 (centre) for mono output or no position. */
int32_t AudioPan(gaddr pos)
{
    int32_t x, y, v;

    if (I32(G_GS_MONO) == 0 && pos != 0) {
        ViewWorldToScreenInt(I32(G_GS_LISTENER), &x, &y, GPTR(float, pos));
        v = (int32_t)(F32(G_GS_PAN_SCALE) * (float)x);
        if (v < 0)
            return 0;
        if (v >= 0x100)
            return 0xFF;
        return v;
    }
    return 0x7F;
}

/* ---- voices ---- */

/* the DCS voice packets: two halfwords in guest scratch memory */
static void dcs_voice_packet(uint16_t op, uint16_t arg)
{
#ifdef GDL_NATIVE_AUDIO_INPUT
    if (gdl_native_services_enabled()) {
        const uint16_t packet[2] = {op, arg};
        if (!gdl_native_dcs_submit(packet, 2u, 0, 0))
            U32(G_GS_SEND_FAILS) = U32(G_GS_SEND_FAILS) + 1u;
        return;
    }
#endif
    gaddr buf = gdl_guest_alloca(4);
    GPTR(uint16_t, buf)[0] = op;
    GPTR(uint16_t, buf)[1] = arg;
    gdl_call_i4(FN_DCS_SEND, buf, 2, 0, 0);
}

#ifdef GDL_NATIVE_AUDIO_INPUT
static void audio_cue_complete(uint16_t status, uint16_t reply, void *opaque)
{
    gaddr record = (gaddr)(uintptr_t)opaque;

    U16(record + 0x18u) = reply;
    U32(record + 0x14u) = status == 0u ? 1u : status;
    AudioCueStarted(record);
}
#endif
/* 0x80045B40
 * Stop the DCS voices in `mask` (bit v = voice v; only the low seven bits count) and clear their use words. */
int32_t AudioVoiceStop(uint32_t mask)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    int32_t lock = I32(G_GS_LOCK);
    uint32_t v;

    if (I32(G_GS_LOADING) == 0 && (mask & 0x7F) != 0) {
        I32(G_GS_LOCK) = 1;
        dcs_voice_packet(0x55AE, (uint16_t)(mask << 8));
        for (v = 0; v < 6; v++)
            if ((mask >> v) & 1u)
                I32(GS_VOICES + v * 0x10u + 4u) = 0;
        if (lock == 0)
            I32(G_GS_LOCK) = 0;
    }
    return 0;
}

/* 0x80045BF8
 * Stop every voice that plays `sound`. */
void AudioVoiceStopSound(int32_t sound)
{
    GDL_SAVED_OWN(0x000F0000u); /* raw SW/LW: s0 s1 s2 s3 (saved_width_own.py) */
    uint32_t v;

    for (v = 0; v < 6; v++)
        if (I32(GS_VOICES + v * 0x10u) == sound)
            AudioVoiceStop(1u << v);
}

/* 0x80045C64
 * Stop every voice that plays `sound` and is in use; the mask of those voices. */
uint32_t AudioVoiceStopActive(int32_t sound)
{
    GDL_SAVED_OWN(0x003F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 (saved_width_own.py) */
    uint32_t v, mask = 0, bit;

    for (v = 0; v < 6; v++) {
        if (I32(GS_VOICES + v * 0x10u) == sound && I32(GS_VOICES + v * 0x10u + 4u) != 0) {
            bit = 1u << v;
            AudioVoiceStop(bit);
            mask |= bit;
        }
    }
    return mask;
}

/* 0x80045CFC
 * Stop every voice whose use word equals `use`; the mask of those voices. */
uint32_t AudioVoiceStopByUse(int32_t use)
{
    GDL_SAVED_OWN(0x003F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 (saved_width_own.py) */
    uint32_t v, mask = 0, bit;

    for (v = 0; v < 6; v++) {
        if (I32(GS_VOICES + v * 0x10u + 4u) == use) {
            bit = 1u << v;
            AudioVoiceStop(bit);
            mask |= bit;
        }
    }
    return mask;
}

/* 0x80045D88
 * Mask of the voices that play `sound` and are in use. */
uint32_t AudioVoicesPlaying(int32_t sound)
{
    uint32_t v, mask = 0;

    for (v = 0; v < 6; v++)
        if (I32(GS_VOICES + v * 0x10u) == sound && I32(GS_VOICES + v * 0x10u + 4u) != 0)
            mask |= 1u << v;
    return mask;
}

/* 0x80045DD4
 * Mask of the voices whose use word equals `use` (the use word of a cue is its priority). */
uint32_t AudioVoicesByUse(int32_t use)
{
    uint32_t v, mask = 0;

    for (v = 0; v < 6; v++)
        if (I32(GS_VOICES + v * 0x10u + 4u) == use)
            mask |= 1u << v;
    return mask;
}

/* 0x80045E14
 * Set the volume of the voices in `mask`. */
int32_t AudioVoiceVolume(uint32_t mask, uint32_t volume)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    int32_t lock = I32(G_GS_LOCK);

    if (I32(G_GS_LOADING) == 0 && (mask & 0x7F) != 0) {
        I32(G_GS_LOCK) = 1;
        dcs_voice_packet(0x55AB, (uint16_t)((mask << 8) | (volume & 0xFF)));
        if (lock == 0)
            I32(G_GS_LOCK) = 0;
    }
    return 0;
}

/* 0x80045E8C
 * Set the pan of the voices in `mask`. */
int32_t AudioVoicePan(uint32_t mask, uint32_t pan)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    int32_t lock = I32(G_GS_LOCK);

    if (I32(G_GS_LOADING) == 0 && (mask & 0x7F) != 0) {
        I32(G_GS_LOCK) = 1;
        dcs_voice_packet(0x55AC, (uint16_t)((mask << 8) | (pan & 0xFF)));
        if (lock == 0)
            I32(G_GS_LOCK) = 0;
    }
    return 0;
}

/* ---- the delayed cue queues ---- */

/* 0x80046928
 * Empty both delayed cue queues. */
void AudioQueuesReset(void)
{
    int32_t lock = I32(G_GS_LOCK);

    I32(G_GS_LOCK) = 1;
    I32(G_GS_QUEUE_COUNTS) = 0;
    I32(G_GS_QUEUE_COUNTS + 4u) = 0;
    I32(G_GS_QUEUE_TIMES) = 0;
    I32(G_GS_QUEUE_TIMES + 4u) = 0;
    I32(G_GS_QUEUE_FLAG) = 0;
    if (lock == 0)
        I32(G_GS_LOCK) = 0;
}

/* the unsigned vertical blank count as a float (through a double, as the compiled code does) */
static float vbl_float(void)
{
    return (float)(double)(uint32_t)I32(G_GS_VBL);
}

/* 0x80046970
 * Queue a cue (sound, vol, a4, prio) on queue q (0 or 1) unless sound is muted or the queue is full (16).  The
 * cues of a queue play one after the other: each entry's length (`len` seconds * 60 vertical blanks; the sound's
 * own length when `len` is not positive) delays the next.  With `limit` >= 0 an entry that would start more than
 * limit seconds from now is dropped.  The sound's last-play time is set to the planned start.  Returns the
 * entry's length in vertical blanks (0 when dropped). */
float AudioQueuePush(int32_t q, int32_t sound, int32_t vol, int32_t a4, int32_t prio, float len, float limit)
{
    int32_t lock = I32(G_GS_LOCK);
    int32_t n;
    float start, now;
    gaddr e;

    if ((U32(G_GS_GAME_STATE) & 0x8000u) != 0 && I32(G_GS_DEMO_STEP) == 0)
        return 0.0f;
    n = I32(G_GS_QUEUE_COUNTS + (uint32_t)q * 4u);
    if (n >= 0x10)
        return 0.0f;
    if (n <= 0) {
        start = vbl_float();
    } else {
        start = F32(G_GS_QUEUE_TIMES + (uint32_t)q * 4u);
        if (start == 0.0f) {
            start = vbl_float();
            start = start + F32(G_GS_QUEUE_BASE + (uint32_t)q * 0x140u + 0x10u);
        }
        {
            int32_t i;

            for (i = 1; i < n; i++)
                start = start + F32(G_GS_QUEUE_BASE + (uint32_t)q * 0x140u + (uint32_t)i * 0x14u + 0x10u);
        }
        if (0.0f <= limit) {
            now = vbl_float();
            if (limit * 60.0f < start - now)
                return 0.0f;
        }
    }
    if (sound >= 0) {
        gaddr root = (gaddr)I32(G_GS_SOUNDS);
        gaddr bank = (gaddr)I32(root + 0x10u) + (uint32_t)(sound >> 16) * 0x2Cu;
        int32_t idx = (int32_t)S16(bank + 0x26u) + (sound & 0xFFF);
        gaddr snd = (gaddr)I32(root + 0x14u) + (uint32_t)idx * 0x1Cu;

        if (len <= 0.0f)
            len = F32(snd + 0x14u) * 60.0f;
        F32(snd + 0x18u) = start;
    }
    e = G_GS_QUEUE_BASE + (uint32_t)q * 0x140u + (uint32_t)n * 0x14u;
    I32(e) = sound;
    I32(e + 4u) = vol;
    I32(e + 8u) = a4;
    F32(e + 0x10u) = len;
    I32(e + 0xCu) = prio;
    I32(G_GS_LOCK) = 1;
    I32(G_GS_QUEUE_COUNTS + (uint32_t)q * 4u) = n + 1;
    if (lock == 0)
        I32(G_GS_LOCK) = 0;
    return len;
}

/* 0x80046BE0
 * Queue a cue on queue 0. */
float AudioQueue0(int32_t sound, int32_t vol, int32_t a4, int32_t prio, float len, float limit)
{
    return AudioQueuePush(0, sound, vol, a4, prio, len, limit);
}

/* 0x80046C28
 * Queue a cue on queue 0 at the default volume (0x7F, 0x7F). */
float AudioQueue0Default(int32_t sound, uint32_t len_bits, uint32_t limit_bits, int32_t prio)
{
    return AudioQueuePush(0, sound, 0x7F, 0x7F, prio, gdl_bits_float(len_bits), gdl_bits_float(limit_bits));
}

/* 0x80046C60
 * Queue a cue on queue 1, except while the world word 0x8021CE9C is 3 or more (nothing is queued then). */
float AudioQueue1(int32_t sound, int32_t vol, int32_t a4, int32_t prio, float len, float limit)
{
    if (I32(G_GS_QUEUE1_OFF) < 3)
        return AudioQueuePush(1, sound, vol, a4, prio, len, limit);
    return 0.0f;
}

/* 0x80046CC4
 * Queue a cue on queue 1 at volume 0xC0, priority 0x7F, with `a4`=2. */
float AudioQueue1Default(int32_t sound, uint32_t len_bits, uint32_t limit_bits)
{
    return AudioQueuePush(1, sound, 0xC0, 0x7F, 2, gdl_bits_float(len_bits), gdl_bits_float(limit_bits));
}

/* 0x80046634
 * Pump the queues once per frame: for a non-empty queue, when its release time is not set play the head cue and set
 * the release time to now + the head's length; when it has passed, shift the entries down and clear it.  Returns 1
 * while any queue is non-empty (0 while a bank loads or the layer is locked). */
uint32_t AudioQueuePump(void)
{
    GDL_SAVED_OWN(0x40FF0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 s7 fp (saved_width_own.py) */
    uint32_t busy = 0;
    int32_t q;

    if (I32(G_GS_LOADING) != 0)
        return 0;
    if (I32(G_GS_LOCK) != 0)
        return busy;
    for (q = 0; q < 2; q++) {
        gaddr entries = G_GS_QUEUE_BASE + (uint32_t)q * 0x140u;
        gaddr tp = G_GS_QUEUE_TIMES + (uint32_t)q * 4u;
        int32_t n = I32(G_GS_QUEUE_COUNTS + (uint32_t)q * 4u);

        if (n <= 0)
            continue;
        busy = 1;
        if (F32(tp) == 0.0f) {
            if (I32(entries) >= 0)
                AudioPlaySound(-1, I32(entries), I32(entries + 4u), 0, I32(entries + 8u), I32(entries + 0xCu));
            F32(tp) = vbl_float() + F32(entries + 0x10u);
        } else if (F32(tp) <= vbl_float()) {
            int32_t i;

            for (i = 1; i < n; i++) {
                gaddr from = entries + (uint32_t)i * 0x14u, to = from - 0x14u;

                I32(to) = I32(from);
                I32(to + 4u) = I32(from + 4u);
                I32(to + 8u) = I32(from + 8u);
                I32(to + 0xCu) = I32(from + 0xCu);
                I32(to + 0x10u) = I32(from + 0x10u);
            }
            I32(tp) = 0;
            I32(G_GS_QUEUE_COUNTS + (uint32_t)q * 4u) = I32(G_GS_QUEUE_COUNTS + (uint32_t)q * 4u) - 1;
        }
    }
    return busy;
}

/* ---- the play commands ---- */

/* 0x800461A8
 * Play `sound` on DCS channel `chan` (-1: any, with priority `prio`).  While banks load or the board is not ready
 * the cue is queued instead (only an any-channel cue without a position).  A sound in a bank that was never loaded
 * is reported once (bank marked failed).  The three-halfword command is (index, volume << 8 | a4, channel or
 * priority); the cue is recorded and logged. */
uint32_t AudioPlaySound(int32_t chan, int32_t sound, int32_t vol, gaddr pos, int32_t a4, int32_t prio)
{
    GDL_SAVED_OWN(0x00FF0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 s7 (saved_width_own.py) */
    int32_t lock = I32(G_GS_LOCK);

    if (I32(G_GS_LOADING) == 0 && I32(G_GS_DCS_STATUS) >= 0) {
        gaddr root = (gaddr)I32(G_GS_SOUNDS);
        gaddr bank = (gaddr)I32(root + 0x10u) + (uint32_t)(sound >> 16) * 0x2Cu;
        uint16_t base = U16(bank + 0x2Au);
        int32_t idx, slot;
        int32_t cmdchan;
        gaddr cmd;

        if (base == 0) {
            gdl_call_i4(FN_GS_DEBUG_PRINTF, STR_GS_BANK_NOT_LOADED, bank + 0x10u,
                        (gaddr)I32(root + 0x14u) + (uint32_t)((int32_t)S16(bank + 0x26u) + (sound & 0xFFF)) * 0x1Cu, 0);
            U32(G_GS_ERRORS) = U32(G_GS_ERRORS) | 4u;
            U16((gaddr)I32(root + 0x10u) + (uint32_t)(sound >> 16) * 0x2Cu + 0x2Au) = 0xFFFF;
            return 0;
        }
        if (base == 0xFFFF)
            return 0;
        idx = (sound & 0xFFF) + (int32_t)base;
        cmdchan = chan >= 0 ? ((chan & 0x7F) | 0x80) : prio;
        I32(G_GS_LOCK) = 1;
        cmd = gdl_guest_alloca(8);
        GPTR(uint16_t, cmd)[0] = (uint16_t)idx;
        GPTR(uint16_t, cmd)[1] = (uint16_t)((vol << 8) | a4);
        GPTR(uint16_t, cmd)[2] = (uint16_t)cmdchan;
        slot = AudioCueFree();
        if (slot >= 0) {
            AudioCueSet(slot, sound, vol, pos, a4, prio);
            gaddr reply = GS_CUES + (uint32_t)slot * GS_CUE_STRIDE + 0x14u;
#ifdef GDL_NATIVE_AUDIO_INPUT
            if (gdl_native_services_enabled()) {
                if (!gdl_native_dcs_submit(GPTR(const uint16_t, cmd), 3u,
                                           audio_cue_complete,
                                           (void *)(uintptr_t)reply))
                    U32(G_GS_ERRORS) = U32(G_GS_ERRORS) | 2u;
            } else {
#endif
                gdl_guest_regs r = { { 0 } };
                r.a[0] = cmd;
                r.a[1] = 3;
                r.a[2] = reply;
                gdl_guest_call(FN_DCS_PLAY, &r);
                if ((int32_t)r.v0 < 1)
                    U32(G_GS_ERRORS) = U32(G_GS_ERRORS) | 2u;
#ifdef GDL_NATIVE_AUDIO_INPUT
            }
#endif
            SoundLogPush(sound, idx);
        }
        if (lock == 0)
            I32(G_GS_LOCK) = 0;
        return 0;
    }
    if (chan < 0 && pos == 0)
        AudioQueue0(sound, vol, a4, prio, gdl_bits_float(0xBF800000u), gdl_bits_float(0x40000000u));
    return 0;
}

/* 0x80046458
 * Play `sound` at world position `pos` (0: not positional) with volume `vol` and priority `prio`; the pan comes
 * from the position.  Muted in attract mode unless the demo plays sound; a negative sound is no sound. */
uint32_t AudioPlayAt(int32_t sound, gaddr pos, int32_t vol, int32_t prio)
{
    GDL_SAVED_OWN(0x000F0000u); /* raw SW/LW: s0 s1 s2 s3 (saved_width_own.py) */
    uint32_t r;

    if ((U32(G_GS_GAME_STATE) & 0x8000u) == 0 || I32(G_GS_DEMO_STEP) != 0) {
        if (sound < 0)
            return 0;
        r = (uint32_t)AudioPan(pos);
        r = AudioPlaySound(-1, sound, vol, pos, (int32_t)r, prio);
        return r & 0xFFFFu;
    }
    return 0;
}

/* 0x800464EC
 * Play `sound` with explicit pan `pan` and priority `prio`; the same mute rules. */
uint32_t AudioPlayVol(int32_t sound, int32_t pan, int32_t vol, int32_t prio)
{
    uint32_t r;

    if ((U32(G_GS_GAME_STATE) & 0x8000u) == 0 || I32(G_GS_DEMO_STEP) != 0) {
        if (sound < 0)
            return 0;
        r = AudioPlaySound(-1, sound, vol, 0, pan, prio);
        return r & 0xFFFFu;
    }
    return 0;
}

/* 0x8004654C
 * Play `sound` at volume `vol` with priority `prio`, centred (pan 0x7F), no mute rule. */
uint32_t AudioPlayNoPos(int32_t sound, int32_t vol, int32_t prio)
{
    return AudioPlaySound(-1, sound, vol, 0, 0x7F, prio) & 0xFFFFu;
}

/* 0x8004658C
 * Play `sound` at `pos` with the pan slot fixed at 0x7F and priority `prio`; the mute rules of AudioPlayAt (no
 * negative-sound test here). */
uint32_t AudioPlayFixed(int32_t sound, gaddr pos, int32_t vol, int32_t prio)
{
    if ((U32(G_GS_GAME_STATE) & 0x8000u) == 0 || I32(G_GS_DEMO_STEP) != 0)
        return AudioPlaySound(-1, sound, vol, pos, 0x7F, prio) & 0xFFFFu;
    return 0;
}

/* 0x800465F0
 * Stop everything: the DCS board stops all sounds, the queues are emptied and all voices are cleared. */
void AudioStopAll(void)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    I32(G_GS_LOCK) = 1;
#ifdef GDL_NATIVE_AUDIO_INPUT
    if (gdl_native_services_enabled()) {
        const uint16_t stop[2] = {0x55AE, 0x3F00};
        if (!gdl_native_dcs_submit(stop, 2u, 0, 0))
            I32(G_GS_ERRORS) = I32(G_GS_ERRORS) + 1;
    } else
#endif
        gdl_call_i4(FN_DCS_STOP_ALL, 0, 0, 0, 0);
    I32(G_GS_PLAYING_SONG) = 0;
    AudioQueuesReset();
    AudioVoiceStop(0x7F);
    I32(G_GS_LOCK) = 0;
}

/* 0x80046828
 * The wait loop of a screen: poll the pump once per call.  While a queue is busy count `ticks` into a 50,000,000
 * budget (past it the layer reports the error, fatal only in a development build); when no queue is busy (and no
 * voice has a pending end time) the count restarts.  Returns 1 while busy. */
uint32_t AudioWaitPlay(int32_t ticks)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    int32_t v;

    gdl_hw_write8(0xA4207000u, 0);
    gdl_call_i4(FN_GS_STATUS_LED, 0x83, 1, 0, 0);
    if (AudioQueuePump() != 0) {
        I32(G_GS_WAIT_PLAY) = I32(G_GS_WAIT_PLAY) + ticks;
        if (I32(G_GS_WAIT_PLAY) > 50000000) {
            if (I32(G_GS_RELEASE) != 0) {
                gdl_call_i4(FN_GS_DEBUG_PRINTF, STR_GS_WAIT_PLAY, 0, 0, 0);
                I32(G_GS_PLAY_TIMEOUTS) = I32(G_GS_PLAY_TIMEOUTS) + 1;
                return 0;
            }
            gdl_call_i4(FN_GS_FATAL_ERROR, STR_GS_WAIT_PLAY, 0, 0, 0);
        }
        return 1;
    }
    for (v = 0; v < GS_VOICE_COUNT; v++) {
        gaddr vo = GS_VOICES + (uint32_t)v * 0x10u;

        if (I32(vo) != 0 && 0.0f < F32(vo + 8u) && F32(G_GS_GAME_TIME) < F32(vo + 8u))
            break; /* (no effect: the count is restarted either way) */
    }
    I32(G_GS_WAIT_PLAY) = 0;
    return 0;
}

/* ---- level cue table entries (DAT_8015461C + 0x2C: 0x18-byte entries, +0x10 the sound) ---- */

/* 0x80046D00
 * The level cue entry `n` (a pointer), or 0 when n is negative or the entry has no sound. */
gaddr LevelCueEntry(int32_t n)
{
    gaddr e;

    if (n < 0)
        return 0;
    e = (gaddr)I32((gaddr)I32(G_GS_LEVEL_CUES) + 0x2Cu) + (uint32_t)n * 0x18u;
    if (I32(e + 0x10u) < 0)
        return 0;
    return e;
}

/* 0x80046D38
 * Play the sound of level cue entry `n` at `pos`, with the volume (+0x14, default 0xE0) and priority (+0x16,
 * default 0x7E) of the entry. */
uint32_t LevelCuePlay(int32_t n, gaddr pos)
{
    gaddr e;
    int32_t vol, prio;

    if (n < 0)
        return 0;
    e = (gaddr)I32((gaddr)I32(G_GS_LEVEL_CUES) + 0x2Cu) + (uint32_t)n * 0x18u;
    if (I32(e + 0x10u) < 0)
        return 0;
    vol = S16(e + 0x14u);
    prio = S16(e + 0x16u);
    if (vol == 0)
        vol = 0xE0;
    if (prio == 0)
        prio = 0x7E;
    return AudioPlayAt(I32(e + 0x10u), pos, vol, prio) & 0xFFFFu;
}
