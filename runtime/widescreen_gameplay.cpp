// SPDX-License-Identifier: BSD-3-Clause
// Widescreen gameplay: the arcade's 4:3 gameplay rules, widened to the 3D view the port draws.
// Design, measurements and limits: docs/widescreen_gameplay.md. Summary:
//
//  * Off (default, GDL_WIDE_ACTIVATION unset or 0, or a 4:3 view): the pc-event handler returns at once and
//    no guest word is written. The run is byte-identical to the arcade (160 s gate).
//  * On: at every game frame (pc event 0x80015528, the return of MBDrawFrame in GameMainLoop):
//      - data: the play-area limits G_SCREEN_LEFT / G_SCREEN_RIGHT (written only by CameraInitAll, read only
//        by PlayerScreenEdgeLimit, PlayerSpawnTryAt, CameraZoomGoal, CameraProbeFit and CameraGameplayFollow)
//        are widened about their centre to play_extent;
//      - data: the game views' horizontal frustum (MBView tan_h / cos_h, 4 views) is widened to view_extent for
//        the game logic, so every gameplay visibility test (MBSphereInView: EnemyFrameUpdate "in view", generator
//        gate and placed creatures in EnemyUpdateAll, EnemyNearestPlayerDist, transporters, pickups) runs translated
//        at full speed with the wide view; a wrapper at the entry of MBDrawFrame puts the 4:3 values back for the
//        draw (the game's own render cull, triangle clipping and the Glide workload stay exactly 4:3) and the next
//        frame event widens them again;
//      - code (entry word -> `j variant; nop`; the translated function refuses the changed first word and the
//        dispatcher runs the variant on the exact fallback interpreter, runtime/guest_interp.h):
//          EnemyIsOnScreen 0x8003D6D4 (generators, aim assist, item targeting): the original answer (the 4:3
//                                      draw's visible bit), or else the (wide) sphere test;
//          CameraFitExtent 0x80056DF0 (camera fit): horizontal reach over half the width * play_extent;
//          MBDrawFrame 0x800A6474     the draw wrapper above (once per frame);
//        and one word: the placed-creature distance test at 0x8003F888 (50 from camera 0's target) jumps to a
//        variant that measures the distance with the sideways part (along the camera's right axis) divided by
//        view_extent: the reach grows only across the screen, never in depth (a round 50 * view_extent made
//        creatures far up the screen, outside the picture, appear early; removed 2026-11-20 for that reason).
//    The game's own render cull stays 4:3 (the Glide workload is unchanged); the wide picture comes from the
//    scene source's port-side cull (docs/scene_render.md section 5).
#include "widescreen_gameplay.h"
#include "recomp.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#endif

extern "C" {
void gdl_set_pc_event_handler(void (*handler)(recomp_context*, uint8_t*, uint32_t, void*), void* user);
// Resolved aspect of the scene source's 3D view (0 until known). Optional: defined by the scene source when
// it publishes it; without it the aspect comes from GDL_WIDE_ASPECT / GDL_SCENE_ASPECT / the offscreen or
// primary display size.
float gdl_scene_view_aspect(void) __attribute__((weak));
// Latest value of a setting the menu applied at run time (scene source's store; startup environment otherwise).
const char* gdl_scene_setting(const char* name) __attribute__((weak));
}

