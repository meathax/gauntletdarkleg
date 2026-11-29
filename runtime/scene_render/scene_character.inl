// Member definitions of SceneRenderer::Impl (included inside the struct): next-gen character shading
// (docs/NEXTGEN_OPTIONS_characters.md, option `character_shading`, environment GDL_SCENE_CHARACTER_SHADING).
//
//   character_level      0 off, 1 enhanced, 2 ultra (decided at renderer creation: it selects a shader variant)
//   character_shader_source()  the scene shader text; with the option on the HLSL below is spliced in front of shade_pixel
//                        and GDL_CHARACTER_SHADING is defined. Off: exactly kSceneShader (byte-identical pictures).
//   character_begin_frame() / character_flags()  which object draws are characters: heroes (player records), creatures
//                        (creature records) and the boss of a boss fight (G_BOSS_FIGHT record) found through their
//                        scene-graph ancestry, plus other dynamically lit opaque meshes outside the world model (summoned or
//                        unlisted actors). The flags ride in the top byte of
//                        DrawCB::rtpad[0] (bits 24..31; the low 24 bits are the impact flash colour), so the constant
//                        buffer layout does not change.
//
// Material classes are found per texel at run time from the player's own texture (hue / saturation / value, local contrast
// and stroke direction of the painted texels): nothing is precomputed and nothing derived from the game's data ships.

    static constexpr uint32_t kCharFlag = 1u << 24, kCharUltra = 1u << 25, kCharHero = 1u << 26, kCharBoss = 1u << 27;
    static constexpr uint32_t kCharPlayerBase = 0x8021E3F0u, kCharPlayerSize = 0x964u;
    static constexpr uint32_t kCharCreatures = 0x80220BB0u, kCharCreatureCount = 0x8021CD28u, kCharCreatureSize = 0x368u;
    static constexpr uint32_t kCharBossFight = 0x8021D168u;      // G_BOSS_FIGHT (scene_emitters.inl): boss record or 0
    static constexpr uint32_t kCharWorldModel = 9;      // the level's world (tools/materials/profiles.py: model 9)
    static constexpr uint32_t kCharLevelType = 0x8021D16Cu;      // current level type: 0x1E..0x28 = the boss levels (docs/game_state_map.md)
    // Identity priors ride in bits 28..30 of the character flags (bit 31: a class map is bound to t1). 0 = none.
    static constexpr uint32_t kCharPriorShift = 28, kCharMapBit = 1u << 31;
    enum : uint32_t { kPriorNone = 0, kPriorBlueSkin = 1, kPriorStone = 2, kPriorFur = 3, kPriorHide = 4, kPriorGhost = 5, kPriorBone = 6, kPriorPaleSkin = 7 };

    int character_level = opt.exact565 ? 0 : choice_level(opt.character_shading, std::getenv("GDL_SCENE_CHARACTER_SHADING"),
                                                          {"off", "enhanced", "ultra"});
    const bool character_log = std::getenv("GDL_SCENE_CHARACTER_LOG") != nullptr;
    std::vector<std::pair<uint32_t, uint32_t>> character_roots;      // (scene node, kCharHero or 0), sorted by node
    uint32_t character_counts[3] = {};                                // draws flagged this frame: actor, other lit, total objects
    uint32_t character_boss_prior = 0;                                // identity prior of the boss of this frame's boss fight
    uint32_t character_boss_model = 0;                                // object model id of the boss parts seen under its skeleton root (0 = none yet)

    // Class maps (scene_char_classify.h): one per (texture, identity prior), built when a character draw first uses the texture
    // and kept until the texture cache is flushed. The map is a small texture of its own, bound to t1 of the draw (character
    // draws have no light map); the draw's flags tell the shader (kCharMapBit). 0 = no map: the shader keeps its texel rules.
    std::unordered_map<uint64_t, uint32_t> character_maps;
    uint32_t char_map_srv = 0;                                        // t1 of the draw being submitted (submit())
    uint32_t character_class_map(const Tex& t, DrawCB& cb) {
        if (!t.chr_texels || t.chr_hash == 0) return 0;
        const uint32_t prior = (cb.rtpad[0] >> kCharPriorShift) & 7u;
        const uint64_t key = t.chr_hash ^ (static_cast<uint64_t>(prior + 1) * 0x9E3779B97F4A7C15ull) ^ (t.clamp_s ? 0x1000000ull : 0ull) ^ (t.clamp_t ? 0x2000000ull : 0ull);
        uint32_t srv;
        const auto it = character_maps.find(key);
        if (it != character_maps.end()) srv = it->second;
        else {
            charclass::Params params;
            params.clamp_s = t.clamp_s; params.clamp_t = t.clamp_t; params.prior = prior;
            std::vector<uint8_t> map;
            charclass::classify(t.chr_texels->data(), t.w, t.h, params, map);
            srv = 0;
            if (next_srv < kSrvTextureEnd) {
                const uint32_t mode = (t.clamp_s ? 0x40u : 0u) | (t.clamp_t ? 0x80u : 0u);
                const auto prepared = prepare(map.data(), t.w, t.h, mode, false);
                const Tex m = install(*prepared, mode);
                if (m.valid) srv = m.srv;
            }
            character_maps.emplace(key, srv);
        }
        if (srv) cb.rtpad[0] |= kCharMapBit;
        return srv;
    }

    std::string character_shader_source() const {
        std::string source = kSceneShader;
        if (const char* f = std::getenv("GDL_SCENE_SHADER_FILE")) {      // dev switch: the shader text from a file (no rebuild per shader edit)
            std::ifstream in(f, std::ios::binary);
            if (in) source.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
        }
        if (!character_level) return source;
        static const char* const anchor = "PsOut shade_pixel(VsOut i, out float3 base) {";
        const size_t at = source.find(anchor);
        if (at == std::string::npos) throw std::runtime_error("character shading: shade_pixel anchor not found in the scene shader");
        source.insert(at, kCharacterHlsl);
        if (std::getenv("GDL_SCENE_CHARACTER_DEBUG")) source.insert(at, std::string("#define GDL_CHARACTER_DEBUG ") + std::getenv("GDL_SCENE_CHARACTER_DEBUG") + "\n");   // class view
        return source;
    }

    // Identity priors from the game's own records (nothing is read from a file): the boss of a boss level, a creature's type.
    static uint32_t character_boss_prior_of(uint32_t level_type) {
        switch (level_type) {
            case 0x20: return kPriorBlueSkin;     // the Genie (desert C5)
            case 0x23: return kPriorFur;          // the Yeti (ice I5)
            case 0x21: return kPriorPaleSkin;     // the Drider (forest D5: the spider boss, a pale woman on a spider's body)
            case 0x1E: case 0x1F: return kPriorHide;    // Dragon (B6), Chimera (A5)
            case 0x22: return kPriorGhost;        // the Plague Fiend (sky K5): green slime, no skin / metal / hair / leather to find
            case 0x24: return kPriorGhost;        // the Wraith (dream J5): translucent dark spirit, nothing to shine
            case 0x25: return kPriorBone;         // the Lich (town G5): pale bone is not skin
            case 0x26: case 0x27: return kPriorHide;    // Skorne 1 (temple E2), Skorne 2 (hell F2): scaled hide
            case 0x28: return kPriorStone;        // Garm (battle H4): a stone gargoyle
            default: return kPriorNone;
        }
    }
    // Creature types of the arcade's enemy table (runtime/scene/scene_gore.cpp: 0 scorpion, 1 troll, 2 demon, 3 rat, 4 grunt, 5 knight,
    // 6 snake, 7 sorcerer, 8 mummy, 9 spider, .. 19 skeleton, 20 ghost, .., 26 golem, 27 death, 28 it, 29 gargoyle, 30 dragon, 31 chimera,
    // 32 genie, 33 drider, 34 plague boss, 35 yeti, 36 wraith, 37 lich, 38/39 skorne, 40 garm).
    static uint32_t character_creature_prior(uint32_t monster_type) {
        switch (monster_type) {
            case 25: case 26: case 29: return kPriorStone;            // statue, golem, gargoyle: painted stone, no metal / skin / strands
            case 20: case 27: case 28: case 36: return kPriorGhost;   // ghost, death, it, wraith: no surface to shine
            case 8: case 19: case 37: return kPriorBone;              // mummy, skeleton, lich: pale bone is not skin
            case 32: return kPriorBlueSkin;                           // genie
            case 33: return kPriorPaleSkin;                           // drider
            case 35: return kPriorFur;                                // yeti
            case 30: case 31: case 38: case 39: return kPriorHide;    // dragon, chimera, skorne: scaled hide
            default: return kPriorNone;
        }
    }

    void character_begin_frame(const GuestRam& ram) {
        if (character_log && character_level && character_counts[2])      // the previous frame's counts
            std::fprintf(stderr, "character shading: level %d, roots %zu, objects %u: actor draws %u, other lit draws %u\n",
                         character_level, character_roots.size(), character_counts[2], character_counts[0], character_counts[1]);
        character_roots.clear();
        character_counts[0] = character_counts[1] = character_counts[2] = 0;
        if (!character_level) return;
        for (unsigned p = 0; p < 4; ++p) {
            const uint32_t player = kCharPlayerBase + p * kCharPlayerSize;
            if (!ram.ok(player, 0xCCu) || ram.u32(player + 0xC8u) != 1) continue;
            const uint32_t node = ram.u32(player + 0x0Cu);
            if (character_log) std::fprintf(stderr, "character shading: player %u character %u node %08X\n", p, ram.u32(player + 8u), node);
            if (node) character_roots.emplace_back(node, kCharHero);
        }
        if (ram.ok(kCharCreatureCount)) {
            const uint32_t count = std::min<uint32_t>(ram.u32(kCharCreatureCount), 64u);
            for (unsigned i = 0; i < count; ++i) {
                const uint32_t cr = kCharCreatures + i * kCharCreatureSize;
                if (!ram.ok(cr, 0xA0u) || !ram.u32(cr + 0x9Cu)) continue;
                const uint32_t node = ram.u32(cr + 4u);
                if (character_log) std::fprintf(stderr, "character shading: creature %u type %u node %08X\n", i, ram.u32(cr), node);
                if (node) character_roots.emplace_back(node, character_creature_prior(ram.u32(cr)) << kCharPriorShift);
            }
        }
        // the boss of a boss fight (G_BOSS_FIGHT 0x8021D168 points at its record; +8 is the root node of its skeleton)
        const uint32_t boss = ram.ok(kCharBossFight) ? ram.u32(kCharBossFight) : 0u;
        character_boss_prior = 0;
        if (!boss) character_boss_model = 0;
        if (boss && ram.ok(kCharLevelType)) character_boss_prior = character_boss_prior_of(ram.u32(kCharLevelType));
        if (character_log && boss) std::fprintf(stderr, "character shading: boss record %08X level type %08X root %08X\n", boss, ram.u32(kCharLevelType), ram.ok(boss, 0x0Cu) ? ram.u32(boss + 8u) : 0u);
        if (boss && ram.ok(boss, 0x0Cu) && ram.u32(boss + 8u)) character_roots.emplace_back(ram.u32(boss + 8u), kCharBoss | (character_boss_prior << kCharPriorShift));
        std::sort(character_roots.begin(), character_roots.end());
    }

    // Top byte of DrawCB::rtpad[0] for an object (0 = shaded as before). Per batch the caller clears it again for
    // light-mapped batches; the shader also requires a lit / pre-lit / metal class, an opaque texture draw and no effect flags.
    uint32_t character_flags(const GuestRam& ram, const SceneObject& o, const Mesh& g, const DrawState& ds, unsigned shade) {
        if (!character_level) return 0;
        if (!ds.zwrite || o.in_alpha_subtree) {          // deferred depth-writing parts (hair, cut-out limbs) are characters too
            if (character_log && (o.obj_id >> 16) != kCharWorldModel)
                std::fprintf(stderr, "character shading: skipped node %08X model %u zwrite %d alpha %u deferred %u blend %u/%u\n",
                             o.node, o.obj_id >> 16, ds.zwrite ? 1 : 0, o.in_alpha_subtree, o.deferred, ds.blend_src, ds.blend_dst);
            return 0;
        }
        ++character_counts[2];
        uint32_t flags = kCharFlag | (character_level > 1 ? kCharUltra : 0u);
        uint32_t node = o.node;
        for (unsigned depth = 0; node && depth < 24; ++depth) {
            const auto it = std::lower_bound(character_roots.begin(), character_roots.end(), std::make_pair(node, 0u));
            if (it != character_roots.end() && it->first == node) {
                ++character_counts[0];
                if (it->second & kCharBoss) character_boss_model = o.obj_id >> 16;     // its other parts (head, wings, tail) hang elsewhere
                return flags | it->second;
            }
            if (!ram.ok(node, 0x1Cu)) break;
            node = depth == 0 ? o.parent : ram.u32(node + 0x18u);
        }
        // Not under a hero or creature record: bosses, their detachable parts and summoned allies. They are lit by the
        // game's light (shade modes 1 / 3), drawn opaque, and live outside the world model; the light-mapped world never is.
        const uint32_t model = o.obj_id >> 16;
        if (character_log)
            std::fprintf(stderr, "character shading: unmatched node %08X parent %08X model %u type %d shade %u radius %.2f\n",
                         o.node, o.parent, model, g.mesh_type, shade, o.radius);
        if ((shade == 1 || shade == 3 || (character_boss_model && model == character_boss_model)) && model != kCharWorldModel && g.mesh_type != 7 && o.radius >= 1.2f) {
            ++character_counts[1];
            return flags | kCharBoss | (character_boss_prior << kCharPriorShift);
        }
        return 0;
    }

    // HLSL spliced in front of shade_pixel (GDL_CHARACTER_SHADING). Inputs: the draw constants of scene_shaders.h; the
    // character flags in rtpad0 bits 24..31.
    static constexpr const char* kCharacterHlsl = R"HLSL(
