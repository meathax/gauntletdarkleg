#pragma once
// Table-driven recognition of special-attack art (docs/EFFECTS_OVERHAUL_PLAN.md §6.2): texture name (+ model directory)
// -> {category, element, class, tier/part, weight}. The table is assets/fx/effect_map.json (agent fxtrace, Phase 0):
//
//   {"version":1,"entries":[{"match":"exact|prefix|regex","name":...,"dir":...,"category":...,"element":...,
//     "class":-1..7,"tier":...,"part":...,"weight":0..4,"actions":[...],"flags":[...],"notes":...}]}
//
// JSON entries are tried first, in file order; a name no entry matches falls back to the built-in seed rules below
// (the name patterns of plan §1/§4). Lookups are cached by the caller per texture id, so this runs once per texture.
// "dir" is a case-insensitive substring of the model directory; "class" -1 = shared art, -2 / absent = from the name or
// the directory (/players/<cls>/, <CLS>_ prefix). "element" absent = from the name, else the class element.

#include "spfx_api.h"
#include "spfx_boss_fx.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <memory>
#include <regex>
#include <sstream>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace gdl::spfx {

struct ClassResult {
    bool hit = false;
    Category category = Category::kNone;
    Element element = Element::kNone;
    int8_t cls = kClassNone;
    int8_t slot = -1;            // colour set of the art (sfxred=0 .. sfxgre=3), -1 unknown
    uint8_t tier = 0, part = 0;
    uint8_t weight = kW0;
    uint16_t entry = 0;          // 1 + JSON entry index, or 0x8000 | seed rule
    uint32_t actions_mask[4] = {};   // actions 0..127 the entry is limited to (all zero: any)
    uint8_t flags = 0;           // kClassFlag*
    // "context": art drawn while its owner runs a team-combo or turbo action takes that action's category, weight and recipe
    uint8_t context = 0;         // kContext*
    uint8_t context_tier = 0xFF, context_part = 0xFF;   // "context_tier" / "context_part" while in context (0xFF: keep)
    // (fxcore5) power-shot conditions: name entries for the same name + dir with a "while_flag" / "while_power" /
    // "while_weapon" condition on the OWNER's flag words (EffectMap::alt_*). The first whose test holds for the emitter's
    // owner replaces this result (SpfxCore::finish). Without such entries alt_n = 0 and nothing changes.
    uint8_t alt_n = 0;
    uint16_t alt_entry[6] = {};   // 1 + JSON entry index, in map order (at most 6)
    const char* boss_part = nullptr;   // (boss_fx) built-in boss rule: recipe part name, interned by EffectMap::classify
};
// kClassFlagBoss: art of a boss attack (spfx_boss_fx.h): never owned by a hero, its light is boosted. kClassFlagPulse: a boss
// eye / mouth glow whose light breathes.
enum : uint8_t { kClassFlagNoLight = 1, kClassFlagNoEmissive = 2, kClassFlagHud = 4, kClassFlagIgnore = 8, kClassFlagBoss = 16, kClassFlagPulse = 32 };
static_assert(kBossRuleNoLight == kClassFlagNoLight && kBossRulePulse == kClassFlagPulse, "spfx_boss_fx.h flag bits");
enum : uint8_t { kContextNone = 0, kContextOwnerAction = 1, kContextOwnerCombo = 2, kContextOwnerTurbo = 3 };
// Does kContext* `context` apply to `action` (combo 0x47..0x49 / 0x6F..0x7A, turbo 0x3D..0x46)?
inline bool context_applies(uint8_t context, int32_t action) {
    const bool combo = (action >= 0x47 && action <= 0x49) || (action >= 0x6F && action <= 0x7A);
    const bool turbo = action >= 0x3D && action <= 0x46;
    return context == kContextOwnerAction ? (combo || turbo) : context == kContextOwnerCombo ? combo : context == kContextOwnerTurbo ? turbo : false;
}

// Trigger rules ("virtual emitters", docs/spfx_recipes.md section 3): map entries with a "trigger" object instead of a "name"
// make an emitter from a hero state change when a move draws no art of its own (partner landing, a wall bounce, COMBODWF3):
//   {"category":"combo","trigger":{"action_enter":"0x77"},"tier":"final","part":"landing","element":"owner","weight":4,
//    "anchor":"hero_feet","life":0.4}
enum : uint8_t { kTrigActionEnter = 1, kTrigActionExit, kTrigRageCross, kTrigPowerRise, kTrigWeaponRise, kTrigPowerKind, kTrigBounce,
                 kTrigFlagRise, kTrigFlagFall, kTrigFlagActive, kTrigPowerActive, kTrigCounterRise, kTrigItemCollected, kTrigHitTaken,
                 kTrigRageAbove };   // (fxcore3) level: active while rage >= the value
enum : uint8_t { kAnchorHeroCentre = 0, kAnchorHeroFeet, kAnchorPartnerCentre, kAnchorPartnerFeet, kAnchorItem };
// Flag words of the player record a trigger can test: +0xF4 (kind 5 shots), +0xF8 (kind 6: shields, invulnerability,
// anti-death), +0xFC (kind 9: levitation, x-ray, invisibility, stop time, phoenix, growth, shrink, pojo, speed 0x10000).
enum : uint8_t { kWordF4 = 0, kWordF8, kWordFC };
enum : uint8_t { kCounterGold = 0, kCounterPotions };
struct FlagTest {
    uint8_t word = kWordFC;
    uint32_t mask = 0, none = 0;   // mask: the bits tested; none: bits that must be clear
    bool all = false;              // all bits of mask (else any)
    bool on(uint32_t v) const { return mask && (all ? (v & mask) == mask : (v & mask) != 0) && !(v & none); }
};
struct TriggerRule {
    std::string id;              // "id": an overlay entry with the same id replaces this one in place ("" = always appended)
    uint8_t kind = 0;            // kTrig*
    uint32_t actions[4] = {};    // action_enter / action_exit: the action ids (bit set 0..127)
    uint32_t during[4] = {};     // "during": the hero action before the change must be one of these (all zero: any)
    float rage = 0.0f;           // rage_cross: the threshold crossed upwards (30 / 60 / 100); rage_above: held while rage >= it
    uint32_t mask = 0;           // power_rise / weapon_rise: bits of +0xF4 / +0xFC that rose
    int32_t power_kind = 0;      // power_kind: a timed power-up of this kind appeared (0: any kind)
    int8_t cls = -2;             // "class": the hero class, -2 any
    Category category = Category::kNone;
    Element element = Element::kNone;
    bool element_owner = true;   // "element": "owner" (or absent) = the class element of the hero
    uint8_t tier = 0, part = 0, weight = kW2;
    uint8_t anchor = kAnchorHeroFeet;
    bool follow = false;         // the emitter follows its anchor hero (false: stays where it was triggered)
    float life = 0.4f;           // seconds (0.05..5)
    float radius = 0.0f;         // in u, 0 = by weight (0.5 / 0.75 / 1 / 1.5 / 2)
    float cooldown = 0.0f;       // seconds before the same rule fires again for the same hero
    float bounce_speed = 2.0f;   // bounce: minimum speed (u per second) before and after the turn
    uint8_t flags = 0;           // kClassFlag* (no_light)
    FlagTest flag;               // flag_rise / flag_fall / flag_active
    bool has_while = false;      // "while_flag": an extra flag condition for any trigger
    FlagTest while_flag;
    uint8_t counter = kCounterGold;   // counter_rise
    bool level = false;          // flag_active / power_active: the emitter lives while the condition holds (+ life to fade)
};

