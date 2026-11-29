// Member definitions of SceneRenderer::Impl: de-lit albedo for the ray-traced frames (scene_delit.h,
// docs/NEXTGEN_OPTIONS_delit.md). Nothing here runs unless the renderer was created with a ray-traced scene.

    // Constructor, after the ray-traced lighting was created (rt is set).
    void delit_configure() {
        const int level = opt.delit_albedo >= 0 ? std::min(opt.delit_albedo, 2) : parse_delit_level(std::getenv("GDL_SCENE_DELIT"));
        delit_level = opt.exact565 ? 0u : static_cast<unsigned>(level);
        delit_chars = false;   // 2026-11-26: strong no longer de-lights characters (their painted shading is their form; flat and pale without it)
        delit_p = delit_params(static_cast<int>(delit_level));
        // expert tuning: GDL_SCENE_DELIT_TUNE=k_low,k_mid,k_shadow,k_highlight,knee (docs/NEXTGEN_OPTIONS_delit.md)
        if (const char* v = std::getenv("GDL_SCENE_DELIT_TUNE"))
            std::sscanf(v, "%f,%f,%f,%f,%f", &delit_p.k_low, &delit_p.k_mid, &delit_p.k_shadow, &delit_p.k_highlight, &delit_p.knee);
        if (const char* v = std::getenv("GDL_SCENE_DELIT_CHARS")) delit_chars = delit_level > 0 && std::atoi(v) != 0;
        // light-mapped world: the baked light map already holds the static lights (torches, lava, lamps); see
        // docs/NEXTGEN_OPTIONS_delit.md section 3 for the measurement behind the default
        delit_lm_blend = delit_level ? 1.0f : 0.0f;
        if (const char* v = std::getenv("GDL_SCENE_DELIT_LM")) delit_lm_blend = delit_level ? std::clamp(std::strtof(v, nullptr), 0.0f, 1.0f) : 0.0f;
        if (debug_log || std::getenv("GDL_SCENE_DELIT_LOG"))
            std::fprintf(stderr, "scene renderer: de-lit albedo level %u (characters %d, light-map blend %.2f)\n", delit_level,
                         delit_chars ? 1 : 0, delit_lm_blend);
    }

    // Any thread (prepare()): the de-lit copy of a world texture, as a texture of its own. Textures the estimator leaves
    // as they are (tiny, see-through, flat, glowing) get none and keep their texels in the ray-traced frames too.
    void delit_prepare(PreparedTexture& out, const uint8_t* rgba, uint32_t w, uint32_t h, uint32_t texture_mode) {
        if (!delit_level) return;
        std::vector<uint8_t> texels;
        if (!delit_texture(rgba, w, h, (texture_mode & 0x40) != 0, (texture_mode & 0x80) != 0, delit_p, texels))
            return;
        out.delit = prepare(texels.data(), w, h, texture_mode, false);
    }

    // Render thread, per opaque batch of a ray-traced frame: draw it with the de-lit copy? Only surfaces whose light the
    // ray tracing takes over: opaque, not an effect, glow, smoke, water or glass, not a luminous texture (torch flames,
    // lava, beams keep their painted light), not a glass / gem / rune / fire / lava pack entry; vertex-lit surfaces
    // (characters, pickups) only when delit_chars.
    bool delit_use(const Tex& t, const SurfaceMaterial& material, const DrawState& ds, uint32_t rtclass,
                   std::pair<TextureFinish, bool> finish) const {
        if (!delit_level || !rt_frame || !t.valid || !t.delit_srv || !ds.zwrite) return false;
        if (ds.blend_src == 1 && ds.blend_dst == 4) return false;                 // additive
        if (material.cls == MaterialClass::kEmissiveEffect || material.cls == MaterialClass::kSmoke ||
            material.cls == MaterialClass::kWater || material.cls == MaterialClass::kGlass)
            return false;
        // The game draws its light-mapped world with the alpha blend (src alpha, 1 - src alpha) and depth writes, so the
        // classifier calls most of it "transparent surface": keep those whose texels are solid (opaque or hard cut-out);
        // soft see-through textures (veils, light shafts, glass panes) keep their texels.
        if (material.cls == MaterialClass::kTransparentSurface && !t.opaque && !t.cutout) return false;
        if (finish.second || finish.first == TextureFinish::Liquid || finish.first == TextureFinish::Vapour) return false;
        if (t.mat_srv) {
            const uint32_t pr = t.mat.profile;           // tools/materials/profiles.py ids
            if (pr == 16 || pr == 17 || pr == 18 || pr == 19 || pr == 20 || pr == 21) return false;   // water glass lava fire gem rune
        }
        if (rtclass == 2u && !delit_chars) return false;
        return true;
    }
