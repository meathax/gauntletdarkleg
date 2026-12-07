#pragma once
// Effect pickups (part of the `pickup_models` setting, GDL_SCENE_PROPS=1; docs/NEXTGEN_OPTIONS_props.md, "Effect pickups").
//
// The arcade draws some pickups as animated effect pictures rather than objects: the growth / shrink potions (a pink
// pulse, a silver-orange whirl), the three breath amulets (fire ball, green gas puff, blue flicker), the four elemental
// shot power-ups (a flat ground card plus an animated flame / light / acid / lightning card) and the glowing shot icons
// (multi-shot, five-way shot, rapid fire, reflect shot, speed boost). With the 3D pickups setting on, the effect draws
// of such an item are hidden (its blob shadow stays) and a procedural real-time effect is drawn in their place: same
// centre, same size, the original's colours, shape language and motion, at a higher fidelity.
//
// How it is drawn: one camera-facing proxy quad per item (the effect itself, evaluated per pixel from animated noise,
// arcs, rings and particles; premultiplied "over" blending so glows add light and gas / metal can cover), plus one
// soft light pool per item that reconstructs the scene surface from depth and adds a little of the effect's colour to
// the floor and walls around it. Both are soft-faded against scene depth (no depth write) and fogged like the game's
// own particles. The pass runs after the opaque scene, the translucent draws and the GPU particles, before bloom, so
// bloom picks up the bright cores. In ray-traced tiers the item's own (hidden) arcade draws keep feeding the dynamic
// light gather (gather_dynamic_lights reads the frame's draw list, not what is drawn), so the effect still lights the
// scene in its arcade colour.
//
// Nothing of the game changes: items, positions, timing and the cards' node state are untouched; with the setting off
// or in the exact arcade mode nothing here runs (nothing is created, nothing is hidden).
// Debug: GDL_SCENE_PICKUP_FX=0 turns only the effects off (the arcade draws come back), GDL_SCENE_PICKUP_FX_LOG=1 prints
// the matched items, their measured draws and the pass GPU time.
//
// Loot glint: keys (KEY, KEYRING, BOSSKEY) and every food item (BANANNA / BANANA, APPLE, GAPPLE, PINEAPPLE, POJOEGG,
// CHICKEN, HAM, STEAK) get one more instance each beside their own effect (SparkleFx / kPfxSparkle): a shine
// sweep (a diagonal band of light over the model read from its surface, with a faint warm breathing), four four-ray stars
// flashing over it on their own slow cycles and a few drifting motes, so the small loot is easy to spot on a dark floor. It is added, never instead: a key keeps its treasure glints and hot
// food its steam.
//
// Realm boss key (BOSSKEY, glint variant 4, no treasure glints): the end-of-stage key gets the metal shine band plus a big blue-white sparkle
// in the spirit of the arcade's 20-picture blue sparkle card (/items/levelA5 #5-24, a bluish glitter cloud beside the
// gold key), balanced all round the key: a pulsing blue halo behind its full height, twelve glitter stars orbiting it
// over its whole height with blue comet tails, a twinkling glitter cloud, motes rising from a turning ground ring and,
// every 2.8 s, a burst of six stars round the key with sparks flying out and a ring sweeping the floor (fx_bosskey). Its proxy is 1.75 times the normal glint's (VSPickup). Test without a boss: GDL_SCENE_PICKUP_FX_ALIAS=KEY:BOSSKEY
// (staged KEY items get the boss key's effect; pair it with a props pack whose KEY record is a boss key model).

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "shader_disk_cache.h"
#include <windows.h>
#include <d3d12.h>
#include <d3dcompiler.h>

#include "gpu_fx.h"
#include "../scene/scene_geometry.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <future>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <vector>

