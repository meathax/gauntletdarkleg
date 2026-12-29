// Member definitions of SceneRenderer::Impl. Texture names come from the sparse
// directories in the game's objects.rom packs. Unnamed additive draws also emit.
static bool luminous_texture(std::string_view name) {
    while (!name.empty() && name.back() >= '0' && name.back() <= '9') name.remove_suffix(1);
    for (auto word : {"GLOW", "FLAME", "LIGHTNING", "SPARK", "PLASMA", "LAVAFLOW",
                      "FIREBALL", "HANDGLOW", "HEADGLOW", "ENERGYBODY", "LIGHTRAY", "BEACON", "LANTERN", "CANDLE",
                      "RUNE", "GLYPH", "SIGIL", "WARP", "PORTAL", "PENTAGRAM", "CRYSTAL", "SWITCH"})
        if (name.find(word) != name.npos) return true;
    // lamp glows of the world: the Sky decks' post lamps (BEACONBRIGHT), lamps and candles (LAMPS, CNDL)
    for (auto prefix : {"LAMP", "CNDL"})
        if (name.starts_with(prefix)) return true;
    // fire art that is not a flat torch flame: the hearth's burning logs (J3 H_FIREWOOD: logs and flames on one card) and
    // the fire-portal sheets (B4 FIRE_PORT_BK, BKA..BKC). Alpha-blended, so they draw as glow cards (logs stay surface,
    // flames emit) and light the room as dynamic lights
    for (auto prefix : {"H_FIREWOOD", "FIRE_PORT_BK"})
        if (name.starts_with(prefix)) return true;
    for (auto prefix : {"BOSS01ATCK5BEAM", "BOSS01ATCK5HIT", "BOSS01ATCK8HIT", "BOSS01ATCK8SHK",
                        "BOSS01ROARARC", "BOSS01ROARBLUE", "BOSS02ATCK13", "BOSS02ATCK11HIT",
                        "BOSS02ATCK2FIRE", "BOSS02ROARFIRE", "BOSS02_DEATH_BEAMS", "GENIE_BEAM",
                        "EXEBEAM", "POT_FIRE_EFX", "POT_LIGHT", "MAGIC_ATTS_", "FIRE_PART"})
        if (name.starts_with(prefix)) return true;
    // boss attack art of the eleven boss models (docs/bosses; the same names special_fx/spfx_boss_fx.h classifies for the raster
    // path): Chimera/Dragon fire, acid and lightning balls, Genie beam and whirl, Skorne 2 attack/roar/death glows, Wraith blur, web,
    // green ball and bolt, Lich attack sheets and beam, Garm stomp ring and arcs, Plague Fiend spray and spit. Alpha-blended cards
    // among them draw as glow cards and join the dynamic light list
    for (auto prefix : {"FBALL_EXP", "FBALL_LP", "GREEN_SPIT", "SPITBALL_ACID", "LIGHTNING_BOSS", "GENIE_ATCK_", "GENIE_BEAM_HIT",
                        "GENIE_SWEEP", "GENIE_WHIRL", "WHIRLWIND", "BOSS01ATCK", "BOSS02ATCK", "BOSS02ROAR", "BOSS02_ATCK",
                        "BOSS02DEATH", "BOSS02_DEATH", "WRAATCK04BLUR", "WRAATCK07", "WRAATCK11", "WRAROARHIT", "EXEATCK",
                        "EXEBEAM", "EXEBREATH", "EXEVORTEX", "GAR1ATCK03TEX", "GAR1ATCK04RING", "GARARC", "GAR4POOL",
                        "PBOSSBREATH", "PBOSSPUKE", "PBOSSSPRAY", "PBOSSFOUNT", "DRISPITPUFF", "DRI_SPIT_SPLSH"})
        if (name.starts_with(prefix)) return true;
    for (auto family : {"FIRE", "FIRECUT", "FIREX", "AMFIRE_", "BOSSES_FIRE", "DEATHFIRE", "DTH_FIRE",
                        "FIRE_HIT", "FIRE_AXE_THROW", "CHAR_FIRE_AXE", "FIRE_WALL", "FIRE_BOWL",
                        "FIRE_AMULET", "LIGHT_AMULET", "FIRE_POTION", "POTION_ARC", "MAGIC_FX_LIGHT",
                        "DEATHLIGHT", "DEATHELEC", "DEATHMAGIC", "DTH_LIGHT", "DTH_YMAGIC",
                        "LIGHT_BEAM_", "BLASTBEAM", "BEAM", "LITEFX_LP", "GREENLIGHTBRIGHTNEW",
                        "LAVA", "FLAVA", "LAVAPOOL", "LAVAFAL", "LAVA_STREAM", "GOLIGHT",
                        "EXPLOSION", "EXPSMALL", "CFLAMEXP", "CFLAMEBLUEXP",
                        "FBALL_EXP", "FBALL_EXP_ARC", "FBALL_EXP_GRN", "FBALL_LP",
                        "DEM_FBALL", "POT_ACID", "POT_ACID_FX", "POT_ARC", "BIO_ARC", "DEATH_ARC",
                        "GARARC", "SUPER_ARC", "TRANSPORTBEAM", "WRAATCK01FLARE", "WRAROARHIT",
                        "BOMB_SPARKS",
                        "TORCH", "TORCHA", "TORCHB", "TORCHC", "LAMPA", "LAMPB", "LAMPC"})
        if (name == family) return true;
    return false;
}