inline std::string upper(std::string_view s) { std::string r(s); for (char& c : r) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c))); return r; }
inline std::string lower(std::string_view s) { std::string r(s); for (char& c : r) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c))); return r; }

inline Element class_element(int cls) {
    static const Element e[8] = {Element::kFire, Element::kLight, Element::kArcane, Element::kNature, Element::kEarth, Element::kSteel,
                                 Element::kVenom, Element::kCartoon};
    return cls >= 0 && cls < 8 ? e[cls] : Element::kNone;
}
// <CLS>_ prefix of the class art sets, or the /players/<cls>/ directory
inline int8_t class_from_name(std::string_view n) {
    static const char* const p[8][5] = {{"WAR", "WARRIOR", "MIN", nullptr, nullptr},
                                        {"VAL", "VALK", "VALKYRIE", "FAL", nullptr},
                                        {"WIZ", "WIZARD", "JAC", nullptr, nullptr},
                                        {"ARC", "ARCHER", "TIG", nullptr, nullptr},
                                        {"DWF", "DWARF", "OGR", nullptr, nullptr},
                                        {"KNI", "KNIGHT", "UNI", nullptr, nullptr},
                                        {"SOR", "SORC", "SORCERES", "SORCERESS", "MED"},
                                        {"JES", "JESTER", "HYE", nullptr, nullptr}};
    for (int c = 0; c < 8; ++c)
        for (const char* q : p[c]) {
            if (!q) continue;
            const size_t l = std::strlen(q);
            if (n.size() > l && n.compare(0, l, q) == 0 && (n[l] == '_' || (l >= 4 && std::isdigit(static_cast<unsigned char>(n[l]))))) return static_cast<int8_t>(c);
        }
    return kClassNone;
}
inline int8_t class_from_dir(std::string_view dir_lower) {
    static const char* const p[8][2] = {{"warrior", "/war"}, {"valkyrie", "/val"}, {"wizard", "/wiz"}, {"archer", "/arc"},
                                        {"dwarf", "/dwf"}, {"knight", "/kni"}, {"sorceress", "/sor"}, {"jester", "/jes"}};
    const size_t at = dir_lower.find("players");
    if (at == std::string_view::npos) return kClassNone;
    const std::string_view rest = dir_lower.substr(at + 7);
    for (int c = 0; c < 8; ++c) for (const char* q : p[c]) if (rest.find(q) != std::string_view::npos) return static_cast<int8_t>(c);
    return kClassNone;
}
inline int8_t slot_from(std::string_view name_upper, std::string_view dir_lower) {
    static const char* const d[4] = {"sfxred", "sfxblu", "sfxyel", "sfxgre"};
    for (int s = 0; s < 4; ++s) if (dir_lower.find(d[s]) != std::string_view::npos) return static_cast<int8_t>(s);
    static const char* const t[4][2] = {{"_RED", "RED"}, {"_BLU", "BLU"}, {"_YEL", "YEL"}, {"_GR", "GRN"}};
    for (int s = 0; s < 4; ++s) if (name_upper.find(t[s][0]) != std::string_view::npos) return static_cast<int8_t>(s);
    return -1;
}
// Case-insensitive full match of a glob (* any run, ? one character) against a model directory: "/players/war/sfx*".
inline bool glob_match(std::string_view pat, std::string_view s) {
    size_t p = 0, i = 0, star = std::string_view::npos, mark = 0;
    auto eq = [](char a, char b) { return std::tolower(static_cast<unsigned char>(a)) == std::tolower(static_cast<unsigned char>(b)); };
    while (i < s.size()) {
        if (p < pat.size() && (pat[p] == '?' || eq(pat[p], s[i]))) { ++p; ++i; }
        else if (p < pat.size() && pat[p] == '*') { star = p++; mark = i; }
        else if (star != std::string_view::npos) { p = star + 1; i = ++mark; }
        else return false;
    }
    while (p < pat.size() && pat[p] == '*') ++p;
    return p == pat.size();
}
// Effect-map tier text -> SpfxTier (case-insensitive; "a_throw" / "athrow" accepted), numbers kept.
inline uint8_t tier_from_text(std::string_view t) {
    const std::string l = lower(t);
    static const char* const n[kTierCount] = {"none", "a", "b", "c", "a_throw", "aura", "setup", "thrown", "final", "area", "shot",
                                              "shield", "trail", "pickup", "active", "impact"};
    for (uint8_t k = 0; k < kTierCount; ++k) if (l == n[k]) return k;
    if (l == "athrow" || l == "a-throw") return kTierAThrow;
    if (!l.empty() && std::isdigit(static_cast<unsigned char>(l[0]))) return static_cast<uint8_t>(std::clamp(std::atoi(l.c_str()), 0, 255));
    return kTierNone;
}
inline Element element_from_name(std::string_view n) {
    auto has = [&](const char* w) { return n.find(w) != std::string_view::npos; };
    if (has("ACID") || has("POISON") || has("VENOM") || has("TOXIC")) return Element::kAcid;
    if (has("ELEC") || has("LIGHTNING") || has("SHOCK") || has("BOLT") || has("ZAP")) return Element::kElectric;
    if (has("FIRE") || has("FLAME") || has("BURN") || has("LAVA") || has("FBALL") || has("EMBER")) return Element::kFire;
    if (has("ICE") || has("FROST") || has("FREEZE")) return Element::kIce;
    if (has("LIGHT") || has("HOLY") || has("STAR") || has("SUN")) return Element::kLight;
    if (has("BLOOD")) return Element::kBlood;
    return Element::kNone;
}
inline Category category_from_text(std::string_view s) {
    const std::string l = lower(s);
    static const char* const n[] = {"none", "turbo", "combo", "magic", "shot", "powerup", "impact", "death"};
    for (size_t i = 0; i < sizeof n / sizeof n[0]; ++i) if (l == n[i]) return static_cast<Category>(i);
    if (l == "power" || l == "power-up" || l == "power_up" || l == "pickup") return Category::kPowerUp;
    if (l == "weapon" || l == "shots") return Category::kShot;
    if (l == "hit" || l == "block") return Category::kImpact;
    return Category::kNone;
}
inline Element element_from_text(std::string_view s) {
    const std::string l = lower(s);
    static const char* const n[] = {"none", "fire", "electric", "light", "acid", "ice", "arcane", "nature", "earth", "steel", "venom", "cartoon", "blood"};
    for (size_t i = 0; i < sizeof n / sizeof n[0]; ++i) if (l == n[i]) return static_cast<Element>(i);
    if (l == "elec" || l == "lightning") return Element::kElectric;
    if (l == "holy") return Element::kLight;
    if (l == "poison") return Element::kVenom;
    return Element::kNone;
}

