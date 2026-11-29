#pragma once
// Boss attack art of special_fx (docs/bosses/*.md, "Enhancement plan" P1): the texture and object names of the eleven boss
// models' attack effects -> {category, element, tier, weight, recipe part}. seed_classify (spfx_classify.h) asks this table
// first, so a boss fireball, acid ball, web ball, beam, breath or death burst becomes an emitter with the existing particle,
// ribbon, flash and light treatment of its category, without a JSON entry.
//
// Keys: the names the game's own packs hold (tools/fx/fxdisk.py on /monsters/<boss>/objects.rom): texture names (FBALL_LP,
// SPITBALL_ACID, GENIE_BEAM, WRAATCK11SPH, GAR1ATCK04RING, EXEBEAM, PBOSSPUKE, BOSS02ATCK13BEAM ...) and object names (the
// effect nodes: EBALL_LOOP, ABALL_EXP, WEBBALL_LOOP, ATCK03FX, BOSSATK5FX, ATTACK8FX, ATK11PROJ ...). The name is upper case
// with its trailing frame digits cut (seed_classify does that). Each rule applies only inside the model directories of the
// bosses it lists, so the same names in player weapons (/weapons, /powerups) or ordinary monsters stay as they are.
// Prefix rules end at the digits; "exact" rules need the whole name (FIRE, FIREX).
//
// Presentation only: this reads names, never guest state, and changes no gameplay timing.
#include "spfx_api.h"

#include <cstddef>
#include <cstdint>
#include <string_view>