namespace gdl::widescreen {
namespace {

constexpr uint32_t kGuestBase = 0x80000000u;
constexpr uint32_t kFramePc = 0x80015528u;         // return of MBDrawFrame in GameMainLoop
constexpr uint32_t kLoadFramePc = 0x800136B8u;     // return of MBDrawFrame in the loading helper FUN_800135D8
constexpr uint32_t kViews = 0x8024AF60u, kViewStride = 0x138u; // MBView[4] (src/include/gdl_structs.h)

// Guest globals (src/game/camera.h).
constexpr uint32_t kScreenLeft = 0x8021CECCu, kScreenRight = 0x8021CF38u;
constexpr uint32_t kGameState = 0x8021CC00u;
constexpr uint32_t kPlayers = 0x8021E3F0u, kPlayerStride = 0x964u, kPlState = 0xC8u, kPlScreenX = 0x830u;

// Patch region: 0x80001000..0x8000FFFF is zero in the game image, has no translated code and is never
// written (every 4 KiB page hashed at all 4,397 frames of the 160 s oracle trace).
constexpr uint32_t kRegion = 0x8000F000u, kRegionEnd = 0x8000F800u;
constexpr uint32_t kParam = kRegion;               // +0 magic, +4 view_extent, +8 play_extent, +0xC.. counters
constexpr uint32_t kMagic = 0x50475357u;           // "WSGP"
constexpr uint32_t kViewK = kParam + 4, kPlayK = kParam + 8;
constexpr uint32_t kCntEisWide = kParam + 0x0C, kCntDraw = kParam + 0x10, kCntEis = kParam + 0x14, kCntFit = kParam + 0x18;
constexpr uint32_t kDrawW0 = kParam + 0x20, kDrawW1 = kParam + 0x24, kDrawJ = kParam + 0x28; // MBDrawFrame entry words
constexpr uint32_t kViewParam = kParam + 0x40;     // per view: wide tan_h, wide cos_h, base tan_h, base cos_h
constexpr uint32_t kCamDist = 0x8022C290u + 0x94u;  // camera 0 eye distance (G_GAME_CAMERAS + CAM_DIST)
constexpr uint32_t kEisW = kRegion + 0x100;        // EnemyIsOnScreen, wide
constexpr uint32_t kDrawW = kRegion + 0x200;       // MBDrawFrame wrapper
constexpr uint32_t kFitCopy = kRegion + 0x400;     // CameraFitExtent with the widened horizontal reach
constexpr uint32_t kPlacedVar = kRegion + 0x700;   // placed-creature distance, elliptical (sideways reach widened)
constexpr uint32_t kRight = kParam + 0x90;         // camera right axis (unit, world) x, y, z; +0xC: 1 - 1/view_extent^2
constexpr uint32_t kCoef = kRight + 0xC;
constexpr uint32_t kCntPlaced = kParam + 0x1C;
constexpr uint32_t kLimits = kParam + 0x80;        // play-area limits: 4:3 left, right, widened left, right (apply_limits)
constexpr int32_t kLimitRange = 1 << 20;           // screen limits are pixel columns: anything beyond is not a limit

// Patched functions: entry, word count, FNV-1a 64 of the original words (from the game image), first words.
struct Target { uint32_t entry, words; uint64_t fnv; uint32_t w0, w1; uint32_t variant; const char* name; };
constexpr Target kDraw{0x800A6474u, 86, 0xa61e96f279228c8eull, 0x27bdffd8u, 0xafbf0020u, kDrawW, "MBDrawFrame"};
constexpr Target kEis{0x8003D6D4u, 31, 0x5a5f0ca1d47d2d47ull, 0x27bdffe8u, 0xafbf0010u, kEisW, "EnemyIsOnScreen"};
constexpr Target kFit{0x80056DF0u, 142, 0x1a3222c523676b07ull, 0x27bdff98u, 0xafb5003cu, kFitCopy, "CameraFitExtent"};
constexpr Target kTargets[] = {kEis, kFit, kDraw};
constexpr uint32_t kFitDivPc = 0x80056F8Cu, kFitDivWord = 0x46011083u; // div.s $f2, $f2, $f1 (reach / half width)
// Placed creatures (class-4 items, inline in EnemyUpdateAll 0x8003EA7C): a creature appears when its spot is in view
// AND within 50 of camera 0's target: `lui $at, 0x4248` (50.0f) at 0x8003F888, a block leader (target of the bc1t at
// 0x8003F874; the live code-word check stops there and the interpreter runs the changed word). At that point $f2 is
// the distance and 0x60..0x68($sp) hold target - spot (stored at 0x8003F840/50/78). Wide: `j kPlacedVar` (the
// original delay slot `mtc1 $at, $f0` is harmless), the variant sets $f2 = sqrt(d^2 - c * lat^2), c = 1 - 1/k^2,
// lat = (target - spot) . right, then `lui $at, 0x4248; j 0x8003F890; mtc1 $at, $f0` as the original.
constexpr uint32_t kPlacedPc = 0x8003F888u, kPlacedWord = 0x3C014248u, kPlacedNext = 0x8003F890u;
constexpr uint32_t kCurView = 0x8021D1F4u;         // current MBView pointer

// ---- MIPS encoding
enum : uint32_t { ZERO = 0, AT = 1, V0 = 2, V1 = 3, A0 = 4, A1 = 5, A2 = 6, A3 = 7, T0 = 8, T1 = 9, T2 = 10, S0 = 16, SP = 29, RA = 31 };
constexpr uint32_t I(uint32_t op, uint32_t rs, uint32_t rt, int32_t imm) { return op << 26 | rs << 21 | rt << 16 | (uint32_t(imm) & 0xFFFFu); }
constexpr uint32_t addiu(uint32_t rt, uint32_t rs, int32_t v) { return I(0x09, rs, rt, v); }
constexpr uint32_t andi(uint32_t rt, uint32_t rs, int32_t v) { return I(0x0C, rs, rt, v); }
constexpr uint32_t lb(uint32_t rt, int32_t o, uint32_t b) { return I(0x20, b, rt, o); }
constexpr uint32_t lbu(uint32_t rt, int32_t o, uint32_t b) { return I(0x24, b, rt, o); }
constexpr uint32_t lhu(uint32_t rt, int32_t o, uint32_t b) { return I(0x25, b, rt, o); }
constexpr uint32_t sltiu(uint32_t rt, uint32_t rs, int32_t v) { return I(0x0B, rs, rt, v); }
constexpr uint32_t lui(uint32_t rt, uint32_t v) { return I(0x0F, 0, rt, int32_t(v)); }
constexpr uint32_t lw(uint32_t rt, int32_t o, uint32_t b) { return I(0x23, b, rt, o); }
constexpr uint32_t sw(uint32_t rt, int32_t o, uint32_t b) { return I(0x2B, b, rt, o); }
constexpr uint32_t ld(uint32_t rt, int32_t o, uint32_t b) { return I(0x37, b, rt, o); }
constexpr uint32_t sd(uint32_t rt, int32_t o, uint32_t b) { return I(0x3F, b, rt, o); }
constexpr uint32_t lwc1(uint32_t ft, int32_t o, uint32_t b) { return I(0x31, b, ft, o); }
constexpr uint32_t swc1(uint32_t ft, int32_t o, uint32_t b) { return I(0x39, b, ft, o); }
constexpr uint32_t ldc1(uint32_t ft, int32_t o, uint32_t b) { return I(0x35, b, ft, o); }
constexpr uint32_t sdc1(uint32_t ft, int32_t o, uint32_t b) { return I(0x3D, b, ft, o); }
constexpr uint32_t or_(uint32_t rd, uint32_t rs, uint32_t rt) { return rs << 21 | rt << 16 | rd << 11 | 0x25u; }
constexpr uint32_t jr(uint32_t rs) { return rs << 21 | 0x08u; }
constexpr uint32_t j(uint32_t t) { return 0x02u << 26 | ((t >> 2) & 0x03FFFFFFu); }
constexpr uint32_t jal(uint32_t t) { return 0x03u << 26 | ((t >> 2) & 0x03FFFFFFu); }
constexpr uint32_t mtc1(uint32_t rt, uint32_t fs) { return 0x11u << 26 | 0x04u << 21 | rt << 16 | fs << 11; }
constexpr uint32_t mfc1(uint32_t rt, uint32_t fs) { return 0x11u << 26 | rt << 16 | fs << 11; }
constexpr uint32_t fops(uint32_t fn, uint32_t fd, uint32_t fs, uint32_t ft) { return 0x11u << 26 | 0x10u << 21 | ft << 16 | fs << 11 | fd << 6 | fn; }
constexpr uint32_t add_s(uint32_t fd, uint32_t fs, uint32_t ft) { return fops(0, fd, fs, ft); }
constexpr uint32_t mul_s(uint32_t fd, uint32_t fs, uint32_t ft) { return fops(2, fd, fs, ft); }
constexpr uint32_t div_s(uint32_t fd, uint32_t fs, uint32_t ft) { return fops(3, fd, fs, ft); }
constexpr uint32_t sqrt_s(uint32_t fd, uint32_t fs) { return fops(4, fd, fs, 0); }
constexpr uint32_t sub_s(uint32_t fd, uint32_t fs, uint32_t ft) { return fops(1, fd, fs, ft); }
constexpr uint32_t mov_s(uint32_t fd, uint32_t fs) { return fops(6, fd, fs, 0); }
constexpr uint32_t c_lt_s(uint32_t fs, uint32_t ft) { return fops(0x3C, 0, fs, ft); }
constexpr uint32_t bc1f(int32_t off) { return 0x11u << 26 | 0x08u << 21 | (uint32_t(off) & 0xFFFFu); }
constexpr uint32_t kNop = 0;
constexpr uint32_t hi(uint32_t a) { return (a + 0x8000u) >> 16; }
constexpr int32_t lo(uint32_t a) { return int32_t(int16_t(a & 0xFFFFu)); }

struct Code {
    uint32_t base;
    std::vector<uint32_t> w;
    uint32_t pc() const { return base + uint32_t(w.size()) * 4u; }
    void operator()(uint32_t x) { w.push_back(x); }
    // beq/bne to a later index, patched by fix()
    size_t branch(uint32_t op, uint32_t rs, uint32_t rt) { w.push_back(I(op, rs, rt, 0)); return w.size() - 1; }
    void fix(size_t at) { w[at] = (w[at] & 0xFFFF0000u) | (uint32_t(int32_t(w.size()) - int32_t(at) - 1) & 0xFFFFu); }
    void count(uint32_t counter) { // counter += 1 (at, t0)
        w.push_back(lui(AT, hi(counter))); w.push_back(lw(T0, lo(counter), AT));
        w.push_back(addiu(T0, T0, 1)); w.push_back(sw(T0, lo(counter), AT));
    }
};

// EnemyIsOnScreen, wide. The original (0x8003D6D4) answers from the 4:3 draw for an item already on screen (flag
// 0x4000) whose node is not hidden: the visible bit of its animation root node, or of its node (a node that is not an
// object counts as visible); otherwise it tests the item's sphere with MBSphereInView. The variant keeps every
// original answer that is "on screen" and replaces a 4:3 "not drawn" by the sphere test, which during the game logic
// uses the widened view. Leaf code except the sphere call (tail call, or one frame to count wide-only answers).
Code eis_wide() {
    Code c{kEisW, {}};
    c.count(kCntEis);
    c(lhu(V0, 0xAC, A0)); c(andi(V0, V0, 0x4000));
    const size_t to_sphere1 = c.branch(0x04, V0, ZERO); c(kNop);
    c(lw(A1, 0x4, A0)); c(lw(V0, 0x4, A1)); c(andi(V0, V0, 0x2));
    const size_t to_sphere2 = c.branch(0x05, V0, ZERO); c(kNop);
    c(lw(V0, 0x54, A0));
    const size_t to_noroot = c.branch(0x04, V0, ZERO); c(kNop);
    c(lw(V0, 0x0, V0)); c(lbu(V0, 0x1, V0)); c(andi(V0, V0, 0x10));
    const size_t ret1 = c.branch(0x05, V0, ZERO); c(kNop);
    const size_t to_wide1 = c.branch(0x04, ZERO, ZERO); c(kNop);
    c.fix(to_noroot);                                           // no animation tree: the node itself
    c(lb(V1, 0x0, A1)); c(addiu(V0, ZERO, 2));
    const size_t ret_one = c.branch(0x05, V1, V0); c(addiu(V0, ZERO, 1));   // not an object: 1 (delay slot)
    c(lbu(V0, 0x1, A1)); c(andi(V0, V0, 0x10));
    const size_t ret2 = c.branch(0x05, V0, ZERO); c(kNop);
    c.fix(to_wide1);                                            // drawn 4:3 said no: wide sphere test, counted
    c(addiu(SP, SP, -0x20)); c(sw(RA, 0x18, SP));
    c(lw(A1, 0xBC, A0)); c(jal(0x800A48F0u)); c(addiu(A0, A0, 0x3C));
    const size_t skip = c.branch(0x04, V0, ZERO); c(kNop);
    c.count(kCntEisWide);
    c.fix(skip);
    c(lw(RA, 0x18, SP)); c(jr(RA)); c(addiu(SP, SP, 0x20));
    c.fix(ret1); c.fix(ret_one); c.fix(ret2);
    c(jr(RA)); c(kNop);
    c.fix(to_sphere1); c.fix(to_sphere2);                       // as the original: the item sphere
    c(lw(A1, 0xBC, A0)); c(j(0x800A48F0u)); c(addiu(A0, A0, 0x3C));
    return c;
}

// MBDrawFrame wrapper: put the 4:3 frustum back into every view the frame event widened (only where the view still
// holds the widened value: a view the game set up again in the meantime keeps its new values), restore the entry
// words, run the translated MBDrawFrame, patch the entry again. Registers: at, t0..t2 only (a0..a3 and v0 pass).
Code draw_wrapper() {
    Code c{kDrawW, {}};
    c(addiu(SP, SP, -0x20)); c(sw(RA, 0x18, SP));
    c.count(kCntDraw);
    for (uint32_t i = 0; i < 4; ++i) {
        const uint32_t v = kViews + i * kViewStride, pv = kViewParam + i * 16u;
        c(lui(T2, hi(v))); c(addiu(T2, T2, lo(v)));
        c(lui(AT, hi(pv))); c(addiu(AT, AT, lo(pv)));
        c(lw(T0, 0x24, T2)); c(lw(T1, 0x0, AT));
        const size_t skip = c.branch(0x05, T0, T1); c(kNop);
        c(lw(T0, 0x8, AT)); c(sw(T0, 0x24, T2)); c(lw(T0, 0xC, AT)); c(sw(T0, 0x34, T2));
        c.fix(skip);
    }
    c(lui(AT, hi(kDrawW0))); c(lw(T0, lo(kDrawW0), AT)); c(lw(T1, lo(kDrawW1), AT));
    c(lui(T2, hi(kDraw.entry))); c(sw(T1, lo(kDraw.entry + 4), T2)); c(sw(T0, lo(kDraw.entry), T2));
    c(jal(kDraw.entry)); c(kNop);
    c(lui(AT, hi(kDrawJ))); c(lw(T0, lo(kDrawJ), AT));
    c(lui(T2, hi(kDraw.entry))); c(sw(ZERO, lo(kDraw.entry + 4), T2)); c(sw(T0, lo(kDraw.entry), T2));
    c(lw(RA, 0x18, SP)); c(jr(RA)); c(addiu(SP, SP, 0x20));
    return c;
}

// CameraFitExtent with `reach / half` replaced by `reach / (half * play_extent)`. The four new words go in
// place of the division; every branch of the function lies before it (verified: beql 0x80056EA0 and
// bne 0x80056F34, both into the tracked-object loop), so the copy needs no other change.
std::vector<uint32_t> fit_wide(const uint32_t* words) {
    const uint32_t split = (kFitDivPc - kFit.entry) / 4u;
    std::vector<uint32_t> out(words, words + split);
    out.push_back(lui(AT, hi(kCntFit))); out.push_back(lw(T0, lo(kCntFit), AT));   // t0 is free here
    out.push_back(addiu(T0, T0, 1)); out.push_back(sw(T0, lo(kCntFit), AT));
    out.push_back(lui(AT, hi(kPlayK))); out.push_back(lwc1(4, lo(kPlayK), AT));
    out.push_back(mul_s(4, 1, 4)); out.push_back(div_s(2, 2, 4));
    out.insert(out.end(), words + split + 1, words + kFit.words);
    return out;
}

// Placed-creature distance, elliptical. Runs mid-EnemyUpdateAll on the interpreter: touches only $at, $f0, $f2 (dead
// or set by the original block) and saves $t0, $f4, $f6 (64-bit) in its own frame.
Code placed_wide() {
    Code c{kPlacedVar, {}};
    c(addiu(SP, SP, -0x20));
    c(sdc1(4, 0x08, SP)); c(sdc1(6, 0x10, SP)); c(sd(T0, 0x18, SP));                            // full 64-bit registers
    c.count(kCntPlaced);
    c(lui(AT, hi(kRight)));
    c(lwc1(0, 0x80, SP)); c(lwc1(4, lo(kRight), AT)); c(mul_s(6, 0, 4));                       // 0x60($sp) + 0x20
    c(lwc1(0, 0x84, SP)); c(lwc1(4, lo(kRight + 4), AT)); c(mul_s(0, 0, 4)); c(add_s(6, 6, 0));
    c(lwc1(0, 0x88, SP)); c(lwc1(4, lo(kRight + 8), AT)); c(mul_s(0, 0, 4)); c(add_s(6, 6, 0));
    c(mul_s(6, 6, 6)); c(lwc1(4, lo(kCoef), AT)); c(mul_s(6, 6, 4));                           // c * lat^2
    c(mul_s(0, 2, 2)); c(sub_s(0, 0, 6));                                                       // d^2 - c * lat^2
    c(mtc1(ZERO, 4)); c(c_lt_s(0, 4)); c(bc1f(2)); c(kNop); c(mov_s(0, 4));                     // rounding: never < 0
    c(sqrt_s(2, 0));
    c(ldc1(4, 0x08, SP)); c(ldc1(6, 0x10, SP)); c(ld(T0, 0x18, SP));
    c(addiu(SP, SP, 0x20));
    c(kPlacedWord); c(j(kPlacedNext)); c(mtc1(AT, 0));
    return c;
}

uint64_t fnv(const uint32_t* w, uint32_t n) {
    uint64_t h = 0xcbf29ce484222325ull;
    for (uint32_t i = 0; i < n; ++i)
        for (int b = 0; b < 4; ++b) { h ^= (w[i] >> (8 * b)) & 0xFFu; h *= 0x100000001b3ull; }
    return h;
}

struct State {
    bool configured = false, requested = false, census = false, installed = false, refused = false, mech_test = false;
    bool party = false;     // an online party runs: every PC keeps the arcade 4:3 rules (party_hold)
    uint32_t placed_word = 0;
    uint32_t view_wide[4] = {}, view_base_tan[4] = {}, view_base_cos[4] = {};
    bool view_have[4] = {};
    std::string aspect_text;
    float fixed_aspect = 0.0f;  // > 0 when the aspect is a number
    float safe_area = 1.0f;
    ViewDescription vd;
    int32_t base_left = 0, base_right = 0, wide_left = 0, wide_right = 0;
    bool have_lr = false;
    uint64_t frames = 0, installs = 0, uninstalls = 0, lr_applied = 0;
    float player_min_x = 1e9f, player_max_x = -1e9f;
    FILE* log = nullptr;
    // census (GDL_WIDE_CENSUS or GDL_WIDE_LOG): creatures by where their centre is on screen
    double dist_sum = 0; uint64_t dist_n = 0;
    uint64_t c_in43 = 0, c_in43_moving = 0, c_side = 0, c_side_moving = 0, c_beyond = 0, c_first_side = 0, c_first_43 = 0, c_first_beyond = 0, p_side = 0;
    float prev_pos[25][3] = {};
    uint32_t prev_node[25] = {};
    uint32_t last_counters[5] = {};
} g;

uint32_t& word(uint8_t* rdram, uint32_t a) { return *reinterpret_cast<uint32_t*>(rdram + (a - kGuestBase)); }
float& fword(uint8_t* rdram, uint32_t a) { return *reinterpret_cast<float*>(rdram + (a - kGuestBase)); }

float env_float(const char* name, float fallback) {
    const char* v = std::getenv(name);
    if (!v || !*v) return fallback;
    char* end = nullptr;
    const double d = std::strtod(v, &end);
    return end != v ? float(d) : fallback;
}

float parse_aspect(const std::string& s) {
    if (s.empty() || s == "4:3") return 4.0f / 3.0f;
    const size_t colon = s.find(':');
    if (colon != std::string::npos) {
        const double a = std::strtod(s.c_str(), nullptr), b = std::strtod(s.c_str() + colon + 1, nullptr);
        return b > 0 ? float(a / b) : 4.0f / 3.0f;
    }
    if (s == "window") return 0.0f;
    const double v = std::strtod(s.c_str(), nullptr);
    return v > 1.3 && v < 4.0 ? float(v) : 4.0f / 3.0f;   // the scene source's rule (1.3 or less = 4:3)
}

bool flag(const char* v) { return v && *v && std::strcmp(v, "0") != 0; }

// GDL_WIDE_ACTIVATION as the menu last applied it (live: Apply switches widescreen gameplay without a restart).
bool requested_now() {
    return flag(gdl_scene_setting ? gdl_scene_setting("GDL_WIDE_ACTIVATION") : std::getenv("GDL_WIDE_ACTIVATION"));
}

void configure() {
    g.configured = true;
    g.requested = requested_now();
    const char* census = std::getenv("GDL_WIDE_CENSUS");   // measurement only: reads guest RAM, writes nothing
    g.census = census && *census && std::strcmp(census, "0") != 0;
    // GDL_WIDE_MECHANISM_TEST=1 (diagnostic, with GDL_WIDE_ACTIVATION=1): install the variants with all extents 1, to
    // measure what the mechanism itself costs on an (almost) unchanged game.
    const char* mech = std::getenv("GDL_WIDE_MECHANISM_TEST");
    g.mech_test = mech && *mech && std::strcmp(mech, "0") != 0;
    const char* forced = std::getenv("GDL_WIDE_ASPECT");      // diagnostic override
    const char* scene = std::getenv("GDL_SCENE_ASPECT");
    g.aspect_text = forced && *forced ? forced : scene ? scene : "4:3";
    g.fixed_aspect = parse_aspect(g.aspect_text);
    g.safe_area = std::clamp(env_float("GDL_SAFE_AREA", 1.0f), 0.5f, 1.0f);
    if (const char* p = std::getenv("GDL_WIDE_LOG")) g.log = std::fopen(p, "w");
}

// The aspect of the 3D view actually drawn. The scene source's live value wins (widescreen toggled, aspect changed or
// the window resized at run time: gameplay never gets wider than the picture); 0 there means no wide view yet -> 4:3.
float resolve_aspect() {
    if (const char* forced = std::getenv("GDL_WIDE_ASPECT"); forced && *forced) return std::max(parse_aspect(forced), 4.0f / 3.0f);
    if (gdl_scene_view_aspect) { const float a = gdl_scene_view_aspect(); return a > 1.0f ? std::max(a, 4.0f / 3.0f) : 4.0f / 3.0f; }
    if (g.fixed_aspect > 0.0f) return g.fixed_aspect;
    if (const char* o = std::getenv("GDL_SCENE_OFFSCREEN")) {
        unsigned w = 0, h = 0;
        if (std::sscanf(o, "%ux%u", &w, &h) == 2 && h) return std::max(float(w) / float(h), 4.0f / 3.0f);
    }
#ifdef _WIN32
    const int w = GetSystemMetrics(SM_CXSCREEN), h = GetSystemMetrics(SM_CYSCREEN);
    return h > 0 ? std::max(float(w) / float(h), 4.0f / 3.0f) : 4.0f / 3.0f;
#else
    return 4.0f / 3.0f;
#endif
}

// Builds the region image (param block + variants) from the live original words; empty when the game's
// words are not the expected ones.
std::vector<uint32_t> build_image(uint8_t* rdram, std::string& why) {
    std::vector<uint32_t> img((kRegionEnd - kRegion) / 4u, 0u);
    auto put = [&](uint32_t at, const std::vector<uint32_t>& w) {
        std::memcpy(&img[(at - kRegion) / 4u], w.data(), w.size() * 4u);
    };
    for (const Target& t : kTargets) {
        const uint32_t* w = &word(rdram, t.entry);
        if (fnv(w, t.words) != t.fnv) { why = std::string(t.name) + " differs from the expected game code"; return {}; }
    }
    if (word(rdram, kFitDivPc) != kFitDivWord) { why = "CameraFitExtent division not found"; return {}; }
    if (word(rdram, kPlacedPc) != kPlacedWord && word(rdram, kPlacedPc) != g.placed_word) { why = "placed-creature distance not found"; return {}; }
    img[0] = kMagic;
    std::memcpy(&img[1], &g.vd.view_extent, 4); std::memcpy(&img[2], &g.vd.play_extent, 4);
    img[(kDrawW0 - kParam) / 4] = kDraw.w0; img[(kDrawW1 - kParam) / 4] = kDraw.w1; img[(kDrawJ - kParam) / 4] = j(kDraw.variant);
    const Code e = eis_wide(), d = draw_wrapper();
    if (e.pc() > kDrawW || d.pc() > kFitCopy) { why = "variant layout overflow (EnemyIsOnScreen " + std::to_string(e.w.size()) + " words, MBDrawFrame wrapper " + std::to_string(d.w.size()) + ")"; return {}; }
    put(kEisW, e.w);
    put(kDrawW, d.w);
    const std::vector<uint32_t> fit = fit_wide(&word(rdram, kFit.entry));
    if (kFitCopy + fit.size() * 4u > kRegionEnd) { why = "variant layout overflow (CameraFitExtent copy " + std::to_string(fit.size()) + " words)"; return {}; }
    put(kFitCopy, fit);
    const Code pw = placed_wide();
    if (pw.pc() > kRegionEnd || kFitCopy + fit.size() * 4u > kPlacedVar) { why = "variant layout overflow (placed-creature variant)"; return {}; }
    put(kPlacedVar, pw.w);
    return img;
}

void install(uint8_t* rdram) {
    std::string why;
    // The region must be untouched (zero) or hold our own image from an earlier install.
    const uint32_t magic = word(rdram, kParam);
    if (magic != kMagic) {
        for (uint32_t a = kRegion; a < kRegionEnd; a += 4)
            if (word(rdram, a) != 0) { why = "patch region 0x8000F000 is in use"; break; }
    }
    std::vector<uint32_t> img;
    if (why.empty()) img = build_image(rdram, why);
    if (img.empty()) {
        if (!g.refused) std::fprintf(stderr, "WIDE gameplay: not installed: %s\n", why.c_str());
        g.refused = true;
        return;
    }
    // Keep the counters of an earlier install.
    if (magic == kMagic) for (uint32_t k = 3; k < 8; ++k) img[k] = word(rdram, kParam + k * 4u);
    std::memcpy(rdram + (kRegion - kGuestBase), img.data(), img.size() * 4u);
    for (const Target& t : kTargets) {   // second word first: it is the delay slot of the entry jump
        word(rdram, t.entry + 4) = kNop;
        word(rdram, t.entry) = j(t.variant);
    }
    g.installed = true;
    ++g.installs;
}

void uninstall(uint8_t* rdram) {
    if (g.placed_word && word(rdram, kPlacedPc) == g.placed_word) word(rdram, kPlacedPc) = kPlacedWord;
    for (uint32_t i = 0; i < 4; ++i) {
        const uint32_t v = kViews + i * kViewStride;
        if (g.view_have[i] && word(rdram, v + 0x24) == g.view_wide[i]) { word(rdram, v + 0x24) = g.view_base_tan[i]; word(rdram, v + 0x34) = g.view_base_cos[i]; }
        g.view_have[i] = false;
    }
    g.placed_word = 0;
    for (const Target& t : kTargets) {
        if (word(rdram, t.entry) == j(t.variant)) { word(rdram, t.entry) = t.w0; word(rdram, t.entry + 4) = t.w1; }
    }
    if (g.have_lr && word(rdram, kScreenLeft) == uint32_t(g.wide_left) && word(rdram, kScreenRight) == uint32_t(g.wide_right)) {
        word(rdram, kScreenLeft) = uint32_t(g.base_left);
        word(rdram, kScreenRight) = uint32_t(g.base_right);
    }
    g.have_lr = false;
    g.installed = false;
    ++g.uninstalls;
}

// Guest RAM restored from a state that was saved while widescreen gameplay was installed (F6 debug state, replay
// resume, a checkpoint of an earlier run or of another window shape) while this module holds no install: the entry
// words are `j variant`, so build_image() would not find the game's code and refuse for good, and with widescreen
// gameplay off the saved variants would keep running. Put the 4:3 game back from what the state itself records:
// entry words, the placed-creature word, every view still holding its recorded wide frustum and the play-area
// limits. Only at a point where no variant runs (frame event, party hold), as uninstall().
void revert_restored(uint8_t* rdram) {
    if (word(rdram, kParam) != kMagic) return;
    bool patched = false;
    for (const Target& t : kTargets)
        if (word(rdram, t.entry) == j(t.variant) && word(rdram, t.entry + 4) == kNop) { word(rdram, t.entry) = t.w0; word(rdram, t.entry + 4) = t.w1; patched = true; }
    if (word(rdram, kPlacedPc) == j(kPlacedVar)) { word(rdram, kPlacedPc) = kPlacedWord; patched = true; }
    if (!patched) return;                          // our own earlier uninstall: nothing of an install is live
    for (uint32_t i = 0; i < 4; ++i) {
        const uint32_t v = kViews + i * kViewStride, pv = kViewParam + i * 16u;
        const uint32_t base = word(rdram, pv + 8);
        float bt; std::memcpy(&bt, &base, 4);
        if (word(rdram, v + 0x24) == word(rdram, pv) && bt > 0.0f && bt < 100.0f) { word(rdram, v + 0x24) = base; word(rdram, v + 0x34) = word(rdram, pv + 12); }
        g.view_have[i] = false;
    }
    const int32_t l = int32_t(word(rdram, kScreenLeft)), r = int32_t(word(rdram, kScreenRight));
    const int32_t rbl = int32_t(word(rdram, kLimits)), rbr = int32_t(word(rdram, kLimits + 4));
    const int32_t rwl = int32_t(word(rdram, kLimits + 8)), rwr = int32_t(word(rdram, kLimits + 12));
    if (rbr > rbl) {
        if (l == rwl && r == rwr) { word(rdram, kScreenLeft) = uint32_t(rbl); word(rdram, kScreenRight) = uint32_t(rbr); }
    } else if (!rbl && !rbr && !rwl && !rwr) {
        // A state from before the limits were recorded: the 4:3 pair that widens (as apply_limits, with the saved
        // play_extent) to exactly the restored limits, nearest to the direct inverse. None found: left as it is.
        const float k = fword(rdram, kPlayK);
        if (k > 1.0f && k <= 8.0f && r > l && l > -kLimitRange && r < kLimitRange) {
            const float c = 0.5f * float(l + r), h = 0.5f * float(r - l) / k;
            const int32_t bl0 = int32_t(std::lround(c - h)), br0 = int32_t(std::lround(c + h));
            int best = 99; int32_t bl = 0, br = 0;
            for (int dl = -2; dl <= 2; ++dl)
                for (int dr = -2; dr <= 2; ++dr) {
                    const int32_t cl = bl0 + dl, cr = br0 + dr;
                    const int cost = std::abs(dl) + std::abs(dr);
                    if (cr <= cl || cost >= best) continue;
                    const float centre = 0.5f * float(cl + cr), half = 0.5f * float(cr - cl);
                    if (int32_t(centre - half * k) == l && int32_t(centre + half * k) == r) { best = cost; bl = cl; br = cr; }
                }
            if (best != 99) { word(rdram, kScreenLeft) = uint32_t(bl); word(rdram, kScreenRight) = uint32_t(br); }
        }
    }
    g.have_lr = false;
    g.placed_word = 0;
    std::fprintf(stderr, "WIDE gameplay: the restored game state carried an install: 4:3 rules put back\n");
}

bool entries_patched(uint8_t* rdram) {
    for (const Target& t : kTargets)
        if (word(rdram, t.entry) != j(t.variant) || word(rdram, t.entry + 4) != kNop) return false;
    return word(rdram, kParam) == kMagic;
}

void apply_limits(uint8_t* rdram) {
    const int32_t l = int32_t(word(rdram, kScreenLeft)), r = int32_t(word(rdram, kScreenRight));
    if (!(g.have_lr && l == g.wide_left && r == g.wide_right)) {
        // Limits this module did not write itself. Restored guest RAM (a state saved under another window shape)
        // holds limits that are already wide: the state's own record names their 4:3 base, so they are not taken
        // as a new base and widened twice.
        const int32_t rbl = int32_t(word(rdram, kLimits)), rbr = int32_t(word(rdram, kLimits + 4));
        if (rbr > rbl && l == int32_t(word(rdram, kLimits + 8)) && r == int32_t(word(rdram, kLimits + 12))) { g.base_left = rbl; g.base_right = rbr; }
        else { g.base_left = l; g.base_right = r; }
        g.have_lr = true;
    }
    if (g.base_right <= g.base_left || g.base_left < -kLimitRange || g.base_right > kLimitRange) return;
    // As CameraInitAll derives them: centre +/- half width, truncated toward zero.
    const float centre = 0.5f * float(g.base_left + g.base_right), half = 0.5f * float(g.base_right - g.base_left);
    const int32_t wl = int32_t(centre - half * g.vd.play_extent), wr = int32_t(centre + half * g.vd.play_extent);
    if (wl != l || wr != r) { word(rdram, kScreenLeft) = uint32_t(wl); word(rdram, kScreenRight) = uint32_t(wr); ++g.lr_applied; }
    g.wide_left = wl; g.wide_right = wr;
    word(rdram, kLimits) = uint32_t(g.base_left); word(rdram, kLimits + 4) = uint32_t(g.base_right);   // travels with a saved state
    word(rdram, kLimits + 8) = uint32_t(wl); word(rdram, kLimits + 12) = uint32_t(wr);
}

// Where a world point is on screen: 0 behind / beyond the wide view, 1 inside the 4:3 view, 2 in a side band.
int classify(uint8_t* rdram, uint32_t view, const float* w) {
    const float* m = &fword(rdram, view + 0x94);
    const float x = w[1] * m[3] + w[0] * m[0] + w[2] * m[6] + m[9];
    const float z = w[1] * m[5] + w[0] * m[2] + w[2] * m[8] + m[11];
    const float t = fword(rdram, view + 0x24);
    if (!(z > 0.0f) || !(t > 0.0f)) return 0;
    const float ax = std::fabs(x);
    if (ax <= t * z) return 1;
    return ax <= t * g.vd.view_extent * z ? 2 : 0;
}

void census(uint8_t* rdram) {
    const uint32_t view = word(rdram, 0x8021D1F4u);
    // the whole MBView (classify() reads up to +0xC4) inside guest RAM, word aligned
    if (view < 0x80000000u || view > 0x80800000u - kViewStride || (view & 3u) || fword(rdram, view + 0x14) < 400.0f) return;
    const uint32_t state = word(rdram, kGameState) & 0xFFFFu;
    if (state != 0x400F && state != 0x4010) { std::memset(g.prev_node, 0, sizeof g.prev_node); return; }   // gameplay only
    { const float d = fword(rdram, kCamDist); if (d > 0.0f && d < 1000.0f) { g.dist_sum += d; ++g.dist_n; } }
    for (uint32_t i = 0; i < 25; ++i) {
        const uint32_t c = 0x80220BB0u + i * 0x368u;
        const uint32_t node = word(rdram, c + 4);
        if (node == 0) { g.prev_node[i] = 0; continue; }
        const float* pos = &fword(rdram, c + 0x2C);
        const int where = classify(rdram, view, pos);
        const bool fresh = g.prev_node[i] != node;
        const bool moving = !fresh && (std::fabs(pos[0] - g.prev_pos[i][0]) + std::fabs(pos[2] - g.prev_pos[i][2])) > 0.01f;
        if (where == 1) { ++g.c_in43; g.c_in43_moving += moving; if (fresh) ++g.c_first_43; }
        else if (where == 2) { ++g.c_side; g.c_side_moving += moving; if (fresh) ++g.c_first_side; }
        else { ++g.c_beyond; if (fresh) ++g.c_first_beyond; }
        std::memcpy(g.prev_pos[i], pos, 12);
        g.prev_node[i] = node;
    }
    for (uint32_t p = 0; p < 4; ++p) {
        const uint32_t rec = kPlayers + p * kPlayerStride;
        if (int32_t(word(rdram, rec + kPlState)) == 1 && classify(rdram, view, &fword(rdram, rec + 0x44)) == 2) ++g.p_side;
    }
}

// Widen every view's horizontal frustum for the game logic (the draw wrapper restores the base for the draw).
void apply_views(uint8_t* rdram) {
    for (uint32_t i = 0; i < 4; ++i) {
        const uint32_t v = kViews + i * kViewStride, pv = kViewParam + i * 16u;
        const uint32_t cur = word(rdram, v + 0x24);
        if (!(g.view_have[i] && cur == g.view_wide[i])) {     // the game set the view up (again): new base
            float t; std::memcpy(&t, &cur, 4);
            if (!(t > 0.0f && t < 100.0f)) { g.view_have[i] = false; word(rdram, pv) = 0xFFFFFFFFu; continue; }
            g.view_base_tan[i] = cur; g.view_base_cos[i] = word(rdram, v + 0x34); g.view_have[i] = true;
            // Restored guest RAM: a view still holding the wide frustum its own record (same state) names is not a
            // new base; the record's 4:3 values are.
            if (word(rdram, pv) == cur) {
                const uint32_t rb = word(rdram, pv + 8);
                float rt; std::memcpy(&rt, &rb, 4);
                if (rt > 0.0f && rt < 100.0f) { g.view_base_tan[i] = rb; g.view_base_cos[i] = word(rdram, pv + 12); }
            }
        }
        float bt; std::memcpy(&bt, &g.view_base_tan[i], 4);
        const float wt = bt * g.vd.view_extent, wc = 1.0f / std::sqrt(1.0f + wt * wt);
        uint32_t wtb, wcb; std::memcpy(&wtb, &wt, 4); std::memcpy(&wcb, &wc, 4);
        word(rdram, v + 0x24) = wtb; word(rdram, v + 0x34) = wcb;
        g.view_wide[i] = wtb;
        word(rdram, pv) = wtb; word(rdram, pv + 4) = wcb; word(rdram, pv + 8) = g.view_base_tan[i]; word(rdram, pv + 12) = g.view_base_cos[i];
    }
}

// Placed-creature reach: the current view's right axis (unit) and c = 1 - 1/k^2. Without a usable view c = 0, so the
// variant gives the original round distance.
void apply_placed(uint8_t* rdram) {
    float r[3] = {0, 0, 0}, coef = 0.0f;
    const uint32_t view = word(rdram, kCurView);
    if (view >= 0x80000000u && view <= 0x80800000u - kViewStride && !(view & 3u)) {
        const float* m = &fword(rdram, view + 0x94);
        const float x = m[0], y = m[3], z = m[6], n = std::sqrt(x * x + y * y + z * z);
        if (n > 1e-6f && n < 1e6f) { r[0] = x / n; r[1] = y / n; r[2] = z / n; coef = 1.0f - 1.0f / (g.vd.view_extent * g.vd.view_extent); }
    }
    std::memcpy(&fword(rdram, kRight), r, 12);
    fword(rdram, kCoef) = coef;
    const uint32_t want = j(kPlacedVar), cur = word(rdram, kPlacedPc);
    if (cur == kPlacedWord || cur == g.placed_word) { word(rdram, kPlacedPc) = want; g.placed_word = want; }
}

void observe(uint8_t* rdram) {
    census(rdram);
    for (uint32_t p = 0; p < 4; ++p) {
        const uint32_t rec = kPlayers + p * kPlayerStride;
        if (int32_t(word(rdram, rec + kPlState)) != 1) continue;
        const float x = fword(rdram, rec + kPlScreenX);
        if (!(x == x)) continue;
        g.player_min_x = std::min(g.player_min_x, x);
        g.player_max_x = std::max(g.player_max_x, x);
    }
    if (g.log && g.frames % 60 == 0) {
        std::fprintf(g.log, "frame %llu state %04X aspect %.4f view %.4f play %.4f installed %d L %d R %d eis %u eis_wide %u draws %u fit %u camdist %.2f px",
                     (unsigned long long)g.frames, word(rdram, kGameState) & 0xFFFFu, g.vd.display_aspect, g.vd.view_extent,
                     g.vd.play_extent, int(g.installed), int32_t(word(rdram, kScreenLeft)), int32_t(word(rdram, kScreenRight)),
                     word(rdram, kCntEis), word(rdram, kCntEisWide), word(rdram, kCntDraw), word(rdram, kCntFit), fword(rdram, kCamDist));
        for (uint32_t p = 0; p < 4; ++p) {
            const uint32_t rec = kPlayers + p * kPlayerStride;
            if (int32_t(word(rdram, rec + kPlState)) == 1) std::fprintf(g.log, " %.1f", fword(rdram, rec + kPlScreenX));
            else std::fprintf(g.log, " -");
        }
        std::fprintf(g.log, "\n");
        std::fflush(g.log);
    }
    if (word(rdram, kParam) == kMagic) {
        g.last_counters[0] = word(rdram, kCntEis); g.last_counters[1] = word(rdram, kCntEisWide); g.last_counters[2] = word(rdram, kCntDraw); g.last_counters[3] = word(rdram, kCntFit); g.last_counters[4] = word(rdram, kCntPlaced);
    }
}

void report() {
    if (!g.requested && !g.census) return;
    std::fprintf(stderr, "WIDE census: creature-frames centre in 4:3 view %llu (moving %llu), in the wide side bands %llu (moving %llu), "
                         "beyond %llu; creatures first seen in the side bands %llu, in 4:3 %llu, outside the view %llu; player-frames in the side bands %llu; mean camera distance %.3f\n",
                 (unsigned long long)g.c_in43, (unsigned long long)g.c_in43_moving, (unsigned long long)g.c_side,
                 (unsigned long long)g.c_side_moving, (unsigned long long)g.c_beyond, (unsigned long long)g.c_first_side,
                 (unsigned long long)g.c_first_43, (unsigned long long)g.c_first_beyond, (unsigned long long)g.p_side, g.dist_n ? g.dist_sum / double(g.dist_n) : 0.0);
    std::fprintf(stderr, "WIDE gameplay: aspect %s -> %.4f view_extent %.4f play_extent %.4f safe_area %.2f frames %llu installs %llu "
                         "uninstalls %llu limits %d..%d (4:3 %d..%d) EnemyIsOnScreen calls %u wide-only %u wrapped draws %u CameraFitExtent calls %u "
                         "placed-creature tests %u player screen x %.1f..%.1f\n",
                 g.aspect_text.c_str(), g.vd.display_aspect, g.vd.view_extent, g.vd.play_extent, g.safe_area,
                 (unsigned long long)g.frames, (unsigned long long)g.installs, (unsigned long long)g.uninstalls, g.wide_left,
                 g.wide_right, g.base_left, g.base_right, g.last_counters[0], g.last_counters[1], g.last_counters[2], g.last_counters[3],
                 g.last_counters[4], g.player_min_x, g.player_max_x);
    if (g.log) std::fclose(g.log), g.log = nullptr;
}

void on_event(recomp_context*, uint8_t* rdram, uint32_t pc, void*) {
    if (!rdram) return;
    if (g.party) return;                            // online party: nothing is written (party_hold took it out)
    if (pc == kLoadFramePc) { if (g.installed) apply_views(rdram); return; }   // frames drawn by the loading helper
    if (pc != kFramePc) return;
    if (!g.configured) { configure(); std::atexit(report); }
    else if ((g.frames & 15u) == 0) g.requested = requested_now();   // menu Apply, seen within 16 frames
    if (!g.installed) revert_restored(rdram);      // a restored state's install (no guest word written otherwise)
    if (!g.requested && !g.census) {               // off: nothing is written (and anything installed is taken out)
        if (g.installed) uninstall(rdram);
        return;
    }
    ++g.frames;
    float aspect = resolve_aspect();
    if (!(aspect >= 4.0f / 3.0f)) aspect = 4.0f / 3.0f;   // NaN or narrower than 4:3
    aspect = std::min(aspect, 8.0f);                     // a silly window shape must not push the guest limits out of range
    g.vd.display_aspect = aspect;
    g.vd.safe_area = g.safe_area;
    g.vd.view_extent = std::max(1.0f, aspect / (4.0f / 3.0f));
    g.vd.play_extent = std::max(1.0f, g.vd.view_extent * g.safe_area);
    g.vd.enabled = g.vd.view_extent > 1.0075f;    // the scene source's "wide" rule (4:3 + 0.01)
    if (g.mech_test && g.requested) { g.vd.view_extent = g.vd.play_extent = 1.0f; g.vd.enabled = true; }
    if (!g.requested) { observe(rdram); return; }  // census only
    if (!g.vd.enabled) { if (g.installed) uninstall(rdram); observe(rdram); return; }
    observe(rdram);                                // first: the views still hold the drawn (4:3) frustum here
    if (!g.installed || !entries_patched(rdram)) {
        if (g.installed) g.installed = false;      // the game reloaded its code: install again
        if (!g.refused) install(rdram);
    }
    if (g.installed) {
        fword(rdram, kViewK) = g.vd.view_extent;
        fword(rdram, kPlayK) = g.vd.play_extent;
        apply_placed(rdram);
        apply_limits(rdram);
        apply_views(rdram);
    }
}

struct Registrar { Registrar() { gdl_set_pc_event_handler(&on_event, nullptr); } } g_registrar;

} // namespace

// Online party (runtime/main.cpp): the rules this module writes come from this PC's window, settings and OS,
// so two PCs would play different games (a hero stopped at the 4:3 screen limit on one PC and walking on
// on the other). While `hold` is set nothing is written and anything installed is taken out first, so the
// checkpoint the host sends and every peer's game carry the arcade 4:3 rules. The picture stays wide.
void party_hold(uint8_t* rdram, size_t, bool hold) {
    if (hold && !g.party) {
        if (rdram) { if (g.installed) uninstall(rdram); else revert_restored(rdram); }
        g.vd = ViewDescription{};
        std::fprintf(stderr, "WIDE gameplay: held for the online party (arcade 4:3 rules on every PC)\n");
    }
    g.party = hold;
}

ViewDescription view_description() {
    ViewDescription d;
    d.enabled = g.vd.enabled;
    d.display_aspect = g.vd.display_aspect;
    d.view_extent = g.vd.view_extent;
    d.play_extent = g.vd.play_extent;
    d.safe_area = g.vd.safe_area;
    return d;
}

} // namespace gdl::widescreen