static bool combat_projectile_texture(std::string_view name) {
    // EXPLBIG_ / EXPLDSML_ are HITDIEFFACE / HITCOLFFACE (plain hit/death puffs on wooden barrels, crates, skeletons), not explosions
    if (name.starts_with("EXPLBIG") || name.starts_with("EXPLDSML")) return false;
    for (auto word : {"FIREBALL", "FBALL", "FIRE_AXE", "CHAR_FIRE_AXE", "LIGHTNING", "SPITBALL",
                      "HANDGLOW", "HEADGLOW", "BOMB", "MAGIC_ATTS_", "POT_FIRE", "POT_LIGHT", "POT_ACID", "POT_ARC",
                      "BEAM", "PLASMA", "EXPL", "BREATH", "WHIRL", "ARC", "BOLT", "ATCK"})
        if (name.find(word) != name.npos) return true;
    return false;
}

enum HeroHeldKind : uint8_t { kHeldNone = 0, kHeldMagicOrb = 1, kHeldMagicStaff = 2, kHeldBombFuse = 3 };

struct HeroHeldItem {
    uint32_t node = 0;
    HeroHeldKind kind = kHeldNone;
    uint8_t character = 0;   // 0..15 (2=wiz, 6=sor, 7=jes, 10=jac, 14=med, 15=hye)
    uint8_t player_idx = 0;
    int wizard_palette = -1;
};

// Collects held light/FX nodes from live player records (0x8021E3F0 + p * 0x964):
//   +0x630 CFGLOW    -> Wizard / Jackal / secret Wizards left-hand magic orb
//   +0x638 WEAP_HOLD -> Sorceress / Medusa / Jackal / crystal-staff Wizard wand/staff, Jester / Hyena lit bomb
size_t collect_hero_held_items(const GuestRam& ram, HeroHeldItem (&out)[12]) const {
    constexpr uint32_t kPlayerBase = 0x8021E3F0u, kPlayerStride = 0x964u;
    size_t n = 0;
    for (uint32_t p = 0; p < 4u; ++p) {
        const uint32_t rec = kPlayerBase + p * kPlayerStride;
        if (!ram.ok(rec, 0x640u) || ram.u32(rec + 0xC8u) != 1u) continue;
        const uint32_t ch = ram.u32(rec + 0x008u);
        const uint32_t knd = ch & 7u;
        const uint32_t cfglow = ram.u32(rec + 0x630u);
        const uint32_t weap = ram.u32(rec + 0x638u);
        if (cfglow) {
            // Preserve the original held-node lifetime and all alternate costumes.
            out[n++] = {cfglow, kHeldMagicOrb, static_cast<uint8_t>(ch & 15u),
                        static_cast<uint8_t>(p), ch == 2u ? static_cast<int>(p) : -1};
        }
        if (weap) {
            if (knd == 7u) out[n++] = {weap, kHeldBombFuse, static_cast<uint8_t>(ch & 15u), static_cast<uint8_t>(p)};
            else if (knd == 6u || knd == 2u) out[n++] = {weap, kHeldMagicStaff, static_cast<uint8_t>(ch & 15u), static_cast<uint8_t>(p)};
        }
        // The skull and bone wands are part of the fitted left hands.
        // They remain present when the throwable in the other hand leaves.
        const auto& h=heroes[p];
        if(knd==7&&h.ready&&h.focus_time>=0&&h.nodes[13]!=weap)
            out[n++]={h.nodes[13],kHeldMagicStaff,uint8_t(ch),uint8_t(p)};
    }
    return n;
}

// Computes the local-space emitter tip of a hero's held item. Returns false if a Wizard staff has no crystal head (lvl 00..20 plain stick).
static bool hero_held_local_tip(const Mesh& mesh, const HeroHeldItem& item, float out[3], float& span_out) {
    if (mesh.pos.size() < 9) return false;
    float lo[3] = {1e9f, 1e9f, 1e9f}, hi[3] = {-1e9f, -1e9f, -1e9f};
    for (size_t i = 0; i + 2 < mesh.pos.size(); i += 3) {
        for (int k = 0; k < 3; ++k) {
            lo[k] = std::min(lo[k], mesh.pos[i + k]);
            hi[k] = std::max(hi[k], mesh.pos[i + k]);
        }
    }
    const float sx = hi[0] - lo[0], sy = hi[1] - lo[1], sz = hi[2] - lo[2];
    const float cx = 0.5f * (lo[0] + hi[0]), cy = 0.5f * (lo[1] + hi[1]), cz = 0.5f * (lo[2] + hi[2]);
    // Wizard lvl 00..20 holds a plain narrow wooden stick (sx, sy < 0.45); lvl 30..90, Jackal (10), Sumner, etc. have wide crystal heads
    if (item.kind == kHeldMagicStaff && item.character == 2u && sx < 0.50f && sy < 0.50f) return false;
    if (item.kind == kHeldMagicStaff) {
        out[0] = cx; out[1] = cy; out[2] = hi[2] - 0.14f * sz;
        span_out = std::max({sx, sy, sz * 0.35f, 0.6f});
    } else if (item.kind == kHeldBombFuse) {
        out[0] = cx; out[1] = hi[1] - 0.34f * sy; out[2] = cz;
        span_out = std::max({sx, sy, 0.7f});
    } else {
        out[0] = cx; out[1] = cy; out[2] = cz;
        span_out = std::max({sx, sy, sz, 0.8f});
    }
    return true;
}

