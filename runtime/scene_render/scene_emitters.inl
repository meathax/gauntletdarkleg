// Member definitions of SceneRenderer::Impl. Texture names come from the sparse
// directories in the game's objects.rom packs. Unnamed additive draws also emit.
static bool luminous_texture(std::string_view name) {
    while (!name.empty() && name.back() >= '0' && name.back() <= '9') name.remove_suffix(1);
    for (auto word : {"GLOW", "FLAME", "LIGHTNING", "SPARK", "PLASMA", "LAVAFLOW",
                      "FIREBALL", "HANDGLOW", "ENERGYBODY", "LIGHTRAY", "BEACON", "LANTERN", "CANDLE"})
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
                        "EXPLBIG_", "EXPLDSML_", "FBALL_EXP", "FBALL_EXP_ARC", "FBALL_EXP_GRN", "FBALL_LP",
                        "DEM_FBALL", "POT_ACID", "POT_ACID_FX", "POT_ARC", "BIO_ARC", "DEATH_ARC",
                        "GARARC", "SUPER_ARC", "TRANSPORTBEAM", "WRAATCK01FLARE", "WRAROARHIT",
                        "TORCH", "TORCHA", "TORCHB", "TORCHC", "LAMPA", "LAMPB", "LAMPC"})
        if (name == family) return true;
    return false;
}

void gather_dynamic_lights(const GuestRam& ram, const SceneFrame& f, const ViewState& v, gdl::rt::Params& p) {
    constexpr unsigned budgets[] = {0, 4, 8, 16, 24};
    constexpr unsigned pt_budgets[] = {0, 40, 72, 128};     // path tracing: every effect light, sampled as an area light
    const unsigned limit = p.pt_level > 0 ? pt_budgets[std::clamp(p.pt_level, 0, 3)]
                                          : budgets[std::clamp(std::max(p.level, p.gi_level), 0, 4)];
    if (!limit) return;
    float scores[gdl::rt::kMaxLights]{};
    const float scale = std::max(p.scene_scale, 0.5f);
    const bool boss = f.state.game_state == 0x400fu && ram.u32(0x8021D168u) != 0; // G_BOSS_FIGHT
    auto point = [&](const float* pos, const float* rgb, float energy, float range) {
        const float distance = std::hypot(pos[0], pos[1], pos[2]);
        if (!(range > 0 && pos[2] + range > 0 && energy > 0)) return;
        const float score = energy * std::max({rgb[0], rgb[1], rgb[2]}) * range / (distance + range);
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
        if (slot == limit) {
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
    auto world = [&](const float* pos, const float* rgb, float energy, float range) {
        float local[3];
        mat_xform(v.view_matrix, pos, local);
        point(local, rgb, energy, range);
    };
    constexpr float white[] = {1.f, 1.f, 1.f};
    for (const auto& source : f.lights)
        if (!(source.flags & 2)) world(source.pos, white, source.intensity_scaled * (p.pt_level > 0 ? 0.35f : 1.f),
                                      source.range > 0 ? source.range : scale * 12.f);

    auto textured = [&](const float* position, uint32_t tid, const float* tint, float energy, float range) {
        const Tex tex = tid == kNoTexture ? Tex{} : texture(ram, tid);
        float rgb[3];
        for (int k = 0; k < 3; ++k) rgb[k] = tint[k] * (tex.valid ? tex.emitter_rgb[k] : 1.f);
        point(position, rgb, energy, range);
    };
    for (auto index : f.draw_order) {
        const auto& o = f.objects[index];
        const Mesh* mesh = geo.get(ram, o);
        if (!mesh || mesh->tris.empty()) continue;
        const auto state = object_state(o, *mesh, o.model_view[11], f.state.shade);
        if (state.blend_src == 2 && state.blend_dst == 0) continue; // multiplicative shadow/smoke
        const bool additive = (state.blend_src == 1 && state.blend_dst == 4) ||
                              (state.blend_src == 4 && state.blend_dst == 1);
        for (const Batch& batch : gpu_mesh(ram, *mesh).batches) {
            uint32_t tid = batch.tex;
            if (o.tex_override && tid != kNoTexture && (o.tex_sel < -1 ||
                (o.tex_sel >= 0 && (tid & 0xffff) == static_cast<unsigned>(o.tex_sel)))) tid = o.tex_override;
            if (!additive && !finish_for(ram, tid).second) continue;
            float position[3];
            mat_xform(o.model_view, batch.center, position);
            const float power = state.c1[3] * (1.25f + std::max<int>(0, o.bright) / 255.f);
            textured(position, tid, o.flags & 0x100 ? state.c1 : white, power * (boss ? 1.6f : 1.f),
                     std::clamp(o.radius * 2.f, scale * 1.5f, scale * (boss ? 8.f : 5.f)));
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
    auto flash = [&](const GoreBurst& burst) {
        const float age = f.state.game_time - burst.born;
        const float life = burst.kind == 6 ? .24f : .72f;
        if (burst.kind == kGoreMistBurst || burst.kind == kGoreHitPuff || age < 0 || age >= life) return; // spray mist and hit puffs are unlit
        const float t = age / life;
        world(burst.origin, burst.colour, (boss ? 5.f : 3.f) * (1.f-t)*(1.f-t),
              std::max(scale, burst.radius * (1.5f+t)));
    };
    if (opt.gore_level || (opt.enhancements & kDeathSpectacle))
        for (const auto& burst : f.gore.bursts) flash(burst);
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
        if (cue.cue == CombatCue::Chips || (cue.cue == CombatCue::Shot && !cue.luminous)) continue;
        float power = 1.f;
        if (cue.cue != CombatCue::Shot) {
            const float life = cue.cue == CombatCue::Ring ? .36f : cue.cue == CombatCue::WeaponPulse ? .32f : .16f;
            power = 2.f * (1.f - cue.age/life);
        }
        world(cue.position, cue.colour.data(), power * (boss ? 1.6f : 1.f), scale + cue.scale * 2.f);
    }
}