// ---- next-gen character shading (scene_character.inl, docs/NEXTGEN_OPTIONS_characters.md)
static const uint CHAR_FLAG = 16777216u, CHAR_ULTRA = 33554432u, CHAR_HERO = 67108864u, CHAR_BOSS = 134217728u;
bool character_draw() {
    return (rtpad0 & CHAR_FLAG) != 0u && (flags & F_TEX0) != 0u &&
           (flags & (F_SCREEN | F_EXACT | F_PARTICLE | F_HOST_GLOW | F_WATER | F_TEX1)) == 0u &&
           (rtmaterial.x <= 3.0 || rtmaterial.x == 7.0);
}
// Per-texel material weights of a character texture, from the painted texel and its neighbourhood.
struct CharMat {
    float skin, leather, hair, metal, gem, cloth;   // sum 1
    float gold;                                     // share of the metal that is gold / brass (tints F0)
    float rough;                                    // roughness for the lobes and the ray-traced G-buffer
    float cavity;                                   // 0 in a painted crevice, 1 on an open surface (specular occlusion)
    float2 strand;                                  // hair / fur stroke direction in texture space (unit), or 0
    float3 dbg;                                     // diagnostics (GDL_SCENE_CHARACTER_DEBUG=2: hue, saturation, value; 3: ridge, coherence, contrast)
};
float char_band(float x, float a, float b, float soft) { return smoothstep(a - soft, a + soft, x) * (1.0 - smoothstep(b - soft, b + soft, x)); }
float3 char_hsv(float3 c) {
    const float hi = max(c.r, max(c.g, c.b)), lo = min(c.r, min(c.g, c.b)), d = hi - lo;
    float h = 0.0;
    if (d > 1e-4) {
        if (hi == c.r) h = (c.g - c.b) / d;
        else if (hi == c.g) h = (c.b - c.r) / d + 2.0;
        else h = (c.r - c.g) / d + 4.0;
        h = frac(h / 6.0 + 1.0) * 360.0;
    }
    return float3(h, d / max(hi, 1e-4), hi);
}
CharMat character_material(VsOut i, float3 base, bool ultra) {
    CharMat m;
    const float2 uv = (flags & F_AFFINE) ? i.uvn : i.uv;
    uint width, height, levels;
    tex0.GetDimensions(0, width, height, levels);
    const float2 texel = 1.0 / max(float2(width, height), float2(1.0, 1.0));
    const float2 gx = ddx(uv), gy = ddy(uv);
    const bool cs = (flags & F_CLAMP_S0) != 0, ct = (flags & F_CLAMP_T0) != 0;
    // class colour from a softer footprint (about one texel of blur): one painted region gets one class, no speckle
    const float3 soft = sample_tex(tex0, uv, gx * 2.0 + float2(texel.x * 1.2, 0), gy * 2.0 + float2(0, texel.y * 1.2), cs, ct).rgb;
    // 3 x 3 texel neighbourhood: local contrast, cavity, the Hessian (ridges = painted strands, blobs = gems) and the
    // structure tensor (coherent strokes) of the luminance
    float t[9];
    [unroll] for (int q = 0; q < 9; ++q) {
        const float2 o = float2(q % 3 - 1, q / 3 - 1) * texel;
        t[q] = q == 4 ? texture_luma(base) : texture_luma(sample_tex(tex0, uv + o, gx, gy, cs, ct).rgb);
    }
    const float l = t[4];
    const float avg = (t[0] + t[1] + t[2] + t[3] + t[5] + t[6] + t[7] + t[8]) * 0.125;
    float jxx = 0.0, jyy = 0.0, jxy = 0.0, contrast = 0.0;
    [unroll] for (int c = 0; c < 4; ++c) {
        const int x = c & 1, y = c >> 1;
        const float a = t[y * 3 + x], b = t[y * 3 + x + 1], d = t[y * 3 + x + 3], e = t[y * 3 + x + 4];
        const float ux = (b - a + e - d) * 0.5, uy = (d - a + e - b) * 0.5;
        jxx += ux * ux; jyy += uy * uy; jxy += ux * uy;
        contrast += abs(ux) + abs(uy);
    }
    contrast *= 0.25;
    const float tr = jxx + jyy;
    const float disc = sqrt(max((jxx - jyy) * (jxx - jyy) + 4.0 * jxy * jxy, 0.0));
    const float coherence = tr > 4e-4 ? disc / tr : 0.0;
    const float2 across = abs(jxy) > 1e-6 ? normalize(float2(jxy, 0.5 * (jyy - jxx + disc))) : (jxx > jyy ? float2(1, 0) : float2(0, 1));
    m.strand = float2(-across.y, across.x);                 // the strokes run across the gradient
    const float hxx = t[3] + t[5] - 2.0 * l, hyy = t[1] + t[7] - 2.0 * l, hxy = (t[8] + t[0] - t[2] - t[6]) * 0.25;
    const float hm = (hxx + hyy) * 0.5, hd = sqrt((hxx - hyy) * (hxx - hyy) * 0.25 + hxy * hxy);
    const float e1 = abs(hm + hd), e2 = abs(hm - hd);
    const float big = max(e1, e2), small = min(e1, e2);
    const float ridge = smoothstep(0.035, 0.09, big) * smoothstep(0.5, 0.85, (big - small) / max(big + small, 1e-4));
    const float blob = smoothstep(0.3, 0.6, small / max(big, 1e-4)) * smoothstep(0.06, 0.14, -hm);
    const float3 hsv = char_hsv(soft);
    const float h = hsv.x, s = hsv.y, v = hsv.z;
    const float warm = max(char_band(h, 2.0, 44.0, 6.0), char_band(h, 342.0, 372.0, 6.0));
    const float yellow = char_band(h, 40.0, 64.0, 5.0);
    // skin, pale to dark: warm hue, moderate saturation (dark skin may be more saturated)
    const float skin_colour = warm * char_band(s, 0.14, lerp(0.62, 0.90, 1.0 - smoothstep(0.35, 0.6, v)), 0.06) * smoothstep(0.16, 0.30, v);
    float skin = skin_colour;
    // leather: very dark warm brown
    float leather = char_band(h, 8.0, 46.0, 6.0) * smoothstep(0.32, 0.50, s) * (1.0 - smoothstep(0.16, 0.28, v)) * smoothstep(0.04, 0.08, v);
    // hair / fur: painted strands (ridges) in hair colours, or coherent strokes of grey and white hair; skin colour resists
    const float hair_colour = max(max(1.0 - smoothstep(0.14, 0.26, v), char_band(h, 0.0, 62.0, 6.0) * smoothstep(0.18, 0.36, s)),
                                  smoothstep(0.62, 0.85, v) * (1.0 - smoothstep(0.12, 0.25, s)));
    const float grey_strokes = (1.0 - smoothstep(0.12, 0.25, s)) * smoothstep(0.5, 0.8, coherence) * smoothstep(0.04, 0.10, contrast) *
                               smoothstep(0.4, 0.7, v);
    // grey strokes alone read as hair only weakly: plate armour of grey and white metal has the same coherent edges
    float hair = max(hair_colour * ridge, grey_strokes * 0.25) * (1.0 - skin_colour * 0.6);
    // metal: mid grey with painted highlights, or saturated yellow with strong unordered contrast (gold, brass)
    const float grey_metal = (1.0 - smoothstep(0.10, 0.24, s)) * smoothstep(0.20, 0.40, v) * (1.0 - smoothstep(0.88, 0.99, v)) *
                             smoothstep(0.015, 0.06, contrast) * (1.0 - smoothstep(0.10, 0.20, contrast)) * 0.8;   // cracked stone is busier
    // gold needs clearly busy highlights: plain yellow costume cloth (jester, sorceress) was read as gold and turned to chrome (2026-11-26)
    float gold = yellow * smoothstep(0.45, 0.62, s) * smoothstep(0.45, 0.65, v) * smoothstep(0.11, 0.22, contrast) *
                       (1.0 - smoothstep(0.45, 0.75, coherence)) * 0.7;
    float metal = max(grey_metal, gold) * (1.0 - ridge * 0.7);
    // class map of this texture (scene_char_classify.h, built on the CPU from the texture's own texels with the identity prior of
    // the draw, sampled with the texture's coordinates): skin, metal, hair, leather. It replaces the texel rules above, which
    // remain the fallback for textures without a map (larger than 128 texels, or no descriptor left).
    const bool mapped = (rtpad0 & 2147483648u) != 0u;
    const uint prior = (rtpad0 >> 28u) & 7u;
    if (mapped) {
        const float4 cm = sample_tex(tex1, uv, gx, gy, cs, ct);
        skin = cm.r; metal = cm.g; hair = cm.b; leather = cm.a;
        gold = metal * char_band(h, 36.0, 68.0, 5.0) * smoothstep(0.38, 0.55, s) * smoothstep(0.40, 0.60, v);
    }
    // gem: a small bright saturated dome brighter than its surround (no glow: bright paint on a character is paint)
    float gem = (ultra && prior != 2u && prior != 5u) ? smoothstep(0.62, 0.80, s) * smoothstep(0.60, 0.85, v) * smoothstep(0.035, 0.10, l - avg) * (1.0 - warm * 0.7) * blob : 0.0;
    if (mapped) {
        const float keep = 1.0 - gem;
        skin *= keep; metal *= keep; hair *= keep; leather *= keep;
    } else {
        hair *= 1.0 - gem;
        skin *= 1.0 - max(hair, metal);
        leather *= (1.0 - max(hair, metal)) * (1.0 - skin);
    }
    const float sum = skin + leather + hair + metal + gem;
    const float k = sum > 1.0 ? 1.0 / sum : 1.0;
    m.skin = skin * k; m.leather = leather * k; m.hair = hair * k; m.metal = metal * k; m.gem = gem * k;
    m.cloth = saturate(1.0 - (m.skin + m.leather + m.hair + m.metal + m.gem));
    m.gold = metal > 1e-3 ? saturate(gold / metal) : 0.0;
    m.rough = m.skin * 0.52 + m.leather * 0.50 + m.hair * 0.42 + m.metal * lerp(0.24, 0.40, saturate(contrast * 4.0)) +
              m.gem * 0.10 + m.cloth * 0.86;
    m.cavity = 0.55 + 0.45 * saturate(1.0 - max(avg - l, 0.0) * 4.0);   // soft: a per-texel mask on every lobe reads as foil
    m.dbg = float3(h / 360.0, s, v);
#if GDL_CHARACTER_DEBUG == 3
    m.dbg = float3(ridge, coherence, saturate(contrast * 8.0));
#endif
    return m;
}
float char_ggx(float3 n, float3 v, float3 l, float rough) {
    const float3 h = normalize(v + l);
    const float ndoth = saturate(dot(n, h)), ndotl = saturate(dot(n, l)), ndotv = max(abs(dot(n, v)), 0.02);
    const float a = max(rough * rough, 0.012), a2 = a * a;
    const float d = ndoth * ndoth * (a2 - 1.0) + 1.0;
    const float dist = a2 / max(3.14159 * d * d, 1e-4);
    const float vis = 0.5 / max(ndotl * sqrt(ndotv * ndotv * (1.0 - a2) + a2) + ndotv * sqrt(ndotl * ndotl * (1.0 - a2) + a2), 1e-3);
    return dist * vis * ndotl;
}
// Charlie sheen (Estevez and Kulla) with the Neubelt visibility: cloth catches light at grazing angles.
float char_sheen(float3 n, float3 v, float3 l, float rough) {
    const float3 h = normalize(v + l);
    const float ndoth = saturate(dot(n, h)), ndotl = saturate(dot(n, l)), ndotv = saturate(dot(n, v));
    const float r = max(rough, 0.07), inv = 1.0 / r;
    const float sin2 = max(1.0 - ndoth * ndoth, 1e-4);
    const float dist = (2.0 + inv) * pow(sin2, inv * 0.5) / 6.28318;
    const float vis = 1.0 / max(4.0 * (ndotl + ndotv - ndotl * ndotv), 1e-3);
    return dist * vis * ndotl;
}
// Kajiya-Kay strand highlight: t is the strand tangent, shifted along the normal for the two lobes.
float char_strand(float3 t, float3 n, float3 v, float3 l, float shift, float power) {
    const float3 ts = normalize(t + n * shift);
    const float3 h = normalize(v + l);
    const float th = dot(ts, h);
    return pow(sqrt(saturate(1.0 - th * th)), power) * smoothstep(-0.15, 0.35, dot(n, l));
}
// Skin, hair and cloth are soft: the bump the painted texture gives the normal (derived detail, authored 'char' maps) turns
// into speckled highlights and ray-traced N.L noise there. Those classes lean back towards the interpolated vertex normal;
// metal, leather and gems keep the detail.
float3 character_normal(VsOut i, float3 n, CharMat m) {
    const float lv = length(i.nv.xyz);
    if (lv < 0.1) return n;
    float3 nv = i.nv.xyz / lv;
    if (dot(nv, n) < 0.0) nv = -nv;
    return normalize(lerp(n, nv, saturate(m.skin * 0.8 + m.hair * 0.7 + m.cloth * 0.6 + m.metal * 0.35 + m.leather * 0.3)));
}
// The shading of a character pixel: c is the arcade-lit colour (texture x game shade, fog), base the texel. Returns the new
// colour; roughness / metallic for the ray-traced G-buffer come from character_material.
float3 character_shade(VsOut i, float3 c, float3 base, float3 nrm, CharMat m) {
    const bool ultra = (rtpad0 & CHAR_ULTRA) != 0u;
#if defined(GDL_CHARACTER_DEBUG) && GDL_CHARACTER_DEBUG != 4
    // class view: skin red, leather brown, hair yellow, metal cyan (gold orange), gem magenta, cloth green; x texel brightness
    const float3 cls = m.skin * float3(1.0, 0.25, 0.2) + m.leather * float3(0.5, 0.28, 0.1) + m.hair * float3(1.0, 0.95, 0.1) +
                       m.metal * lerp(float3(0.1, 0.9, 1.0), float3(1.0, 0.55, 0.0), m.gold) + m.gem * float3(1.0, 0.1, 1.0) +
                       m.cloth * float3(0.15, 0.8, 0.2);
#if GDL_CHARACTER_DEBUG == 2 || GDL_CHARACTER_DEBUG == 3
    return m.dbg;
#endif
    return cls * (0.35 + 0.65 * texture_luma(base));
#endif
    const float fogk = 1.0 - fog_share(i);
    if (fogk <= 0.0) return c;
    const float3 view = normalize(-i.vp.xyz);
    float3 n = character_normal(i, nrm, m);
    if (dot(n, view) < 0.0) n = -n;
    // the game's light, in the convention of the vertex shade: mode 1 mirrors z, mode 3 uses -dot(n, light)
    const float3 raw_l = shademode == 1 ? float3(light.x, light.y, -light.z) : -light.xyz;
    const float l_len = length(raw_l);
    const float3 L = l_len > 1e-3 ? raw_l / l_len : float3(0.0, 0.7071, -0.7071);
    // key light strength as the game applies it (shade units per unit N.L) and the ambient part of this pixel's shade
    const float key = (shademode == 1 || shademode == 3) ? saturate(shadeg.x * light.w / 255.0) : 0.35;
    const float ambient = (shademode == 1 || shademode == 3) ? saturate(i.vp.w) : 0.5;
    const float lit = saturate(texture_luma(c) / max(texture_luma(base), 0.04));    // the shade baked into the pixel
    const float ndl = dot(n, L);
    const float lam = saturate(ndl);
#if defined(GDL_CHARACTER_DEBUG) && GDL_CHARACTER_DEBUG == 4
    return float3(key, ambient, lit);
#endif
    const float nv = saturate(dot(n, view));
    // specular occlusion: painted crevices and the unlit side never shine; dark ambient keeps highlights small
    const float spec_occ = m.cavity * smoothstep(0.02, 0.45, lit) * key;
    float3 add = 0.0;
    // ---- skin: wrapped diffuse with a red-shifted terminator (pre-integrated scattering, curvature-free form)
    if (m.skin > 0.01) {
        const float wrap = ultra ? 0.55 : 0.40;
        const float wrapped = saturate((ndl + wrap) / (1.0 + wrap));
        const float scatter = max(wrapped * wrapped - lam, 0.0);                    // light that bleeds past the terminator
        const float3 tint = float3(1.0, 0.36, 0.22);
        add += base * key * scatter * tint * (ultra ? 0.85 : 0.60) * m.skin;
        // softer shadow side: some red returns where the shade is deep (blood under the skin), bounded by the ambient
        add += base * tint * (1.0 - lam) * saturate(ambient + 0.25) * (ultra ? 0.22 : 0.16) * m.skin;
        // two-lobe skin specular (broad sheen and a tighter oily lobe), F0 0.028, with a soft fresnel sheen at grazing view
        add += (char_ggx(n, view, L, 0.55) * 0.07 + char_ggx(n, view, L, 0.32) * 0.035) * spec_occ * m.skin;
        // grazing skin sheen only where the key light actually reaches (was pow 2 x 0.18: lit the whole outline of arms and legs)
        add += base * pow(1.0 - nv, 4.0) * key * lam * lam * 0.06 * m.skin;
    }
    // ---- metal armour: GGX with a coloured F0, reflections of the level's sky / ground (ray traced with RT Ultra)
    if (m.metal > 0.01) {
        const float3 f0 = lerp(float3(0.62, 0.62, 0.64), saturate(base * 1.35), lerp(0.65, 0.95, m.gold));   // tinted by the art (grey F0 read as chrome)
        const float3 h = normalize(view + L);
        const float3 fres = f0 + (1.0 - f0) * pow(1.0 - saturate(dot(view, h)), 5.0);
        add += min(char_ggx(n, view, L, m.rough) * fres, 2.0) * spec_occ * (ultra ? 0.55 : 0.45) * m.metal;
        const float3 r = reflect(-view, n);
        const float up = dot(world_y.xyz, r);
        const float3 sky = lerp(performance.yzw, fogc.rgb, 0.35) + float3(0.10, 0.10, 0.11);
        const float3 env = lerp(fogc.rgb * 0.40 + 0.02, sky, smoothstep(-0.35, 0.55, up));
        const float3 fenv = f0 + (max(1.0 - m.rough, f0) - f0) * pow(1.0 - nv, 5.0);
        add += env * fenv * (1.0 - m.rough) * (0.25 + 0.75 * lit) * (ultra ? 0.30 : 0.22) * m.metal * m.cavity;
        c *= 1.0 - 0.12 * m.metal * (1.0 - m.gold * 0.5);                              // metal has little diffuse
    }
    // ---- cloth: Charlie sheen, almost no specular
    if (m.cloth > 0.01) {
        const float3 sheen = sqrt(saturate(base)) * 0.55 + 0.08;
        // stone and ghosts (identity priors 2 and 5) are not fabric: no sheen
        const uint prior = (rtpad0 >> 28u) & 7u;
        const float fabric = prior == 2u ? 0.15 : (prior == 5u ? 0.0 : 1.0);
        // Charlie sheen peaks at grazing view, i.e. on every silhouette of a low-poly mesh: keep it small and on the lit side
        add += sheen * min(char_sheen(n, view, L, 0.55), 1.0) * key * lam * (ultra ? 0.16 : 0.12) * m.cloth * m.cavity * fabric;
    }
    // ---- leather: broad low specular plus a faint sheen
    if (m.leather > 0.01) {
        add += char_ggx(n, view, L, 0.46) * 0.05 * spec_occ * m.leather;
        add += sqrt(saturate(base)) * min(char_sheen(n, view, L, 0.65), 1.0) * key * lam * 0.05 * m.leather;
    }
    // ---- hair / fur: Kajiya-Kay strands along the painted stroke direction (two lobes on Ultra)
    if (m.hair > 0.01 && dot(m.strand, m.strand) > 0.25) {
        const float2 duv_dx = ddx(i.uv), duv_dy = ddy(i.uv);
        const float3 px = ddx(i.vp.xyz), py = ddy(i.vp.xyz);
        float3 pu = duv_dy.y * px - duv_dx.y * py;
        float3 pv = duv_dx.x * py - duv_dy.x * px;
        const float det = duv_dx.x * duv_dy.y - duv_dx.y * duv_dy.x;
        float3 t = (pu * m.strand.x + pv * m.strand.y) * sign(det);
        t -= n * dot(n, t);
        const float tl = length(t);
        if (abs(det) > 1e-14 && tl > 1e-8) {
            t /= tl;
            float strands = char_strand(t, n, view, L, 0.08, 64.0) * (ultra ? 0.34 : 0.26);
            float3 hair_add = strands.xxx;
            if (ultra) hair_add += saturate(base * 1.6 + 0.05) * char_strand(t, n, view, L, -0.12, 16.0) * 0.22;
            add += hair_add * key * m.hair * m.cavity * smoothstep(0.02, 0.35, lit);
        }
    }
    // ---- gems: sharp glints that twinkle with the view, and a faint inner light (Ultra)
    if (m.gem > 0.01) {
        const float3 h = normalize(view + L);
        const float glint = pow(saturate(dot(n, h)), 180.0) * 3.0 + pow(1.0 - nv, 4.0) * 0.35;
        add += (saturate(base) * 0.6 + 0.4) * glint * key * m.gem * 0.35;
        add += base * m.gem * 0.10 * (0.5 + 0.5 * sin(dot(i.vp.xyz, float3(3.1, 2.3, 1.7)) + nv * 6.0));
    }
    // ---- rim light from a real back / side light only (2026-11-27: the old rim was pow(1-n.v, 2.5) with a floor of about 0.22 for
    // any light direction, so every silhouette edge of the low-poly meshes lit up white and bloom spread it into a halo: heroes and
    // enemies looked like glowing cut-outs). Now the edge brightens only on surfaces the key light reaches (N.L > 0) and only when
    // that light comes from behind the character relative to the camera; with the usual overhead light and steep camera there is none.
    const float rim = pow(1.0 - nv, 4.0);
    const float backlit = smoothstep(0.05, 0.65, dot(L, -view));
    const float toward = lam * backlit;
    const float rim_class = m.metal * 0.42 + m.skin * 0.24 + m.cloth * 0.26 + m.leather * 0.22 + m.hair * 0.32 + m.gem * 0.3;
    const float3 skyc = lerp(performance.yzw, float3(1.0, 1.0, 1.0), 0.6);
    float3 rim_colour = lerp(saturate(base * 1.2 + 0.15), skyc, 0.35);     // the light picks up the surface colour, not pure white
    add += rim_colour * rim * toward * key * rim_class * m.cavity * (ultra ? 0.35 : 0.28);
    // readability in dark dungeons: a very dim edge only where the character would sink into near-black (heroes more)
    const float dark = 1.0 - smoothstep(0.03, 0.16, texture_luma(c));
    const float readable = (rtpad0 & CHAR_HERO) != 0u ? 0.05 : 0.03;
    add += saturate(base + 0.10) * rim * dark * readable * m.cavity;
    // bound the added light against the art (2026-11-26: was up to 0.55 x (0.35 + 1.5 luma), about 0.7 of full scale of mostly white
    // light on top of the game-lit colour: characters looked chrome-plated and blown out). Now at most about a quarter of the texel's
    // level, and added into the headroom only (a screen blend), so lit colours never clip to white or lose their hue.
    add = min(add, float3(0.30, 0.30, 0.30) * (0.20 + saturate(texture_luma(base))));
    return c + add * saturate(1.0 - c) * fogk;
}
)HLSL";