// ------------------------------------------------------------------------------------------------ built-in seed rules
// Used for every name the JSON map does not cover (or all names when the file is absent).
inline ClassResult seed_classify(std::string_view raw_name, std::string_view dir_lower) {
    ClassResult r;
    std::string n = upper(raw_name);
    while (!n.empty() && std::isdigit(static_cast<unsigned char>(n.back()))) n.pop_back();   // flip-book frame numbers
    const std::string_view s(n);
    if (const BossFxRule* b = boss_fx_find(s, dir_lower)) {       // boss attack art (11 bosses), before the generic name rules
        r.hit = true; r.category = b->category; r.element = b->element; r.cls = kClassNone; r.slot = -1;
        r.tier = b->tier; r.weight = b->weight; r.flags = b->flags | kClassFlagBoss; r.boss_part = b->part;
        r.entry = static_cast<uint16_t>(0x8000u | (100u + static_cast<uint16_t>(b - kBossFxRules)));
        return r;
    }
    auto starts = [&](const char* p) { return s.rfind(p, 0) == 0; };
    auto has = [&](const char* w) { return s.find(w) != std::string_view::npos; };
    auto set = [&](Category c, Element e, uint8_t w, uint16_t rule) { r.hit = true; r.category = c; r.element = e; r.weight = w; r.entry = static_cast<uint16_t>(0x8000u | rule); };
    const int8_t cls_name = class_from_name(s), cls_dir = class_from_dir(dir_lower);
    const int8_t cls = cls_name >= 0 ? cls_name : cls_dir;
    const Element named = element_from_name(s);
    const size_t us = s.find('_');
    const std::string_view after = us == std::string_view::npos ? std::string_view() : s.substr(us + 1);
    // ---- class art sets (players/<cls>/sfx<col>)
    if (cls_name >= 0 && (after.rfind("PWR", 0) == 0 || after.rfind("POWER", 0) == 0 || after.rfind("TA", 0) == 0)) {
        set(Category::kTurbo, class_element(cls), kW2, 1);
        // tier: PWRA / PWRB / PWRC, TA1..3 (the letter or digit after the stem)
        const size_t stem = after.rfind("PWR", 0) == 0 ? 3 : after.rfind("POWER", 0) == 0 ? 5 : 2;
        if (after.size() > stem) {
            const char t = after[stem];
            if (t >= 'A' && t <= 'C') r.tier = static_cast<uint8_t>(t - 'A' + 1);
        }
        if (stem == 2) {           // TA<n>: digit kept in the raw name (stripped above), read it there
            const std::string full = upper(raw_name);
            const size_t at = full.find("_TA");
            if (at != std::string::npos && at + 3 < full.size() && std::isdigit(static_cast<unsigned char>(full[at + 3]))) r.tier = static_cast<uint8_t>(std::clamp(full[at + 3] - '0', 1, 3));
        }
        if (r.tier == 2) r.weight = kW3;
        if (r.tier == 3) r.weight = kW4;
    } else if (cls_name >= 0 && after.rfind("COMBO", 0) == 0) {
        set(Category::kCombo, class_element(cls), kW3, 2);
        const std::string full = upper(raw_name);
        if ((cls == kWarrior || cls == kDwarf) && full.find("COMBO3") != std::string::npos) r.weight = kW4;
    } else if (starts("COMBO")) {                       // COMBO_SPH, COMBO_RED/BLU/YEL/GRN, COMBOXPWING, COMBO1LOFTE, ...
        set(Category::kCombo, named, kW3, 3);
    } else if (has("_THROW") || starts("WEAP_THROW")) {
        set(Category::kShot, named != Element::kNone ? named : class_element(cls), kW1, 4);
    } else if (starts("WEAP_HOLD")) {
        set(Category::kShot, named != Element::kNone ? named : class_element(cls), kW0, 5);
    } else if (starts("FAMILIAR")) {
        set(Category::kPowerUp, Element::kFire, has("SPIT") ? kW1 : kW0, 6);
    }
    // ---- shared weapon / magic set (/weapons)
    else if (starts("MP_")) {
        const Element e = has("FIRE") ? Element::kFire : has("ELEC") ? Element::kElectric : has("LIGHT") ? Element::kLight : has("ACID") ? Element::kAcid : named;
        set(Category::kMagic, e, kW3, 7);
        if (has("REVOLVE")) { r.weight = kW1; }          // the orbiting light orbs: small moving lights
    } else if (starts("MS_")) {
        const Element e = has("FIRE") ? Element::kFire : has("ELEC") ? Element::kElectric : has("LIGHT") ? Element::kLight : has("ACID") ? Element::kAcid : named;
        // MS_<col>NS_SHIEL: the Turbo+Magic ring (magic flag 2) on the caster, about 70 frames, weight W2 by what it draws
        if (has("SHIEL")) { set(Category::kMagic, e, kW2, 8); r.tier = kTierShield; }
        else { set(Category::kMagic, e, kW1, 9); }        // thrown magic shot
    } else if (starts("POT_") || starts("POTION")) {
        const Element e = has("FIRE") ? Element::kFire : has("ELEC") ? Element::kElectric : has("LIGHT") ? Element::kLight : has("ACID") ? Element::kAcid : named;
        if (has("_TW")) { set(Category::kMagic, e, kW1, 10); }        // trail of a thrown potion
        else if (has("_EFX") || has("_FX")) { set(Category::kMagic, e, kW3, 11); }   // impact / area of a magic shot
        else { set(Category::kPowerUp, e, kW0, 12); }
    } else if (starts("MAGICFX") || starts("MAGIC_FX") || starts("MAGIC_ATTS")) {
        set(Category::kMagic, named, kW3, 13);
    } else if (has("BREATHE")) {                       // BREATHE*, BOSS_BREATHE, HEAD_BREATHEF/E/A (the letter after BREATHE)
        Element e = Element::kNone;
        const size_t at = s.find("BREATHE") + 7;
        const char t = at < s.size() ? s[at] : 'F';
        e = t == 'E' ? Element::kElectric : t == 'A' ? Element::kAcid : t == 'F' ? Element::kFire : named;
        if (e == Element::kNone) e = Element::kFire;
        set(Category::kShot, e, kW2, 14);
    } else if (starts("BOSSG_")) {
        set(Category::kShot, has("ACID") ? Element::kAcid : Element::kElectric, kW2, 15);
    } else if (starts("SUPERARROW") || starts("SUPERXBOW") || starts("SUPER_ARC")) {
        set(Category::kShot, Element::kLight, kW2, 16);
    } else if (starts("HAMMER_HD")) {
        set(Category::kShot, Element::kEarth, kW2, 17);
    } else if (starts("STREAK")) {
        set(Category::kShot, Element::kNone, kW1, 18);
    } else if (starts("PHOENIX")) {
        set(Category::kPowerUp, Element::kFire, has("FBALL") ? kW1 : kW0, 19);
    } else if (has("SHLD_ACTIVE")) {                   // SHLD_ACTIVE, L_SHLD_ACTIVE (lightning), FW_SHLD_ACTIVE (fire wall)
        set(Category::kPowerUp, starts("L_") ? Element::kElectric : Element::kFire, kW0, 20);
    } else if (starts("TURBO_GLOW")) {
        set(Category::kTurbo, class_element(cls), kW0, 21);
    } else if (starts("TRBO_")) {
        set(Category::kTurbo, Element::kNone, kW0, 22);
        r.flags |= kClassFlagHud;
    }
    // ---- deaths, hits, block (§4F)
    else if (starts("DEATHFIRE") || starts("FIREDIE")) set(Category::kDeath, Element::kFire, kW2, 23);
    else if (starts("DEATHELEC") || starts("ELECDIE")) set(Category::kDeath, Element::kElectric, kW2, 24);
    else if (starts("DEATHACID") || starts("ACIDDIE")) set(Category::kDeath, Element::kAcid, kW2, 25);
    else if (starts("DEATHMAGIC") || starts("LIGHTDIE") || starts("DEATHLIGHT")) set(Category::kDeath, Element::kLight, kW2, 26);
    else if (starts("BLOODHIT")) { set(Category::kImpact, Element::kBlood, kW1, 27); r.flags |= kClassFlagNoLight; }
    else if (starts("BLOCKFX")) set(Category::kImpact, Element::kSteel, kW1, 28);
    else if (starts("SPARKS") || starts("HITSPARK")) set(Category::kImpact, Element::kSteel, kW1, 29);
    else if (starts("EXPLOSION")) set(Category::kImpact, Element::kFire, kW3, 30);
    else if (starts("EXPSMALL")) set(Category::kImpact, Element::kFire, kW2, 30);
    // pick-up icons in /powerups, /powerups2 (breath, phoenix, potion icons on the floor): W0 power-up glints, not attacks
    if (r.hit && dir_lower.find("/powerups") != std::string_view::npos) { r.category = Category::kPowerUp; r.weight = kW0; }
    if (r.hit) {
        r.cls = (r.category == Category::kTurbo || r.category == Category::kCombo || r.category == Category::kShot) ? cls : cls_dir;
        r.slot = slot_from(s, dir_lower);
        if (r.element == Element::kNone) r.element = cls >= 0 ? class_element(cls) : Element::kLight;
    }
    return r;
}