// Use the same fitted position and palette for illumination and particles.
// Unmodified costumes and non-fitted items keep the original mesh probe.
bool hero_held_source(const GuestRam& ram,const SceneObject& o,const Mesh& mesh,
                      HeroHeldItem& item,const ViewState& view,float* pos,float& span,float* rgb){
    const auto& h=heroes[item.player_idx];
    if(h.ready){
        if(item.kind==kHeldBombFuse&&h.asset->fuse&&(h.present&(1ull<<h.asset->held))){
            const auto* hands=hero_view(h);
            auto center=hands?hands->fuse:hero_fuse(h);
            float p[]={center.x,center.y,center.z};
            mat_xform(view.view_matrix,p,pos);
            span=.68f;
            const float lit=hands?hands->out.lit:1.f;
            rgb[0]=lit;rgb[1]=.49f*lit;rgb[2]=.095f*lit;
            return lit>.01f;
        }
        const bool orb=h.spell_node&&h.spell_node==o.node;
        const bool wand=item.kind==kHeldMagicStaff&&h.focus_time>=0&&
                        h.nodes[h.asset->focus_bone]==o.node;
        if(orb||wand){
            const auto center=orb?hero_magic(h):hero_focus(h);
            float p[]={center.x,center.y,center.z};
            mat_xform(view.view_matrix,p,pos);
            span=orb?.80f:h.cls==2||h.cls==10?.97f:.69f;
            auto colour=hero_magic_colour(h.cls,h.colour);
            rgb[0]=colour.x;rgb[1]=colour.y;rgb[2]=colour.z;
            if(orb&&h.cls==2)item.wizard_palette=int(h.colour);
            return true;
        }
    }
    float tip[3];
    if(!hero_held_local_tip(mesh,item,tip,span))return false;
    mat_xform(o.model_view,tip,pos);
    hero_held_color(ram,o,gpu_mesh(ram,mesh),item,rgb);
    return true;
}

void hero_held_color(const GuestRam& ram, const SceneObject& o, const GpuMesh& gm, const HeroHeldItem& item, float rgb[3]) {
    if (item.wizard_palette >= 0) {
        static constexpr float hues[4][3] = {
            {1.00f, 0.64f, 0.13f}, {0.20f, 0.63f, 1.00f},
            {1.00f, 0.14f, 0.045f}, {0.09f, 1.00f, 0.44f}
        };
        std::copy_n(hues[item.wizard_palette], 3, rgb);
        return;
    }
    if (item.kind == kHeldBombFuse) {
        rgb[0] = 1.00f; rgb[1] = 0.54f; rgb[2] = 0.14f;
        return;
    }
    if (item.kind == kHeldMagicStaff && (item.character == 6u || item.character == 14u)) {
        // Sorceress & Medusa: vivid emerald arcane crystal tip
        rgb[0] = 0.24f; rgb[1] = 1.00f; rgb[2] = 0.44f;
        return;
    }
    // Sample the brightest saturated batch texture on the orb/staff (picks up red/blue/yellow/green HANDGLOW, Sumner's blue orb/staff, Evil Wizard's magenta/crimson)
    float best_score = 0.0f;
    float best_rgb[3] = {};
    for (const Batch& batch : gm.batches) {
        uint32_t tid = batch.tex;
        if (o.tex_override && tid != kNoTexture && (o.tex_sel < -1 ||
            (o.tex_sel >= 0 && (tid & 0xffff) == static_cast<unsigned>(o.tex_sel)))) tid = o.tex_override;
        if (tid == kNoTexture) continue;
        const Tex tex = texture(ram, tid);
        if (!tex.valid) continue;
        const float hi = std::max({tex.emitter_rgb[0], tex.emitter_rgb[1], tex.emitter_rgb[2]});
        const float lo = std::min({tex.emitter_rgb[0], tex.emitter_rgb[1], tex.emitter_rgb[2]});
        const float sat = hi > 1e-3f ? (hi - lo) / hi : 0.0f;
        const float score = hi * (0.35f + sat);
        if (score > best_score && hi > 0.22f) {
            best_score = score;
            for (int k = 0; k < 3; ++k) best_rgb[k] = tex.emitter_rgb[k] / hi;
        }
    }
    if (best_score > 0.0f) {
        for (int k = 0; k < 3; ++k) rgb[k] = best_rgb[k];
        return;
    }
    if (item.kind == kHeldMagicStaff) {
        if (item.character == 10u) { rgb[0] = 0.88f; rgb[1] = 0.78f; rgb[2] = 1.00f; } // Jackal crystal orb staff
        else { rgb[0] = 1.00f; rgb[1] = 0.82f; rgb[2] = 0.42f; }                       // Wizard crystal staff
    } else {
        rgb[0] = 0.68f; rgb[1] = 0.50f; rgb[2] = 1.00f;                                // Fallback arcane orb
    }
}