namespace gdl::scene_render {

enum PickupFxKind : uint32_t {
    kPfxGrow = 0, kPfxShrink, kPfxBreathFire, kPfxBreathGas, kPfxBreathElec,
    kPfxFire, kPfxLight, kPfxAcid, kPfxElec,
    kPfxMulti, kPfxMulti5, kPfxRapid, kPfxReflect, kPfxBoost, kPfxBluePotion, kPfxTreasure,
    kPfxSparkle,   // the glint that marks keys and food (SparkleFx; sits on the item's 3D model like the effects below)
    // effects on the 3D pickup models (their own placement, see ModelFx and the 'model effects' block of the shader)
    kPfxGem, kPfxPotion, kPfxRune, kPfxJewel, kPfxSand, kPfxSteam, kPfxGleam, kPfxKindCount
};
constexpr uint32_t kPfxFirstModelKind = kPfxGem;

// Per kind: item type name (+0x28 of the type record); proxy radius as a share of the measured size of the arcade
// draw (the larger of its height and width); height of the centre above the draw's lowest point (share of the height);
// keep = the arcade draw stays and the effect is added to it (the medallions of the multi-shot icons, the winged boot);
// two colours (display values) and the brightness of the light pool.
struct PickupFxStyle {
    const char* name;
    float radius, centre;
    bool keep;
    float c0[3], c1[3];
    float pool;
};
inline const PickupFxStyle& pickup_fx_style(uint32_t k) {
    static const PickupFxStyle s[kPfxKindCount] = {
        {"GROWPOT",       0.60f, 0.50f, false, {1.00f, 0.40f, 0.80f}, {1.00f, 0.84f, 0.96f}, 0.10f},   // pink orb potion, swelling
        {"SHRINKPOT",     0.84f, 0.50f, false, {0.80f, 0.85f, 0.95f}, {1.00f, 0.55f, 0.15f}, 0.07f},   // silver cap, gold-orange twisted bottle
        {"BREATHEF_ICON", 0.60f, 0.50f, false, {1.00f, 0.45f, 0.08f}, {1.00f, 0.92f, 0.55f}, 0.14f},   // fire ball
        {"BREATHEA_ICON", 0.60f, 0.50f, false, {0.30f, 0.85f, 0.18f}, {0.80f, 1.00f, 0.55f}, 0.06f},   // green gas puff
        {"BREATHEE_ICON", 0.50f, 0.50f, false, {0.30f, 0.60f, 1.00f}, {0.85f, 0.95f, 1.00f}, 0.10f},   // blue electric tendril
        {"FIREICON",      0.52f, 0.50f, false, {1.00f, 0.42f, 0.06f}, {1.00f, 0.90f, 0.50f}, 0.14f},   // bronze amulet in flames
        {"LIGHTICON",     0.52f, 0.50f, false, {1.00f, 0.84f, 0.42f}, {1.00f, 0.98f, 0.88f}, 0.12f},   // golden amulet, radiant
        {"ACIDICON",      0.52f, 0.50f, false, {0.40f, 0.95f, 0.15f}, {0.90f, 1.00f, 0.60f}, 0.10f},   // amulet oozing acid
        {"ELECICON",      0.52f, 0.50f, false, {0.40f, 0.62f, 1.00f}, {0.92f, 0.97f, 1.00f}, 0.10f},   // silver amulet, lightning
        {"MULTIICON",     0.75f, 0.50f, true,  {1.00f, 0.72f, 0.28f}, {1.00f, 0.96f, 0.80f}, 0.08f},   // three bolts circling the medallion
        {"MULTI5ICON",    0.75f, 0.50f, true,  {1.00f, 0.55f, 0.20f}, {1.00f, 0.92f, 0.75f}, 0.08f},   // five bolts
        {"RAPIDFIRE",     0.58f, 0.50f, false, {0.78f, 0.36f, 1.00f}, {1.00f, 0.75f, 1.00f}, 0.09f},   // violet crystal, magenta streaks
        {"REFLECTICON",   0.62f, 0.50f, false, {0.60f, 0.85f, 1.00f}, {0.95f, 0.98f, 1.00f}, 0.06f},   // ricocheting bolt
        {"BOOSTICON",     0.55f, 0.50f, true,  {1.00f, 0.85f, 0.50f}, {1.00f, 0.97f, 0.88f}, 0.05f},   // wind past the winged boot
        {"POT_BLU",       0.62f, 0.45f, true,  {0.30f, 0.60f, 1.00f}, {0.85f, 0.95f, 1.00f}, 0.10f},   // lightning arcs round the 3D flask (the model took the arcade draw's place)
        {"TREAS_*",       0.80f, 0.50f, true,  {1.00f, 0.80f, 0.35f}, {1.00f, 0.97f, 0.85f}, 0.00f},   // glints on the surface of every treasure heap (its arcade mesh stays)
        {"FX_SPARKLE",    1.00f, 0.50f, true,  {1.00f, 0.90f, 0.55f}, {1.00f, 0.99f, 0.90f}, 0.00f},   // keys and food: the glint of SparkleFx (added to the arcade draw or the 3D model)
        {"FX_GEM",        1.00f, 0.50f, true,  {1.00f, 1.00f, 1.00f}, {1.00f, 1.00f, 1.00f}, 0.00f},   // model effects: names never match an item, ModelFx finds them
        {"FX_POTION",     1.00f, 0.50f, true,  {1.00f, 1.00f, 1.00f}, {1.00f, 1.00f, 1.00f}, 0.00f},
        {"FX_RUNE",       1.00f, 0.50f, true,  {1.00f, 1.00f, 1.00f}, {1.00f, 1.00f, 1.00f}, 0.00f},
        {"FX_JEWEL",      1.00f, 0.50f, true,  {1.00f, 1.00f, 1.00f}, {1.00f, 1.00f, 1.00f}, 0.00f},
        {"FX_SAND",       1.00f, 0.50f, true,  {1.00f, 1.00f, 1.00f}, {1.00f, 1.00f, 1.00f}, 0.00f},
        {"FX_STEAM",      1.00f, 0.50f, true,  {1.00f, 1.00f, 1.00f}, {1.00f, 1.00f, 1.00f}, 0.00f},
        {"FX_GLEAM",      1.00f, 0.50f, true,  {1.00f, 1.00f, 1.00f}, {1.00f, 1.00f, 1.00f}, 0.00f},
    };
    return s[k < kPfxKindCount ? k : 0];
}

struct PickupFxGpuInst {          // HLSL Inst, 128 bytes
    float pos_rad[4] = {};        // world centre, proxy radius (world units)
    float kind_seed[4] = {};      // kind, seed (0..1), 1 = the arcade draw is kept (effect added around it), visibility (0..1)
    float c0[4] = {};             // colour 0 rgb, intensity
    float c1[4] = {};             // colour 1 rgb, light pool strength
    // model effects and the sparkle (kind >= kPfxSparkle): c0.w = variant, c1.w = model height; the model's own axes and origin in
    // view space (its normalised mesh: height 1, base at y 0, centred on x / z), exactly the matrix the model is drawn with
    float mx[4] = {}, my[4] = {}, mz[4] = {}, mo[4] = {};
};
static_assert(sizeof(PickupFxGpuInst) == 128);

// Effects on the 3D pickup models. Per item type: the effect kind, a variant number (its colours / its table in the
// shader), the model-space height of the proxy centre, the proxy radius in model heights, and two colours.
struct ModelFx {
    const char* name; uint32_t kind, variant;
    float cy, rf;
    float c0[3], c1[3];
};
inline const ModelFx* model_fx_table(size_t& n) {
    static const ModelFx t[] = {
        {"POT_RED",     kPfxPotion, 0, 0.40f, 0.62f, {1.00f, 0.30f, 0.18f}, {1.00f, 0.75f, 0.65f}},
        {"POT_YEL",     kPfxPotion, 1, 0.40f, 0.62f, {1.00f, 0.80f, 0.15f}, {1.00f, 0.96f, 0.65f}},
        {"POT_GRE",     kPfxPotion, 2, 0.40f, 0.62f, {0.25f, 0.95f, 0.28f}, {0.80f, 1.00f, 0.75f}},
        {"POT_BLU",     kPfxPotion, 3, 0.40f, 0.62f, {0.25f, 0.55f, 1.00f}, {0.75f, 0.90f, 1.00f}},
        {"TIMEICON",    kPfxSand,   0, 0.45f, 0.62f, {1.00f, 0.80f, 0.38f}, {1.00f, 0.95f, 0.75f}},
        {"CHICKEN",     kPfxSteam,  0, 0.60f, 0.50f, {0.95f, 0.95f, 0.95f}, {1.00f, 1.00f, 1.00f}},
        {"HAM",         kPfxSteam,  1, 0.60f, 0.50f, {0.95f, 0.95f, 0.95f}, {1.00f, 1.00f, 1.00f}},
        {"STEAK",       kPfxSteam,  2, 0.85f, 0.50f, {0.95f, 0.95f, 0.95f}, {1.00f, 1.00f, 1.00f}},
        {"RUNEA1",      kPfxRune,   0, 0.50f, 0.70f, {0.30f, 0.55f, 1.00f}, {0.80f, 0.90f, 1.00f}},
        {"RUNEA2",      kPfxRune,   1, 0.50f, 0.70f, {0.30f, 0.55f, 1.00f}, {0.80f, 0.90f, 1.00f}},
        {"RUNEA3",      kPfxRune,   2, 0.50f, 0.70f, {0.30f, 0.55f, 1.00f}, {0.80f, 0.90f, 1.00f}},
        {"RUNEB1",      kPfxRune,   3, 0.50f, 0.70f, {1.00f, 0.25f, 0.20f}, {1.00f, 0.80f, 0.70f}},
        {"RUNEB2",      kPfxRune,   4, 0.50f, 0.70f, {1.00f, 0.25f, 0.20f}, {1.00f, 0.80f, 0.70f}},
        {"RUNEB3",      kPfxRune,   5, 0.50f, 0.70f, {1.00f, 0.25f, 0.20f}, {1.00f, 0.80f, 0.70f}},
        {"RUNEC1",      kPfxRune,   6, 0.50f, 0.70f, {1.00f, 0.85f, 0.25f}, {1.00f, 0.97f, 0.70f}},
        {"RUNEC2",      kPfxRune,   7, 0.50f, 0.70f, {1.00f, 0.85f, 0.25f}, {1.00f, 0.97f, 0.70f}},
        {"RUNEC3",      kPfxRune,   8, 0.50f, 0.70f, {1.00f, 0.85f, 0.25f}, {1.00f, 0.97f, 0.70f}},
        {"RUNED1",      kPfxRune,   9, 0.50f, 0.70f, {0.30f, 1.00f, 0.40f}, {0.80f, 1.00f, 0.80f}},
        {"RUNED2",      kPfxRune,  10, 0.50f, 0.70f, {0.30f, 1.00f, 0.40f}, {0.80f, 1.00f, 0.80f}},
        {"RUNED3",      kPfxRune,  11, 0.50f, 0.70f, {0.30f, 1.00f, 0.40f}, {0.80f, 1.00f, 0.80f}},
        {"RUNEE1",      kPfxRune,  12, 0.50f, 0.70f, {0.75f, 0.40f, 1.00f}, {0.92f, 0.80f, 1.00f}},
        {"INVISICON",   kPfxJewel,  1, 0.50f, 0.70f, {0.70f, 0.60f, 1.00f}, {0.95f, 0.90f, 1.00f}},
        {"INVULICON",   kPfxJewel,  2, 0.50f, 0.80f, {0.90f, 0.90f, 1.00f}, {1.00f, 1.00f, 1.00f}},
        {"INVULGICON",  kPfxJewel,  3, 0.50f, 0.80f, {1.00f, 0.85f, 0.45f}, {1.00f, 0.97f, 0.80f}},
        {"QUEST_SWORD", kPfxGleam,  0, 0.50f, 0.80f, {0.90f, 0.95f, 1.00f}, {1.00f, 1.00f, 1.00f}},
        {"QUEST_BELLOWS", kPfxGleam, 1, 0.50f, 0.80f, {1.00f, 0.88f, 0.60f}, {1.00f, 0.98f, 0.85f}},
        {"QUEST_BOOK",  kPfxGleam,  2, 0.50f, 0.80f, {1.00f, 0.85f, 0.50f}, {1.00f, 0.97f, 0.82f}},
        {"QUEST_PARCH", kPfxGleam,  3, 0.50f, 0.80f, {1.00f, 0.92f, 0.72f}, {1.00f, 0.99f, 0.90f}},
        {"QUEST_JAV",   kPfxGleam,  4, 0.50f, 0.80f, {0.90f, 0.95f, 1.00f}, {1.00f, 1.00f, 1.00f}},
        {"QUEST_ICE",   kPfxGleam,  5, 0.50f, 0.80f, {0.65f, 0.88f, 1.00f}, {0.92f, 0.98f, 1.00f}},
        {"QUEST_LAMP",  kPfxGleam,  6, 0.50f, 0.80f, {1.00f, 0.82f, 0.45f}, {1.00f, 0.97f, 0.80f}},
        {"QUEST_SLAMP", kPfxGleam,  7, 0.50f, 0.80f, {1.00f, 0.82f, 0.45f}, {1.00f, 0.97f, 0.80f}},
        {"QUEST_SOUL",  kPfxGleam,  8, 0.50f, 0.80f, {0.60f, 0.95f, 1.00f}, {0.92f, 1.00f, 1.00f}},
        {"TREAS_MISC1", kPfxGem,    0, 0.50f, 1.30f, {1.00f, 1.00f, 1.00f}, {1.00f, 1.00f, 1.00f}},
        {"TREAS_MISC2", kPfxGem,    1, 0.50f, 1.50f, {1.00f, 1.00f, 1.00f}, {1.00f, 1.00f, 1.00f}},
    };
    n = sizeof t / sizeof t[0];
    return t;
}

// The glint that marks the loot that is easy to miss on a dark floor: keys and every food item. It is an extra effect
// beside the item's own (a key keeps its treasure glints, hot food its steam): a shine band sweeps over the
// model's surface in the item's colour, four four-ray sparkles flash over it on their own slow cycles and tiny motes drift up. Colour 0 is the glint's warm
// tint, colour 1 the near-white core it lifts to; the item type names are the disk image's (+0x28 of the type record).
struct SparkleFx { const char* name; float c0[3], c1[3]; float variant; };   // variant: 0 metal (keys), 1 food, 2 glass (bottles), 3 magic (runes, jewels), 4 realm boss key (metal + fx_bosskey, proxy 1.75 x)
inline const SparkleFx* sparkle_fx_table(size_t& n) {
    static const SparkleFx t[] = {
        {"KEY",       {0.95f, 0.80f, 0.38f}, {1.00f, 0.98f, 0.86f}, 0.0f},
        {"KEYRING",   {0.95f, 0.80f, 0.38f}, {1.00f, 0.98f, 0.86f}, 0.0f},
        {"BOSSKEY",   {1.00f, 0.76f, 0.30f}, {1.00f, 0.96f, 0.80f}, 4.0f},   // + the end-of-stage key's blue sparkle (fx_bosskey)
        {"BANANNA",   {1.00f, 0.92f, 0.50f}, {1.00f, 1.00f, 0.92f}, 1.0f},
        {"BANANA",    {1.00f, 0.92f, 0.50f}, {1.00f, 1.00f, 0.92f}, 1.0f},   // the game's own string of the same item
        {"APPLE",     {1.00f, 0.86f, 0.46f}, {1.00f, 1.00f, 0.90f}, 1.0f},
        {"GAPPLE",    {1.00f, 0.86f, 0.46f}, {1.00f, 1.00f, 0.90f}, 1.0f},
        {"PINEAPPLE", {1.00f, 0.90f, 0.48f}, {1.00f, 1.00f, 0.90f}, 1.0f},
        {"POJOEGG",   {1.00f, 0.94f, 0.66f}, {1.00f, 1.00f, 0.94f}, 1.0f},
        {"CHICKEN",   {1.00f, 0.86f, 0.56f}, {1.00f, 0.99f, 0.90f}, 1.0f},
        {"HAM",       {1.00f, 0.88f, 0.62f}, {1.00f, 0.99f, 0.92f}, 1.0f},
        {"STEAK",     {1.00f, 0.88f, 0.62f}, {1.00f, 0.99f, 0.92f}, 1.0f},
        {"POT_RED",   {1.00f, 0.55f, 0.40f}, {1.00f, 0.92f, 0.88f}, 2.0f},
        {"POT_YEL",   {1.00f, 0.88f, 0.35f}, {1.00f, 0.98f, 0.80f}, 2.0f},
        {"POT_GRE",   {0.50f, 1.00f, 0.50f}, {0.90f, 1.00f, 0.90f}, 2.0f},
        {"POT_BLU",   {0.50f, 0.75f, 1.00f}, {0.90f, 0.97f, 1.00f}, 2.0f},
        {"TIMEICON",  {1.00f, 0.85f, 0.50f}, {1.00f, 0.98f, 0.88f}, 3.0f},
        {"INVISICON", {0.80f, 0.70f, 1.00f}, {0.96f, 0.93f, 1.00f}, 3.0f},
        {"INVULICON", {0.90f, 0.92f, 1.00f}, {1.00f, 1.00f, 1.00f}, 3.0f},
        {"INVULGICON",{1.00f, 0.88f, 0.50f}, {1.00f, 0.98f, 0.85f}, 3.0f},
    };
    n = sizeof t / sizeof t[0];
    return t;
}

// ------------------------------------------------------------------------------------------------ HLSL
inline const char* const kPickupFxShader = R"HLSL(
#ifndef FX_SAMPLES
#define FX_SAMPLES 1
#endif
#if FX_SAMPLES > 1
#define FX_MS 1
#endif
cbuffer FxCB : register(b0) {
    float4 vrow0, vrow1, vrow2;
    float4 vproj;                 // xscale, yscale, xcenter, ycenter
    float4 scr;                   // game width, 384, near, samples
    float4 tgt;                   // target width, height, 1 / width, 1 / height
    float4 tm;                    // jitter xy (ndc), game time, dt
    float4 simp;
    float4 misc;                  // w: count of instances
    float4 upv;                   // world up in view space
    uint4 cnt;
    float4 amb;
    float4 lights[32];
};
cbuffer Frame : register(b1) {
    float4 fogc;
    float4 viewp;
    float4 viewp_prev;
    float4 screen;
    float4 rt;
    float4 light;
    float4 shadeg;
    float4 fogt[16];
};
struct Inst { float4 pos_rad; float4 kind_seed; float4 c0; float4 c1; float4 mx; float4 my; float4 mz; float4 mo; };
StructuredBuffer<Inst> insts : register(t0);
cbuffer Base : register(b2) { uint base_inst; };      // first instance of this draw (one draw per kind)
#ifdef FX_MS
Texture2DMS<float> depth_tex : register(t2);
#else
Texture2D<float> depth_tex : register(t2);
#endif

static const float PI = 3.14159265;
static const float TAU = 6.2831853;

float h11(float p) { p = frac(p * 0.1031); p *= p + 33.33; p *= p + p; return frac(p); }
float h21(float2 p) { float3 q = frac(float3(p.xyx) * 0.1031); q += dot(q, q.yzx + 33.33); return frac((q.x + q.y) * q.z); }
float2 h22(float2 p) { float3 q = frac(float3(p.xyx) * float3(0.1031, 0.1030, 0.0973)); q += dot(q, q.yzx + 33.33); return frac((q.xx + q.yz) * q.zy); }
float vnoise(float2 p) {
    float2 i = floor(p), f = frac(p);
    float a = h21(i), b = h21(i + float2(1, 0)), c = h21(i + float2(0, 1)), d = h21(i + float2(1, 1));
    float2 u = f * f * (3.0 - 2.0 * f);
    return lerp(lerp(a, b, u.x), lerp(c, d, u.x), u.y);
}
float fbm(float2 p) {
    float s = 0.0, a = 0.5;
    [unroll] for (int k = 0; k < 4; ++k) { s += a * vnoise(p); p = p * 2.03 + 11.7; a *= 0.5; }
    return s * 1.0667;
}
float fbm3(float2 p) {
    float s = 0.0, a = 0.5;
    [unroll] for (int k = 0; k < 3; ++k) { s += a * vnoise(p); p = p * 2.07 + 7.3; a *= 0.5; }
    return s * 1.1429;
}
float n1(float x, float s) { return vnoise(float2(x, s * 17.0)); }
float2 rot2(float2 p, float a) { float s = sin(a), c = cos(a); return float2(c * p.x - s * p.y, s * p.x + c * p.y); }

float4 fx_project(float3 v) {
    float sxz = v.x * vproj.x + vproj.z * v.z, syz = v.y * vproj.y + vproj.w * v.z;
    float4 p = float4(sxz * 2.0 / scr.x - v.z, syz * 2.0 / scr.y - v.z, scr.z, v.z);
    p.xy += tm.xy * p.w;
    return p;
}
float3 to_view(float3 w) { float4 p = float4(w, 1.0); return float3(dot(vrow0, p), dot(vrow1, p), dot(vrow2, p)); }
float fog_amount(float z) {
    float zz = clamp(z, 1.0, 65535.0);
    float e = floor(log2(zz));
    float m = zz / exp2(e);
    float pos = (e + (2.0 - 2.0 / m)) * 4.0;
    int i = clamp((int)floor(pos), 0, 63);
    float f = saturate(pos - i);
    int j = min(i + 1, 63);
    float a = fogt[i >> 2][i & 3], b = fogt[j >> 2][j & 3];
    return saturate((a * (1.0 - f) + b * f) / 255.0);
}
float scene_z_pixel(uint2 p) {
    float d = 0.0;
#ifdef FX_MS
    [unroll] for (uint s = 0; s < FX_SAMPLES; ++s) d = max(d, depth_tex.Load(int2(p), s));
#else
    d = depth_tex.Load(int3(p, 0));
#endif
    return d > 1e-9 ? scr.z / d : 1e30;
}
// view-space point of the scene surface under a pixel (inverse of fx_project)
float3 scene_point(float2 px, float z) {
    float2 ndc = float2(px.x * tgt.z * 2.0 - 1.0, 1.0 - px.y * tgt.w * 2.0) - tm.xy;
    float sx = (ndc.x + 1.0) * scr.x * 0.5, sy = (ndc.y + 1.0) * scr.y * 0.5;
    return float3((sx - vproj.z) / vproj.x * z, (sy - vproj.w) / vproj.y * z, z);
}

struct Vs {
    float4 pos : SV_Position;
    float2 q : TEXCOORD0;          // proxy coordinates: x right, y world-up, radius 1
    nointerpolation float4 ks : TEXCOORD1;   // kind, seed, pq (0 effect, 1 light pool), visibility
    nointerpolation float4 vc : TEXCOORD2;   // view centre, radius
    nointerpolation float4 c0 : TEXCOORD3;
    nointerpolation float4 c1 : TEXCOORD4;
    nointerpolation float4 ax : TEXCOORD5;   // screen-plane up (xy), right (zw) in view space
    nointerpolation uint iid : TEXCOORD6;    // index into insts (the model effects read the model matrix there)
};
static const float2 quad_pos[6] = {float2(-1, -1), float2(-1, 1), float2(1, 1), float2(-1, -1), float2(1, 1), float2(1, -1)};

Vs VSPickup(uint vid : SV_VertexID, uint iid : SV_InstanceID) {
    Vs o = (Vs)0;
    o.pos = float4(2.0, 2.0, 2.0, 1.0);
    Inst it = insts[base_inst + iid];
    const uint pq = vid / 6u;
    float3 v = to_view(it.pos_rad.xyz);
    float rad = it.pos_rad.w;
    if ((uint)(it.kind_seed.x + 0.5) == 16u && it.c0.w > 3.5) rad *= 1.75;   // the boss key's sparkle (fx_bosskey) reaches well past the key
    if (v.z < scr.z * 2.5 || it.kind_seed.w <= 0.0) return o;
    // screen-plane axes: world up projected into the view plane (the camera looks down, so it is shortened but kept unit)
    float2 up = upv.xy;
    up = dot(up, up) > 1e-6 ? normalize(up) : float2(0, 1);
    float2 rt2 = float2(up.y, -up.x);
    float2 c = quad_pos[vid % 6u];
    float ext = pq == 0u ? 1.0 : 3.2;            // light pool: a sphere of three radii around the item
    float3 vp = v + float3((rt2 * c.x + up * c.y) * rad * ext, 0.0);
    if (pq == 1u) vp.z = max(v.z - rad * ext, scr.z * 2.6);   // in front of everything it may light
    o.pos = fx_project(vp);
    o.q = c * ext;
    o.ks = float4(it.kind_seed.x, it.kind_seed.y, pq == 1u ? 1.0 : 2.0 * it.kind_seed.z, it.kind_seed.w);   // z: 1 light pool, 2 effect over a kept arcade draw
    o.vc = float4(v, rad);
    o.c0 = it.c0; o.c1 = it.c1;
    o.ax = float4(up, rt2);
    o.iid = base_inst + iid;
    return o;
}

// ---------------------------------------------------------------- building blocks
float glow(float r, float k) { return exp(-r * r * k); }
// jagged electric arc from a to b: (core, halo)
float2 arc(float2 q, float2 a, float2 b, float t, float seed, float amp, float width) {
    float2 ab = b - a;
    float L = max(length(ab), 1e-4);
    float2 d = ab / L, n = float2(-d.y, d.x);
    float2 aq = q - a;
    float s = dot(aq, d) / L;
    float sc = saturate(s);
    float env = sin(PI * sc);
    float off = (fbm3(float2(sc * 5.0 * L + seed * 31.0, t + seed * 7.0)) - 0.5) * 2.0 * amp * env
              + (vnoise(float2(sc * 19.0 * L + seed * 13.0, t * 1.7)) - 0.5) * amp * 0.45 * env;
    float dist = length(aq - d * (sc * L) - n * off);
    return float2(exp(-dist / (width * 0.35)), exp(-dist / (width * 2.8)));
}
// rising, twinkling sparkles on a jittered grid
float sparkles(float2 q, float t, float seed, float cells, float rise, float size) {
    float2 p = q * cells + float2(seed * 11.0, -t * rise * cells);
    float2 id = floor(p), f = frac(p) - 0.5;
    float2 o2 = h22(id + seed * 3.1) - 0.5;
    float tw = 0.5 + 0.5 * sin(t * (5.0 + 6.0 * h21(id * 1.7)) + h21(id) * TAU);
    float on = step(0.55, h21(id + 4.2));
    float d = length(f - o2 * 0.7);
    return on * tw * tw * exp(-d * d / (size * size));
}
float3 fire_ramp(float x, float3 base, float3 hot) {
    float3 deep = base * base * float3(0.65, 0.30, 0.14);
    float3 c = lerp(float3(0, 0, 0), deep, saturate(x * 3.0));
    c = lerp(c, base, saturate(x * 2.0 - 0.45));
    c = lerp(c, hot, saturate(x * 1.7 - 0.9));
    c = lerp(c, float3(1.0, 0.98, 0.92), saturate(x * 2.0 - 1.7));
    return c;
}
// glowing projectile: head plus a trail behind it along dir (unit)
float bolt(float2 q, float2 at, float2 dir, float len, float w) {
    float2 d = q - at;
    float along = dot(d, -dir), side = dot(d, float2(-dir.y, dir.x));
    float head = exp(-dot(d, d) / (w * w));
    float tr = (along > 0.0 ? exp(-along / len) : exp(-along * along / (w * w))) * exp(-side * side / (w * w * (0.35 + 0.6 * saturate(along / len))));
    return head * 1.6 + tr * 0.85;
}
float seg_dist(float2 p, float2 a, float2 b) {
    float2 ab = b - a; float h = saturate(dot(p - a, ab) / max(dot(ab, ab), 1e-6));
    return length(p - a - ab * h);
}
// The game's lighting at the item (key light, ambient, the scene and emitter lights), as the GPU particles get it.
float3 lit(float3 vpos, float3 n) {
    float ndl = dot(n, -normalize(light.xyz + 1e-6));
    float key = saturate((ndl + 0.25) / 1.25) * shadeg.x * light.w * (1.0 / 255.0) * amb.w;
    float3 c = amb.rgb * 1.2 + key.xxx * float3(1.0, 0.96, 0.9);
    [loop] for (uint k = 0; k < 16u; ++k) {
        float4 pr = lights[k * 2], ci = lights[k * 2 + 1];
        if (pr.w <= 0.0) break;
        float3 d = pr.xyz - vpos;
        float dist = length(d);
        float att = saturate(1.0 - dist / pr.w);
        c += ci.rgb * ci.w * att * att * (0.4 + 0.6 * saturate(dot(n, d / max(dist, 1e-3)) * 0.5 + 0.5)) * 0.55;
    }
    return min(c, 1.6);
}
// view-space normal of a billboard-space normal (x right, y up, z towards the viewer)
static float3 g_vpos;
static float2 g_up, g_rt;
float3 to_vn(float3 n) { return normalize(float3(g_rt * n.x + g_up * n.y, -n.z)); }
// soft environment reflection for metals and glass: bright sky above, dark ground below, a warm horizon
float3 env(float3 n) {
    float y = n.y;
    return lerp(float3(0.20, 0.17, 0.14), float3(1.0, 0.98, 0.94), smoothstep(-0.35, 0.85, y)) + 0.35 * pow(saturate(1.0 - abs(y)), 4.0);
}
// Polished metal / glass: diffuse from the game's lighting, a mirror term from env() and a highlight.
float3 shade_solid(float3 n, float3 albedo, float metal, float gloss) {
    float3 vn = to_vn(n);
    float3 L = lit(g_vpos, vn);
    float3 r = reflect(float3(0, 0, -1), n);
    float fres = 0.04 + 0.96 * pow(1.0 - saturate(n.z), 5.0);
    float3 spec = env(r) * lerp(fres.xxx, albedo, metal);
    float hl = pow(saturate(dot(r, normalize(float3(-0.45, 0.7, 0.55)))), lerp(16.0, 90.0, gloss)) * lerp(0.6, 1.6, gloss);
    float3 c = albedo * (1.0 - metal) * L * 0.9 + (spec * (0.35 + 0.45 * gloss) + hl.xxx * lerp(float3(1, 1, 1), albedo, metal * 0.5)) * min(L * 0.6 + 0.4, 1.2);
    return c;
}

// ---------------------------------------------------------------- the effects (q: proxy coordinates, radius 1, y up)
// Each returns premultiplied colour and coverage. c0 / c1: the item's two colours.

// GROWPOT: the arcade shows a pink round potion that swells, loop after loop. A pink glass orb with a cork, glowing
// liquid swirling inside, swelling in the same 1.6 s loop, a soft pink aura and ripples running outwards as it grows.
float4 fx_grow(float2 q, float t, float seed, float3 c0, float3 c1) {
    float u = frac(t / 1.6);
    float g = u < 0.88 ? u / 0.88 : 1.0 - (u - 0.88) / 0.12;       // grows, then settles back quickly
    g = g * g * (3.0 - 2.0 * g);
    float s = lerp(0.48, 1.0, g);
    float R = 0.44 * s;
    float2 c = float2(0, -0.10 * s);
    float2 p = (q - c) / R;
    float r = length(p);
    float4 o = 0;
    // aura and ripples behind the glass
    float rr = length(q - c);
    float aura = glow(rr / (R * 1.25), 1.6) * (0.35 + 0.35 * g);
    float rip = 0.0;
    [unroll] for (int k = 0; k < 2; ++k) {
        float ph = frac(u + k * 0.5);
        rip += exp(-pow((rr - R * (1.0 + ph * 0.9)) / (0.03 + 0.04 * ph), 2.0)) * (1.0 - ph) * (1.0 - ph);
    }
    o.rgb = c0 * (aura + rip * 0.55);
    // the cork: a rounded brown plug on top
    float2 kp = (q - c - float2(0, R * 0.98)) / R;
    float cork = smoothstep(0.03, -0.01, max(abs(kp.x) - 0.26, abs(kp.y - 0.10) - 0.16) - 0.04);
    if (cork > 0.0 && r > 0.9) {
        float3 n = normalize(float3(kp.x / 0.3, 0.25, sqrt(saturate(1.0 - kp.x * kp.x / 0.09))));
        float grain = 0.8 + 0.2 * vnoise(kp * 30.0);
        float3 cc = shade_solid(n, float3(0.42, 0.27, 0.15) * grain, 0.0, 0.1);
        o = float4(cc, 1.0) * cork + o * (1.0 - cork);
    }
    if (r < 1.0) {
        float3 n = float3(p, sqrt(1.0 - r * r));
        // liquid inside: swirling, brighter towards the bottom, its own pink light
        float sw = fbm(rot2(p, t * 0.8) * 1.6 + float2(seed * 5.0, -t * 0.5));
        float liquid = (0.45 + 0.75 * sw) * (0.7 + 0.5 * saturate(-p.y * 0.8 + 0.4));
        float3 inside = c0 * liquid * (0.75 + 0.45 * g) + c1 * pow(saturate(sw * 1.3 - 0.35), 3.0) * 0.8;
        float3 glass = shade_solid(n, lerp(c0, float3(1, 1, 1), 0.35), 0.0, 0.95);
        float rim = pow(1.0 - n.z, 3.0);
        float3 col = inside * (0.55 + 0.45 * n.z) + glass * 0.55 + c1 * rim * 0.45;
        float edge = smoothstep(1.0, 0.94, r);
        o = float4(col, 0.94) * edge + o * (1.0 - edge * 0.94);
    }
    o.rgb += c1 * sparkles(q, t, seed, 5.0, 0.2, 0.08) * smoothstep(0.95, 0.5, length(q)) * 0.9;
    return o;
}

// SHRINKPOT: the arcade shows a gold-and-orange twisted bottle with a silver cap that dwindles. A twisted glass bottle
// whose golden spiral bands turn (the whirl), a silver cap, shrinking in the same 1.6 s loop, while silver sparks are
// drawn in towards it.
float4 fx_shrink(float2 q, float t, float seed, float3 c0, float3 c1) {
    float u = frac(t / 1.6);
    float g = u < 0.88 ? u / 0.88 : 1.0 - (u - 0.88) / 0.12;
    g = g * g * (3.0 - 2.0 * g);
    float s = lerp(1.0, 0.5, g);
    float2 p = q / s;
    float4 o = 0;
    // sparks spiralling inwards
    float rr = length(q), aa = atan2(q.y, q.x);
    float sp = 0.0;
    [unroll] for (int k = 0; k < 6; ++k) {
        float ph = frac(t * 0.8 + k / 6.0 + seed);
        float a = k * TAU / 6.0 + ph * 2.5 + seed * 3.0;
        float rad = lerp(0.95, 0.15, ph);
        float2 at = float2(cos(a), sin(a)) * rad;
        sp += exp(-dot(q - at, q - at) / 0.0012) * smoothstep(0.0, 0.2, ph) * (1.0 - ph);
    }
    o.rgb = c0 * sp * 1.3 + c1 * glow(rr / s, 3.0) * 0.18;
    // bottle: rounded body, neck, silver cap
    float2 bp = p - float2(0, -0.14);
    float body = length(bp * float2(1.0 / 0.32, 1.0 / 0.36));
    float neck = max(abs(p.x) - 0.11, abs(p.y - 0.27) - 0.10);
    float2 cp = p - float2(0, 0.42);
    float cap = max(length(cp * float2(1.0 / 0.17, 1.0 / 0.10)) - 1.0, -cp.y - 0.06);
    if (cap < 0.0) {
        float3 n = normalize(float3(cp.x / 0.17, max(cp.y, 0.0) / 0.10 + 0.2, sqrt(saturate(1.0 - cp.x * cp.x / 0.03))));
        float3 cc = shade_solid(n, c0, 1.0, 0.85);
        float e = smoothstep(0.0, -0.08, cap);
        return float4(cc, 1.0) * e + o * (1.0 - e);
    }
    float inside = min(body - 1.0, neck / 0.12);
    if (inside < 0.0) {
        float x = body < 1.0 ? bp.x / 0.32 / sqrt(max(1.0 - bp.y * bp.y / 0.1296, 0.04)) : p.x / 0.11;
        x = clamp(x, -1.0, 1.0);
        float3 n = normalize(float3(x, body < 1.0 ? -bp.y / 0.36 * 0.6 : 0.0, sqrt(1.0 - x * x)));
        // spiral bands round the body, turning (the whirl)
        float ang = asin(x) / PI;
        float band = sin(TAU * (ang * 1.0 + p.y * 2.6 - t * 1.4));
        float3 gold = lerp(c1, float3(1.0, 0.85, 0.45), 0.45);
        float3 albedo = lerp(c1 * float3(0.75, 0.45, 0.25), gold, smoothstep(-0.25, 0.25, band));
        float3 cc = shade_solid(n, albedo, 0.25, 0.9);
        cc += c1 * 0.25 * smoothstep(0.6, 1.0, band);         // the bands glow faintly
        float e = smoothstep(0.0, -0.06, inside);
        o = float4(cc, 1.0) * e + o * (1.0 - e);
    }
    return o;
}

// BREATHEF / FIREICON flame: a turbulent fire ball, layered, flame licking upward, white-hot core, embers.
float4 fx_flame(float2 q, float t, float seed, float3 c0, float3 c1, float tall, float size) {
    float2 p = q / size;
    float taper = lerp(1.0, lerp(1.0, 0.45, saturate(p.y * 0.5 + 0.5)), tall);
    p.x /= taper;
    float r = length(p * float2(1.0, lerp(1.0, 0.75, tall)) + float2(0, lerp(0.0, 0.15, tall)));
    float2 w = q / size * 2.0 + float2(seed * 13.0, -t * (2.0 + tall * 0.8));
    float n1v = fbm(w);
    float n2v = fbm(w * 2.2 + n1v * 1.8 + float2(3.1, -t * 1.4));
    float lick = saturate(p.y + 0.3) * (n2v - 0.45) * 1.1;
    float dens = saturate(1.05 - r * 1.25 + (n1v - 0.5) * 0.9 + lick);
    float inner = glow(r, 5.0);
    float heat = saturate(pow(dens, 1.2) * 1.02 + inner * 0.32);
    float3 col = fire_ramp(heat, c0, c1) * (heat * 1.5 + 0.05);
    float emb = sparkles(q, t, seed, 7.0, 0.55, 0.07) * smoothstep(-0.3, 0.5, q.y) * smoothstep(1.0, 0.55, length(q));
    col += lerp(c0, c1, 0.5) * emb * 1.2;
    col += c0 * glow(length(q) / size, 1.8) * 0.18;
    return float4(col, saturate(smoothstep(0.1, 0.55, dens) * 0.4));
}

// BREATHEA: a soft green gas puff: rolling lobes, gently breathing, softly lit from above with a wet sheen.
float4 fx_gas(float2 q, float t, float seed, float3 c0, float3 c1) {
    float2 p = rot2(q, t * 0.35);
    float r = length(q);
    float2 w = p * 1.5 + float2(seed * 7.0, t * 0.3);
    float n1v = fbm3(w);
    float n2v = fbm3(w * 1.9 + n1v * 1.5 - t * 0.2);
    float breathe = 0.94 + 0.06 * sin(t * 2.2 + seed * 6.0);
    float dens = saturate((0.66 + (n1v - 0.5) * 0.38 + (n2v - 0.5) * 0.22 - r / (0.66 * breathe)) * 1.8 + 0.45);
    float body = smoothstep(0.0, 1.0, dens);
    float3 n = normalize(float3(q * 1.1 + (float2(n1v, n2v) - 0.5) * 0.6, 0.65));
    float3 L = lit(g_vpos, to_vn(n));
    float shine = pow(saturate(dot(n, normalize(float3(-0.3, 0.65, 0.7)))), 18.0) * body * 0.6;
    float3 albedo = c0 * (0.55 + 0.45 * n2v);
    float3 col = albedo * body * (L * 0.55 + 0.45) + c1 * shine * 0.6 + c0 * glow(r, 3.5) * 0.25;
    float wisp = smoothstep(0.55, 0.8, n2v) * smoothstep(1.0, 0.55, r) * (1.0 - body);
    col += c0 * wisp * 0.25;
    return float4(col, saturate(body * 0.85 + wisp * 0.2));
}

// BREATHEE: the arcade's blue flicker grows up from a point as a crackling, coiling tendril of lightning. A spark at the
// base, arcs that climb and coil upward and re-form several times a second, a cold blue glow.
float4 fx_elec_wisp(float2 q, float t, float seed, float3 c0, float3 c1) {
    float hop = floor(t * 10.0);
    float cyc = frac(t / 1.6);
    float grow = smoothstep(0.0, 0.45, cyc) * (1.0 - smoothstep(0.85, 1.0, cyc) * 0.6);
    float flick = 0.7 + 0.3 * h11(hop + seed * 51.0);
    float2 base = float2(0, -0.6);
    float top = lerp(-0.4, 0.75, grow);
    float c = 0.0, h = 0.0;
    float2 prev = base;
    [unroll] for (int k = 1; k <= 4; ++k) {
        float y = lerp(base.y, top, k / 4.0);
        float2 nxt = float2(0.32 * sin(k * 1.9 + t * 3.0 + seed * 6.0) * (k / 4.0), y);
        float2 v = arc(q, prev, nxt, hop * 0.37 + k, seed + k * 0.17, 0.12, 0.045);
        c += v.x; h += v.y;
        prev = nxt;
    }
    [unroll] for (int b = 0; b < 2; ++b) {
        float2 from = float2(0.2 * sin(b * 3.0 + t * 3.0), lerp(base.y, top, 0.4 + 0.3 * b));
        float2 to = from + float2((h11(hop + b * 7.0) - 0.5) * 0.7, 0.15 + 0.15 * h11(hop * 3.0 + b));
        float2 v = arc(q, from, to, hop * 0.41 + b * 3.0, seed + b * 0.31, 0.08, 0.03);
        c += v.x * 0.6; h += v.y * 0.4;
    }
    float spark = glow(length(q - base), 90.0) * 1.2;
    float spark_glow = glow(length(q - base), 14.0) * 0.35;
    float halo = glow(length((q - float2(0, (base.y + top) * 0.5)) * float2(1.8, 1.1)), 2.4) * 0.14 * (0.4 + grow);
    float3 col = (c0 * (h * 0.6 + halo + spark_glow) + c1 * (c * 1.4 + spark)) * flick;
    return float4(col, 0.0);
}

// The elemental power-ups (FIREICON, LIGHTICON, ACIDICON, ELECICON): the arcade shows a round amulet wrapped in its
// element. Here: a polished medallion with a raised rim, an engraved star and a glowing gem, swinging gently to face
// the camera, wrapped in the element's effect.
float4 over(float4 top, float4 bottom) { return top + bottom * (1.0 - top.a); }
float4 medallion(float2 q, float t, float seed, float3 metal, float3 gem, float gem_glow) {
    float sw = 0.55 * sin(t * 1.3 + seed * TAU);
    float sx = max(abs(cos(sw)), 0.3);
    float2 p = float2(q.x / sx, q.y) / 0.40;
    float r = length(p);
    if (r > 1.0) return 0;
    float a = atan2(p.y, p.x);
    // relief: rim ring, slightly domed face with an eight-pointed engraved star, domed gem in the middle
    float rim = smoothstep(0.74, 0.82, r) * (1.0 - smoothstep(0.93, 1.0, r));
    float star = smoothstep(0.02, -0.02, r - (0.30 + 0.32 * pow(abs(cos(a * 4.0)), 6.0))) * step(0.27, r);
    float gr = r / 0.27;
    float2 grad = p / max(r, 1e-3);
    float slope = rim > 0.0 ? (r < 0.86 ? 1.2 : -1.6) : (gr < 1.0 ? -gr * 1.5 : -0.25);
    float3 n = normalize(float3(grad * slope * 0.6, 1.0));
    n.x = n.x * cos(sw) + n.z * sin(sw);
    n = normalize(n);
    float edge = smoothstep(1.0, 0.95, r);
    float3 col;
    if (gr < 1.0) {
        float3 gn = normalize(float3(p / 0.27 * 0.8, sqrt(saturate(1.0 - gr * gr)) + 0.2));
        float3 inner = gem * (0.55 + 0.6 * glow(gr, 1.5)) * (0.8 + 0.2 * sin(t * 3.0 + seed * 5.0));
        col = inner * gem_glow + shade_solid(gn, gem * 0.6, 0.0, 1.0) * 0.6;
    } else {
        float3 m = metal * (star > 0.0 ? 0.62 : 1.0) * (0.9 + 0.1 * vnoise(p * 9.0));
        col = shade_solid(n, m, 1.0, star > 0.0 ? 0.45 : 0.8);
        col += gem * gem_glow * 0.25 * glow(gr - 1.0, 6.0);      // the gem lights the metal around it
    }
    return float4(col * edge, edge);
}

float4 fire_ring(float2 q, float t, float seed, float3 c0, float3 c1, float rim) {
    float r = length(q), a = atan2(q.y, q.x);
    float up = saturate(0.5 + 0.5 * q.y / max(r, 1e-3));            // tongues are tallest on top
    float n1v = fbm(float2(a * 2.6 + seed * 7.0, r * 3.2 - t * 2.4));
    float n2v = fbm(float2(a * 5.3 - seed * 3.0, r * 6.0 - t * 3.6) + n1v);
    float reach = 0.07 + 0.22 * up * up + 0.11 * n1v;
    float d = (r - rim) / reach;                                       // 0 at the rim, 1 at a tongue's tip
    float dens = saturate(1.0 - d + (n2v - 0.5) * 0.7) * smoothstep(rim - 0.06, rim, r) * (0.55 + 0.6 * n1v);
    float heat = saturate(dens * 1.25);
    float3 col = fire_ramp(heat, c0, c1) * (heat * 1.5);
    return float4(col, saturate(dens * 0.35));
}
float4 fx_fire_icon(float2 q, float t, float seed, float3 c0, float3 c1) {
    // a ring of flame tongues licking up round a bronze medallion with an ember-red gem, a taller flame above it
    float4 back = over(fire_ring(q, t, seed, c0, c1, 0.36), fx_flame(q - float2(0, 0.25), t, seed, c0, c1, 1.0, 0.85) * smoothstep(-0.3, 0.1, q.y));
    float4 m = medallion(q, t, seed, float3(0.78, 0.48, 0.26), float3(1.0, 0.35, 0.08), 1.3);
    float4 front = fx_flame(q * float2(1.2, 1.0) - float2(0, 0.25), t * 1.1, seed + 0.37, c0, c1, 1.0, 0.75);
    front.rgb *= smoothstep(-0.15, 0.25, q.y) * 0.8; front.a *= 0.4;
    return over(float4(front.rgb, front.a * 0.5), over(m, back));
}
float4 fx_light_icon(float2 q, float t, float seed, float3 c0, float3 c1) {
    // radiant light: soft turning rays and a halo behind a golden medallion with a dazzling white gem, motes of light
    float r = length(q), a = atan2(q.y, q.x);
    float rays = pow(0.5 + 0.5 * cos(a * 8.0 + t * 0.7), 6.0) + 0.7 * pow(0.5 + 0.5 * cos(a * 13.0 - t * 1.1 + 1.3), 10.0);
    rays *= (0.55 + 0.45 * fbm3(float2(a * 4.0, r * 2.0 - t * 0.8 + seed * 5.0))) * smoothstep(1.0, 0.4, r) * smoothstep(0.3, 0.45, r);
    float pulse = 0.85 + 0.15 * sin(t * 2.6 + seed * 6.0);
    float halo = exp(-pow((r - 0.52 * pulse) / 0.05, 2.0)) * 0.45;
    float4 back = float4(c0 * (rays * 0.55 + halo + glow(r, 2.2) * 0.3) * pulse, 0.0);
    float4 m = medallion(q, t, seed, float3(1.0, 0.80, 0.38), c1, 1.6);
    float4 front = float4(c1 * (sparkles(q, t, seed, 5.0, 0.12, 0.08) * smoothstep(1.0, 0.4, r) * 1.2), 0.0);
    return over(front, over(m, back));
}
float4 fx_acid_icon(float2 q, float t, float seed, float3 c0, float3 c1) {
    // a green-bronze medallion with a glowing acid gem; glossy acid oozes over its rim and drips off the bottom
    float4 m = medallion(q, t, seed, float3(0.55, 0.62, 0.35), c0, 1.5);
    float a = atan2(q.y, q.x), r = length(q);
    // ooze: a lumpy ring of liquid sliding round the rim
    float ring = 0.41 + 0.03 * sin(a * 5.0 - t * 1.6 + seed * 4.0) + 0.025 * (fbm3(float2(a * 3.0, t * 0.6)) - 0.5);
    float th = 0.022 + 0.03 * pow(0.5 + 0.5 * sin(a * 3.0 + t * 1.1 + seed * 7.0), 2.0) + 0.04 * smoothstep(0.0, -1.0, q.y / max(r, 1e-3)) * (0.5 + 0.5 * sin(a * 7.0 + t));
    float d = abs(r - ring) - th;
    float drip = 1e3;
    [unroll] for (int k = 0; k < 3; ++k) {
        float x = (k - 1.0) * 0.17 + 0.04 * sin(seed * 9.0 + k);
        float cyc = frac(t * 0.5 + k * 0.37 + seed);
        float y0 = -sqrt(max(ring * ring - x * x, 0.0)) - th * 0.5;
        float fall = cyc < 0.65 ? 0.0 : (cyc - 0.65) * (cyc - 0.65) * 8.0;
        float sw = cyc < 0.65 ? cyc / 0.65 : 1.0;
        float2 dp = float2(x, y0 - 0.03 - 0.10 * sw - fall);
        float rad = (0.025 + 0.03 * sw) * (1.0 - smoothstep(0.85, 1.0, cyc));
        float neck = cyc < 0.65 ? seg_dist(q, float2(x, y0), dp) - 0.012 * sw : 1e3;
        drip = min(drip, min(length((q - dp) * float2(1.0, 0.85)) - rad, neck));
    }
    float sd = min(d, drip);
    float cov = smoothstep(0.012, -0.008, sd);
    float4 o = m;
    if (cov > 0.0) {
        float h = saturate(-sd / 0.05);
        float3 n = normalize(float3((q / max(r, 1e-3)) * (r > ring ? 1.0 : -1.0) * (1.0 - h) * 1.5, 0.6 + h));
        float3 cc = shade_solid(n, c0 * 0.55, 0.0, 1.0) + c0 * (0.12 + 0.25 * h);
        float bub = step(0.97, vnoise(q * 40.0 + float2(0, -t * 2.0))) * 0.6;
        cc += c1 * bub;
        o = over(float4(cc, 0.9) * cov, o);
    }
    o.rgb += c0 * glow(r, 2.3) * 0.22 * (1.0 - o.a);
    return o;
}
float4 fx_elec_icon(float2 q, float t, float seed, float3 c0, float3 c1) {
    // a silver medallion with a pale blue gem; lightning crawls round its rim and leaps outward in branching arcs
    float hop = floor(t * 9.0);
    float flick = 0.75 + 0.25 * h11(hop + seed * 23.0);
    float4 m = medallion(q, t, seed, float3(0.82, 0.86, 0.95), c0, 1.5);
    float c = 0.0, h = 0.0;
    [unroll] for (int k = 0; k < 4; ++k) {
        float a0 = (h11(hop * 1.3 + k * 7.1 + seed * 11.0) + k / 4.0) * TAU;
        float a1 = a0 + 0.8 + 0.8 * h11(hop + k);
        float2 from = float2(cos(a0), sin(a0)) * 0.40, to = float2(cos(a1), sin(a1)) * 0.40;
        float2 v = arc(q, from, to, hop * 0.37 + k, seed + k * 0.17, 0.10, 0.035);
        c += v.x; h += v.y;
        float2 out2 = float2(cos(a0 + 0.3), sin(a0 + 0.3)) * (0.72 + 0.2 * h11(hop * 2.0 + k));
        float2 w = arc(q, from, out2, hop * 0.53 + k * 2.0, seed + k * 0.29, 0.12, 0.03);
        c += w.x * 0.8; h += w.y * 0.6;
    }
    float r = length(q);
    float4 back = float4(c0 * glow(r, 2.5) * 0.35 * flick, 0.0);
    float4 arcs = float4((c0 * h * 0.6 + c1 * c * 1.3) * flick, 0.0);
    return over(arcs, over(m, back));
}

// MULTIICON / MULTI5ICON: the arcade's bronze medallion with three / five arrows stays; glowing bolts circle it, one
// per shot, on a tilted ring (the far side dimmer and smaller), with comet trails.
float4 fx_orbit(float2 q, float t, float seed, float3 c0, float3 c1, int count, float speed, float tilt) {
    float3 col = c0 * glow(length(q), 3.0) * 0.12;
    [loop] for (int k = 0; k < count; ++k) {
        float ang = t * speed + k * TAU / count + seed * TAU;
        float depth = sin(ang);                                 // +1 near
        float2 at = float2(cos(ang) * 0.86, sin(ang) * 0.86 * tilt);
        float2 dir = normalize(float2(-sin(ang), cos(ang) * tilt));
        float sz = 0.065 * (1.0 + 0.3 * depth);
        float b = bolt(q, at, dir, 0.55, sz);
        col += lerp(c0, c1, 0.35 + 0.3 * depth) * b * (0.9 + 0.6 * depth);
    }
    return float4(col, 0.0);
}

// RAPIDFIRE: the arcade shows a violet crystal orb whipped round by a fast magenta streak. A faceted violet crystal
// with magenta energy streaks racing round it (behind it they pass out of sight).
float4 fx_rapid(float2 q, float t, float seed, float3 c0, float3 c1) {
    float R = 0.36;
    float r = length(q);
    float4 o = float4(c0 * glow(r, 3.0) * 0.25, 0.0);
    float3 streak_back = 0, streak_front = 0;
    [unroll] for (int k = 0; k < 2; ++k) {
        float tl = k == 0 ? 0.42 : 0.30;
        float rot = k == 0 ? 0.35 : -0.9;
        float dir = k == 0 ? 1.0 : -1.0;
        float head = t * 7.0 * dir + seed * TAU + k * 2.0;
        float2 p = rot2(q, -rot);
        float2 e = float2(p.x / 0.66, p.y / (0.66 * tl));
        float er = length(e), ang = atan2(e.y, e.x);
        float dist = abs(er - 1.0) * 0.66 * lerp(tl, 1.0, abs(e.x) / max(er, 1e-3));
        float behind = frac((head - ang) * dir / TAU) * TAU;          // how far behind the head along the motion
        float trail = exp(-behind / 1.6) * (0.35 + 0.65 * exp(-behind / 0.25));
        float w = 0.065 * (0.4 + 0.6 * exp(-behind / 1.2));
        float v = exp(-dist * dist / (w * w)) * trail * 1.7;
        if (sin(ang) > 0.0) streak_front += lerp(c0, c1, exp(-behind / 0.3)) * v; else streak_back += c0 * v * 0.55;
    }
    o.rgb += streak_back;
    if (r < R) {
        float2 p = q / R;
        float a = atan2(p.y, p.x);
        float fi = floor(a / TAU * 7.0 + 0.5 + seed * 7.0);
        float2 fr = h22(float2(fi, floor(length(p) * 2.2))) - 0.5;
        float3 n = normalize(float3(p + fr * 0.45, sqrt(saturate(1.0 - dot(p, p))) + 0.1));
        float3 cc = shade_solid(n, c0 * float3(0.75, 0.7, 1.0), 0.0, 1.0);
        float neb = fbm(rot2(p, t * 1.5) * 2.2 + seed * 9.0);
        cc += c0 * (0.18 + 0.55 * neb * neb) + c1 * pow(saturate(neb * 1.4 - 0.45), 3.0) * 0.9 + c1 * pow(saturate(n.z), 8.0) * 0.3;
        float e = smoothstep(1.0, 0.93, length(p));
        o = over(float4(cc, 1.0) * e, o);
    }
    o.rgb += streak_front * 1.3 + c1 * streak_front * 0.4;
    return o;
}

// REFLECTICON: the arcade shows a crossbow bolt ricocheting along a zig-zag. A silver-tipped bolt bounces between
// invisible walls, a bright trail along its zig-zag path and a flash where it rebounds.
float2 zig(float s) {
    float x = lerp(-0.42, 0.52, s);
    float tri = abs(frac(s * 1.5 + 0.25) * 2.0 - 1.0);
    return float2(x, lerp(-0.34, 0.34, tri));
}
float4 fx_reflect(float2 q, float t, float seed, float3 c0, float3 c1) {
    float s = frac(t * 0.55 + seed);
    float fade = smoothstep(0.0, 0.08, s) * smoothstep(1.0, 0.9, s);
    float trail = 0.0;
    float2 prev = zig(s);
    [unroll] for (int k = 1; k <= 10; ++k) {
        float sk = s - k * 0.025;
        if (sk < 0.0) break;
        float2 nxt = zig(sk);
        trail += exp(-pow(seg_dist(q, prev, nxt) / (0.03 + 0.005 * k), 2.0)) * (1.0 - k / 11.0);
        prev = nxt;
    }
    float2 at = zig(s), ah = zig(s + 0.004);
    float2 dir = normalize(ah - at + 1e-5);
    float2 nrm = float2(-dir.y, dir.x);
    float2 d = q - at;
    float along = dot(d, dir), side = dot(d, nrm);
    // the bolt: shaft behind the head, a silver arrowhead, gold fletching at the tail
    float shaft = smoothstep(-0.50, -0.47, along) * step(along, 0.0) * exp(-side * side / 0.00035);
    float head = smoothstep(0.0, 0.01, along) * step(along, 0.14) * smoothstep(0.012, 0.0, abs(side) - (0.14 - along) * 0.45);
    float fl = step(-0.52, along) * step(along, -0.38) * smoothstep(0.01, 0.0, abs(side) - 0.05 - (along + 0.38) * -0.25);
    float bounce = 0.0;
    [unroll] for (int b = 0; b < 3; ++b) {
        float sb = (b * 2.0 + 1.0) / 6.0;          // the bounce points of zig()
        float age = s - sb;
        if (age >= 0.0 && age < 0.2) bounce += exp(-age * 18.0) * glow(length(q - zig(sb)), 120.0);
    }
    float3 col = c0 * trail * 0.9 + c1 * bounce * 1.5 + c1 * glow(length(d), 60.0) * 0.8;
    float3 solid = lerp(float3(0.75, 0.78, 0.85), c1, 0.3) * shaft + float3(0.95, 0.97, 1.0) * head + float3(0.95, 0.72, 0.25) * fl;
    float sa = saturate(shaft + head + fl);
    float4 o = float4(col * fade, 0.0);
    return over(float4(solid * fade, sa * fade), o);
}

// BOOSTICON: the arcade's winged boot stays; a rush of wind streaks past it, golden light and drifting feather motes.
float4 fx_boost(float2 q, float t, float seed, float3 c0, float3 c1) {
    float r = length(q);
    float3 col = c0 * glow(r, 2.6) * 0.20;
    float str = 0.0;
    [unroll] for (int k = 0; k < 6; ++k) {
        float y = (h11(k * 3.7 + seed * 5.0) - 0.5) * 1.3;
        float sp = 1.6 + h11(k * 1.3) * 1.2;
        float x = frac(t * sp * 0.5 + h11(k * 9.1 + seed)) * 2.6 - 1.3;
        float len = 0.35 + 0.25 * h11(k * 2.2);
        float dx = q.x - x;
        float v = step(-len, dx) * step(dx, 0.0) * (1.0 + dx / len) * exp(-pow((q.y - y) / 0.012, 2.0));
        str += v * smoothstep(0.25, 0.45, abs(q.y - 0.0) + abs(q.x) * 0.3);
    }
    col += c1 * str * 0.75;
    col += c1 * sparkles(q, t, seed, 4.0, 0.25, 0.07) * smoothstep(1.0, 0.5, r) * 0.9;
    return float4(col, 0.0);
}

// POT_BLU: the arcade's blue potion is one card holding a flask and lightning arcs that play over it. The flask is a
// 3D model now (scene_props.h), so the arcs are made here: jagged arcs crawl round the flask's outline and leap out
// from it, re-forming ten times a second like the arcade's, with a cold blue glow.
float4 fx_blue_arcs(float2 q, float t, float seed, float3 c0, float3 c1) {
    float hop = floor(t * 10.0);
    float flick = 0.75 + 0.25 * h11(hop + seed * 29.0);
    float2 ctr = float2(0.0, -0.05), ab = float2(0.40, 0.62);
    float c = 0.0, h = 0.0;
    [unroll] for (int k = 0; k < 5; ++k) {
        float a0 = (h11(hop * 1.7 + k * 5.3 + seed * 13.0) + k / 5.0) * TAU;
        float a1 = a0 + 0.9 + 1.1 * h11(hop + k * 3.1);
        float2 from = ctr + float2(cos(a0), sin(a0)) * ab, to = ctr + float2(cos(a1), sin(a1)) * ab;
        float2 v = arc(q, from, to, hop * 0.37 + k, seed + k * 0.17, 0.09, 0.03);
        c += v.x; h += v.y;
        if (k < 3) {
            float2 out2 = ctr + float2(cos(a0 + 0.35), sin(a0 + 0.35)) * ab * (1.7 + 0.5 * h11(hop * 2.0 + k));
            float2 w = arc(q, from, out2, hop * 0.53 + k * 2.0, seed + k * 0.29, 0.10, 0.025);
            c += w.x * 0.8; h += w.y * 0.6;
        }
    }
    float back = glow(length((q - ctr) / ab), 1.6) * 0.20;
    return float4((c0 * (h * 0.55 + back) + c1 * c * 1.3) * flick, 0.0);
}

// Glint size and brightness are the same at every tier (measured: bright area and summed light of a star at Medium, Ultra and
// path traced within 5 %, tools in build/agent_props/glintmeasure.py): the bloom of the High tiers adds light to a bright star, so
// g_bloom (1 where bloom follows, 0 at Medium) scales the star by kBloomGain (kBloomSize stays 1: bloom did not change its area).
static const float kBloomSize = 1.0, kBloomGain = 0.91;
static float g_zs, g_rad, g_c0w, g_c1w, g_bloom;
static float2 g_pxy;
float4 fx_treasure(float2 q, float t, float seed, float3 c0, float3 c1) {
    float3 wup = float3(vrow0.y, vrow1.y, vrow2.y), cx = float3(vrow0.x, vrow1.x, vrow2.x), cz = float3(vrow0.z, vrow1.z, vrow2.z);
    // c0.w = 1 + height / radius + 4 x (tenths of the height below the gold: barrel heaps) + 40 x (stones: coloured glints)
    float gl = floor((g_c0w - 1.0) / 400.0 + 0.001);                 // 400 x 1: key / coin gleam (narrow column, glints over the whole height)
    float gemf = floor((g_c0w - 1.0 - 400.0 * gl) / 40.0 + 0.001), rest = g_c0w - 1.0 - 400.0 * gl - 40.0 * gemf;
    float bandi = floor(rest / 4.0 + 0.001), band = bandi * 0.1;
    float hh = max(rest - 4.0 * bandi, 0.05);
    float disk = lerp(lerp(0.5, 0.36, step(0.5, bandi)), 0.12, gl);
    float rpx = g_rad * vproj.y / (scr.y * max(g_vpos.z, 1.0)) * tgt.y;     // the proxy radius in target pixels
    float3 col = float3(0, 0, 0);
    [unroll] for (int k = 0; k < 12; ++k) {
        float a = h11(k * 7.3 + seed * 91.0) * TAU, rr = sqrt(h11(k * 3.1 + seed * 33.0 + 1.7)) * disk;
        float oy = (g_c1w + hh * lerp(band + (1.0 - band) * (0.04 + 0.26 * h11(k * 5.7 + seed * 13.0)), 0.12 + 0.76 * h11(k * 5.7 + seed * 13.0), gl)) * g_rad;
        float3 gc = lerp(c0, c1, 0.0);
        if (gemf > 0.5) { float hv = h11(k * 6.1 + seed * 7.0); gc = lerp(float3(1.0, 0.25, 0.3), lerp(float3(0.3, 0.55, 1.0), float3(0.4, 1.0, 0.6), step(0.66, hv)), step(0.33, hv)); }
        float3 P = g_vpos + (cx * cos(a) + cz * sin(a)) * (rr * g_rad) + wup * oy;
        if (P.z <= 0.0) continue;
        float4 cp = fx_project(P);
        float2 ndc = cp.xy / cp.w;
        float2 sp = float2((ndc.x + 1.0) * 0.5 * tgt.x, (1.0 - ndc.y) * 0.5 * tgt.y);
        float rate = 0.5 + 0.9 * h11(k * 1.9 + seed * 5.0), ph = h11(k * 2.3 + seed * 17.0) * TAU;
        float tw = pow(saturate(sin(t * rate + ph)), 8.0);
        float sz = max(rpx * (0.05 + 0.055 * h11(k * 4.4 + seed)) * tw * lerp(1.0, kBloomSize, g_bloom), 0.5);
        float2 dl = (g_pxy - sp) / sz;
        float core = exp(-dot(dl, dl) * 3.0);
        float rays = exp(-abs(dl.x) * 0.9) * exp(-abs(dl.y) * 6.0) + exp(-abs(dl.y) * 0.9) * exp(-abs(dl.x) * 6.0);
        float vis = (g_zs < P.z - 0.12 * g_rad) ? 0.0 : 1.0;
        col += lerp(gc, c1, saturate(core) * (gemf > 0.5 ? 0.6 : 1.0)) * (core * 1.6 + rays * 0.9) * tw * vis * lerp(1.0, kBloomGain, g_bloom);
    }
    return float4(col, 0.0);
}

// ---------------------------------------------------------------- model effects (kinds 16..23)
// The 3D pickup models (scene_props.h) are opaque meshes placed by prop_world; the instance carries that matrix in view space
// (g_mx / g_my / g_mz = the model axes, g_mo = the origin of its normalised mesh: height 1, base at y 0, centred on x / z).
// Points are given in that model space. An effect either puts points of the model into the picture (mpt -> pixels: twinkles, bubbles,
// grains, always checked against the scene depth) or reads the scene depth of its own pixel back into model space (surf: the pixel
// surface point, so a glow can follow the model surface, its glyphs, its liquid, whatever turns or leans).
static float3 g_mx, g_my, g_mz, g_mo;
static float g_hgt, g_var;
float3 mpt(float3 p) { return g_mo + g_mx * p.x + g_my * p.y + g_mz * p.z; }
float3 to_model(float3 v) {
    float3 d = v - g_mo;
    return float3(dot(d, g_mx) / dot(g_mx, g_mx), dot(d, g_my) / dot(g_my, g_my), dot(d, g_mz) / dot(g_mz, g_mz));
}
float2 to_px(float3 P) {
    float4 cp = fx_project(P);
    float2 ndc = cp.xy / cp.w;
    return float2((ndc.x + 1.0) * 0.5 * tgt.x, (1.0 - ndc.y) * 0.5 * tgt.y);
}
float px_len(float z, float len) { return len * vproj.y / (scr.y * max(z, 1.0)) * tgt.y; }
// 1 when nothing nearer than P - tol hides the point (the scene depth at this pixel against the point depth)
float vis_at(float3 P, float tol) { return saturate((g_zs - (P.z - tol)) / max(0.5 * tol, 1e-4)); }
// the scene surface under this pixel, in model space (false: empty sky)
bool surf(out float3 m) {
    m = float3(0, 0, 0);
    if (g_zs > 1e29) return false;
    m = to_model(scene_point(g_pxy, g_zs));
    return true;
}
// the same four-ray star as the treasure glints (their size and brightness; bloom-balanced like them)
float star_shape(float2 dl) {
    float core = exp(-dot(dl, dl) * 3.0);
    float rays = exp(-abs(dl.x) * 0.9) * exp(-abs(dl.y) * 6.0) + exp(-abs(dl.y) * 0.9) * exp(-abs(dl.x) * 6.0);
    return core * 1.6 + rays * 0.9;
}
float bloom_gain() { return lerp(1.0, kBloomGain, g_bloom); }
// per effect, where bloom follows (g_bloom 1): the gain that brings the summed light of fx-on minus fx-off at Ultra / path traced to Medium's
// (measured per effect with cmp.py on the staged recordings; the broad glows and the sub-pixel gem stars react to bloom differently)
float gain_k(float k) { return lerp(1.0, k, g_bloom); }

// Gem twinkles (TREAS_MISC1 crown jewels, TREAS_MISC2 gem heap, the chest gems): the facets of the real gems of the model (their
// position, colour and the azimuth / elevation of their top facet were measured on the packed mesh). A lamp turns round the view
// (one turn in about seven seconds); a gem flashes when the lamp is in line with its facet direction as the camera sees it and
// the facet looks towards the camera, so the flashes follow each model own gems, turn with a turning model and never come from
// the far side. A faint slow glitter of its own keeps every gem alive between flashes.
static const float4 kGemPos[32] = {
    float4(-0.182, 0.994, 0.214, 0.089),
    float4(0.512, 0.284, 0.548, 0.054),
    float4(0.136, 0.226, -0.074, 0.070),
    float4(0.169, 0.293, 0.324, 0.149),
    float4(0.223, 0.393, 0.543, 0.040),
    float4(-0.264, 0.846, 0.159, 0.030),
    float4(-0.068, 0.865, 0.256, 0.030),
    float4(-0.123, 0.885, 0.101, 0.033),
    float4(-0.212, 0.862, 0.313, 0.033),
    float4(0.145, 0.262, 0.001, 0.072),
    float4(-0.792, 0.898, 0.033, 0.124),
    float4(0.385, 0.535, -0.035, 0.126),
    float4(-0.223, 0.352, -0.035, 0.146),
    float4(-0.454, 0.888, -0.015, 0.081),
    float4(0.106, 0.422, -0.108, 0.145),
    float4(-0.619, 0.837, 0.225, 0.106),
    float4(0.236, 0.446, 0.158, 0.138),
    float4(-0.633, 0.991, 0.107, 0.093),
    float4(-0.625, 0.919, -0.036, 0.093),
    float4(-0.736, 0.908, 0.175, 0.079),
    float4(0.301, 0.568, 0.124, 0.118),
    float4(-0.216, 0.449, 0.066, 0.134),
    float4(0.342, 0.735, -0.139, 0.121),
    float4(-0.664, 0.313, -0.250, 0.100),
    float4(-0.314, 0.572, 0.378, 0.112),
    float4(0.585, 0.368, 0.287, 0.101),
    float4(-0.289, 0.774, -0.154, 0.098),
    float4(0.168, 0.647, 0.304, 0.115),
    float4(-0.576, 0.505, 0.089, 0.095),
    float4(-0.532, 0.593, -0.240, 0.103),
    float4(-0.333, 0.693, 0.117, 0.098),
    float4(-0.034, 0.502, 0.392, 0.081)
};
static const float4 kGemCol[32] = {
    float4(1.00, 0.05, 0.12, 2.68),
    float4(0.04, 1.00, 0.33, 1.54),
    float4(1.00, 0.03, 0.09, -2.23),
    float4(1.00, 0.10, 0.20, 0.19),
    float4(1.00, 0.05, 0.12, 2.26),
    float4(0.06, 1.00, 0.34, 0.83),
    float4(0.07, 0.30, 1.00, -2.38),
    float4(0.69, 0.15, 1.00, 1.97),
    float4(0.08, 0.31, 1.00, 1.97),
    float4(1.00, 0.04, 0.12, -1.67),
    float4(0.04, 1.00, 0.31, 2.97),
    float4(0.05, 0.28, 1.00, -0.17),
    float4(0.05, 1.00, 0.35, -1.49),
    float4(1.00, 0.04, 0.12, -0.18),
    float4(0.04, 1.00, 0.33, 0.38),
    float4(0.69, 0.12, 1.00, -0.91),
    float4(0.04, 1.00, 0.30, 0.12),
    float4(1.00, 0.04, 0.12, -0.75),
    float4(0.08, 0.30, 1.00, -1.82),
    float4(1.00, 0.05, 0.12, 1.27),
    float4(0.07, 1.00, 0.36, 0.26),
    float4(1.00, 0.05, 0.12, -2.89),
    float4(0.06, 0.88, 1.00, -0.75),
    float4(0.05, 1.00, 0.37, -1.78),
    float4(0.05, 0.86, 1.00, 1.39),
    float4(0.70, 0.15, 1.00, 0.90),
    float4(0.68, 0.13, 1.00, -2.12),
    float4(0.05, 1.00, 0.32, -0.07),
    float4(0.08, 0.31, 1.00, 2.09),
    float4(1.00, 0.03, 0.10, -2.21),
    float4(1.00, 0.04, 0.12, 2.29),
    float4(1.00, 0.05, 0.10, 0.71)
};
static const float kGemEl[32] = {1.44, 0.72, -0.57, -0.09, 0.56, 0.93, 0.77, -0.10, -0.10, -0.80, -0.07, -0.27, 1.00, 0.68, 1.44, 1.12, 0.71, 1.33, 0.97, 1.13, 1.19, 0.14, 0.85, 1.06, 0.27, -0.11, 1.31, 0.08, -0.05, 1.13, -0.16, -0.75};
float4 fx_gem(float2 q, float t, float seed, float3 c0, float3 c1) {
    uint v = (uint)(g_var + 0.5);
    uint base = v == 0u ? 0u : (v == 1u ? 10u : 22u), cnt = v == 1u ? 12u : 10u;
    float3 ax = normalize(g_mx), ay = normalize(g_my), az = normalize(g_mz);
    float lamp = t * 0.9 + seed * TAU;
    float3 col = float3(0, 0, 0);
    [unroll] for (uint k = 0; k < 12u; ++k) {
        if (k >= cnt) continue;
        float4 gp = kGemPos[base + k], gc = kGemCol[base + k];
        float el = kGemEl[base + k];
        float3 P = mpt(gp.xyz);
        if (P.z <= 0.0) continue;
        float3 nm = float3(cos(el) * cos(gc.w), sin(el), cos(el) * sin(gc.w));
        float3 nv = normalize(ax * nm.x + ay * nm.y + az * nm.z);
        float face = smoothstep(0.0, 0.45, -nv.z);
        float fl = pow(saturate(cos(lamp - atan2(nv.y, nv.x))), 36.0) * face;
        float glit = pow(0.5 + 0.5 * sin(t * (0.8 + 0.9 * h11(k * 3.7 + seed * 5.0)) + h11(k * 1.3 + seed * 9.0) * TAU), 12.0) * 0.45;
        float tw = saturate(fl + glit);
        float2 sp = to_px(P);
        float rp = px_len(P.z, g_hgt);
        float sz = max(rp * (0.032 + 0.28 * min(gp.w, 0.12)) * (0.45 + 0.55 * tw), 0.6);
        float2 dl = (g_pxy - sp) / sz;
        float core = exp(-dot(dl, dl) * 3.0);
        float vis = vis_at(P, 0.05 * g_hgt);
        col += lerp(gc.rgb, float3(1, 1, 1), saturate(core) * 0.55) * star_shape(dl) * tw * vis * gain_k(0.62);
    }
    return float4(col, 0.0);
}

// Potions: a faint pulse of the liquid own colour over the liquid (read from the model surface, so it follows the flask as it turns)
// and tiny bubbles rising through the liquid column (points of the model, seen through the glass: only something far in front hides them).
float4 fx_potion(float2 q, float t, float seed, float3 c0, float3 c1) {
    float3 col = float3(0, 0, 0), m;
    if (surf(m)) {
        float rr = length(m.xz);
        float body = smoothstep(0.08, 0.20, m.y) * (1.0 - smoothstep(0.44, 0.56, m.y)) * (1.0 - smoothstep(0.30, 0.38, rr));
        float pulse = 0.5 + 0.5 * sin(t * 1.3 + seed * TAU);
        float shim = vnoise(float2(m.x * 9.0 + m.z * 7.0 + t * 0.45, m.y * 11.0 - t * 0.8));
        col += c0 * body * (0.07 + 0.09 * pulse + 0.10 * shim * shim) * gain_k(0.80);
    }
    [unroll] for (int k = 0; k < 8; ++k) {
        float ph = frac(t * (0.20 + 0.18 * h11(k * 3.3 + seed * 7.0)) + h11(k * 5.1 + seed * 3.0));
        float y = 0.13 + 0.36 * ph;
        float a = h11(k * 9.7 + seed) * TAU + ph * 1.5;
        float rr = 0.17 * sqrt(h11(k * 2.9 + seed * 11.0)) * (1.0 - 0.3 * ph);
        float3 P = mpt(float3(rr * cos(a), y, rr * sin(a)));
        if (P.z <= 0.0) continue;
        float2 sp = to_px(P);
        float sz = max(px_len(P.z, g_hgt) * (0.011 + 0.010 * h11(k * 1.7 + seed)), 0.7);
        float2 d = (g_pxy - sp) / sz;
        float env = sin(PI * ph);
        float front = 0.5 + 0.5 * saturate((g_mo.z + 0.5 * g_my.z - P.z) / (0.3 * g_hgt) + 0.5);
        col += lerp(c1, c0, 0.25) * exp(-dot(d, d) * 1.6) * env * front * vis_at(P, 0.45 * g_hgt) * 1.5 * bloom_gain();
    }
    return float4(col, 0.0);
}

// Runestones: the carved glyph (rasterised from the model own texture into a 32 x 40 grid per face, kRuneMask) breathes slowly
// in the realm colour, with a soft halo round the strokes. Read from the surface under the pixel, so it sticks to the stone as it swings.
static const uint kRuneMask[1040] = {
    0x00000000u, 0x00000000u, 0x00000000u, 0x00000000u, 0x00100000u, 0x00180000u, 0x00000000u, 0x00000000u,
    0x00000000u, 0x00000000u, 0x00000000u, 0x00000000u, 0x00000000u, 0x00000000u, 0x00000000u, 0x00080000u,
    0x00280000u, 0x00280000u, 0x00200000u, 0x00000000u, 0x00080000u, 0x00280000u, 0x00240000u, 0x00210000u,
    0x002C2000u, 0x00201000u, 0x0000C200u, 0x00083180u, 0x000C0040u, 0x002303C0u, 0x002000C0u, 0x002C0000u,
    0x0021C200u, 0x00007181u, 0x003C0C43u, 0x00380380u, 0x00000000u, 0x00000000u, 0x00000000u, 0x00000000u,
    0x00000000u, 0x00000000u, 0x00000000u, 0x00000000u, 0x00000C00u, 0x00001C00u, 0x00001400u, 0x00001000u,
    0x00001000u, 0x00001400u, 0x00001400u, 0x00001400u, 0x00001400u, 0x00001000u, 0x00001400u, 0x00001400u,
    0x00001400u, 0x00001000u, 0x00001000u, 0x00001000u, 0x00001000u, 0x00001000u, 0x80006000u, 0x80008000u,
    0x80043000u, 0x80001400u, 0x80610000u, 0x81841000u, 0x82203000u, 0x02C0C400u, 0x00001400u, 0x00041401u,
    0x00610401u, 0x01860000u, 0x02001C00u, 0x02C00C00u, 0x00000000u, 0x00000000u, 0x00000000u, 0x00000000u,
    0x00000000u, 0x00000000u, 0x00000000u, 0x00000000u, 0x00000600u, 0x00400700u, 0x00000400u, 0x00000400u,
    0x00800400u, 0x00A00C00u, 0x00A00C00u, 0x00A00D00u, 0x00800500u, 0x00A00500u, 0x01A00500u, 0x01A00500u,
    0x01A00500u, 0x01A00500u, 0x00A00500u, 0x00800400u, 0x00800000u, 0x00800400u, 0x00800400u, 0x00800400u,
    0x01800500u, 0x01800500u, 0x01800800u, 0x01802400u, 0x00805800u, 0x00A0B000u, 0x01A26000u, 0x01BD0000u,
    0x00BB0000u, 0x00A00000u, 0x00000000u, 0x00000000u, 0x00000000u, 0x00000000u, 0x00000000u, 0x00000000u,
    0x00000000u, 0x00000000u, 0x00000000u, 0x00000000u, 0x00000600u, 0x00E00700u, 0x00A00500u, 0x00A00D00u,
    0x00A00D00u, 0x00A00500u, 0x00A00500u, 0x01A00500u, 0x01800400u, 0x01A00400u, 0x00A00400u, 0x00A00C00u,
    0x01A00D00u, 0x01A00D00u, 0x01A00500u, 0x00800500u, 0x01800500u, 0x01800D00u, 0x01A00D00u, 0x00A00D00u,
    0x00A00C00u, 0x00A00D00u, 0x00100101u, 0x000C0501u, 0x00360501u, 0x001B0503u, 0x000E6503u, 0x0000B501u,
    0x0000DF01u, 0x00003A00u, 0x00000000u, 0x00000000u, 0x00000000u, 0x00000000u, 0x00000000u, 0x00000000u,
    0x00001C00u, 0x00000000u, 0x00000000u, 0x00000000u, 0x00200000u, 0x80300000u, 0x80100000u, 0x00400000u,
    0x00400000u, 0x00400000u, 0x00400000u, 0x00400000u, 0x00480000u, 0x00420000u, 0x00590000u, 0x00542000u,
    0x00503000u, 0x0051B800u, 0x00407000u, 0x00501800u, 0x00403200u, 0x00400000u, 0x00009000u, 0x00103000u,
    0x00100000u, 0x00190000u, 0x00020000u, 0x00040000u, 0x00100000u, 0x00100000u, 0x00400000u, 0x00400000u,
    0x00400000u, 0x00400000u, 0x00700000u, 0x00000000u, 0x00000000u, 0x00000000u, 0x00000000u, 0x00000000u,
    0x00000000u, 0x00000000u, 0x00000000u, 0x00000000u, 0x00000000u, 0x00000C00u, 0x00000800u, 0x00000800u,
    0x00000800u, 0x00000A00u, 0x00000A00u, 0x00000A00u, 0x00002000u, 0x00004000u, 0x00001800u, 0x00043800u,
    0x000C1800u, 0x00191800u, 0x000E0800u, 0x00180800u, 0x000C0200u, 0x00060200u, 0x00010A00u, 0x000C0800u,
    0x00003800u, 0x00001A00u, 0x0000C200u, 0x00006200u, 0x00000200u, 0x00000200u, 0x00000200u, 0x00000A00u,
    0x00000A00u, 0x00000A00u, 0x00000600u, 0x00000000u, 0x00000000u, 0x00000000u, 0x00000000u, 0x00000000u,
    0x00000000u, 0x00000000u, 0x00000000u, 0x00000000u, 0x00000000u, 0x00100000u, 0x00000000u, 0x00200000u,
    0x00080000u, 0x00080000u, 0x00280000u, 0x00280000u, 0x00280000u, 0x00280000u, 0x00280000u, 0x00280000u,
    0x00280000u, 0x00680000u, 0x00600000u, 0x00200300u, 0x00000100u, 0x00000200u, 0x00008000u, 0x00080000u,
    0x000C0000u, 0x00210000u, 0x00260000u, 0x00080780u, 0x00080180u, 0x00002300u, 0x00008400u, 0x00280000u,
    0x002C0000u, 0x00210000u, 0x00260000u, 0x00300000u, 0x00000000u, 0x00000000u, 0x00000000u, 0x00000000u,
    0x00000000u, 0x00000000u, 0x00000000u, 0x00000000u, 0x00001800u, 0x00001C00u, 0x00002000u, 0x00002000u,
    0x00002400u, 0x00000400u, 0x00000400u, 0x00000000u, 0x00002000u, 0x00002000u, 0x00002000u, 0x00002000u,
    0x00002400u, 0x00002400u, 0x00000400u, 0x01C00400u, 0x01002000u, 0x018C0000u, 0x00430400u, 0x00080000u,
    0x00002000u, 0x00018400u, 0x0080C401u, 0x01C02401u, 0x01002001u, 0x01CE0003u, 0x00430003u, 0x00080001u,
    0x00002001u, 0x00018000u, 0x00004800u, 0x00000000u, 0x00000000u, 0x00000000u, 0x00000000u, 0x00000000u,
    0x00001C00u, 0x00000000u, 0x00000000u, 0x00000000u, 0x00000200u, 0x80200300u, 0x80000900u, 0x00801000u,
    0x00802000u, 0x00806000u, 0x00904800u, 0x00809000u, 0x00812000u, 0x00806000u, 0x00804000u, 0x009C0000u,
    0x00990000u, 0x009B0000u, 0x00920000u, 0x00940000u, 0x00880000u, 0x00800000u, 0x009C0000u, 0x00970000u,
    0x009E8000u, 0x00907000u, 0x0091F800u, 0x00A07800u, 0x00B07000u, 0x00F0CC00u, 0x00F01000u, 0x00FC0000u,
    0x00770000u, 0x002E0000u, 0x00000000u, 0x00000000u, 0x00000000u, 0x00000000u, 0x00000000u, 0x00000000u,
    0x00000000u, 0x00000000u, 0x00000000u, 0x00000000u, 0x00C00000u, 0x00E00400u, 0x00900100u, 0x00080100u,
    0x00080100u, 0x00040100u, 0x00120100u, 0x00090100u, 0x00040000u, 0x00040000u, 0x00020000u, 0x00002900u,
    0x00009800u, 0x00009800u, 0x00004800u, 0x00002800u, 0x00001000u, 0x00001000u, 0x00007800u, 0x0000E800u,
    0x00017800u, 0x000CE800u, 0x00178800u, 0x001E0500u, 0x000C0E00u, 0x00320E00u, 0x00080A00u, 0x00003E00u,
    0x00007C00u, 0x00007C00u, 0x00001800u, 0x00000000u, 0x00000000u, 0x00000000u, 0x00000000u, 0x00000000u,
    0x00000000u, 0x00000000u, 0x00000000u, 0x00000000u, 0x00000000u, 0x00000000u, 0x00000000u, 0x00000200u,
    0x00000200u, 0x00000000u, 0x00000000u, 0x00004800u, 0x00001000u, 0x00002000u, 0x00000000u, 0x000C0000u,
    0x001B0000u, 0x001E0000u, 0x00640000u, 0x00680000u, 0x00580000u, 0x003C0000u, 0x00160000u, 0x001D0000u,
    0x00040000u, 0x00020000u, 0x00002000u, 0x00009000u, 0x00004800u, 0x00002400u, 0x00001300u, 0x00000B00u,
    0x00000700u, 0x00000000u, 0x00000000u, 0x00000000u, 0x80000000u, 0x00000000u, 0x00000000u, 0x00000000u,
    0x00000000u, 0x00000000u, 0x00000000u, 0x00000000u, 0x00000000u, 0x00000000u, 0x00000000u, 0x00600000u,
    0x00400000u, 0x00000000u, 0x00000000u, 0x00000000u, 0x00000000u, 0x00040000u, 0x00002000u, 0x00001000u,
    0x0000F800u, 0x00006C00u, 0x00003600u, 0x00000A00u, 0x00000B00u, 0x00003E00u, 0x00007400u, 0x00007800u,
    0x00003000u, 0x00002000u, 0x00040000u, 0x00080000u, 0x00100000u, 0x00220000u, 0x00440000u, 0x00D00000u,
    0x00700000u, 0x00000000u, 0x00000000u, 0x00000000u, 0x00000000u, 0x00000000u, 0x00000000u, 0x00000000u,
    0x00001C00u, 0x00000000u, 0x00000000u, 0x00000000u, 0x00000000u, 0x80000000u, 0x820000C0u, 0x04000120u,
    0x00000200u, 0x02400200u, 0x01200480u, 0x00900900u, 0x00901200u, 0x00481200u, 0x00242400u, 0x00324800u,
    0x00139000u, 0x00099000u, 0x00042000u, 0x00024000u, 0x00004000u, 0x00040000u, 0x00099000u, 0x00125800u,
    0x00364800u, 0x00202400u, 0x00481200u, 0x00900A00u, 0x01A00900u, 0x01200080u, 0x02000040u, 0x00800040u,
    0x05800100u, 0x070000C0u, 0x00000000u, 0x00000000u, 0x00000000u, 0x00000000u, 0x00000000u, 0x00000000u,
    0x00000000u, 0x00000000u, 0x00000000u, 0x00000000u, 0x00000000u, 0x00000000u, 0x070000E0u, 0x04800120u,
    0x04800060u, 0x02400240u, 0x01200080u, 0x00900100u, 0x00900000u, 0x00480000u, 0x00242000u, 0x00104000u,
    0x00128000u, 0x00098000u, 0x00042000u, 0x00064000u, 0x00044000u, 0x00042000u, 0x00098000u, 0x0012C000u,
    0x00144800u, 0x00240400u, 0x00400200u, 0x00100200u, 0x01A00000u, 0x00200000u, 0x00400240u, 0x00000140u,
    0x00000160u, 0x020000E0u, 0x00000000u, 0x00000000u, 0x00000000u, 0x00000000u, 0x00000000u, 0x00000000u,
    0x00000000u, 0x00000000u, 0x00000000u, 0x00000000u, 0x00100000u, 0x00380000u, 0x00280000u, 0x00280000u,
    0x00000000u, 0x00280000u, 0x00280000u, 0x00280000u, 0x00280000u, 0x00280000u, 0x00280000u, 0x00280000u,
    0x00280000u, 0x002C0000u, 0x002C0000u, 0x00280000u, 0x00280000u, 0x00260000u, 0x00210000u, 0x002C2000u,
    0x00283000u, 0x0020D000u, 0x00207000u, 0x00280400u, 0x00280600u, 0x0020C600u, 0x003C9800u, 0x003C0000u,
    0x001D0000u, 0x000B0000u, 0x00040000u, 0x00000000u, 0x80000000u, 0x00000000u, 0x00000000u, 0x00000000u,
    0x00000000u, 0x00000000u, 0x00000000u, 0x00000000u, 0x00000C00u, 0x00001C00u, 0x00000400u, 0x00000400u,
    0x00000400u, 0x00000600u, 0x00000400u, 0x00000400u, 0x00000400u, 0x00000400u, 0x00000400u, 0x00000400u,
    0x00001400u, 0x00001400u, 0x00001400u, 0x00001600u, 0x00001600u, 0x00006400u, 0x00008400u, 0x00003400u,
    0x00061400u, 0x00010400u, 0x002E0600u, 0x00200400u, 0x00261000u, 0x00330000u, 0x00081C00u, 0x00043400u,
    0x0000F800u, 0x00007000u, 0x00002000u, 0x00000000u, 0x00000000u, 0x00000000u, 0x00000000u, 0x00000000u,
    0x00000000u, 0x00000000u, 0x00000000u, 0x00000000u, 0x00E00200u, 0x00600700u, 0x00200500u, 0x01A00500u,
    0x01A00500u, 0x00A00500u, 0x01A00500u, 0x01A00500u, 0x01A00500u, 0x01A00500u, 0x01A00900u, 0x00801100u,
    0x01806100u, 0x01A0CD00u, 0x00A01500u, 0x00A02500u, 0x01A00500u, 0x00A90500u, 0x00A00100u, 0x00800100u,
    0x00900100u, 0x01A00000u, 0x00A00000u, 0x00800000u, 0x00800000u, 0x00800400u, 0x00800100u, 0x00800100u,
    0x01800100u, 0x00800100u, 0x00C00700u, 0x00400200u, 0x00000000u, 0x00000000u, 0x00000000u, 0x00000000u,
    0x00000000u, 0x00000000u, 0x00000000u, 0x00000000u, 0x00C00600u, 0x00E00700u, 0x00A00500u, 0x00A00500u,
    0x00A00500u, 0x00A00500u, 0x00A00500u, 0x00A00500u, 0x00A00500u, 0x00A00500u, 0x00B00100u, 0x00880100u,
    0x00840100u, 0x00B30500u, 0x00B90500u, 0x00A00500u, 0x00A03500u, 0x00A09D00u, 0x00A04D00u, 0x00802100u,
    0x00801100u, 0x00A00500u, 0x00A00500u, 0x00A00100u, 0x00A00100u, 0x00A00100u, 0x00A00100u, 0x00A00500u,
    0x00A00500u, 0x00A00500u, 0x00E00700u, 0x00400200u, 0x00000000u, 0x00000000u, 0x00000000u, 0x00000000u,
    0x00000000u, 0x00000000u, 0x00000000u, 0x00000000u, 0x00008000u, 0x00008000u, 0x00000000u, 0x00000000u,
    0x00000000u, 0x00000000u, 0x00000000u, 0x00004000u, 0x00004000u, 0x00004000u, 0x00024000u, 0x00024380u,
    0x00024880u, 0x00027100u, 0x00026200u, 0x00000C00u, 0x00001000u, 0x00042000u, 0x00080000u, 0x00324000u,
    0x00C64000u, 0x019A4000u, 0x01A24000u, 0x01C24000u, 0x00024000u, 0x00024000u, 0x00024000u, 0x00000000u,
    0x00020000u, 0x00020000u, 0x00018000u, 0x00000000u, 0x80000000u, 0x00000000u, 0x00000000u, 0x00000000u,
    0x00000000u, 0x00000000u, 0x00000000u, 0x00000000u, 0x00008000u, 0x0001C000u, 0x00000000u, 0x00000000u,
    0x00000000u, 0x00000000u, 0x00000000u, 0x00000000u, 0x00000000u, 0x00000000u, 0x00024000u, 0x01E24000u,
    0x01124000u, 0x008E4000u, 0x00664000u, 0x00100000u, 0x00040000u, 0x00002000u, 0x00001000u, 0x00004000u,
    0x00007000u, 0x00006880u, 0x00004780u, 0x00004300u, 0x00004000u, 0x00004000u, 0x00004000u, 0x00004000u,
    0x00024000u, 0x00024000u, 0x0001C000u, 0x00000000u, 0x00000000u, 0x00000000u, 0x00000000u, 0x00000000u,
    0x00000000u, 0x00000000u, 0x00000000u, 0x00000000u, 0x00001000u, 0x00002000u, 0x00007800u, 0x0000D000u,
    0x0000D000u, 0x0000D000u, 0x00006000u, 0x00004000u, 0x00002000u, 0x00001000u, 0x00000000u, 0x00000800u,
    0x00000400u, 0x00000780u, 0x00000300u, 0x00000000u, 0x00000000u, 0x00C00000u, 0x01E00000u, 0x00200000u,
    0x00900000u, 0x00100000u, 0x00080000u, 0x00040000u, 0x00060000u, 0x00060000u, 0x00020000u, 0x000A0000u,
    0x001E0000u, 0x00160000u, 0x00240000u, 0x00000000u, 0x00000000u, 0x00000000u, 0x00000000u, 0x00000000u,
    0x00000000u, 0x00000000u, 0x00000000u, 0x00800000u, 0x00400000u, 0x00240000u, 0x00160000u, 0x001E0000u,
    0x000A0000u, 0x000B0000u, 0x00160000u, 0x00340000u, 0x00240000u, 0x00480000u, 0x00D80000u, 0x00900000u,
    0x01200000u, 0x01E00000u, 0x01C00000u, 0x00000000u, 0x00000000u, 0x00000380u, 0x00000780u, 0x00000C80u,
    0x00000900u, 0x00001200u, 0x00001600u, 0x00002400u, 0x00004800u, 0x00007800u, 0x0000D000u, 0x00005000u,
    0x00005000u, 0x00007800u, 0x00002400u, 0x00003200u, 0x00000000u, 0x00000000u, 0x00000000u, 0x00000000u,
    0x00000000u, 0x00000000u, 0x00000000u, 0x00000000u, 0x00000000u, 0x00000000u, 0x00000000u, 0x0003C000u,
    0x000FF000u, 0x001FF800u, 0x003FFC00u, 0x007FFE00u, 0x007FFE00u, 0x00FFFF00u, 0x00FFFF00u, 0x00FFFF00u,
    0x01FFFF80u, 0x01FFFF80u, 0x01FFFF80u, 0x01FFFF80u, 0x01FFFF80u, 0x01FFFF80u, 0x01FFFF80u, 0x01FFFF80u,
    0x00FFFF00u, 0x00FFFF00u, 0x00FFFF00u, 0x007FFE00u, 0x007FFE00u, 0x003FFC00u, 0x001FF800u, 0x000FF000u,
    0x0003C000u, 0x00000000u, 0x00000000u, 0x00000000u, 0x00000000u, 0x00000000u, 0x00000000u, 0x00000000u,
    0x00000000u, 0x00000000u, 0x00000000u, 0x00000000u, 0x00000000u, 0x00000000u, 0x00000000u, 0x0003C000u,
    0x000FF000u, 0x001FF800u, 0x003FFC00u, 0x007FFE00u, 0x007FFE00u, 0x00FFFF00u, 0x00FFFF00u, 0x00FFFF00u,
    0x01FFFF80u, 0x01FFFF80u, 0x01FFFF80u, 0x01FFFF80u, 0x01FFFF80u, 0x01FFFF80u, 0x01FFFF80u, 0x01FFFF80u,
    0x00FFFF00u, 0x00FFFF00u, 0x00FFFF00u, 0x007FFE00u, 0x007FFE00u, 0x003FFC00u, 0x001FF800u, 0x000FF000u,
    0x0003C000u, 0x00000000u, 0x00000000u, 0x00000000u, 0x00000000u, 0x00000000u, 0x00000000u, 0x00000000u,
    0x00000000u, 0x00000000u, 0x00000000u, 0x00000000u, 0x00018000u, 0x0002C000u, 0x00024000u, 0x00024000u,
    0x00024000u, 0x00024000u, 0x00024000u, 0x00024000u, 0x00024000u, 0x00024000u, 0x00024000u, 0x00024000u,
    0x00024000u, 0x00024000u, 0x00024000u, 0x00024000u, 0x00024000u, 0x00024000u, 0x00002000u, 0x00001000u,
    0x00124000u, 0x00264800u, 0x00666000u, 0x004A5200u, 0x00824900u, 0x01224480u, 0x00020280u, 0x02820040u,
    0x04820140u, 0x070200C0u, 0x00038000u, 0x00000000u, 0x00000000u, 0x00000000u, 0x00000000u, 0x00000000u,
    0x00000000u, 0x00000000u, 0x00000000u, 0x00000000u, 0x00018000u, 0x00030000u, 0x00020000u, 0x00020000u,
    0x00020000u, 0x00020000u, 0x00020000u, 0x00020000u, 0x00024000u, 0x00024000u, 0x00024000u, 0x00024000u,
    0x00024000u, 0x00024000u, 0x00024000u, 0x00024000u, 0x00024000u, 0x00024000u, 0x00042000u, 0x00081000u,
    0x00124800u, 0x00264C00u, 0x00266400u, 0x004A5200u, 0x00924900u, 0x01224480u, 0x026246C0u, 0x06C24260u,
    0x04824120u, 0x070240E0u, 0x00038000u, 0x00018000u, 0x00000000u, 0x00000000u, 0x00000000u, 0x00000000u
};
float rune_bit(uint v, uint side, int cx, int cy) {
    if (cx < 0 || cx >= 32 || cy < 0 || cy >= 40) return 0.0;
    return (float)((kRuneMask[v * 80u + side * 40u + (uint)cy] >> (uint)cx) & 1u);
}
float rune_tap(uint v, uint side, float2 xy) {
    float2 u = float2((xy.x + 0.37) / 0.74 * 32.0 - 0.5, xy.y * 40.0 - 0.5);
    int2 i0 = (int2)floor(u);
    float2 f = frac(u);
    return lerp(lerp(rune_bit(v, side, i0.x, i0.y), rune_bit(v, side, i0.x + 1, i0.y), f.x), lerp(rune_bit(v, side, i0.x, i0.y + 1), rune_bit(v, side, i0.x + 1, i0.y + 1), f.x), f.y);
}
float4 fx_rune(float2 q, float t, float seed, float3 c0, float3 c1) {
    float3 m;
    if (!surf(m) || abs(m.z) < 0.09 || abs(m.z) > 0.30 || abs(m.x) > 0.42 || m.y < 0.0 || m.y > 1.0) return float4(0, 0, 0, 0);
    uint v = (uint)(g_var + 0.5), side = m.z > 0.0 ? 0u : 1u;
    float g = rune_tap(v, side, m.xy);
    float halo = 0.25 * (rune_tap(v, side, m.xy + float2(0.035, 0.035)) + rune_tap(v, side, m.xy + float2(-0.035, 0.035)) + rune_tap(v, side, m.xy + float2(0.035, -0.035)) + rune_tap(v, side, m.xy + float2(-0.035, -0.035)));
    float pulse = 0.5 + 0.5 * sin(t * 1.1 + seed * TAU);
    float sweep = 0.5 + 0.5 * sin(t * 2.2 - m.y * 7.0);
    float3 col = c0 * (g * (0.30 + 0.55 * pulse) + halo * (0.06 + 0.12 * pulse)) * (0.85 + 0.15 * sweep) + c1 * g * pulse * pulse * 0.25;
    return float4(col * gain_k(1.22), 0.0);
}

// Gem items (INVISICON crystal, the invulnerability cube): a soft glow in the gem colour breathing over the whole stone, read from its
// surface, and a small star that flashes at its heart now and then.
float4 fx_jewel(float2 q, float t, float seed, float3 c0, float3 c1) {
    float3 col = float3(0, 0, 0), m;
    float pulse = 0.5 + 0.5 * sin(t * 1.0 + seed * TAU);
    float rho = g_var < 1.5 ? 0.42 : 0.75;
    if (surf(m)) {
        float3 d = m - float3(0.0, 0.5, 0.0);
        float inside = step(abs(m.x), 0.6) * step(abs(m.z), 0.6) * step(0.0, m.y) * step(m.y, 1.0);
        col += c0 * exp(-dot(d, d) / (rho * rho)) * inside * (0.05 + 0.13 * pulse * pulse) * gain_k(1.12);
    }
    float3 P = mpt(float3(0.0, 0.5, 0.0));
    if (P.z > 0.0) {
        float tw = pow(saturate(sin(t * 0.8 + seed * TAU)), 10.0);
        float sz = max(px_len(P.z, g_hgt) * 0.05 * (0.4 + 0.6 * tw), 0.6);
        float2 dl = (g_pxy - to_px(P)) / sz;
        col += lerp(c0, c1, saturate(exp(-dot(dl, dl) * 3.0))) * star_shape(dl) * tw * 0.8 * vis_at(P, 0.5 * g_hgt) * bloom_gain();
    }
    return float4(col, 0.0);
}

// Hourglass: grains of sand falling through the neck and a glitter on the two heaps of sand (inside the glass: points of the model,
// hidden only by something far in front; the glitter is read from the glass surface where the sand lies behind it).
float4 fx_sand(float2 q, float t, float seed, float3 c0, float3 c1) {
    float3 col = float3(0, 0, 0), m;
    float3 Pt = mpt(float3(0.0, 0.54, 0.0)), Pb = mpt(float3(0.0, 0.31, 0.0));
    if (Pt.z > 0.0 && Pb.z > 0.0) {                  // the thin stream
        float2 a = to_px(Pt), b = to_px(Pb);
        float2 ab = b - a;
        float s = saturate(dot(g_pxy - a, ab) / max(dot(ab, ab), 1e-3));
        float dist = length(g_pxy - a - ab * s);
        float w = max(px_len(Pt.z, g_hgt) * 0.007, 0.6);
        col += c0 * exp(-dist * dist / (w * w)) * (0.35 + 0.2 * sin(t * 9.0 + s * 12.0)) * vis_at(Pt, 0.4 * g_hgt) * bloom_gain();
    }
    [unroll] for (int k = 0; k < 7; ++k) {
        float ph = frac(t * 1.3 + k / 7.0 + seed);
        float3 P = mpt(float3((h11(k * 2.3 + seed * 5.0) - 0.5) * 0.014, 0.54 - 0.23 * (0.35 * ph + 0.65 * ph * ph), (h11(k * 4.1 + seed * 3.0) - 0.5) * 0.014));
        if (P.z <= 0.0) continue;
        float sz = max(px_len(P.z, g_hgt) * 0.010, 0.8);
        float2 d = (g_pxy - to_px(P)) / sz;
        col += c1 * exp(-dot(d, d) * 1.4) * smoothstep(0.0, 0.08, ph) * (1.0 - smoothstep(0.9, 1.0, ph)) * vis_at(P, 0.4 * g_hgt) * 1.6 * bloom_gain();
    }
    if (surf(m)) {
        float rr = length(m.xz);
        float heap = step(rr, 0.20) * (step(0.14, m.y) * step(m.y, 0.31) + step(0.57, m.y) * step(m.y, 0.80));
        float3 cell = floor(float3(m.x, m.y, m.z) * 46.0);
        float r = h21(cell.xy + cell.z * 7.3 + floor(t * 3.0 + h21(cell.xz) * 5.0) * 1.7);
        col += c1 * heap * step(0.972, r) * 0.55 * bloom_gain() + c0 * heap * 0.05 * (0.5 + 0.5 * sin(t * 1.4 + seed * TAU));
    }
    return float4(col, 0.0);
}

// Hot food: faint wisps of steam rising from the meat, drifting a little (screen-space puffs along the world up; the proxy sits on the meat).
float4 fx_steam(float2 q, float t, float seed, float3 c0, float3 c1) {
    float dens = 0.0;
    [unroll] for (int k = 0; k < 3; ++k) {
        float x0 = (k - 1.0) * 0.30 + (h11(k * 7.1 + seed * 5.0) - 0.5) * 0.12;
        [unroll] for (int j = 0; j < 5; ++j) {
            float ph = frac(t * 0.30 + j / 5.0 + h11(k * 3.7 + seed * 2.0));
            float y = -0.15 + 1.0 * ph;
            float x = x0 + 0.13 * sin(t * 0.9 + ph * 5.5 + k * 2.1 + seed * TAU) * (0.3 + ph);
            float r = 0.11 + 0.20 * ph;
            float2 d = (q - float2(x, y)) / r;
            dens += exp(-dot(d, d) * 1.3) * (1.0 - ph) * smoothstep(0.0, 0.18, ph) * 0.22;
        }
    }
    dens = saturate(dens * 1.7) * 0.5;
    return float4(c0 * dens, dens);
}

// Quest items: a gentle gleam sweeping over the model every few seconds (a soft band across its surface in model space, so it
// follows the model own turn and shape: only surface points inside the model own box get it) and two small stars on it.
static const float2 kQuestBox[9] = {float2(0.17, 0.04), float2(0.20, 0.13), float2(0.52, 0.25), float2(0.46, 0.19), float2(0.13, 0.02), float2(0.25, 0.22), float2(0.93, 0.36), float2(0.21, 0.21), float2(0.29, 0.25)};
float4 fx_gleam(float2 q, float t, float seed, float3 c0, float3 c1) {
    float3 col = float3(0, 0, 0), m;
    float2 bx = kQuestBox[min((uint)(g_var + 0.5), 8u)];
    float period = 4.6, ph = frac((t + seed * period) / period);
    if (surf(m)) {
        float inside = step(abs(m.x), bx.x * 1.12 + 0.02) * step(abs(m.z), bx.y * 1.12 + 0.02) * step(0.0, m.y) * step(m.y, 1.02);
        float u = dot(float2(m.x / max(bx.x, 0.1), m.y), float2(0.5, 0.85));
        float s = lerp(-0.6, 1.4, ph * 1.6 - 0.1);
        col += c0 * exp(-pow((u - s) / 0.13, 2.0)) * inside * 0.30 * gain_k(0.88);
    }
    [unroll] for (int k = 0; k < 2; ++k) {
        float tp = frac((t + seed * period) / period + k * 0.37);
        float tw = pow(saturate(sin(PI * saturate(tp * 4.0))), 3.0) * step(tp, 0.25);
        float3 P = mpt(float3((h11(k * 5.3 + seed * 3.0) - 0.5) * 1.3 * bx.x, 0.25 + 0.55 * h11(k * 2.9 + seed * 7.0), 0.0));
        if (P.z <= 0.0) continue;
        float sz = max(px_len(P.z, g_hgt) * 0.05 * (0.35 + 0.65 * tw), 0.6);
        float2 dl = (g_pxy - to_px(P)) / sz;
        col += lerp(c0, c1, 0.6) * star_shape(dl) * tw * 0.8 * vis_at(P, 0.08 * g_hgt) * bloom_gain();
    }
    return float4(col, 0.0);
}

// Keys and food: a warm glint that makes the small loot easy to spot on a dark floor. A diagonal shine band sweeps over
// the item's surface (read from the model, so it follows the model's turn and never spills onto the floor) with a faint breathing
// of its colour, four four-ray sparkles flash over it (one just above its top, pinged at the end of each sweep, the others at its
// sides and above, each on its own slow cycle) and a few motes drift up, so the item keeps catching the eye. Same star and bloom balance as the treasure glints.
// Realm boss keys (glint variant 4): the arcade draws the end-of-stage key with a second flipbook card, a bluish-white
// glitter cloud with pin-point white stars (/items/levelA5 #5-24). Here the whole key is wrapped in it, balanced on all
// sides and over its full height (the top is not the one focal point: the warm glint stars and the treasure glints are
// off for this key), in model space round the key's 3D model (height 1, so it scales with the key), functions of game time:
//  - halo: a soft blue glow behind the key's full height (a capsule round its axis), breathing, kept low over the key's
//    own surface so the gold stays clearly readable;
//  - swirl: twelve ice-white glitter stars orbiting round the key at heights spread over the whole key (half of them
//    the other way round), slowly climbing, each with a blue comet tail; the key hides the ones behind it;
//  - glitter: fourteen pin-point stars popping in and out in a cloud on every side (the arcade card's twinkle);
//  - ground: a turning dashed blue ring and a faint disc on the floor under the key, motes rising from below;
//  - burst: every 2.8 s six stars flash at once on a ring round the key at staggered heights, sparks fly out from the
//    key's middle in every direction and a ring sweeps out across the floor.
// Every point is tested against the scene depth (vis_at): a hero in front hides it.
// subtle (the stage-select keys on the rune wheel, sparkle variant 5; scene_realm_hub_fx.h): only a soft, tight halo,
// five orbiting stars with short tails and five twinkles, at a fraction of the strength; no floor, motes or bursts. The
// in-world key passes the literal false, so its code is unchanged.
static const float3 kBossBlue = float3(0.30, 0.44, 1.00), kBossIce = float3(0.80, 0.90, 1.00);
float3 fx_bosskey(float t, float seed, bool subtle) {
    float3 col = float3(0, 0, 0), m;
    float3 C = mpt(float3(0, 0.55, 0));
    if (C.z <= 0.0) return col;
    float u = max(px_len(C.z, g_hgt), 1.0);              // one key height in target pixels
    float pulse = 0.5 + 0.5 * sin(t * 2.2 + seed * TAU);
    float bph = frac(t / 2.8 + seed * 0.37);              // burst cycle
    float burst = subtle ? 0.0 : smoothstep(0.0, 0.025, bph) * exp(-bph * 5.0);
    bool on = surf(m);
    float on_key = on ? step(abs(m.x), 0.42) * step(abs(m.z), 0.42) * smoothstep(0.04, 0.14, m.y) * step(m.y, 1.06) : 0.0;
    float gk = gain_k(0.9);
    // halo behind the whole key (screen-space distance to its axis, in key heights)
    {
        float2 a = to_px(mpt(float3(0, 0.02, 0))), b = to_px(mpt(float3(0, 1.04, 0)));
        float d = seg_dist(g_pxy, a, b) / u;
        float aura = exp(-d * d * 12.0) * 0.45 + exp(-d * d * 2.6) * 0.28;
        if (subtle) aura = exp(-d * d * 16.0) * 0.16;
        aura *= (0.70 + 0.30 * pulse + 0.60 * burst) * vis_at(C, 0.35 * g_hgt) * (1.0 - 0.8 * on_key);
        col += lerp(kBossBlue, kBossIce, 0.2) * aura * 0.75 * gk;
    }
    // the floor under the key (it may float above it): a turning dashed ring, a faint disc and the burst's ring sweeping out
    if (on && !subtle) {
        float fl = smoothstep(-0.95, -0.65, m.y) * smoothstep(0.3, 0.1, m.y) * (1.0 - on_key);
        float rr = length(m.xz);
        float ang = atan2(m.z, m.x);
        float rd = (rr - (0.58 + 0.03 * sin(t * 1.3))) / 0.045;
        float ring = exp(-rd * rd) * (0.55 + 0.45 * sin(ang * 6.0 + t * 2.4)) * (0.6 + 0.4 * pulse);
        float disc = exp(-rr * rr * 4.0) * 0.22;
        float rb = (rr - (0.15 + 1.0 * bph)) / 0.07;
        float bring = exp(-rb * rb) * (1.0 - bph) * (1.0 - bph) * smoothstep(0.0, 0.04, bph);
        col += (kBossBlue * (ring * 0.55 + disc) + kBossIce * bring * 0.6) * fl * gk;
    }
    // swirl: glitter stars orbiting round the key over its whole height, each with a blue tail
    [unroll] for (int k = 0; k < 12; ++k) {
        if (subtle && k >= 5) continue;
        float fk = k;
        float dir = (k & 1) ? -1.0 : 1.0;
        float yph = frac(fk * 0.618 + t * 0.05 + seed);    // heights spread over the key, climbing slowly
        float life = smoothstep(0.0, 0.12, yph) * smoothstep(1.0, 0.85, yph);
        float y = 0.0 + 1.12 * yph;
        float rr = 0.50 + 0.08 * sin(fk * 1.7 + t * 0.9);
        float ang = dir * (t * (1.3 + 0.25 * h11(fk + seed * 9.0))) + fk * 2.39996 + seed * TAU;
        float tw = 0.55 + 0.45 * sin(t * 8.0 + fk * 2.3);
        [unroll] for (int j = 0; j < 4; ++j) {
            if (subtle && j >= 2) continue;
            float aj = ang - dir * j * 0.22;
            float3 P = mpt(float3(cos(aj) * rr, y - j * 0.012, sin(aj) * rr));
            if (P.z <= 0.0) continue;
            float v = vis_at(P, 0.06 * g_hgt) * life;
            if (subtle) v *= 0.45;
            if (j == 0) {
                float2 dl = (g_pxy - to_px(P)) / max(u * 0.05, 0.8);
                col += lerp(kBossBlue, kBossIce, 0.85) * star_shape(dl) * tw * v * 0.8 * gk;
            } else {
                float2 dl = (g_pxy - to_px(P)) / max(u * (0.045 + 0.012 * j), 0.8);
                col += kBossBlue * exp(-dot(dl, dl) * 1.3) * v * (0.45 - 0.11 * j) * gk;
            }
        }
    }
    // glitter cloud: pin-point stars popping in and out on every side of the key
    [unroll] for (int g = 0; g < 14; ++g) {
        if (subtle && g >= 5) continue;
        float per = 0.9 + 0.35 * h11(g * 3.7 + seed * 11.0);
        float cyc = t / per + h11(g * 1.9 + seed * 5.0);
        float ph = frac(cyc);
        float2 hj = h22(float2(g * 1.31 + 2.0, floor(cyc) + seed * 17.0));
        float ha = h11(floor(cyc) * 1.7 + g * 4.3 + seed) * TAU;
        float hr = 0.30 + 0.40 * hj.x;
        float3 P = mpt(float3(cos(ha) * hr, 0.0 + hj.y * 1.15, sin(ha) * hr));
        if (P.z <= 0.0) continue;
        float tw = pow(saturate(sin(PI * ph)), 4.0);
        float2 dl = (g_pxy - to_px(P)) / max(u * 0.042 * (0.5 + 0.5 * tw), 0.7);
        col += kBossIce * star_shape(dl) * tw * vis_at(P, 0.08 * g_hgt) * (subtle ? 0.35 : 0.7) * gk;
    }
    if (subtle) return col;
    // motes rising from below, off the ground ring, up past the key
    [unroll] for (int j2 = 0; j2 < 8; ++j2) {
        float cyc = t * 0.33 + j2 / 8.0 + seed * 2.3;
        float mph = frac(cyc);
        float a = h11(floor(cyc) * 3.1 + j2 * 7.7 + seed) * TAU;
        float3 P = mpt(float3(cos(a) * 0.56, -0.45 + mph * 1.9, sin(a) * 0.56));
        if (P.z <= 0.0) continue;
        float2 dl = (g_pxy - to_px(P)) / max(u * 0.03, 0.7);
        col += lerp(kBossBlue, kBossIce, 0.5) * exp(-dot(dl, dl) * 1.5) * sin(PI * mph) * 0.8 * vis_at(P, 0.1 * g_hgt) * gk;
    }
    // burst: six stars on a ring round the key at staggered heights, sparks from its middle in every direction
    if (burst > 0.003) {
        [unroll] for (int b = 0; b < 6; ++b) {
            float a = b * 1.0472 + seed * TAU + floor(t / 2.8 + seed * 0.37) * 0.5;
            float3 P = mpt(float3(cos(a) * 0.55, 0.12 + 0.17 * b, sin(a) * 0.55));
            if (P.z <= 0.0) continue;
            float2 dl = (g_pxy - to_px(P)) / max(u * (0.05 + 0.10 * burst), 0.9);
            float r2 = dot(dl, dl);
            col += lerp(kBossBlue, kBossIce, saturate(exp(-r2 * 2.0))) * (star_shape(dl) + exp(-r2 * 0.4) * 0.25) * burst * vis_at(P, 0.1 * g_hgt) * 0.9 * gk;
        }
        float vh = vis_at(C, 0.35 * g_hgt);
        float2 hp = to_px(C);
        [unroll] for (int s = 0; s < 10; ++s) {
            float a = s * 0.6283 + seed * TAU + 0.3;
            float2 sp = hp + float2(cos(a) * 0.8, sin(a) * 1.0) * u * (0.30 + 0.55 * bph);
            float2 ds = (g_pxy - sp) / max(u * 0.03, 0.8);
            col += kBossIce * exp(-dot(ds, ds) * 1.4) * (1.0 - bph) * smoothstep(0.0, 0.04, bph) * step(bph, 0.6) * vh * 0.8 * gk;
        }
    }
    return col;
}

static const float3 kSparkPos[4] = {float3(0.02, 1.06, 0.04), float3(0.44, 0.50, 0.10), float3(-0.40, 0.28, -0.06), float3(0.10, 0.80, -0.10)};
float4 fx_sparkle(float2 q, float t, float seed, float3 c0, float3 c1) {
    float3 col = float3(0, 0, 0), m;
    float food = step(0.5, g_var) * step(g_var, 1.5);
    float pulse = 0.5 + 0.5 * sin(t * 1.7 + seed * TAU);
    // one glint cycle: a diagonal band of light runs over the model (the 'shine' of a polished item), then a star pings at
    // its top and the item rests until the next cycle
    float cyc = 3.4 + 1.2 * frac(seed * 7.3);
    float cph = frac(t / cyc + seed);
    float sw = saturate(cph / 0.42);
    if (surf(m)) {
        float box = step(abs(m.x), 0.66) * step(abs(m.z), 0.66) * step(-0.05, m.y) * step(m.y, 1.08);
        float d = (m.x * 0.6 + m.y * 0.8 - lerp(-0.75, 1.55, sw)) * 6.0;
        float band = exp(-d * d) * sin(PI * sw) * (1.0 - 0.45 * food);
        col += lerp(c0, c1, 0.55) * box * band * 0.62 * gain_k(0.95);
        col += c0 * box * (0.045 + 0.055 * pulse) * (0.50 + 0.50 * saturate(m.y)) * gain_k(0.95);
    }
    float warm = g_var > 3.5 ? 0.0 : 1.0;   // the boss key: its blue sparkle (fx_bosskey) takes the place of the warm stars and motes
    [unroll] for (int k = 0; k < 4; ++k) {
        if (warm < 0.5) continue;
        float3 P = mpt(kSparkPos[k] + float3(0.018 * sin(t * 0.7 + seed * 9.0 + k * 2.1), 0.0, 0.0));
        if (P.z <= 0.0) continue;
        float per = 2.0 + 1.3 * k;
        float ph = frac((t + seed * per * 1.7) / per + 0.41 * k);
        float tw = 0.22 + 0.78 * pow(saturate(sin(PI * ph)), 5.0);
        float big = 1.0;
        if (k == 3) { tw *= 0.8; }
        if (k == 0) { tw = 0.22 + 0.78 * pow(saturate(sin(PI * saturate((cph - 0.30) / 0.36))), 3.0); big = 1.25; }
        float sz = max(px_len(P.z, g_hgt) * (0.15 - 0.025 * k) * big * (0.55 + 0.45 * tw), 0.9);
        float2 dl = (g_pxy - to_px(P)) / sz;
        float r2 = dot(dl, dl);
        float3 sc = lerp(c0, c1, saturate(exp(-r2 * 2.5)));
        col += (sc * (star_shape(dl) + exp(-r2 * 0.8) * 0.30) * tw * (1.0 - 0.14 * k) * vis_at(P, 0.14 * g_hgt)) * gain_k(0.92);
    }
    // a few tiny motes drifting up off the item, so the spot reads even while the stars rest
    [unroll] for (int j = 0; j < 4; ++j) {
        if (warm < 0.5) continue;
        float mph = frac(t * 0.20 + j * 0.25 + seed * 3.1);
        float2 hj = h22(float2(j + 1.0, floor(t * 0.20 + j * 0.25 + seed * 3.1)));
        float3 P = mpt(float3((hj.x - 0.5) * 0.9, 0.15 + mph * 1.05, (hj.y - 0.5) * 0.5));
        if (P.z <= 0.0) continue;
        float sz = max(px_len(P.z, g_hgt) * 0.035, 0.8);
        float2 dl = (g_pxy - to_px(P)) / sz;
        col += lerp(c0, c1, 0.5) * exp(-dot(dl, dl) * 1.6) * sin(PI * mph) * 0.9 * vis_at(P, 0.14 * g_hgt) * gain_k(0.92);
    }
    if (g_var > 4.5) col += fx_bosskey(t, seed, true);        // variant 5: the stage-select keys (subtle)
    else if (g_var > 3.5) col += fx_bosskey(t, seed, false);
    return float4(col, 0.0);
}

float4 effect(uint kind, float2 q, float t, float seed, float3 c0, float3 c1) {
#ifdef PFX_KIND
    kind = PFX_KIND;                  // one pipeline per kind: only that effect is compiled in
#endif
    [branch] switch (kind) {
    case 0u: return fx_grow(q, t, seed, c0, c1);
    case 1u: return fx_shrink(q, t, seed, c0, c1);
    case 2u: return fx_flame(q, t, seed, c0, c1, 0.0, 0.62);
    case 3u: return fx_gas(q, t, seed, c0, c1);
    case 4u: return fx_elec_wisp(q, t, seed, c0, c1);
    case 5u: return fx_fire_icon(q, t, seed, c0, c1);
    case 6u: return fx_light_icon(q, t, seed, c0, c1);
    case 7u: return fx_acid_icon(q, t, seed, c0, c1);
    case 8u: return fx_elec_icon(q, t, seed, c0, c1);
    case 9u: return fx_orbit(q, t, seed, c0, c1, 3, 2.6, 0.45);
    case 10u: return fx_orbit(q, t, seed, c0, c1, 5, 2.1, 0.45);
    case 11u: return fx_rapid(q, t, seed, c0, c1);
    case 12u: return fx_reflect(q, t, seed, c0, c1);
    case 14u: return fx_blue_arcs(q, t, seed, c0, c1);
    case 15u: return fx_treasure(q, t, seed, c0, c1);
    case 16u: return fx_sparkle(q, t, seed, c0, c1);
    case 17u: return fx_gem(q, t, seed, c0, c1);
    case 18u: return fx_potion(q, t, seed, c0, c1);
    case 19u: return fx_rune(q, t, seed, c0, c1);
    case 20u: return fx_jewel(q, t, seed, c0, c1);
    case 21u: return fx_sand(q, t, seed, c0, c1);
    case 22u: return fx_steam(q, t, seed, c0, c1);
    case 23u: return fx_gleam(q, t, seed, c0, c1);
    default: return fx_boost(q, t, seed, c0, c1);
    }
}

float4 shade(Vs i) {
    float2 q = i.q;
    uint kind = (uint)(i.ks.x + 0.5);
    float seed = i.ks.y;
    float vis = i.ks.w;
    float rad = i.vc.w;
    float zs = scene_z_pixel(uint2(i.pos.xy));
    if (i.ks.z > 0.5 && i.ks.z < 1.5) {
        // light pool: the scene surface around the item gets a little of its colour (soft falloff over three radii)
        if (zs > 1e29 || kind >= 15u) discard;       // (the treasure glints and the model effects carry other data in c0.w / c1.w and want no pool)
        float3 sp = scene_point(i.pos.xy, zs);
        float d = length(sp - i.vc.xyz) / rad;
        if (d > 3.0) discard;
        float fall = saturate(1.0 - d / 3.0);
        float lp = fall * fall / (1.0 + d * d * 0.8) * smoothstep(1.0, 0.85, max(abs(q.x), abs(q.y)) / 3.2);
        float fog = fog_amount(max(zs, 1.0));
        return float4(i.c0.rgb * lp * i.c1.w * vis * (1.0 - fog), 0.0);
    }
    float r2 = dot(q, q);
    if (r2 >= 1.0) discard;
    float zfront = i.vc.z - (i.ks.z > 1.5 ? rad : sqrt(1.0 - r2) * rad);
    float soft = saturate((zs - zfront) / (rad * 0.8 + 0.05));
    // the blue potion's arcs (14) play on and round the flask, whose front surface is at most 0.3 radii before the proxy
    // centre: whatever the depth buffer holds nearer than that (a hero, an enemy, a prop, the world) hides them, with a
    // soft edge of 0.1 radii; the flask's own surface and everything behind it leave them whole
    if (kind == 14u) soft = saturate((zs - (i.vc.z - 0.4 * rad)) / (0.1 * rad));
    soft = soft * soft * (3.0 - 2.0 * soft);
    if (kind == 15u || (kind >= 16u && kind != 22u)) soft = 1.0;   // glints, the sparkle and the model effects sit on the model itself and test the depth point by point (steam: the sphere test above)
    if (soft <= 0.002) discard;
    g_vpos = i.vc.xyz; g_up = i.ax.xy; g_rt = i.ax.zw;
    g_zs = zs; g_rad = rad; g_pxy = i.pos.xy; g_c0w = i.c0.w; g_c1w = i.c1.w; g_bloom = saturate((i.ks.z - 2.0) / 0.8);
    if (kind >= 16u) {                                 // model effects: the model's own axes and origin (view space) of this instance
        Inst mi = insts[i.iid];
        g_mx = mi.mx.xyz; g_my = mi.my.xyz; g_mz = mi.mz.xyz; g_mo = mi.mo.xyz;
        g_hgt = length(g_my); g_var = i.c0.w;
    }
    float t = tm.z + seed * 37.0;
    float4 c = effect(kind, q, t, seed, i.c0.rgb, i.c1.rgb);
    float edge = smoothstep(1.0, 0.86, sqrt(r2));
    float k = soft * edge * vis;
    float fog = fog_amount(max(zfront, 1.0));
    c.rgb = lerp(c.rgb * (kind >= 15u ? 1.0 : i.c0.w), fogc.rgb * c.a, fog) * k;
    c.a *= k;
    // soft knee: hot cores keep their hue in the 8-bit target and under bloom
    c.rgb = c.rgb / (1.0 + max(max(c.r, c.g), c.b) * 0.45);
    return c;
}
float4 PSPickup(Vs i) : SV_Target0 { return shade(i); }
// reactive mask of a temporal upscaler: the effect's disc (the procedural detail is not needed to say "do not trust
// history here"), cheap and shared by every kind
float4 PSPickupMask(Vs i) : SV_Target0 {
    float r2 = dot(i.q, i.q);
    if ((i.ks.z > 0.5 && i.ks.z < 1.5) || r2 >= 1.0) discard;
    float zs = scene_z_pixel(uint2(i.pos.xy));
    float zfront = i.vc.z - sqrt(1.0 - r2) * i.vc.w;
    float soft = saturate((zs - zfront) / (i.vc.w * 0.8 + 0.05));
    return float4(saturate((i.ks.x > 15.5 ? 0.35 : 0.9) * smoothstep(1.0, 0.5, sqrt(r2)) * soft * i.ks.w), 0, 0, 0);
}
)HLSL";