// ------------------------------------------------------------------------------------------------ JSON effect map
namespace json {
struct Value {
    enum Type : uint8_t { kNull, kBool, kNumber, kString, kArray, kObject } type = kNull;
    bool b = false; double num = 0; std::string str;
    std::vector<Value> arr;
    std::vector<std::pair<std::string, Value>> obj;
    const Value* get(const char* key) const { for (const auto& kv : obj) if (kv.first == key) return &kv.second; return nullptr; }
};
struct Parser {
    const char* p; const char* end; bool ok = true;
    void ws() { while (p < end && (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r')) ++p; }
    bool lit(const char* s) { const size_t l = std::strlen(s); if (static_cast<size_t>(end - p) >= l && std::memcmp(p, s, l) == 0) { p += l; return true; } return false; }
    std::string string() {
        std::string out;
        if (p >= end || *p != '"') { ok = false; return out; }
        ++p;
        while (p < end && *p != '"') {
            if (*p == '\\' && p + 1 < end) {
                ++p;
                switch (*p) { case 'n': out += '\n'; break; case 't': out += '\t'; break; case 'u': out += '?'; p += std::min<ptrdiff_t>(4, end - p - 1); break; default: out += *p; }
                ++p;
            } else out += *p++;
        }
        if (p < end) ++p; else ok = false;
        return out;
    }
    Value value(int depth = 0) {
        Value v;
        ws();
        if (p >= end || depth > 32) { ok = false; return v; }
        if (*p == '{') {
            v.type = Value::kObject; ++p; ws();
            if (p < end && *p == '}') { ++p; return v; }
            while (ok && p < end) {
                ws(); std::string k = string(); ws();
                if (p >= end || *p != ':') { ok = false; break; }
                ++p;
                v.obj.emplace_back(std::move(k), value(depth + 1));
                ws();
                if (p < end && *p == ',') { ++p; continue; }
                if (p < end && *p == '}') { ++p; break; }
                ok = false;
            }
        } else if (*p == '[') {
            v.type = Value::kArray; ++p; ws();
            if (p < end && *p == ']') { ++p; return v; }
            while (ok && p < end) {
                v.arr.push_back(value(depth + 1));
                ws();
                if (p < end && *p == ',') { ++p; continue; }
                if (p < end && *p == ']') { ++p; break; }
                ok = false;
            }
        } else if (*p == '"') { v.type = Value::kString; v.str = string(); }
        else if (lit("true")) { v.type = Value::kBool; v.b = true; }
        else if (lit("false")) { v.type = Value::kBool; }
        else if (lit("null")) {}
        else {
            char* stop = nullptr;
            v.num = std::strtod(p, &stop);
            if (stop == p) { ok = false; return v; }
            v.type = Value::kNumber; p = stop;
        }
        return v;
    }
};
} // namespace json

class EffectMap {
public:
    static constexpr size_t kMaxTriggers = 64;
    // Loads the first readable file of `paths`. Returns the number of entries (0: absent or invalid, the seed rules apply).
    size_t load(const std::vector<std::string>& paths, std::string* status = nullptr) {
        entries_.clear(); has_cond_ = false;
        index_dirty_ = true;
        triggers_.clear();
        parts_.clear();
        for (const std::string& path : paths) {
            std::ifstream in(path, std::ios::binary);
            if (!in) continue;
            std::stringstream ss; ss << in.rdbuf();
            const std::string text = ss.str();
            json::Parser ps{text.data(), text.data() + text.size()};
            json::Value root = ps.value();
            if (!ps.ok || root.type != json::Value::kObject) { if (status) *status = "effect map " + path + ": parse error"; continue; }
            const json::Value* list = root.get("entries");
            if (!list || list->type != json::Value::kArray) { if (status) *status = "effect map " + path + ": no entries"; continue; }
            for (const json::Value& e : list->arr) add(e);
            source_ = path;
            const size_t base = entries_.size();
            // overlays: <map folder>/map/*.json in name order, same schema; an entry with the same match / name / dir replaces
            // the earlier one in place, any other entry is appended (category agents tune through these files only)
            const size_t overlays = load_overlays(std::filesystem::path(path).parent_path() / "map");
            if (status) *status = "effect map " + path + " (" + std::to_string(base) + " entries, " + std::to_string(overlays) + " overlay files, " +
                                  std::to_string(entries_.size()) + " in all)";
            return entries_.size();
        }
        if (status && status->empty()) *status = "effect map: not found, built-in seed rules";
        return 0;
    }
    // Applies every *.json of `dir` in name order (also usable alone, e.g. by tests). Returns the number of files applied.
    size_t load_overlays(const std::filesystem::path& dir) {
        std::error_code ec;
        std::vector<std::filesystem::path> files;
        for (const auto& de : std::filesystem::directory_iterator(dir, ec))
            if (de.is_regular_file(ec) && lower(de.path().extension().string()) == ".json") files.push_back(de.path());
        std::sort(files.begin(), files.end(), [](const auto& a, const auto& b) { return a.filename().string() < b.filename().string(); });
        size_t n = 0;
        for (const auto& f : files) {
            std::ifstream in(f, std::ios::binary);
            if (!in) continue;
            std::stringstream ss; ss << in.rdbuf();
            const std::string text = ss.str();
            json::Parser ps{text.data(), text.data() + text.size()};
            json::Value root = ps.value();
            const json::Value* list = ps.ok && root.type == json::Value::kObject ? root.get("entries") : nullptr;
            if (!list || list->type != json::Value::kArray) { std::fprintf(stderr, "spfx: effect map overlay %s: not a valid map, skipped\n", f.string().c_str()); continue; }
            for (const json::Value& e : list->arr) add(e, true);
            ++n;
        }
        return n;
    }
    size_t size() const { return entries_.size(); }
    const std::vector<TriggerRule>& triggers() const { return triggers_; }
    // Name of a part code of the loaded map ("prop", "blast_flipbook", "turbo_magic_ring", ...); "" = none / seed.
    const std::string& part_name(uint8_t code) const { static const std::string none; return code && code <= parts_.size() ? parts_[code - 1] : none; }
    const std::string& source() const { return source_; }

    ClassResult classify(std::string_view name, std::string_view dir) const {
        const std::string n = upper(name), d = lower(dir);
        // (fxperf) the first entry in map order that matches, found without testing every entry: exact names come from a
        // hash index, the directory globs once per directory (a model's names share one), and prefix / regex entries are
        // tried only below the best exact match. Same result as the plain scan over entries_ in order.
        if (index_dirty_) build_index();
        const std::vector<uint8_t>& ok = dir_mask(d);
        size_t best = entries_.size();
        if (const auto it = exact_.find(n); it != exact_.end())
            for (const uint32_t i : it->second) if (ok[i] && !entries_[i].has_cond) { best = i; break; }
        for (const uint32_t i : others_) {
            if (i >= best) break;
            if (!ok[i] || entries_[i].has_cond) continue;
            const Entry& e = entries_[i];
            const bool m = e.kind == 1 ? n.rfind(e.name, 0) == 0 : (e.re && std::regex_search(n, *e.re));
            if (m) { best = i; break; }
        }
        ClassResult r;
        if (best < entries_.size()) {
            const size_t i = best;
            const Entry& e = entries_[i];
            r = e.result;
            r.hit = !(r.flags & kClassFlagIgnore);
            r.entry = static_cast<uint16_t>(i + 1);
            if (e.cls_auto) { const int8_t c = class_from_name(n); r.cls = c >= 0 ? c : class_from_dir(d); }
            if (r.element == Element::kNone) { r.element = element_from_name(n); if (r.element == Element::kNone) r.element = class_element(r.cls); }
            r.slot = slot_from(n, d);
        } else {
            r = seed_classify(name, d);
            if (r.boss_part) r.part = part_code(r.boss_part);
        }
        // (fxcore5) conditional alternatives (power shots): only when the base matched and the map has any
        if (r.hit && has_cond_)
            for (uint32_t i = 0; i < entries_.size() && r.alt_n < 6; ++i) {
                const Entry& e = entries_[i];
                if (!e.has_cond || !ok[i]) continue;
                const bool m = e.kind == 0 ? n == e.name : e.kind == 1 ? n.rfind(e.name, 0) == 0 : (e.re && std::regex_search(n, *e.re));
                if (m) r.alt_entry[r.alt_n++] = static_cast<uint16_t>(i + 1);
            }
        return r;
    }
    // (fxcore5) a conditional alternative (ClassResult::alt_entry): its flag test, and its result over the base result
    // (class / element / slot of the base when the alternative leaves them automatic)
    const FlagTest& alt_cond(uint16_t entry) const { static const FlagTest none; return entry && entry <= entries_.size() ? entries_[entry - 1].cond : none; }
    ClassResult alt_result(uint16_t entry, const ClassResult& base) const {
        if (!entry || entry > entries_.size()) return base;
        const Entry& e = entries_[entry - 1];
        ClassResult r = e.result;
        r.hit = !(r.flags & kClassFlagIgnore);
        r.entry = entry;
        if (e.cls_auto) r.cls = base.cls;
        if (r.element == Element::kNone) r.element = base.element;
        r.slot = base.slot;
        r.alt_n = 0;
        return r;
    }
private:
    // (fxperf) classify() indexes, rebuilt after any change of entries_
    mutable bool index_dirty_ = true;
    mutable std::unordered_map<std::string, std::vector<uint32_t>> exact_;   // exact name -> entry indices, ascending
    mutable std::vector<uint32_t> others_;                                    // prefix and regex entries, ascending
    mutable std::unordered_map<std::string, std::vector<uint8_t>> dir_ok_;   // lower-case dir -> entry dir glob matches it
    void build_index() const {
        exact_.clear(); others_.clear(); dir_ok_.clear();
        for (size_t i = 0; i < entries_.size(); ++i) {
            if (entries_[i].kind == 0) exact_[entries_[i].name].push_back(static_cast<uint32_t>(i));
            else others_.push_back(static_cast<uint32_t>(i));
        }
        index_dirty_ = false;
    }
    const std::vector<uint8_t>& dir_mask(const std::string& d) const {
        auto it = dir_ok_.find(d);
        if (it != dir_ok_.end()) return it->second;
        std::vector<uint8_t> ok(entries_.size());
        for (size_t i = 0; i < entries_.size(); ++i) ok[i] = entries_[i].dir.empty() || glob_match(entries_[i].dir, d);
        return dir_ok_.emplace(d, std::move(ok)).first->second;
    }
public:

private:
    struct Entry {
        uint8_t kind = 0;   // 0 exact, 1 prefix, 2 regex
        std::string name, dir;
        std::shared_ptr<std::regex> re;
        bool cls_auto = true;
        ClassResult result;
        bool has_cond = false;   // (fxcore5) "while_flag" / "while_power" / "while_weapon": a conditional alternative
        FlagTest cond;
    };
    void add(const json::Value& v, bool overlay = false) {
        if (v.type != json::Value::kObject) return;
        Entry e;
        auto str = [&](const char* k) -> std::string { const json::Value* x = v.get(k); return x && x->type == json::Value::kString ? x->str : std::string(); };
        auto num = [&](const char* k, double dflt) -> double { const json::Value* x = v.get(k); return x && x->type == json::Value::kNumber ? x->num : dflt; };
        const std::string match = lower(str("match"));
        e.kind = match == "prefix" ? 1 : match == "regex" ? 2 : 0;
        e.name = upper(str("name"));
        e.dir = lower(str("dir"));
        if (const json::Value* t = v.get("trigger"); t && t->type == json::Value::kObject) { add_trigger(v, *t, overlay); return; }
        if (e.name.empty()) return;
        if (e.kind == 2) {
            try { e.re = std::make_shared<std::regex>(e.name, std::regex::ECMAScript | std::regex::icase | std::regex::optimize); }
            catch (const std::exception&) { return; }
        }
        e.result.category = category_from_text(str("category"));
        e.result.element = element_from_text(str("element"));
        const double c = num("class", -2);
        e.cls_auto = c < -1.5;
        e.result.cls = e.cls_auto ? kClassNone : static_cast<int8_t>(std::clamp(c, -1.0, 7.0));
        // tier: one distinct SpfxTier per schema value; part: every distinct string gets its own code (part_name())
        if (const json::Value* x = v.get("tier")) {
            if (x->type == json::Value::kNumber) e.result.tier = static_cast<uint8_t>(std::clamp(x->num, 0.0, 255.0));
            else if (x->type == json::Value::kString) e.result.tier = tier_from_text(x->str);
        }
        if (const json::Value* x = v.get("part")) {
            if (x->type == json::Value::kNumber) e.result.part = static_cast<uint8_t>(std::clamp(x->num, 0.0, 255.0));
            else if (x->type == json::Value::kString && !x->str.empty() && lower(x->str) != "none") e.result.part = part_code(lower(x->str));
        }
        e.result.weight = static_cast<uint8_t>(std::clamp(num("weight", 0), 0.0, 4.0));
        if (const json::Value* a = v.get("actions"); a && a->type == json::Value::kArray)
            for (const json::Value& x : a->arr) {
                int id = -1;
                if (x.type == json::Value::kNumber) id = static_cast<int>(x.num);
                else if (x.type == json::Value::kString) id = static_cast<int>(std::strtol(x.str.c_str(), nullptr, 0));
                if (id >= 0 && id < 128) e.result.actions_mask[id >> 5] |= 1u << (id & 31);
            }
        if (const json::Value* fl = v.get("flags"); fl && fl->type == json::Value::kArray)
            for (const json::Value& x : fl->arr) {
                if (x.type != json::Value::kString) continue;
                const std::string f = lower(x.str);
                if (f == "no_light") e.result.flags |= kClassFlagNoLight;
                else if (f == "no_emissive") e.result.flags |= kClassFlagNoEmissive;
                else if (f == "hud") e.result.flags |= kClassFlagHud;
                else if (f == "ignore") e.result.flags |= kClassFlagIgnore;
            }
        if (const std::string cx = lower(str("context")); !cx.empty())
            e.result.context = cx == "owner_action" ? kContextOwnerAction : cx == "owner_combo" ? kContextOwnerCombo : cx == "owner_turbo" ? kContextOwnerTurbo : kContextNone;
        if (const json::Value* x = v.get("context_tier"); x && x->type == json::Value::kString) e.result.context_tier = tier_from_text(x->str);
        if (const json::Value* x = v.get("context_part"); x && x->type == json::Value::kString) e.result.context_part = lower(x->str) == "none" ? 0 : part_code(lower(x->str));
        // (fxcore5) power-shot condition on the owner's flag words: "while_flag" {word, mask, none, all}, or the shorthands
        // "while_power" (+0xF4 bits) / "while_weapon" (+0xFC bits). Such an entry is never a plain match; it replaces the
        // matched entry of the same name while its owner's test holds.
        if (const json::Value* w = v.get("while_flag")) { e.cond = flag_test(*w); e.has_cond = e.cond.mask != 0; }
        else if (const json::Value* w2 = v.get("while_power")) { e.cond.word = kWordF4; e.cond.mask = bits_of(*w2); e.has_cond = e.cond.mask != 0; }
        else if (const json::Value* w3 = v.get("while_weapon")) { e.cond.word = kWordFC; e.cond.mask = bits_of(*w3); e.has_cond = e.cond.mask != 0; }
        if (e.has_cond) has_cond_ = true;
        index_dirty_ = true;
        if (overlay)
            for (Entry& old : entries_)
                if (old.kind == e.kind && old.name == e.name && old.dir == e.dir && old.has_cond == e.has_cond &&
                    (!e.has_cond || (old.cond.word == e.cond.word && old.cond.mask == e.cond.mask && old.cond.none == e.cond.none))) { old = std::move(e); return; }
        entries_.push_back(std::move(e));
    }
public:
    // Code of a part name of the loaded map (0 when the map has no such part).
    uint8_t find_part(std::string_view p) const {
        const std::string l = lower(p);
        for (size_t i = 0; i < parts_.size(); ++i) if (parts_[i] == l) return static_cast<uint8_t>(i + 1);
        return 0;
    }
private:
    static void action_set(const json::Value& x, uint32_t out[4]) {
        auto one = [&](const json::Value& y) {
            int id = -1;
            if (y.type == json::Value::kNumber) id = static_cast<int>(y.num);
            else if (y.type == json::Value::kString) id = static_cast<int>(std::strtol(y.str.c_str(), nullptr, 0));
            if (id >= 0 && id < 128) out[id >> 5] |= 1u << (id & 31);
        };
        if (x.type == json::Value::kArray) for (const json::Value& y : x.arr) one(y);
        else one(x);
    }
    static uint32_t bits_of(const json::Value& x) {
        if (x.type == json::Value::kNumber) return static_cast<uint32_t>(x.num);
        if (x.type == json::Value::kString) return static_cast<uint32_t>(std::strtoul(x.str.c_str(), nullptr, 0));
        return 0;
    }
    // {"word":"f8","mask":"0x10000","none":"0x100000","all":false}
    static FlagTest flag_test(const json::Value& x) {
        FlagTest f;
        if (x.type != json::Value::kObject) return f;
        if (const json::Value* w = x.get("word"); w && w->type == json::Value::kString) {
            const std::string s = lower(w->str);
            f.word = s == "f4" || s == "0xf4" ? kWordF4 : s == "f8" || s == "0xf8" ? kWordF8 : kWordFC;
        }
        if (const json::Value* m = x.get("mask")) f.mask = bits_of(*m);
        if (const json::Value* n = x.get("none")) f.none = bits_of(*n);
        if (const json::Value* a = x.get("all"); a && a->type == json::Value::kBool) f.all = a->b;
        return f;
    }
    void add_trigger(const json::Value& v, const json::Value& t, bool overlay) {
        TriggerRule r;
        auto str = [&](const char* k) -> std::string { const json::Value* x = v.get(k); return x && x->type == json::Value::kString ? x->str : std::string(); };
        auto num = [&](const char* k, float& out) { const json::Value* x = v.get(k); if (x && x->type == json::Value::kNumber) out = static_cast<float>(x->num); };
        if (const json::Value* x = t.get("action_enter")) { r.kind = kTrigActionEnter; action_set(*x, r.actions); }
        else if (const json::Value* x2 = t.get("action_exit")) { r.kind = kTrigActionExit; action_set(*x2, r.actions); }
        else if (const json::Value* x3 = t.get("rage_cross"); x3 && x3->type == json::Value::kNumber) { r.kind = kTrigRageCross; r.rage = static_cast<float>(x3->num); }
        else if (const json::Value* xa = t.get("rage_above"); xa && xa->type == json::Value::kNumber) { r.kind = kTrigRageAbove; r.rage = static_cast<float>(xa->num); r.level = true; }
        else if (const json::Value* x4 = t.get("power_rise")) { r.kind = kTrigPowerRise; r.mask = bits_of(*x4); }
        else if (const json::Value* x5 = t.get("weapon_rise")) { r.kind = kTrigWeaponRise; r.mask = bits_of(*x5); }
        else if (const json::Value* x6 = t.get("power_kind")) { r.kind = kTrigPowerKind; r.power_kind = static_cast<int32_t>(bits_of(*x6)); }
        else if (const json::Value* x7 = t.get("bounce")) { r.kind = kTrigBounce; if (x7->type == json::Value::kNumber) r.bounce_speed = static_cast<float>(x7->num); }
        else if (const json::Value* f1 = t.get("flag_rise")) { r.kind = kTrigFlagRise; r.flag = flag_test(*f1); }
        else if (const json::Value* f2 = t.get("flag_fall")) { r.kind = kTrigFlagFall; r.flag = flag_test(*f2); }
        else if (const json::Value* f3 = t.get("flag_active")) { r.kind = kTrigFlagActive; r.flag = flag_test(*f3); r.level = true; }
        else if (const json::Value* p1 = t.get("power_active")) { r.kind = kTrigPowerActive; r.power_kind = static_cast<int32_t>(bits_of(*p1)); r.level = true; }
        else if (const json::Value* c1 = t.get("counter_rise"); c1 && c1->type == json::Value::kString) {
            const std::string c = lower(c1->str);
            r.kind = kTrigCounterRise; r.counter = c == "potions" || c == "potion" ? kCounterPotions : kCounterGold;
        }
        else if (t.get("item_collected")) { r.kind = kTrigItemCollected; }
        else if (t.get("hit_taken")) { r.kind = kTrigHitTaken; }
        if (const json::Value* w = t.get("while_flag")) { r.while_flag = flag_test(*w); r.has_while = r.while_flag.mask != 0; }
        if (((r.kind == kTrigFlagRise || r.kind == kTrigFlagFall || r.kind == kTrigFlagActive) && !r.flag.mask) || (r.kind == kTrigPowerActive && !r.power_kind)) r.kind = 0;
        if (!r.kind || ((r.kind == kTrigPowerRise || r.kind == kTrigWeaponRise) && !r.mask) ||
            ((r.kind == kTrigActionEnter || r.kind == kTrigActionExit) && !(r.actions[0] | r.actions[1] | r.actions[2] | r.actions[3]))) {
            std::fprintf(stderr, "spfx: effect map trigger without a known trigger kind or action, skipped\n");
            return;
        }
        if (const json::Value* x = t.get("during")) action_set(*x, r.during);
        r.id = str("id");
        r.category = category_from_text(str("category"));
        const std::string el = lower(str("element"));
        r.element_owner = el.empty() || el == "owner" || el == "<owner element>";
        if (!r.element_owner) r.element = element_from_text(el);
        if (const json::Value* x = v.get("class")) {
            if (x->type == json::Value::kNumber) r.cls = static_cast<int8_t>(std::clamp(x->num, -2.0, 7.0));
            else if (x->type == json::Value::kString && x->str != "*" && !x->str.empty()) {
                r.cls = class_from_name(upper(x->str) + "_");
                if (r.cls < 0) std::fprintf(stderr, "spfx: effect map trigger: unknown class \"%s\" (war val wiz arc dwf kni sor jes or \"*\"), it matches no hero\n", x->str.c_str());
            }
        }
        if (const json::Value* x = v.get("tier")) {
            if (x->type == json::Value::kNumber) r.tier = static_cast<uint8_t>(std::clamp(x->num, 0.0, 255.0));
            else if (x->type == json::Value::kString) r.tier = tier_from_text(x->str);
        }
        if (const std::string pt = lower(str("part")); !pt.empty() && pt != "none") r.part = part_code(pt);
        float w = 2.0f; num("weight", w); r.weight = static_cast<uint8_t>(std::clamp(std::isfinite(w) ? w : 2.0f, 0.0f, 4.0f));
        const std::string an = lower(str("anchor"));
        r.anchor = an == "hero_centre" || an == "hero_center" ? kAnchorHeroCentre : an == "partner_centre" || an == "partner_center" ? kAnchorPartnerCentre
                 : an == "partner_feet" ? kAnchorPartnerFeet : an == "item" ? kAnchorItem : kAnchorHeroFeet;
        if (const json::Value* x = v.get("follow"); x && x->type == json::Value::kBool) r.follow = x->b;
        num("life", r.life); num("radius", r.radius); num("cooldown", r.cooldown);
        r.life = std::isfinite(r.life) ? std::clamp(r.life, 0.05f, 5.0f) : 0.4f;
        r.radius = std::isfinite(r.radius) ? std::clamp(r.radius, 0.0f, 8.0f) : 0.0f;
        r.cooldown = std::isfinite(r.cooldown) ? std::clamp(r.cooldown, 0.0f, 30.0f) : 0.0f;
        r.bounce_speed = std::isfinite(r.bounce_speed) ? std::clamp(r.bounce_speed, 0.1f, 100.0f) : 2.0f;
        if (const json::Value* fl = v.get("flags"); fl && fl->type == json::Value::kArray)
            for (const json::Value& x : fl->arr) if (x.type == json::Value::kString && lower(x.str) == "no_light") r.flags |= kClassFlagNoLight;
        if (overlay && !r.id.empty())
            for (TriggerRule& old : triggers_) if (old.id == r.id) { old = std::move(r); return; }
        if (triggers_.size() < kMaxTriggers) triggers_.push_back(std::move(r));
    }
    uint8_t part_code(const std::string& p) const {
        for (size_t i = 0; i < parts_.size(); ++i) if (parts_[i] == p) return static_cast<uint8_t>(i + 1);
        if (parts_.size() >= 250) return 255;
        parts_.push_back(p);
        return static_cast<uint8_t>(parts_.size());
    }
    std::vector<Entry> entries_;
    bool has_cond_ = false;   // (fxcore5) any conditional name entry
    std::vector<TriggerRule> triggers_;
    mutable std::vector<std::string> parts_;   // mutable: classify() interns the built-in boss rules' recipe parts
    std::string source_;
};

// Weight and category the running action of a hero gives the effects its art sets draw (§6.1). 0xFF: no special action.
inline uint8_t action_weight(int32_t action, Category* category) {
    Category c = Category::kNone;
    uint8_t w = 0xFF;
    if (action >= 0x3D && action <= 0x44) { c = Category::kTurbo; w = kW2; }          // turbo A (low / close / med / throw; 0x40 / 0x42 / 0x44 the release "R" actions)
    else if (action == 0x45) { c = Category::kTurbo; w = kW3; }                       // turbo B
    else if (action == 0x46) { c = Category::kTurbo; w = kW4; }                       // turbo C (full gauge)
    else if (action >= 0x47 && action <= 0x49) { c = Category::kCombo; w = kW3; }     // COMBOACT1..3
    else if (action == 0x71 || action == 0x77) { c = Category::kCombo; w = kW4; }     // COMBOWAR3 / COMBODWF3
    else if (action >= 0x6F && action <= 0x7A) { c = Category::kCombo; w = kW3; }     // class combos
    else if (action == 0x5C || action == 0x5D) { c = Category::kMagic; w = kW3; }     // MAGICS / MAGICR area blast
    else if (action == 0x5E || action == 0x5F) { c = Category::kMagic; w = kW1; }     // THROWPOTION (W3 at impact: art entry)
    else if (action >= 0x50 && action <= 0x52) { c = Category::kShot; w = kW2; }      // super shot
    else if (action >= 0x53 && action <= 0x5A) { c = Category::kShot; w = kW2; }      // breath, hammer, boss gauntlets
    else if (action >= 0x4A && action <= 0x4F) { c = Category::kShot; w = kW1; }      // ranged shots
    else if (action >= 0x14 && action <= 0x16) { c = Category::kShot; w = kW2; }      // grab-kill
    if (category) *category = c;
    return w;
}

} // namespace gdl::spfx