void gather_dynamic_lights(const GuestRam& ram, const SceneFrame& f, const ViewState& v, gdl::rt::Params& p) {
    constexpr unsigned budgets[] = {0, 4, 8, 16, 24};
    constexpr unsigned pt_budgets[] = {0, 40, 72, 128, 128};     // path tracing: every effect light, sampled as an area light
    const unsigned limit = p.pt_level > 0 ? pt_budgets[std::clamp(p.pt_level, 0, 4)]
                                          : budgets[std::clamp(std::max(p.level, p.gi_level), 0, 4)];
    if (!limit) return;
    float scores[gdl::rt::kMaxLights]{};
    const float scale = std::max(p.scene_scale, 0.5f);
    const bool boss = f.state.game_state == 0x400fu && ram.u32(0x8021D168u) != 0; // G_BOSS_FIGHT
    auto point = [&](const float* pos, const float* rgb, float energy, float range, float priority_boost = 1.0f) {
        const float distance = std::hypot(pos[0], pos[1], pos[2]);
        if (!(range > 0 && pos[2] + range > 0 && energy > 0)) return;
        const float score = energy * priority_boost * std::max({rgb[0], rgb[1], rgb[2]}) * range / (distance + range);
        if (!(score > 0) || !std::isfinite(score)) return;
        unsigned slot = p.light_count;
        // Several strips or nodes can describe the same flame. Keep its brightest
        // sample so overlapping geometry cannot spend the entire ray budget.
        for (unsigned i = 0; i < p.light_count; ++i) {
            const auto& other = p.lights[i];
            const float separation = .08f * std::min(range, other.position_range[3]);
            float d2 = 0.f, hue_error = 0.f;
            const float peak = std::max({rgb[0], rgb[1], rgb[2]});
            const float* c = other.color_intensity;
            const float old_peak = std::max({c[0], c[1], c[2]});
            for (int k = 0; k < 3; ++k) {
                const float d = pos[k] - other.position_range[k];
                d2 += d*d;
                hue_error = std::max(hue_error, std::abs(rgb[k]/peak - c[k]/old_peak));
            }
            if (d2 < separation*separation && hue_error < .12f) {
                if (score <= scores[i]) return;
                slot = i;
                break;
            }
        }
        if (slot == p.light_count && slot >= limit) {   // list full (or handed in above the budget): replace, never grow
            slot = static_cast<unsigned>(std::min_element(scores, scores + limit) - scores);
            if (scores[slot] >= score) return;
        } else if (slot == p.light_count) ++p.light_count;
        scores[slot] = score;
        auto& light = p.lights[slot];
        std::copy_n(pos, 3, light.position_range);
        std::copy_n(rgb, 3, light.color_intensity);
        light.position_range[3] = range;
        light.color_intensity[3] = energy;
    };
    auto world = [&](const float* pos, const float* rgb, float energy, float range, float priority_boost = 1.0f) {
        float local[3];
        mat_xform(v.view_matrix, pos, local);
        point(local, rgb, energy, range, priority_boost);
    };
    constexpr float white[] = {1.f, 1.f, 1.f};
    for (const auto& source : f.lights)
        if (!(source.flags & 2)) world(source.pos, white, source.intensity_scaled * (p.pt_level > 0 ? 0.35f : 1.f),
                                      source.range > 0 ? source.range : scale * 12.f);

    auto textured = [&](const float* position, uint32_t tid, const float* tint, float energy, float range, float priority_boost = 1.0f) {
        if (tid != kNoTexture && named_beacon(ram, tid)) {
            const float phase = f.state.game_time * 0.95f - std::floor(f.state.game_time * 0.95f);
            const float wave = 0.5f - 0.5f * std::cos(phase * 6.2831853f);
            const float p = 0.22f + 0.78f * std::pow(std::clamp(wave, 0.0f, 1.0f), 1.65f);
            const float rgb[3] = {tint[0] * 1.00f, tint[1] * 0.34f, tint[2] * 0.36f};
            point(position, rgb, energy * p, range, priority_boost);
            return;
        }
        const Tex tex = tid == kNoTexture ? Tex{} : texture(ram, tid);
        float rgb[3];
        for (int k = 0; k < 3; ++k) rgb[k] = tint[k] * (tex.valid ? tex.emitter_rgb[k] : 1.f);
        point(position, rgb, energy, range, priority_boost);
    };
    HeroHeldItem held_items[12];
    const size_t held_count = collect_hero_held_items(ram, held_items);
    const float t_now = f.state.game_time;
    for (auto index : f.draw_order) {
        const auto& o = f.objects[index];
        const Mesh* mesh = geo.get(ram, o);
        if (!mesh || mesh->tris.empty()) continue;
        const auto state = object_state(o, *mesh, o.model_view[11], f.state.shade);
        if (state.blend_src == 2 && state.blend_dst == 0) continue; // multiplicative shadow/smoke
        const bool additive = (state.blend_src == 1 && state.blend_dst == 4) ||
                              (state.blend_src == 4 && state.blend_dst == 1);
        // Hero held luminous items: Wizard/Jackal magic orb (CFGLOW), Sorceress/Medusa/Jackal/Wizard crystal staff, Jester/Hyena lit bomb
        bool hero_held_handled = false;
        for (size_t hi = 0; hi < held_count; ++hi) {
            if (held_items[hi].node != o.node) continue;
            float tip_view[3], span = 0.8f, hrgb[3];
            if(!hero_held_source(ram,o,*mesh,held_items[hi],v,tip_view,span,hrgb))break;
            const float ph = static_cast<float>(held_items[hi].player_idx) * 2.13f;
            float energy = 1.0f, range = scale * 3.0f;
            if (held_items[hi].kind == kHeldBombFuse) {
                const float flk = 0.86f + 0.14f * std::sin(t_now * 19.0f + ph) * std::cos(t_now * 11.3f + ph * 0.7f);
                energy = 1.38f * flk;
                range = std::clamp(scale * 3.2f, 2.8f, 6.2f);
            } else if (held_items[hi].wizard_palette >= 0) {
                const int palette = held_items[hi].wizard_palette;
                static constexpr float tempo[] = {3.1f, 6.4f, 11.2f, 2.3f};
                const float beat = std::sin(tempo[palette] * t_now + ph);
                const float ripple = std::cos(t_now * 17.8f + 0.5f * ph);
                energy = 1.32f + 0.19f * beat + (palette == 2 ? 0.19f : 0.046f) * ripple;
                range = std::clamp(scale * (3.15f + 0.15f * beat), 2.8f, 6.1f);
            } else if (held_items[hi].kind == kHeldMagicOrb) {
                const float pulse = 0.90f + 0.10f * std::sin(t_now * 5.2f + ph);
                energy = 1.42f * pulse;
                range = std::clamp(scale * 3.6f, 3.2f, 6.8f);
            } else {
                // Crystal wand / staff tip
                const float pulse = 0.92f + 0.08f * std::sin(t_now * 4.1f + ph);
                energy = 1.18f * pulse;
                range = std::clamp(scale * 3.0f, 2.6f, 5.8f);
            }
            point(tip_view, hrgb, energy * (boss ? 1.25f : 1.0f), range, 2.4f);
            hero_held_handled = true;
            break;
        }
        if (hero_held_handled) continue;
        // Green-barrel poison explosion (item BARPOI, object 0xA2 of /weapons): vivid emerald glow lighting walls & living fog!
        if (!blast_on && (o.obj_id & 0xFFFFu) == kOozeObject && mesh->mesh_type == 9 && ooze_model(ram, *mesh)) {
            constexpr float green_blast[3] = {0.26f, 1.00f, 0.18f};
            const float pos[3] = {o.model_view[9], o.model_view[10] + 1.2f, o.model_view[11]};
            point(pos, green_blast, 1.95f * (boss ? 1.3f : 1.0f), std::clamp(o.radius * 2.9f, scale * 3.2f, scale * 8.5f));
        }
        const bool weapons_pack = ooze_model(ram, *mesh);
        const uint32_t obj_idx = o.obj_id & 0xFFFFu;
        for (const Batch& batch : gpu_mesh(ram, *mesh).batches) {
            uint32_t tid = batch.tex;
            if (o.tex_override && tid != kNoTexture && (o.tex_sel < -1 ||
                (o.tex_sel >= 0 && (tid & 0xffff) == static_cast<unsigned>(o.tex_sel)))) tid = o.tex_override;
            const auto traits = tex_traits(ram, tid);
            uint8_t fxc = fx_batch_kind(ram, tid, batch.tex);
            if (!additive && !traits.luminous() && (fxc & 15u) != kFxFuse) continue;
            if ((fxc & 15u) == kFxFuse) {
                // Thrown / enemy lit bombs: warm orange (or icy/toxic) fuse light without making the dark iron bomb luminous
                float position[3];
                mat_xform(o.model_view, batch.center, position);
                const float col[3] = {(fxc & 16u) ? 0.42f : (fxc & 32u) ? 0.28f : 1.00f,
                                      (fxc & 16u) ? 0.88f : (fxc & 32u) ? 1.00f : 0.54f,
                                      (fxc & 16u) ? 1.00f : (fxc & 32u) ? 0.18f : 0.14f};
                point(position, col, 1.35f * (boss ? 1.25f : 1.0f), std::clamp(scale * 3.0f, 2.6f, 5.8f), 2.2f);
                continue;
            }
            if (weapons_pack && (fxc & 15u) == kFxExplosion) {
                if (obj_idx == 0x51u) fxc |= 32u;
                else if (obj_idx == 0x58u || obj_idx == 0x9Eu || obj_idx == 0x00u) fxc = kFxTorch;
                else if (obj_idx == 0x9Cu) fxc = kFxMagic | 16;
            }
            const bool is_expl = (fxc & 15u) == kFxExplosion;
            if (is_expl && blast_on) continue;                    // lit by the blast that stands for it (below)
            const bool is_big_expl = is_expl && ((fxc & 32u) != 0);
            float position[3];
            mat_xform(o.model_view, batch.center, position);
            const bool is_proj = is_expl || (traits.flags & TexNameTraits::kProjectile);
            const float expl_gain = is_big_expl ? 1.70f : (is_expl ? 1.45f : (is_proj ? 1.22f : 1.0f));
            // Keep opaque carved runes/warp pads glowing warmly without over-exposing heroes standing directly on top
            const float rune_damp = (!additive && !is_expl && fxc == kFxNone) ? 0.62f : 1.0f;
            const float power = state.c1[3] * (1.25f + std::max<int>(0, o.bright) / 255.f) * expl_gain * rune_damp;
            const float max_r = is_big_expl ? 9.5f : (is_expl ? 7.5f : (is_proj ? 6.5f : (boss ? 8.f : 5.f)));
            textured(position, tid, o.flags & 0x100 ? state.c1 : white, power * (boss ? 1.6f : 1.f),
                     std::clamp(o.radius * (is_expl ? 2.9f : (is_proj ? 2.35f : 2.f)), scale * (is_expl ? 2.8f : 1.5f), scale * max_r),
                     is_proj ? 2.5f : 1.0f);
        }
    }
    for (const auto& sprite : f.sprites) {
        if (!sprite.blit.address || !finish_for(ram, sprite.blit.tex).second) continue;
        auto state = blit_state(sprite.blit.flags, sprite.blit.colour, sprite.blit.alpha);
        textured(sprite.view_pos, sprite.blit.tex, state.c0,
                 state.c0[3] * (1.f - sprite.transparency / 255.f), scale * 2.f);
    }
    for (const auto& poly : f.polys) {
        if (poly.hidden || poly.count < 3 || !finish_for(ram, poly.tex).second ||
            poly.first_vertex > f.poly_vertices.size() || size_t(poly.count) > f.poly_vertices.size()-poly.first_vertex) continue;
        float center[3]{}, position[3];
        for (int i = 0; i < poly.count; ++i)
            for (int k = 0; k < 3; ++k) center[k] += f.poly_vertices[poly.first_vertex+i].pos[k] / poly.count;
        mat_xform(v.view_matrix, center, position);
        const auto state = poly_state(poly.colour, poly.alpha);
        textured(position, poly.tex, state.c0, state.c0[3], scale * 3.f);
    }
    for (const auto& system : f.psys) {
        if (system.evaluator == 255 || !system.particle_count || system.node_flags & 0x40000000u) continue;
        const auto tid = record_tid(ram, system.texture_record, f.state.model_count);
        if (!(system.node_flags & 0x800000u) && !finish_for(ram, tid).second) continue;
        float center[3]{}, rgb[3]{}, weight = 0.f, size = 0.f;
        for (size_t i = system.first_particle; i < f.particles.size() && i-system.first_particle < system.particle_count; ++i) {
            const auto& particle = f.particles[i];
            const float w = particle.bgra[3] / 255.f * std::sqrt(std::max(0.f, particle.size));
            if (!(w > 0)) continue;
            for (int k = 0; k < 3; ++k) {
                center[k] += w * particle.pos[k];
                rgb[k] += w * particle.bgra[2-k] / 255.f;
            }
            size = std::max(size, particle.size);
            weight += w;
        }
        if (!(weight > 0)) continue;
        for (int k = 0; k < 3; ++k) { center[k] /= weight; rgb[k] /= weight; }
        float local[3];
        mat_xform(v.view_matrix, center, local);
        textured(local, tid, rgb, std::min(weight * .12f, boss ? 4.f : 3.f),
                 scale * 1.5f + std::min(size, scale * 4.f));
    }
    if (f.state.game_state != 0x400fu) return;
    if (blast_on) for (const Blast& b : blasts.items()) {
        const BlastLight l = blast_light(b, fxr.now, blast_calm());
        const float at[3] = {b.pos[0], blast_base(b) + l.height, b.pos[2]};
        if (l.energy > 0.0f) world(at, l.rgb, l.energy * (boss ? 1.3f : 1.0f), std::clamp(l.range, scale * 2.8f, scale * 11.0f), 3.0f);
    }
    auto flash = [&](const GoreBurst& burst) {
        const float age = f.state.game_time - burst.born;
        if (burst.kind == kGoreKamikazeBlast) {
            if (blast_on) return;
            const float life = 0.62f;
            if (age < 0.0f || age >= life) return;
            const float t = age / life;
            const float k = (1.0f - t) * (1.0f - t);
            constexpr float kami_rgb[3] = {1.0f, 0.54f, 0.14f};
            world(burst.origin, kami_rgb, (boss ? 7.0f : 5.5f) * k,
                  std::clamp(burst.radius * (3.6f + 1.8f * t), scale * 6.0f, scale * 12.5f), 3.0f);
            return;
        }
        const float life = burst.kind == 6 ? .24f : .72f;
        if (burst.kind != 6 || age < 0 || age >= life) return; // only the hit flash is drawn (soft clouds removed), so only it lights
        const float t = age / life;
        world(burst.origin, burst.colour, (boss ? 5.f : 3.f) * (1.f-t)*(1.f-t),
              std::max(scale, burst.radius * (1.5f+t)));
    };
    for (const auto& burst : f.gore.bursts)
        if (burst.kind == kGoreKamikazeBlast || opt.gore_level || (opt.enhancements & kDeathSpectacle))
            flash(burst);
    for (const auto& burst : f.gore.impacts) flash(burst);
    if (opt.enhancements & kSummoningEffects) {
        // a spawn is a short bright flash (generator charge-up light removed, user 2026-11-26)
        for (const auto& s : f.gore.summons) {
            const float age = f.state.game_time - s.born;
            if (age < 0.f || age >= 0.6f) continue;
            const float t = 1.f - age / 0.6f;
            const float body[3] = {s.origin[0], s.origin[1] + s.height * 0.6f, s.origin[2]};
            world(body, s.colour.data(), (boss ? 4.5f : 3.4f) * t * t, std::max(scale * 1.5f, s.height * 3.2f));
        }
    }
    if (opt.enhancements & kProjectileFeedback) for (const auto& cue : f.gore.combat) {
        if (cue.cue == CombatCue::Chips || (cue.cue == CombatCue::Shot && !cue.luminous) || (cue.cue == CombatCue::Ring && blast_covers(cue.position))) continue;
        float power = 1.f;
        if (cue.cue != CombatCue::Shot) {
            const float life = cue.cue == CombatCue::Ring ? .36f : cue.cue == CombatCue::WeaponPulse ? .32f : .16f;
            power = 2.f * (1.f - cue.age/life);
        }
        world(cue.position, cue.colour.data(), power * 1.24f * (boss ? 1.6f : 1.f), (scale + cue.scale * 2.f) * 1.18f, 2.6f);
    }
    // Active & idle teleporter + level-exit portal light (illuminates world, hero, living fog & swirling white mist)
    for (const TeleportSite& ts : teleport_fx.sites()) {
        if (ts.kind == TeleportKind::IdlePad) {
            const float pulse = 0.84f + 0.16f * std::sin(f.state.game_time * 3.8f + static_cast<float>(ts.key & 0xFFu) * 0.6f);
            const float rgb[3] = {0.86f, 0.93f, 1.00f};
            const float lpos[3] = {ts.pos[0], ts.pos[1] + 1.4f, ts.pos[2]};
            world(lpos, rgb, 1.45f * pulse, std::clamp(ts.radius * 3.2f, scale * 2.2f, scale * 6.5f), 1.6f);
            continue;
        }
        const bool is_exit = (ts.kind == TeleportKind::LevelExit);
        const float pulse = 0.88f + 0.12f * std::sin(f.state.game_time * 14.0f + static_cast<float>(ts.hero_slot) * 1.7f);
        const float burst_boost = (ts.transit || (ts.onset && ts.kind == TeleportKind::Departure)) ? 1.85f : 1.0f;
        static constexpr float kRecallLight[4][3] = {
            {1.00f, 0.91f, 0.68f}, // P1 Gold-white
            {0.68f, 0.86f, 1.00f}, // P2 Sapphire-white
            {1.00f, 0.68f, 0.64f}, // P3 Crimson-white
            {0.68f, 0.98f, 0.76f}, // P4 Emerald-white
        };
        float rgb[3] = {
            is_exit ? 0.82f : 0.86f,
            is_exit ? 0.62f : 0.94f,
            is_exit ? 1.00f : 1.00f
        };
        if (ts.companion_recall && !is_exit) {
            const float* rc = kRecallLight[(ts.hero_slot >= 0 && ts.hero_slot < 4) ? ts.hero_slot : 1];
            rgb[0] = rc[0]; rgb[1] = rc[1]; rgb[2] = rc[2];
        }
        const float lpos[3] = {ts.pos[0], ts.pos[1] + ts.height * 0.48f, ts.pos[2]};
        const float energy = (is_exit ? 4.6f : 4.5f) * ts.intensity * pulse * burst_boost;
        const float range = std::clamp(ts.radius * (is_exit ? 5.2f : 4.8f), scale * 3.0f, scale * 11.0f);
        world(lpos, rgb, energy, range, 3.2f);
    }
    // Active floor/wall danger emitter lights (fire, toxic, frost, electric) synced to real damage timing
    for (const TrapEmitter& te : trap_fx.emitters()) {
        const float flk = 0.86f + 0.14f * std::sin(f.state.game_time * 18.0f + static_cast<float>(te.key & 0xFFu) * 0.9f);
        float rgb[3] = {1.00f, 0.48f, 0.12f};
        if (te.element == TrapElement::Toxic) { rgb[0] = 0.28f; rgb[1] = 1.00f; rgb[2] = 0.20f; }
        else if (te.element == TrapElement::FrostSteam) { rgb[0] = 0.68f; rgb[1] = 0.90f; rgb[2] = 1.00f; }
        else if (te.element == TrapElement::Electric) { rgb[0] = 0.48f; rgb[1] = 0.82f; rgb[2] = 1.00f; }
        const float lpos[3] = {te.pos[0] + te.dir[0] * 1.4f, te.pos[1] + te.dir[1] * 1.4f + 0.6f, te.pos[2] + te.dir[2] * 1.4f};
        const float energy = (te.phase == TrapPhase::Damaging ? 3.2f : 1.0f) * te.intensity * flk;
        const float range = std::clamp(te.radius * (te.phase == TrapPhase::Damaging ? 3.8f : 2.2f), scale * 2.5f, scale * 8.5f);
        world(lpos, rgb, energy, range, 2.2f);
    }
    // Enhanced Magic Potion attack lights (illuminates dungeon, heroes, RT shadows & volumetric froxel clouds!)
    for (const MagicSite& ms : magic_fx.sites()) {
        const uint8_t el = static_cast<uint8_t>(ms.element) & 3u;
        const MagicElementStyle& es = kMagicElementStyle[el];
        const float flk = (ms.element == MagicElement::Electric)
            ? (0.78f + 0.36f * std::fabs(std::sin(f.state.game_time * 38.0f + static_cast<float>(ms.key & 0xFFu))))
            : (0.90f + 0.14f * std::sin(f.state.game_time * 14.0f + static_cast<float>(ms.key & 0xFFu)));
        const float lpos[3] = {
            ms.pos[0],
            (ms.mode == MagicMode::Shot ? ms.pos[1] : std::max(ms.pos[1], ms.feet[1] + 3.2f)),
            ms.pos[2]
        };
        float energy = 4.0f, range = scale * 6.0f, prio = 4.0f;
        if (ms.mode == MagicMode::Blast) {
            energy = (ms.element == MagicElement::Light ? 5.2f : 4.8f) * ms.intensity * flk;
            range = std::clamp(ms.area_radius * 1.45f, scale * 6.0f, scale * 16.0f);
            prio = 5.5f;
        } else if (ms.mode == MagicMode::Shield) {
            energy = 3.6f * ms.intensity * flk;
            range = std::clamp(ms.radius * 3.2f, scale * 4.5f, scale * 10.5f);
            prio = 4.4f;
        } else if (ms.mode == MagicMode::Shot) {
            energy = 4.2f * ms.intensity * flk;
            range = std::clamp(scale * 5.2f, 12.0f, 24.0f);
            prio = 4.0f;
        } else if (ms.mode == MagicMode::Cast) {
            energy = 3.8f * ms.intensity;
            range = std::clamp(scale * 4.5f, 10.0f, 20.0f);
            prio = 3.8f;
        } else {
            energy = 2.8f * ms.intensity;
            range = std::clamp(scale * 3.8f, 9.0f, 18.0f);
            prio = 3.2f;
        }
        world(lpos, es.light_rgb, energy, range, prio);
    }
    // Enhanced Turbo, Team Combo, Rage Aura & Power-Up dynamic/RT lights (all 16 characters, balanced dark-gothic contrast!)
    for (const TurboSite& ts : turbo_fx.sites()) {
        const TurboCharStyle& cs = turbo_char_style(ts.char_kind);
        float rgb[3] = {cs.primary_rgb[0], cs.primary_rgb[1], cs.primary_rgb[2]};
        if (ts.kind == TurboKind::BreathFire || ts.kind == TurboKind::FireShield || ts.kind == TurboKind::Phoenix) {
            rgb[0] = 1.00f; rgb[1] = 0.44f; rgb[2] = 0.10f;
        } else if (ts.kind == TurboKind::BreathElec || ts.kind == TurboKind::GauntletElec || ts.kind == TurboKind::LightShield) {
            rgb[0] = 0.36f; rgb[1] = 0.78f; rgb[2] = 1.00f;
        } else if (ts.kind == TurboKind::BreathAcid || ts.kind == TurboKind::GauntletAcid) {
            rgb[0] = 0.34f; rgb[1] = 1.00f; rgb[2] = 0.22f;
        } else if (ts.kind == TurboKind::HammerChop) {
            rgb[0] = 1.00f; rgb[1] = 0.52f; rgb[2] = 0.12f;
        } else if (ts.kind == TurboKind::SuperShot) {
            rgb[0] = 0.78f; rgb[1] = 1.00f; rgb[2] = 0.44f;
        } else if (ts.kind == TurboKind::InvulnGold || ts.kind == TurboKind::AntiDeathRevive) {
            rgb[0] = 1.00f; rgb[1] = 0.88f; rgb[2] = 0.42f;
        } else if (ts.kind == TurboKind::Invuln || ts.kind == TurboKind::ReflectArmor) {
            rgb[0] = 0.78f; rgb[1] = 0.90f; rgb[2] = 1.00f;
        } else if (cs.is_twin) {
            for (int k = 0; k < 3; ++k) rgb[k] = 0.65f * cs.primary_rgb[k] + 0.35f * cs.twin_rgb[k];
        }
        const float phase_seed = static_cast<float>(ts.key & 0xFFu) * 0.37f;
        const float flk = (ts.kind == TurboKind::BreathElec || ts.kind == TurboKind::LightShield || ts.kind == TurboKind::GauntletElec)
            ? (0.80f + 0.32f * std::fabs(std::sin(f.state.game_time * 34.0f + phase_seed)))
            : (0.92f + 0.12f * std::sin(f.state.game_time * 13.0f + phase_seed));
        const float fwd_x = std::sin(ts.heading), fwd_z = std::cos(ts.heading);
        float lpos[3] = {ts.pos[0], std::max(ts.pos[1], ts.feet[1] + 2.8f), ts.pos[2]};
        float energy = 0.0f, range = scale * 4.0f, prio = 2.0f;
        switch (ts.kind) {
        case TurboKind::RageAura:
            break;
        case TurboKind::TurboA:
            lpos[0] += fwd_x * 2.2f; lpos[2] += fwd_z * 2.2f;
            energy = 3.1f * ts.intensity * flk;
            range = std::clamp(ts.radius * 2.4f, scale * 4.2f, scale * 9.0f);
            prio = 3.6f;
            break;
        case TurboKind::TurboB:
            lpos[0] += fwd_x * 2.5f; lpos[2] += fwd_z * 2.5f;
            energy = 4.2f * ts.intensity * flk;
            range = std::clamp(ts.radius * 2.1f, scale * 5.5f, scale * 12.0f);
            prio = 4.6f;
            break;
        case TurboKind::TurboC:
        case TurboKind::ComboFinisher:
            energy = 5.2f * ts.intensity * flk;
            range = std::clamp(ts.radius * 1.9f, scale * 7.2f, scale * 15.5f);
            prio = 5.4f;
            break;
        case TurboKind::ComboSetup:
        case TurboKind::ComboActive:
            energy = 3.6f * ts.intensity * flk;
            range = std::clamp(ts.radius * 2.2f, scale * 5.0f, scale * 11.0f);
            prio = 4.2f;
            break;
        case TurboKind::BreathFire:
        case TurboKind::BreathElec:
        case TurboKind::BreathAcid:
            lpos[0] += fwd_x * 5.2f; lpos[2] += fwd_z * 5.2f;
            energy = 4.5f * ts.intensity * flk;
            range = std::clamp(scale * 7.5f, 14.0f, 30.0f);
            prio = 4.8f;
            break;
        case TurboKind::HammerChop:
            lpos[0] += fwd_x * 2.8f; lpos[2] += fwd_z * 2.8f;
            energy = 4.8f * ts.intensity * flk;
            range = std::clamp(scale * 7.2f, 14.0f, 28.0f);
            prio = 4.8f;
            break;
        case TurboKind::SuperShot:
        case TurboKind::GauntletElec:
        case TurboKind::GauntletAcid:
            lpos[0] += fwd_x * 3.0f; lpos[2] += fwd_z * 3.0f;
            energy = 3.8f * ts.intensity * flk;
            range = std::clamp(scale * 5.5f, 12.0f, 24.0f);
            prio = 4.0f;
            break;
        case TurboKind::FireShield:
        case TurboKind::LightShield:
            energy = (ts.onset ? 4.4f : 2.65f) * ts.intensity * flk;
            range = std::clamp(scale * 4.8f, 10.0f, 20.0f);
            prio = ts.onset ? 4.4f : 3.2f;
            break;
        case TurboKind::AntiDeathRevive:
            energy = 5.4f * ts.intensity;
            range = std::clamp(scale * 8.5f, 16.0f, 34.0f);
            prio = 5.5f;
            break;
        case TurboKind::InvulnGold:
        case TurboKind::Invuln:
        case TurboKind::ReflectArmor:
            energy = (ts.kind == TurboKind::InvulnGold ? 2.1f : 1.45f) * ts.intensity;
            range = scale * 3.4f;
            prio = 2.4f;
            break;
        case TurboKind::TransformBurst:
        case TurboKind::Phoenix:
        case TurboKind::SpeedBoost:
            energy = (ts.kind == TurboKind::TransformBurst ? 3.2f : 1.55f) * ts.intensity;
            range = scale * 3.6f;
            prio = 2.5f;
            break;
        default:
            break;
        }
        if (energy > 0.05f) world(lpos, rgb, energy, range, prio);
    }
}