// ------------------------------------------------------------------------------------------------ Direct3D 12
class PickupFxGpu {
public:
    static constexpr uint32_t kMaxInst = 256;
    PickupFxGpu(ID3D12Device* device, unsigned msaa, std::string cache_dir) : dev_(device), msaa_(msaa), cache_(std::move(cache_dir)) {
        dev_->AddRef();
        try { init(); } catch (...) { release_all(); throw; }   // a throwing constructor never runs the destructor
    }
    ~PickupFxGpu() { release_all(); }
    PickupFxGpu(const PickupFxGpu&) = delete;
    PickupFxGpu& operator=(const PickupFxGpu&) = delete;

    // Records the effect quads and light pools into the bound colour target (scene depth in a readable state). The list
    // must be ordered by kind: one draw per kind with its own pipeline.
    void draw(ID3D12GraphicsCommandList* cmd, unsigned ctx, const FxConstants& cb, const std::vector<PickupFxGpuInst>& list,
              D3D12_GPU_DESCRIPTOR_HANDLE depth, D3D12_GPU_VIRTUAL_ADDRESS frame_cb, bool mask = false) {
        Ctx& c = ctx_[ctx];
        const uint32_t n = static_cast<uint32_t>(std::min<size_t>(list.size(), kMaxInst));
        if (!n) return;
        if (!mask) {
            std::memcpy(c.cb_p, &cb, sizeof cb);
            std::memcpy(c.inst_p, list.data(), n * sizeof(PickupFxGpuInst));
        }
        cmd->SetGraphicsRootSignature(root_);
        cmd->SetGraphicsRootConstantBufferView(0, c.cb->GetGPUVirtualAddress());
        cmd->SetGraphicsRootConstantBufferView(1, frame_cb);
        cmd->SetGraphicsRootShaderResourceView(2, c.inst->GetGPUVirtualAddress());
        cmd->SetGraphicsRootDescriptorTable(3, depth);
        cmd->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        if (mask) {                                        // the mask covers the effect quads only, one shader for all kinds
            cmd->SetGraphicsRoot32BitConstant(4, 0, 0);
            cmd->SetPipelineState(pso_mask_);
            cmd->DrawInstanced(6, n, 0, 0);
            return;
        }
        for (uint32_t first = 0; first < n;) {
            const uint32_t kind = static_cast<uint32_t>(list[first].kind_seed[0]);
            uint32_t end = first + 1;
            while (end < n && static_cast<uint32_t>(list[end].kind_seed[0]) == kind) ++end;
            if (kind < kPfxKindCount) {
                cmd->SetGraphicsRoot32BitConstant(4, first, 0);
                cmd->SetPipelineState(pso_[kind]);
                cmd->DrawInstanced(12, end - first, 0, 0);
            }
            first = end;
        }
    }
    void stamp(ID3D12GraphicsCommandList* cmd, unsigned slot) { if (query_) cmd->EndQuery(query_, D3D12_QUERY_TYPE_TIMESTAMP, slot); }
    void resolve(ID3D12GraphicsCommandList* cmd, unsigned ctx) { if (query_) cmd->ResolveQueryData(query_, D3D12_QUERY_TYPE_TIMESTAMP, 0, 2, ctx_[ctx].query_read, 0); }
    double read_ms(ID3D12CommandQueue* queue, unsigned ctx) {
        UINT64 freq = 0; uint64_t* t = nullptr; D3D12_RANGE rr{0, 16};
        if (!query_ || FAILED(queue->GetTimestampFrequency(&freq)) || !freq || FAILED(ctx_[ctx].query_read->Map(0, &rr, reinterpret_cast<void**>(&t)))) return 0.0;
        const double ms = t[1] > t[0] ? double(t[1] - t[0]) * 1000.0 / double(freq) : 0.0;
        D3D12_RANGE none{0, 0};
        ctx_[ctx].query_read->Unmap(0, &none);
        return ms;
    }

private:
    struct Ctx { ID3D12Resource *cb = nullptr, *inst = nullptr, *query_read = nullptr; uint8_t *cb_p = nullptr, *inst_p = nullptr; };
    void release_all() {
        for (Ctx& c : ctx_) { rel(c.cb); rel(c.inst); rel(c.query_read); }
        for (auto*& p : pso_) rel(p);
        rel(query_); rel(pso_mask_); rel(root_); rel(dev_);
    }
    void init() {
        if (cache_.empty()) if (const char* c = std::getenv("GDL_SCENE_PICKUP_FX_CACHE")) cache_ = c;   // offline tools (no cache folder of their own)
        build_root();
        // one pixel shader per kind (PFX_KIND), compiled side by side: a single shader holding all fourteen effects took
        // about 13 s to compile; each kind alone is a fraction of that (with the shader cache it is read from disk)
        std::vector<std::future<ID3DBlob*>> jobs;
        for (uint32_t k = 0; k < kPfxKindCount; ++k)
            jobs.push_back(std::async(std::launch::async, [this, k] { return compile("PSPickup", "ps_5_0", static_cast<int>(k)); }));
        ID3DBlob *vs = nullptr, *pm = nullptr;
        std::string error;
        try {
            vs = compile("VSPickup", "vs_5_0");
            pm = compile("PSPickupMask", "ps_5_0");
        } catch (const std::exception& e) { error = e.what(); }
        for (uint32_t k = 0; k < kPfxKindCount; ++k) {
            ID3DBlob* ps = nullptr;
            try {
                ps = jobs[k].get();
                if (error.empty()) pso_[k] = graphics(vs, ps, false);
            } catch (const std::exception& e) { if (error.empty()) error = e.what(); }
            rel(ps);
        }
        if (error.empty()) {
            try { pso_mask_ = graphics(vs, pm, true); } catch (const std::exception& e) { error = e.what(); }
        }
        rel(vs); rel(pm);
        if (!error.empty()) throw std::runtime_error(error);
        for (Ctx& c : ctx_) {
            c.cb_p = map(c.cb, 1024, "pickup fx constants");
            c.inst_p = map(c.inst, sizeof(PickupFxGpuInst) * kMaxInst, "pickup fx instances");
            c.query_read = create(buffer_desc(16), D3D12_HEAP_TYPE_READBACK, D3D12_RESOURCE_STATE_COPY_DEST, "pickup fx timestamps");
        }
        D3D12_QUERY_HEAP_DESC qh{};
        qh.Type = D3D12_QUERY_HEAP_TYPE_TIMESTAMP; qh.Count = 2;
        if (FAILED(dev_->CreateQueryHeap(&qh, __uuidof(ID3D12QueryHeap), reinterpret_cast<void**>(&query_)))) query_ = nullptr;
    }
    template <class T> static void rel(T*& p) { if (p) { p->Release(); p = nullptr; } }
    static void check(HRESULT hr, const char* what) {
        if (FAILED(hr)) {
            char text[160];
            std::snprintf(text, sizeof text, "pickup fx: %s failed (0x%08lx)", what, static_cast<unsigned long>(hr));
            throw std::runtime_error(text);
        }
    }
    static D3D12_RESOURCE_DESC buffer_desc(uint64_t size) {
        D3D12_RESOURCE_DESC d{};
        d.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER; d.Width = size; d.Height = 1; d.DepthOrArraySize = 1; d.MipLevels = 1;
        d.SampleDesc.Count = 1; d.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
        return d;
    }
    ID3D12Resource* create(const D3D12_RESOURCE_DESC& d, D3D12_HEAP_TYPE type, D3D12_RESOURCE_STATES state, const char* what) {
        D3D12_HEAP_PROPERTIES hp{}; hp.Type = type;
        ID3D12Resource* r = nullptr;
        check(dev_->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &d, state, nullptr, __uuidof(ID3D12Resource), reinterpret_cast<void**>(&r)), what);
        return r;
    }
    uint8_t* map(ID3D12Resource*& r, uint64_t size, const char* what) {
        r = create(buffer_desc(size), D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_STATE_GENERIC_READ, what);
        void* p = nullptr;
        check(r->Map(0, nullptr, &p), "Map");
        std::memset(p, 0, static_cast<size_t>(size));
        return static_cast<uint8_t*>(p);
    }
    void build_root() {
        D3D12_DESCRIPTOR_RANGE range{};
        range.RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV; range.NumDescriptors = 1; range.BaseShaderRegister = 2;
        D3D12_ROOT_PARAMETER p[5]{};
        p[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_CBV; p[0].Descriptor.ShaderRegister = 0;
        p[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_CBV; p[1].Descriptor.ShaderRegister = 1;
        p[2].ParameterType = D3D12_ROOT_PARAMETER_TYPE_SRV; p[2].Descriptor.ShaderRegister = 0;
        p[3].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
        p[3].DescriptorTable.NumDescriptorRanges = 1; p[3].DescriptorTable.pDescriptorRanges = &range;
        p[3].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
        p[4].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS; p[4].Constants.ShaderRegister = 2; p[4].Constants.Num32BitValues = 1;
        D3D12_ROOT_SIGNATURE_DESC rd{};
        rd.NumParameters = 5; rd.pParameters = p;
        ID3DBlob *blob = nullptr, *error = nullptr;
        if (FAILED(D3D12SerializeRootSignature(&rd, D3D_ROOT_SIGNATURE_VERSION_1, &blob, &error))) {
            std::string m = std::string("pickup fx root signature: ") + (error ? static_cast<const char*>(error->GetBufferPointer()) : "?");
            if (error) error->Release();
            throw std::runtime_error(m);
        }
        const HRESULT hr = dev_->CreateRootSignature(0, blob->GetBufferPointer(), blob->GetBufferSize(), __uuidof(ID3D12RootSignature), reinterpret_cast<void**>(&root_));
        blob->Release();
        check(hr, "root signature");
    }
    ID3DBlob* compile(const char* entry, const char* target, int kind = -1) const {
        char count[8], kind_text[8];
        std::snprintf(count, sizeof count, "%u", msaa_);
        std::snprintf(kind_text, sizeof kind_text, "%d", kind);
        std::string cache;
        if (!cache_.empty()) {
            uint64_t h = 1469598103934665603ull;
            for (const char* p = kPickupFxShader; *p; ++p) { h ^= static_cast<uint8_t>(*p); h *= 1099511628211ull; }
            char name[128];
            std::snprintf(name, sizeof name, "/pfx_%s%s_%u_%016llx.cso", entry, kind >= 0 ? kind_text : "", msaa_, static_cast<unsigned long long>(h));
            cache = cache_ + name;
            if (FILE* f = std::fopen(cache.c_str(), "rb")) {
                std::fseek(f, 0, SEEK_END);
                const long n = std::ftell(f);
                std::fseek(f, 0, SEEK_SET);
                ID3DBlob* blob = nullptr;
                if (n > 0 && SUCCEEDED(D3DCreateBlob(static_cast<SIZE_T>(n), &blob)) && std::fread(blob->GetBufferPointer(), 1, static_cast<size_t>(n), f) == static_cast<size_t>(n)) {
                    std::fclose(f);
                    return blob;
                }
                if (blob) blob->Release();
                std::fclose(f);
            }
        }
        D3D_SHADER_MACRO macros[] = {{"FX_SAMPLES", count}, {kind >= 0 ? "PFX_KIND" : nullptr, kind_text}, {nullptr, nullptr}};
        ID3DBlob *code = nullptr, *error = nullptr;
        const HRESULT hr = D3DCompile(kPickupFxShader, std::strlen(kPickupFxShader), "pickup_fx", macros, nullptr, entry, target,
                                      D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &code, &error);
        if (FAILED(hr)) {
            std::string message = std::string("pickup fx shader ") + entry + ": " +
                (error ? std::string(static_cast<const char*>(error->GetBufferPointer()), error->GetBufferSize()) : "compile failed");
            if (error) error->Release();
            throw std::runtime_error(message);
        }
        if (error) error->Release();
        if (!cache.empty())
            gdl::shader_cache_store(cache, code->GetBufferPointer(), code->GetBufferSize());
        return code;
    }
    ID3D12PipelineState* graphics(ID3DBlob* vs, ID3DBlob* ps, bool mask) {
        D3D12_GRAPHICS_PIPELINE_STATE_DESC d{};
        d.pRootSignature = root_;
        d.VS = {vs->GetBufferPointer(), vs->GetBufferSize()};
        d.PS = {ps->GetBufferPointer(), ps->GetBufferSize()};
        D3D12_RENDER_TARGET_BLEND_DESC& b = d.BlendState.RenderTarget[0];
        b.BlendEnable = TRUE;
        b.BlendOp = b.BlendOpAlpha = mask ? D3D12_BLEND_OP_MAX : D3D12_BLEND_OP_ADD;
        b.RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
        if (mask) {
            b.SrcBlend = b.DestBlend = b.SrcBlendAlpha = b.DestBlendAlpha = D3D12_BLEND_ONE;
        } else {
            b.SrcBlend = D3D12_BLEND_ONE; b.DestBlend = D3D12_BLEND_INV_SRC_ALPHA;      // premultiplied over: glows add, gas covers
            b.SrcBlendAlpha = D3D12_BLEND_ZERO; b.DestBlendAlpha = D3D12_BLEND_ONE;
        }
        d.SampleMask = ~0u;
        d.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
        d.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
        d.RasterizerState.DepthClipEnable = TRUE;
        d.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
        d.NumRenderTargets = 1;
        d.RTVFormats[0] = mask ? DXGI_FORMAT_R8_UNORM : DXGI_FORMAT_R8G8B8A8_UNORM;
        d.SampleDesc.Count = mask ? 1u : msaa_;
        ID3D12PipelineState* pso = nullptr;
        check(dev_->CreateGraphicsPipelineState(&d, __uuidof(ID3D12PipelineState), reinterpret_cast<void**>(&pso)), mask ? "mask pipeline" : "pipeline");
        return pso;
    }
    ID3D12Device* dev_ = nullptr;
    unsigned msaa_ = 1;
    std::string cache_;
    ID3D12RootSignature* root_ = nullptr;
    ID3D12PipelineState* pso_[kPfxKindCount] = {};
    ID3D12PipelineState* pso_mask_ = nullptr;
    ID3D12QueryHeap* query_ = nullptr;
    Ctx ctx_[2];
};

// ------------------------------------------------------------------------------------------------ item lookup
// Per frame: which draws belong to an effect pickup, and where its effect stands. The item array is the same one the
// 3D pickup models read (scene_props.h scan_items; docs/game_state_map.md section 3); this lookup is independent of the
// model pack, so no prop record is needed for these items.
class PickupFxItems {
public:
    struct Item {
        uint32_t kind = 0, node = 0;
        uint32_t band = 0, gem = 0, gleam = 0;  // gleam: a key / coin model (glints over its height, narrow)
        int fx = -1;                 // row of model_fx_table(): an effect that sits on the item's 3D model
        int sparkle = -1;            // row of sparkle_fx_table(): the extra glint of keys and food (beside fx, if any)
        std::vector<uint16_t> draws; // objects of the frame that belong to the item (for the model's placement)
        // treasure heaps: band = where the gold starts (tenths of the height: barrel heaps carry it on top), gem = 1 for stones (MISC2)
        float lo[3] = {1e30f, 1e30f, 1e30f}, hi[3] = {-1e30f, -1e30f, -1e30f};
        bool seen = false;           // at least one of its effect draws is in this frame's draw list
    };
    static int log_level() {
        static const int level = [] { const char* e = std::getenv("GDL_SCENE_PICKUP_FX_LOG"); return e ? std::max(1, std::atoi(e)) : 0; }();
        return level;
    }
    template <class Ram> void scan(const Ram& ram) {
        node_item_.clear(); items_.clear(); item_roots_.clear();
        const uint32_t base = ram.u32(0x8021CDA8u);
        const int32_t n = static_cast<int32_t>(ram.u32(0x8021CDA0u));
        if (n <= 0 || n > 4096 || !ram.ok(base, static_cast<uint32_t>(n) * 0xD8u)) return;
        for (int32_t i = 0; i < n; ++i) {
            const uint32_t it = base + static_cast<uint32_t>(i) * 0xD8u;
            if (static_cast<int16_t>(ram.u16(it + 0xACu)) == -1) continue;
            const uint32_t node = ram.u32(it + 4);
            if (node && ram.ok(node, 0x24u)) item_roots_.insert(node);
        }
        std::vector<std::pair<uint32_t, uint32_t>> world_enters, pickup_enters;
        for (int32_t i = 0; i < n; ++i) {
            const uint32_t it = base + static_cast<uint32_t>(i) * 0xD8u;
            if (static_cast<int16_t>(ram.u16(it + 0xACu)) == -1) continue;
            const uint32_t info = ram.u32(it), node = ram.u32(it + 4);
            if (!node || !ram.ok(node, 0x24u) || !ram.ok(info, 0x38u)) continue;
            const uint32_t cls = ram.u32(info);
            char name[17] = {};
            for (unsigned k = 0; k < 16; ++k) name[k] = static_cast<char>(ram.u8(info + 0x28u + k));
            static const char* alias = std::getenv("GDL_SCENE_PICKUP_FX_ALIAS");   // test only: 'KEY:QUEST_SWORD' gives the effect of the second name to items of the first
            if (alias) {
                const char* colon = std::strchr(alias, ':');
                if (colon && std::strlen(name) == static_cast<size_t>(colon - alias) && std::strncmp(name, alias, colon - alias) == 0) std::snprintf(name, sizeof name, "%s", colon + 1);
            }
            int fx = -1;                                     // an effect on the item's model (the chests are class 2 / 10 world items)
            size_t nfx = 0;
            const ModelFx* tab = model_fx_table(nfx);
            for (size_t k = 0; k < nfx; ++k) if (std::strcmp(name, tab[k].name) == 0) { fx = static_cast<int>(k); break; }
            int sparkle = -1;                                // the glint of keys and food (an extra effect, beside fx)
            size_t nsp = 0;
            const SparkleFx* stab = sparkle_fx_table(nsp);
            for (size_t k = 0; k < nsp; ++k) if (std::strcmp(name, stab[k].name) == 0) { sparkle = static_cast<int>(k); break; }
            if (cls != 1 && !(fx >= 0 && (cls == 2 || cls == 10) && tab[fx].kind == kPfxGem)) continue;
            int kind = -1;
            for (uint32_t k = 0; k < kPfxFirstModelKind; ++k) if (std::strcmp(name, pickup_fx_style(k).name) == 0) { kind = static_cast<int>(k); break; }
            bool gleam = false;
            if (kind < 0 && (std::strcmp(name, "KEY") == 0 || std::strcmp(name, "KEYRING") == 0 || std::strncmp(name, "COIN_", 5) == 0)) { kind = static_cast<int>(kPfxTreasure); gleam = true; }
            // (BOSSKEY: no treasure glints, whose brightest star sits on the key's top; its glint variant 4 surrounds the whole key)
            if (kind < 0 && std::strncmp(name, "TREAS_", 6) == 0 && std::strcmp(name, "TREAS_MISC2") != 0) kind = static_cast<int>(kPfxTreasure);   // TREAS_GOLD, MISC1, 3, 4 (the gem heap has facet twinkles instead)
            if (kind < 0 && fx >= 0) kind = static_cast<int>(tab[fx].kind);
            if (kind < 0 && sparkle >= 0) kind = static_cast<int>(kPfxSparkle);   // a glint-only item still needs its record and draw bounds
            if (kind < 0) continue;
            const uint32_t idx = static_cast<uint32_t>(items_.size());
            Item item; item.kind = static_cast<uint32_t>(kind); item.node = node; item.fx = fx; item.sparkle = sparkle;
            item.gleam = gleam ? 1u : 0u;
            if (kind == static_cast<int>(kPfxTreasure) && !gleam) {
                if (std::strcmp(name, "TREAS_MISC3") == 0) item.band = 7;
                else if (std::strcmp(name, "TREAS_MISC4") == 0) item.band = 9;
            }
            items_.push_back(item);
            (cls == 1 ? pickup_enters : world_enters).emplace_back(node, idx);
        }
        for (const auto& [node, idx] : world_enters) { node_item_[node] = idx; enter(ram, ram.u32(node + 0x1Cu), idx, 0); }
        for (const auto& [node, idx] : pickup_enters) { node_item_[node] = idx; enter(ram, ram.u32(node + 0x1Cu), idx, 0); }
    }
    // The item a draw belongs to (parent is the item or below it, or the mesh hangs on the item node itself), or -1.
    int item_of(const gdl::scene::SceneObject& o) const {
        auto it = node_item_.find(o.node);
        if (it != node_item_.end()) return static_cast<int>(it->second);
        if (item_roots_.count(o.node)) return -1;
        it = node_item_.find(o.parent);
        return it != node_item_.end() ? static_cast<int>(it->second) : -1;
    }
    // The blob shadow under the item (a flat card of at most 8 triangles: type 11, or type 9 under the elemental icons)
    // stays and does not count for the effect's size; everything else of the item is the arcade's effect.
    static bool is_shadow(const gdl::scene::SceneObject& o, const gdl::scene::Mesh& g) {
        if ((g.mesh_type != 11 && g.mesh_type != 9) || g.tris.size() > 8) return false;
        float lo = 1e30f, hi = -1e30f, span = 0.0f;
        for (size_t i = 0; i < g.vertex_count(); ++i) {
            const float* p = &g.pos[i * 3];
            const float y = o.world[1] * p[0] + o.world[4] * p[1] + o.world[7] * p[2];
            lo = std::min(lo, y); hi = std::max(hi, y);
            span = std::max({span, std::fabs(o.world[0] * p[0] + o.world[3] * p[1] + o.world[6] * p[2]), std::fabs(o.world[2] * p[0] + o.world[5] * p[1] + o.world[8] * p[2])});
        }
        return hi - lo < 0.15f * std::max(span, 1e-3f);
    }
    void gather(const gdl::scene::SceneObject& o, const gdl::scene::Mesh& g, uint16_t object_index) {
        const int k = item_of(o);
        if (k < 0 || is_shadow(o, g)) return;
        Item& it = items_[k];
        it.seen = true;
        it.draws.push_back(object_index);
        for (size_t i = 0; i < g.vertex_count(); ++i) {
            const float* p = &g.pos[i * 3];
            for (int j = 0; j < 3; ++j) {
                const float w = o.world[j] * p[0] + o.world[3 + j] * p[1] + o.world[6 + j] * p[2] + o.world[9 + j];
                it.lo[j] = std::min(it.lo[j], w); it.hi[j] = std::max(it.hi[j], w);
            }
        }
        if (log_level() >= 2) {
            char key[160];
            std::snprintf(key, sizeof key, "%s type %d tris %zu bb %d/%d tex %08X", pickup_fx_style(it.kind).name, g.mesh_type, g.tris.size(),
                          o.billboard, o.billboard_applied, g.tris.empty() ? 0u : g.tris[0].tex);
            if (noted_.emplace(key, 0).second) std::fprintf(stderr, "pickup fx draw: %s node %08X\n", key, o.node);
        }
    }
    bool hides(const gdl::scene::SceneObject& o, const gdl::scene::Mesh& g) const {
        const int k = item_of(o);
        return k >= 0 && !pickup_fx_style(items_[k].kind).keep && !is_shadow(o, g);
    }
    bool any() const { return !items_.empty(); }
    const std::vector<Item>& items() const { return items_; }

private:
    std::unordered_map<uint32_t, uint32_t> node_item_;
    std::unordered_set<uint32_t> item_roots_;
    std::vector<Item> items_;
    std::unordered_map<std::string, int> noted_;
    template <class Ram> void enter(const Ram& ram, uint32_t child, uint32_t idx, unsigned depth) {
        for (unsigned k = 0; child && k < 64 && depth < 8 && ram.ok(child, 0x24u); ++k, child = ram.u32(child + 0x20u)) {
            if (item_roots_.count(child)) continue;
            node_item_[child] = idx;
            enter(ram, ram.u32(child + 0x1Cu), idx, depth + 1);
        }
    }
};

// Per-renderer state (one member of SceneRenderer::Impl).
struct PickupFxRuntime {
    std::unique_ptr<PickupFxGpu> gpu;
    PickupFxItems items;
    std::vector<PickupFxGpuInst> list;
    bool on = false;                  // effects active for this renderer (pickup models on, not exact)
    bool scanned = false;             // items scanned for the current frame
    uint32_t ran[2] = {0, 0};
    double ms_sum = 0.0; uint32_t ms_count = 0;
};

} // namespace gdl::scene_render