namespace gdl::spfx {

enum BossBit : uint16_t {
    kBossChimera = 1, kBossDragon = 2, kBossGenie = 4, kBossDrider = 8, kBossSkorne1 = 16, kBossSkorne2 = 32, kBossLich = 64,
    kBossGarm = 128, kBossYeti = 256, kBossWraith = 512, kBossPlague = 1024, kBossAll = 2047
};
// ClassResult::flags bits (the values of kClassFlag* in spfx_classify.h; checked there)
inline constexpr uint8_t kBossRuleNoLight = 1, kBossRulePulse = 32;

struct BossFxRule {
    const char* stem;            // upper case, no frame digits
    uint16_t bosses;             // BossBit set
    bool exact;
    Category category;
    Element element;
    uint8_t tier;                // SpfxTier
    uint8_t weight;              // Weight
    const char* part;            // recipe part of assets/fx/tune (nullptr: the category's generic recipe)
    uint8_t flags;
};

// Existing recipes reused (assets/fx/tune/shot.json, magic.json):
//   shot_fire / shot_electric / shot_light / shot_acid : magic shot, tier shot, ribbon + embers/sparks/motes/drips
//   blast_fire / blast_electric / blast_light / blast_acid : magic area burst, ring + flash + light
//   breath_boss / breath_acid : shot cone of flame licks / spore mist;  boss_gauntlet_elec : arcing bolt with ribbon
//   breath_head : glow only (W0/W1);  cast_flash : area flash;  hit_hard : impact sparks;  death / elec_death_flipbook
inline constexpr BossFxRule kBossFxRules[] = {
    // ---- shared fire art (Chimera lion, Dragon, Skorne): flight, impact, flames
    {"FBALL_LOOP", kBossChimera | kBossDragon | kBossSkorne2, false, Category::kMagic, Element::kFire, kTierShot, kW2, "shot_fire", 0},
    {"FBALL_LP", kBossChimera | kBossDragon | kBossSkorne2, false, Category::kMagic, Element::kFire, kTierShot, kW2, "shot_fire", 0},
    {"FBALL_EXP_ARC", kBossChimera, false, Category::kMagic, Element::kElectric, kTierArea, kW2, "blast_electric", 0},
    {"FBALL_EXP_GRN", kBossChimera, false, Category::kMagic, Element::kAcid, kTierArea, kW2, "blast_acid", 0},
    {"FBALL_EXP", kBossChimera | kBossDragon | kBossSkorne2, false, Category::kMagic, Element::kFire, kTierArea, kW2, "blast_fire", 0},
    {"SPLITFBALL", kBossDragon, false, Category::kMagic, Element::kFire, kTierShot, kW2, "shot_fire", 0},
    {"DBLFBALL", kBossDragon, false, Category::kMagic, Element::kFire, kTierShot, kW2, "shot_fire", 0},
    {"RKFBALL", kBossDragon, false, Category::kMagic, Element::kFire, kTierShot, kW2, "shot_fire", 0},
    {"FASTBALL", kBossDragon, false, Category::kMagic, Element::kFire, kTierShot, kW2, "shot_fire", 0},
    {"FIREX", kBossChimera | kBossDragon, true, Category::kShot, Element::kFire, kTierShot, kW2, "breath_boss", 0},
    {"FIREL", kBossDragon, true, Category::kShot, Element::kFire, kTierShot, kW2, "breath_boss", 0},
    {"FIRER", kBossDragon, true, Category::kShot, Element::kFire, kTierShot, kW2, "breath_boss", 0},
    {"FIRE", kBossChimera | kBossDragon, true, Category::kShot, Element::kFire, kTierShot, kW2, "breath_boss", 0},
    {"BOSSES_FIRE", kBossSkorne2, false, Category::kShot, Element::kFire, kTierShot, kW2, "breath_boss", 0},
    // ---- Chimera heads: lion fire, snake acid, eagle lightning
    {"LIONFIREFX", kBossChimera, false, Category::kShot, Element::kFire, kTierShot, kW2, "breath_boss", 0},
    {"SUPERFIREFX", kBossChimera, false, Category::kShot, Element::kFire, kTierShot, kW3, "breath_boss", 0},
    {"SNAKEFIREFX", kBossChimera, false, Category::kShot, Element::kAcid, kTierShot, kW2, "breath_acid", 0},
    {"EAGLEFIREFX", kBossChimera, false, Category::kShot, Element::kElectric, kTierShot, kW2, "boss_gauntlet_elec", 0},
    {"LIGHTNING_BOSS", kBossChimera, false, Category::kShot, Element::kElectric, kTierShot, kW2, "boss_gauntlet_elec", 0},
    {"POT_ARC", kBossChimera, false, Category::kMagic, Element::kElectric, kTierArea, kW2, "blast_electric", 0},
    {"EBALL_LOOP", kBossChimera | kBossSkorne1, false, Category::kMagic, Element::kElectric, kTierShot, kW2, "shot_electric", 0},
    {"EBALL_EXP", kBossChimera | kBossSkorne1, false, Category::kMagic, Element::kElectric, kTierArea, kW2, "blast_electric", 0},
    {"ABALL_LOOP", kBossChimera | kBossSkorne1, false, Category::kMagic, Element::kAcid, kTierShot, kW2, "shot_acid", 0},
    {"ABALL_EXP", kBossChimera | kBossSkorne1, false, Category::kMagic, Element::kAcid, kTierArea, kW2, "blast_acid", 0},
    {"GREEN_SPIT", kBossChimera | kBossPlague, false, Category::kMagic, Element::kAcid, kTierShot, kW2, "shot_acid", 0},
    {"SPITBALL_ACID", kBossChimera | kBossSkorne1 | kBossPlague, false, Category::kMagic, Element::kAcid, kTierShot, kW2, "shot_acid", 0},
    // ---- Genie: eye beam (red), beam hit, sweep, whirlwind
    {"EYEBEAM", kBossGenie, false, Category::kShot, Element::kFire, kTierShot, kW3, "boss_gauntlet_elec", 0},
    {"GENIE_BEAM_HIT", kBossGenie, false, Category::kMagic, Element::kLight, kTierArea, kW2, "blast_light", 0},
    {"GENIE_BEAM", kBossGenie, false, Category::kShot, Element::kFire, kTierShot, kW3, "boss_gauntlet_elec", 0},
    {"GENIE_SWEEP", kBossGenie, false, Category::kMagic, Element::kLight, kTierArea, kW1, "blast_light", 0},
    {"GENIE_ATCK_", kBossGenie, false, Category::kMagic, Element::kLight, kTierArea, kW1, "blast_light", 0},
    {"DJINATK", kBossGenie, false, Category::kMagic, Element::kLight, kTierArea, kW1, "blast_light", 0},
    {"WHIRLWIND", kBossGenie, false, Category::kShot, Element::kLight, kTierAura, kW1, "breath_head", 0},
    {"GENIE_WHIRL", kBossGenie, false, Category::kShot, Element::kLight, kTierAura, kW1, "breath_head", 0},
    {"WHIRL_BLD", kBossGenie, false, Category::kShot, Element::kLight, kTierAura, kW1, "breath_head", 0},
    // ---- Drider: web balls (pale), spit balls (green)
    {"WEBBALL_HIT", kBossDrider, false, Category::kMagic, Element::kLight, kTierArea, kW2, "blast_light", 0},
    {"WEBBALL", kBossDrider, false, Category::kMagic, Element::kLight, kTierShot, kW2, "shot_light", 0},
    {"SPITBALL_HIT", kBossDrider, false, Category::kMagic, Element::kAcid, kTierArea, kW2, "blast_acid", 0},
    {"SPITBALL", kBossDrider, false, Category::kMagic, Element::kAcid, kTierShot, kW2, "shot_acid", 0},
    {"DEATHFX", kBossDrider | kBossPlague, false, Category::kDeath, Element::kAcid, kTierImpact, kW3, "death", 0},
    // ---- Plague Fiend: acid balls, sprays, puke, eye
    {"ACID_BALL", kBossPlague, false, Category::kMagic, Element::kAcid, kTierShot, kW2, "shot_acid", 0},
    {"ACID_HIT", kBossPlague, false, Category::kMagic, Element::kAcid, kTierArea, kW2, "blast_acid", 0},
    {"ATCK03FX", kBossPlague, false, Category::kMagic, Element::kAcid, kTierShot, kW2, "shot_acid", 0},
    {"ATCK01FX", kBossPlague, false, Category::kShot, Element::kAcid, kTierShot, kW1, "breath_acid", 0},
    {"ATCK04FX", kBossPlague, false, Category::kShot, Element::kAcid, kTierShot, kW2, "breath_acid", 0},
    {"ATCK06FX", kBossPlague, false, Category::kShot, Element::kAcid, kTierShot, kW2, "breath_acid", 0},
    {"ATCK08LFX", kBossPlague, false, Category::kShot, Element::kAcid, kTierShot, kW2, "breath_acid", 0},
    {"ATCK08RFX", kBossPlague, false, Category::kShot, Element::kAcid, kTierShot, kW2, "breath_acid", 0},
    {"ATCK12FX", kBossPlague, false, Category::kShot, Element::kAcid, kTierShot, kW2, "breath_acid", 0},
    {"PBOSSBREATH", kBossPlague, false, Category::kShot, Element::kAcid, kTierShot, kW2, "breath_acid", 0},
    {"PBOSSPUKE", kBossPlague, false, Category::kShot, Element::kAcid, kTierShot, kW2, "breath_acid", 0},
    {"PBOSSSPRAY", kBossPlague, false, Category::kShot, Element::kAcid, kTierShot, kW2, "breath_acid", 0},
    {"PBOSSFOUNT", kBossPlague, false, Category::kShot, Element::kAcid, kTierShot, kW2, "breath_acid", 0},
    {"DRISPITPUFF", kBossPlague, false, Category::kMagic, Element::kAcid, kTierArea, kW1, "blast_acid", 0},
    {"DRI_SPIT_SPLSH", kBossPlague, false, Category::kMagic, Element::kAcid, kTierArea, kW1, "blast_acid", 0},
    {"PBOSSEYEBALL", kBossPlague, false, Category::kShot, Element::kLight, kTierAura, kW0, "breath_head", kBossRulePulse},
    {"PBOSSQEYEBALL", kBossPlague, false, Category::kShot, Element::kLight, kTierAura, kW0, "breath_head", kBossRulePulse},
    // ---- Skorne 1 (E2) and 2 (F2): object nodes
    {"BOSSATK3FX", kBossSkorne1 | kBossSkorne2, false, Category::kMagic, Element::kElectric, kTierArea, kW2, "blast_electric", 0},
    {"BOSSATK4FX", kBossSkorne1 | kBossSkorne2, false, Category::kMagic, Element::kAcid, kTierArea, kW2, "blast_acid", 0},
    {"BOSSATK5FX", kBossSkorne1 | kBossSkorne2, false, Category::kShot, Element::kLight, kTierShot, kW3, "boss_gauntlet_elec", 0},
    {"BOSSATK8FX", kBossSkorne1, false, Category::kMagic, Element::kFire, kTierArea, kW3, "blast_fire", 0},
    {"BOSSATK11FX", kBossSkorne2, false, Category::kMagic, Element::kFire, kTierArea, kW2, "blast_fire", 0},
    {"BOSSATK12FX", kBossSkorne2, false, Category::kImpact, Element::kEarth, kTierImpact, kW2, "hit_hard", 0},
    {"BOSSATK13FX", kBossSkorne2, false, Category::kShot, Element::kLight, kTierShot, kW3, "boss_gauntlet_elec", 0},
    {"BOSSATK6FX", kBossSkorne1, false, Category::kImpact, Element::kEarth, kTierImpact, kW1, "hit_hard", kBossRuleNoLight},
    {"BOSSATK7FX", kBossSkorne1, false, Category::kImpact, Element::kEarth, kTierImpact, kW1, "hit_hard", kBossRuleNoLight},
    {"BOSSATK10FX", kBossSkorne1 | kBossSkorne2, false, Category::kImpact, Element::kEarth, kTierImpact, kW1, "hit_hard", kBossRuleNoLight},
    {"BOSSROARFX", kBossSkorne1 | kBossSkorne2, false, Category::kMagic, Element::kFire, kTierArea, kW2, "cast_flash", 0},
    {"BOSSDEATHFX", kBossSkorne1 | kBossSkorne2, false, Category::kDeath, Element::kLight, kTierImpact, kW3, "elec_death_flipbook", 0},
    {"BOSSDTHFX", kBossSkorne1 | kBossSkorne2, false, Category::kDeath, Element::kLight, kTierImpact, kW3, "elec_death_flipbook", 0},
    // Skorne 2 textures
    {"BOSS01ATCK5BEAM", kBossSkorne2, false, Category::kShot, Element::kLight, kTierShot, kW3, "boss_gauntlet_elec", 0},
    {"BOSS02ATCK13BEAM", kBossSkorne2, false, Category::kShot, Element::kLight, kTierShot, kW3, "boss_gauntlet_elec", 0},
    {"BOSS02ATCK13SUN", kBossSkorne2, false, Category::kMagic, Element::kLight, kTierArea, kW3, "blast_light", 0},
    {"BOSS01ATCK5GLOW", kBossSkorne2, false, Category::kMagic, Element::kLight, kTierArea, kW2, "cast_flash", 0},
    {"BOSS01ATCK5HIT", kBossSkorne2, false, Category::kMagic, Element::kLight, kTierArea, kW2, "blast_light", 0},
    {"BOSS02ATCK2GLOW", kBossSkorne2, false, Category::kMagic, Element::kFire, kTierArea, kW2, "cast_flash", 0},
    {"BOSS02ATCK2FIRE", kBossSkorne2, false, Category::kMagic, Element::kFire, kTierArea, kW2, "blast_fire", 0},
    {"BOSS02ATCK11HIT", kBossSkorne2, false, Category::kMagic, Element::kFire, kTierArea, kW2, "blast_fire", 0},
    {"BOSS02ROARGLOW", kBossSkorne2, false, Category::kMagic, Element::kFire, kTierArea, kW2, "cast_flash", 0},
    {"BOSS02ROARFIRE", kBossSkorne2, false, Category::kMagic, Element::kFire, kTierArea, kW2, "blast_fire", 0},
    {"BOSS02_DEATH_BEAMS", kBossSkorne2, false, Category::kDeath, Element::kLight, kTierImpact, kW3, "elec_death_flipbook", 0},
    {"BOSS02DEATH_FADE", kBossSkorne2, false, Category::kDeath, Element::kLight, kTierImpact, kW3, "death", 0},
    // ---- Wraith (J5): blur blades, web throw, green ball, bolt, roar
    {"WRAATCK01FLARE", kBossWraith, false, Category::kMagic, Element::kLight, kTierArea, kW2, "blast_light", 0},
    {"WRAATCK04BLUR", kBossWraith, false, Category::kShot, Element::kLight, kTierAura, kW1, "breath_head", 0},
    {"ATK04FX", kBossWraith, false, Category::kShot, Element::kLight, kTierAura, kW1, "breath_head", 0},
    {"WRAATCK07TEX", kBossWraith, false, Category::kMagic, Element::kLight, kTierShot, kW2, "shot_light", 0},
    {"ATK07", kBossWraith, false, Category::kMagic, Element::kLight, kTierShot, kW2, "shot_light", 0},
    {"WRAATCK11PROJ", kBossWraith, false, Category::kShot, Element::kElectric, kTierShot, kW2, "boss_gauntlet_elec", 0},
    {"ATK11PROJ", kBossWraith, false, Category::kShot, Element::kElectric, kTierShot, kW2, "boss_gauntlet_elec", 0},
    {"WRAATCK11", kBossWraith, false, Category::kMagic, Element::kAcid, kTierShot, kW2, "shot_acid", 0},
    {"ATK10", kBossWraith, false, Category::kMagic, Element::kAcid, kTierShot, kW2, "shot_acid", 0},
    {"WRAROARHIT", kBossWraith, false, Category::kMagic, Element::kLight, kTierArea, kW2, "cast_flash", 0},
    {"DEATHFXPART", kBossWraith, false, Category::kDeath, Element::kLight, kTierImpact, kW2, "death", 0},
    // ---- Lich (G5): grab sigil (green), spit and head toss (warm), hand conjure (green), death beam
    {"ATK11", kBossLich, false, Category::kMagic, Element::kAcid, kTierArea, kW2, "blast_acid", 0},
    {"ATK12HIT", kBossLich, false, Category::kMagic, Element::kFire, kTierArea, kW2, "blast_fire", 0},
    {"ATK12PROJ", kBossLich, false, Category::kMagic, Element::kFire, kTierShot, kW2, "shot_fire", 0},
    {"ATK14", kBossLich, false, Category::kShot, Element::kAcid, kTierAura, kW1, "breath_head", 0},
    {"ATK15", kBossLich, false, Category::kMagic, Element::kFire, kTierShot, kW2, "shot_fire", 0},
    {"DEATHFX0", kBossLich, false, Category::kDeath, Element::kLight, kTierImpact, kW3, "elec_death_flipbook", 0},
    {"EXEBEAM", kBossLich, false, Category::kShot, Element::kLight, kTierShot, kW2, "boss_gauntlet_elec", 0},
    {"EXEBREATH", kBossLich, false, Category::kShot, Element::kAcid, kTierShot, kW2, "breath_acid", 0},
    {"EXEATCK11TEX", kBossLich, false, Category::kMagic, Element::kAcid, kTierArea, kW2, "blast_acid", 0},
    {"EXEATCK12SPLAT", kBossLich, false, Category::kMagic, Element::kFire, kTierArea, kW2, "blast_fire", 0},
    {"EXEATCK13TEX", kBossLich, false, Category::kMagic, Element::kLight, kTierArea, kW2, "blast_light", 0},
    {"EXEATCK15TEX", kBossLich, false, Category::kMagic, Element::kFire, kTierShot, kW2, "shot_fire", 0},
    {"EXEATCK09TEX", kBossLich, false, Category::kImpact, Element::kEarth, kTierImpact, kW1, "hit_hard", kBossRuleNoLight},
    {"EXEVORTEX", kBossLich, false, Category::kShot, Element::kAcid, kTierAura, kW1, "breath_head", 0},
    // ---- Garm (H4): purple fire balls and pools, stomp, floor arcs
    {"GAR1ATK1", kBossGarm, false, Category::kMagic, Element::kArcane, kTierShot, kW2, "shot_light", 0},
    {"GAR1ATK4", kBossGarm, false, Category::kMagic, Element::kArcane, kTierShot, kW2, "shot_light", 0},
    {"GAR1ATCK04RING", kBossGarm, false, Category::kMagic, Element::kArcane, kTierArea, kW2, "blast_light", 0},
    {"GAR4POOL", kBossGarm, false, Category::kMagic, Element::kArcane, kTierArea, kW1, "blast_light", 0},
    {"GAR1ATCK03TEX", kBossGarm, false, Category::kImpact, Element::kEarth, kTierImpact, kW2, "hit_hard", 0},
    {"GARARC", kBossGarm, false, Category::kShot, Element::kElectric, kTierShot, kW2, "boss_gauntlet_elec", 0},
    // ---- Yeti (I5): frost breath, avalanche rock, pound
    {"ATTACK3FX", kBossYeti, false, Category::kMagic, Element::kIce, kTierArea, kW2, "blast_light", 0},
    {"ATTACK8FXB", kBossYeti, false, Category::kMagic, Element::kIce, kTierArea, kW3, "blast_light", 0},
    {"ATTACK8FX", kBossYeti, false, Category::kMagic, Element::kIce, kTierShot, kW2, "shot_light", 0},
    {"ATTACK4FX", kBossYeti, false, Category::kImpact, Element::kIce, kTierImpact, kW1, "hit_hard", kBossRuleNoLight},
    {"ATTACK12FX", kBossYeti, false, Category::kImpact, Element::kIce, kTierImpact, kW2, "hit_hard", 0},
    {"ATTACK11FX", kBossYeti, false, Category::kMagic, Element::kIce, kTierArea, kW1, "blast_light", 0},
    {"ROARFX", kBossYeti, false, Category::kMagic, Element::kIce, kTierArea, kW1, "cast_flash", 0},
};
inline constexpr size_t kBossFxRuleCount = sizeof kBossFxRules / sizeof kBossFxRules[0];

// Boss of a lower-case model directory ("/monsters/skorne2", "/monsters/skorne2/..."), 0 when it is not a boss model.
inline uint16_t boss_of_dir(std::string_view dir) {
    struct D { const char* key; uint16_t bit; };
    static constexpr D table[] = {{"/monsters/chimera", kBossChimera}, {"/monsters/dragon", kBossDragon}, {"/monsters/djinn", kBossGenie},
                                  {"/monsters/drider", kBossDrider}, {"/monsters/skorne1", kBossSkorne1}, {"/monsters/skorne2", kBossSkorne2},
                                  {"/monsters/lich", kBossLich}, {"/monsters/garm", kBossGarm}, {"/monsters/yeti", kBossYeti},
                                  {"/monsters/wraith", kBossWraith}, {"/monsters/pboss", kBossPlague}};
    for (const D& d : table) {
        const std::string_view k(d.key);
        if (dir.size() >= k.size() && dir.compare(0, k.size(), k) == 0 && (dir.size() == k.size() || dir[k.size()] == '/')) return d.bit;
    }
    return 0;
}

// The rule of `name` (upper case, frame digits cut) in model directory `dir_lower`, or nullptr. First match in table order.
inline const BossFxRule* boss_fx_find(std::string_view name, std::string_view dir_lower) {
    const uint16_t boss = boss_of_dir(dir_lower);
    if (!boss || name.empty()) return nullptr;
    for (const BossFxRule& r : kBossFxRules) {
        if (!(r.bosses & boss)) continue;
        const std::string_view stem(r.stem);
        if (r.exact ? name == stem : name.compare(0, stem.size(), stem) == 0) return &r;
    }
    return nullptr;
}

}  // namespace gdl::spfx
