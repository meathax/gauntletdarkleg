// Member definitions of SceneRenderer::Impl: explosions (explosion_events.h, explosion_fx.h; docs/scene_render.md, "Explosions").
// Included from scene_gpu_fx.inl. The arcade shows an explosion as one flat card with a painted fireball. Here its place, kind and
// first moment are taken from that card (or from the gore burst of a barrel carrier) and a filmed gas simulation, sparks, dust,
// light, a pressure wave, debris and a mark on the ground take its place. Nothing is written to the guest.

std::unique_ptr<ExplosionFx> blast_fx;
bool blast_fx_failed = false;
bool blast_on = false;                     // this picture: the films are there
BlastList blasts;
std::unordered_map<uint32_t, std::vector<BlastPiece>> blast_debris;      // by the seed of the blast
std::vector<uint16_t> blast_parts[static_cast<size_t>(BlastStuff::kCount)];   // parts of debris.gkit by their kind
ExplosionFx::Draw blast_draws;             // of the current picture or pane
unsigned blast_view = 0;
static_assert(ExplosionFx::kSlots == 4, "kSrvBlast (scene_renderer.cpp) reserves 4 descriptors");

// GDL_SCENE_BLAST=0: the arcade's card (comparison); 2: wait for the films (offline pictures)
static int blast_mode() {
    static const int mode = [] { const char* e = std::getenv("GDL_SCENE_BLAST"); return e && *e >= '0' && *e <= '2' ? *e - '0' : 1; }();
    return mode;
}
bool blast_wanted() const { return opt.gpu_fx > 0 && !opt.exact565 && !blast_fx_failed && blast_mode() != 0 && fxr.gpu && fxr.gpu->has_particles(); }
bool blast_calm() const { return spfx.reduced_motion || !spfx.flash; }        // no flash, no flicker, no pressure wave

void blast_start() {
    if (blast_fx || !blast_wanted()) return;
    ExplosionFx::Setup s;
    s.device = device.get(); s.msaa = opt.msaa; s.cache_dir = opt.shader_cache_dir;
    if (const char* e = std::getenv("GDL_BLAST_ASSETS"); e && *e) s.folders.push_back(e);
    s.folders.push_back(executable_folder() + "/fx/explosion");
    s.folders.push_back("assets/fx/explosion");
    s.cpu = srv_cpu(kSrvBlast); s.gpu = srv_gpu(kSrvBlast); s.srv_inc = srv_inc;
    blast_fx = std::make_unique<ExplosionFx>(std::move(s));
}

// Once per picture or pane, before anything asks for a blast.
void blast_begin(bool restart) {
    blast_on = false;
    if (restart) blasts.clear();
    blasts.expire(fxr.now);
    if (blast_debris.size() > blasts.items().size())
        std::erase_if(blast_debris, [&](const auto& d) { return std::none_of(blasts.items().begin(), blasts.items().end(), [&](const Blast& b) { return b.seed == d.first; }); });
    if (!blast_wanted()) return;
    blast_start();
    try {
        const auto retire = [&](ID3D12Resource* r) { Com<ID3D12Resource> keep; *keep.put() = r; fx->pending_uploads.push_back(std::move(keep)); };
        blast_on = blast_fx->ready(blast_mode() == 2) && blast_fx->record_uploads(cmd.get(), blast_mode() == 2 ? ~0ull : 10ull << 20, retire);
    } catch (const std::exception& e) {
        std::fprintf(stderr, "scene renderer: filmed explosions not available: %s\n", e.what());
        blast_fx.reset();
        blast_fx_failed = true;
    }
}

Blast blast_make(const GuestRam& ram, uint64_t key, BlastKind kind, const float world[3], float arcade_radius, bool spreads) const {
    const BlastLook& look = blast_look(kind);
    Blast b;
    b.key = key; b.kind = kind; b.born = b.seen = fxr.now;
    b.radius = std::clamp(arcade_radius * look.radius, look.lo, look.hi);
    std::copy_n(world, 3, b.pos);
    gdl::scene::GroundHit hit;
    b.ground = gdl::scene::GroundProbe(ram).probe(world[0], world[2], world[1] + 0.5f, hit) == gdl::scene::Ground::kHit;
    b.floor = b.ground ? hit.y : world[1] - 1.0e3f;
    b.spreads = spreads;
    // over the hero's hand and clear of the mesh, which hides what is in it
    if (spreads && b.ground) b.pos[1] = std::max(b.pos[1], b.floor + std::min(6.4f, 0.8f * arcade_radius));
    b.seed = fx_hash(static_cast<uint32_t>(std::lround(world[0] * 16.0f)), static_cast<uint32_t>(std::lround(world[2] * 16.0f)), static_cast<uint32_t>(std::lround(fxr.now * 60.0f)));
    return b;
}
// The game shows an explosion. True: a blast stands for it and its own card is left out. `marks`: it may leave one on the ground;
// `spreads`: it is the wave of a potion (Blast::spreads).
bool blast_see(const GuestRam& ram, uint64_t key, BlastKind kind, const float world[3], float arcade_radius, bool marks, bool spreads = false) {
    if (!blast_on) {
        if (marks && fxr.book.first_sight(key, fxr.frame)) blast_marks(blast_make(ram, key, kind, world, arcade_radius, false));
        return false;
    }
    const BlastFilm& film = blast_fx->film();
    if (const Blast* known = blasts.find(key, fxr.now)) return fxr.now - known->born < film.length(known->book) / known->rate() + 0.3f;
    const Blast b = blast_make(ram, key, kind, world, arcade_radius, spreads);
    bool fresh = false;
    const Blast* s = blasts.see(b, fxr.now, &fresh);
    if (fresh) blasts.cast(static_cast<unsigned>(film.books.size()));
    if (fxr.debug && fresh) std::fprintf(stderr, "fx: blast kind %d at %.1f %.1f %.1f ground %.1f radius %.2f (arcade %.2f) film %u t %.3f\n", int(s->kind), s->pos[0], s->pos[1], s->pos[2], s->floor, s->radius, arcade_radius, s->book, fxr.now);
    if (fresh && marks) blast_marks(*s);
    if (fresh) blast_debris[s->seed] = blast_pieces(*s, opt.gpu_fx >= 2, gdl::scene::GroundProbe(ram));
    return true;
}

// A flame card the game puts inside a filmed blast (what it hit burns up) is part of that fire. True: leave the card out; the smoke
// would cover it everywhere but on the pieces that fly in front, where it looked like a painted tile.
bool blast_takes(uint64_t key, const float p[3]) {
    if (!blast_on) return false;
    const BlastFilm& film = blast_fx->film();
    if (const Blast* known = blasts.find(key, fxr.now)) return fxr.now - known->born < film.length(known->book) / known->rate() + 0.3f;
    for (const Blast& b : blasts.items()) {
        const float x = p[0] - b.pos[0], y = p[1] - b.pos[1], z = p[2] - b.pos[2];
        if (fxr.now - b.born < 0.6f && x * x + y * y + z * z < 1.7f * b.radius * b.radius) { blasts.join(b.key, key, fxr.now); return true; }
    }
    return false;
}

// Height the film stands on: the ground, or a little under a blast in the air.
static float blast_base(const Blast& b) {
    const float up = b.pos[1] - b.floor;
    return b.ground && up < 1.5f * b.radius ? b.floor : b.pos[1] - 0.6f * b.radius;
}

void blast_marks(const Blast& b) {
    const float up = b.pos[1] - b.floor;
    if (!b.ground || up > 2.2f * b.radius) return;
    const BlastLook& look = blast_look(b.kind);
    const float near_ = std::clamp(1.4f - 0.5f * up / b.radius, 0.35f, 1.0f);            // the higher it goes off, the fainter
    const float at[3] = {b.pos[0], b.floor + 0.1f, b.pos[2]};
    DecalDesc d = fx_decal(look.hue == BlastHue::kAcid ? DecalKind::kAcid : look.hue == BlastHue::kCold ? DecalKind::kFrost : DecalKind::kScorch,
                           at, b.radius * look.scorch, fxr.now, b.seed);
    d.above = 2.4f; d.below = 1.6f;
    d.opacity *= near_;
    d.born = fxr.now + 0.05f; d.fade_in = 0.30f;                                          // the film lies over it, it need not wait
    fxr.decals.add(d, fxr.now);
}

// What the picture of this view needs of every blast.
void blast_collect(const SceneFrame&, const ViewState& v) {
    blast_draws.clear();
    if (!blast_on) return;
    const BlastFilm& film = blast_fx->film();
    const bool high = opt.gpu_fx >= 2, calm = blast_calm();
    float rows[3][4];
    rows_from(v.view_matrix, rows);
    const float near_z = v.near_z > 0.0f ? v.near_z : 1.0f;
    const float px = std::fabs(v.yscale) * static_cast<float>(opt.height) / 384.0f;       // pixels a unit is high at distance 1
    const float up[3] = {rows[0][1], rows[1][1], rows[2][1]};
    std::vector<std::pair<float, BlastCard>> cards;
    for (const Blast& b : blasts.items()) {
        const float age = fxr.now - b.born;
        if (age < 0.0f) continue;
        const BlastLook& look = blast_look(b.kind);
        const float R = b.radius, t = age * b.rate(), length = film.length(b.book), base = blast_base(b);
        const float foot[4] = {b.pos[0], base, b.pos[2], 1.0f};
        float g[3];
        for (int k = 0; k < 3; ++k) g[k] = rows[k][0] * foot[0] + rows[k][1] * foot[1] + rows[k][2] * foot[2] + rows[k][3];
        if (g[2] + 3.0f * R < near_z) continue;                                          // behind the camera
        if (t < length) {
            const auto& book = film.books[b.book];
            const BlastFilm::At at = film.at(b.book, t);
            const BlastFrame &fa = book[at.a], &fb = book[at.b];
            const float yc = (fa.height + (fb.height - fa.height) * at.f + blast_lift(t)) * R;
            float c[3], n[3], r[3], u[3];
            for (int k = 0; k < 3; ++k) c[k] = g[k] + up[k] * yc;
            const float dist = std::max(std::sqrt(c[0] * c[0] + c[1] * c[1] + c[2] * c[2]), 1.0e-3f);
            for (int k = 0; k < 3; ++k) n[k] = -c[k] / dist;                              // towards the viewer
            r[0] = n[1] * up[2] - n[2] * up[1]; r[1] = n[2] * up[0] - n[0] * up[2]; r[2] = n[0] * up[1] - n[1] * up[0];
            const float rl = std::sqrt(r[0] * r[0] + r[1] * r[1] + r[2] * r[2]);
            if (rl > 1.0e-3f) for (float& x : r) x /= rl; else { r[0] = 1.0f; r[1] = r[2] = 0.0f; }
            u[0] = r[1] * n[2] - r[2] * n[1]; u[1] = r[2] * n[0] - r[0] * n[2]; u[2] = r[0] * n[1] - r[1] * n[0];
            const float lean = up[0] * u[0] + up[1] * u[1] + up[2] * u[2];
            const float turn = b.ground ? b.roll : 2.0f * b.roll, ct = std::cos(turn), st = std::sin(turn);      // on the ground it stands on its foot
            for (int k = 0; k < 3; ++k) { const float x = r[k], y = u[k]; r[k] = ct * x + st * y; u[k] = ct * y - st * x; }
            const float lift = blast_lift(t);
            const float oa = ((fa.height + lift) * R - yc) * lean, ob = ((fb.height + lift) * R - yc) * lean;
            const float ha = fa.half * R, hb = fb.half * R;
            // inside or next to the cloud the camera would see nothing but it
            const float open = std::clamp((dist / R - 0.55f) / 0.75f, 0.0f, 1.0f);
            const float opacity = open * open * (3.0f - 2.0f * open) * std::clamp((1.0f - t / length) * 12.0f, 0.0f, 1.0f);
            if (opacity > 0.004f) {
                BlastCard d;
                for (int k = 0; k < 3; ++k) { d.c[k] = c[k]; d.ax[k] = r[k]; d.ay[k] = u[k]; d.smoke[k] = look.smoke[k]; }
                d.c[3] = std::max(ha + std::fabs(oa), hb + std::fabs(ob));
                d.ax[3] = b.mirror ? -1.0f : 1.0f; d.ay[3] = opacity;
                d.a[0] = -oa; d.a[1] = ha; d.a[2] = static_cast<float>(at.a); d.a[3] = fa.motion;
                d.b[0] = -ob; d.b[1] = hb; d.b[2] = static_cast<float>(at.b); d.b[3] = fb.motion;
                d.k[0] = at.f; d.k[1] = static_cast<float>(b.book); d.k[2] = fx_unit(b.seed); d.k[3] = static_cast<float>(look.hue);
                d.smoke[3] = look.cover * blast_thin(t, look.linger);
                d.heat[0] = blast_gain(t); d.cool[0] = blast_cool(t); d.cool[1] = blast_glow(t); d.cool[2] = 0.6f; d.cool[3] = 0.2f;
                d.heat[1] = std::max(0.0f, std::log2(static_cast<float>(blast_fx->cell()) / (2.0f * ha) / (px / std::max(dist, near_z))));
                d.heat[2] = R; d.heat[3] = high ? 1.0f : 0.0f;
                cards.emplace_back(dist, d);
            }
        }
        const float spark_life = 1.9f * look.spark_life;
        const float front = 1.0f - std::exp(-age * 9.0f), dust_u = age / 0.30f;
        const bool dust = b.ground && b.pos[1] - b.floor < 1.4f * R && R > 1.6f && dust_u < 1.0f;
        const float flash = calm || age > 0.075f ? 0.0f : 0.80f * std::exp(-age / 0.024f);
        const bool sparks = age < spark_life;
        if (!sparks && !dust && flash <= 0.0f) continue;
        BlastGpu d;
        std::copy_n(b.pos, 3, d.pos); d.pos[3] = R;
        if (b.ground && b.pos[1] - b.floor < 1.5f * R) d.pos[1] = b.floor + 0.45f * R;    // the heart of the filmed fire
        d.prm[0] = age; d.prm[1] = b.ground ? b.floor : -1.0e9f; d.prm[2] = static_cast<float>(look.hue); d.prm[3] = 1.0f / 48.0f;
        const float size = std::clamp(std::sqrt(R / 3.3f), 0.55f, 1.15f);
        d.spark[0] = look.spark_speed * size; d.spark[1] = look.spark_life; d.spark[2] = std::clamp(R / 3.3f, 0.7f, 1.1f); d.spark[3] = 1.0f;
        d.dust[0] = R * (0.75f + 2.7f * front); d.dust[1] = R * (0.20f + 0.45f * dust_u);
        d.dust[2] = dust ? 0.36f * std::pow(1.0f - dust_u, 1.4f) * std::min(1.0f, age / 0.02f) : 0.0f; d.dust[3] = 0.25f + 0.75f * dust_u;
        const float eye = std::sqrt(g[0] * g[0] + g[1] * g[1] + g[2] * g[2]) / R;
        d.flash[0] = flash * std::clamp((eye - 0.8f) / 1.2f, 0.0f, 1.0f); d.flash[1] = 1.8f * R;
        d.seed[0] = b.seed; d.seed[1] = fx_hash(b.seed, 3u, 9u);
        blast_draws.blasts.push_back(d);
        blast_draws.sparks.push_back(sparks ? look.sparks[high ? 1 : 0] : 0u);
    }
    std::sort(cards.begin(), cards.end(), [](const auto& p, const auto& q) { return p.first > q.first; });
    for (const auto& c : cards) blast_draws.cards.push_back(c.second);
    blast_collect_puffs(rows, near_z, px, cards.empty() ? 0.0f : cards.back().second.c[2]);
}

// The fire some pieces drag along: licks of flame left on the way, which rise, shrink and end as a wisp of smoke. When the piece
// lies still they go on for a moment as a small flame on it. `card_z`: distance of the nearest cloud.
void blast_collect_puffs(const float rows[3][4], float near_z, float px, float card_z) {
    std::vector<BlastPuff> front;
    const bool high = opt.gpu_fx >= 2;
    for (const Blast& b : blasts.items()) {
        const auto found = blast_debris.find(b.seed);
        const float age = fxr.now - b.born;
        if (found == blast_debris.end() || age < 0.0f || age > 3.6f) continue;
        for (const BlastPiece& p : found->second) {
            if (p.burn <= 0.0f || age > p.burn + 0.5f) continue;
            const auto path = gdl::scene::gore_fragment_path(p.f);
            const float step = high ? 1.0f / 50.0f : 1.0f / 28.0f, last = 0.44f;
            const float phase = blast_unit(p.f.seed, 5u) * step;
            for (float born = std::floor((age - phase) / step) * step + phase; born > age - last && born >= 0.0f; born -= step) {
                const float old = age - born, left = 1.0f - born / p.burn;
                const auto n = static_cast<uint32_t>(std::lround((born - phase) / step));
                const float r0 = blast_unit(p.f.seed, 100u + 3u * n), r1 = blast_unit(p.f.seed, 101u + 3u * n), r2 = blast_unit(p.f.seed, 102u + 3u * n);
                const float life = last * (0.55f + 0.45f * r0), u = old / life;
                if (u >= 1.0f || left <= 0.0f) continue;
                gdl::scene::GoreFragmentPose pose;
                if (!blast_piece_pose(p, path, born, pose)) continue;
                const bool flying = born < path.contact;
                if (!flying && (n & 1u)) continue;                                       // a calmer fire once it lies
                const float big = p.stuff == BlastStuff::kStave ? 1.0f : 0.72f, a = 6.2831853f * r1;
                const float grow = (flying ? 0.15f + 0.24f * u : 0.20f * (1.0f - 0.5f * u)) * big * (0.65f + 0.35f * left);
                const float drift = flying ? 0.030f * (1.0f - std::exp(-old * 9.0f)) : 0.0f;
                const float w[3] = {pose.position[0] + p.f.velocity[0] * drift + 0.16f * std::cos(a) * (0.3f + u) * big,
                                    pose.position[1] + (flying ? 0.7f : 2.1f) * old + (flying ? 0.0f : 0.10f), pose.position[2] + p.f.velocity[2] * drift + 0.16f * std::sin(a) * (0.3f + u) * big};
                BlastPuff q;
                for (int k = 0; k < 3; ++k) q.p[k] = rows[k][0] * w[0] + rows[k][1] * w[1] + rows[k][2] * w[2] + rows[k][3];
                if (q.p[2] < near_z * 1.5f || grow * px < 0.6f * q.p[2]) continue;
                q.p[3] = grow;
                // the flame is there for the first half, then only its smoke
                q.k[0] = std::clamp(1.15f - 1.9f * u, 0.0f, 1.0f) * (0.55f + 0.45f * left);
                q.k[1] = (flying ? 0.55f : 0.40f) * std::min(1.0f, 4.0f * (1.0f - u)) * std::min(1.0f, 3.0f * left);
                q.k[2] = r2; q.k[3] = static_cast<float>(blast_look(b.kind).hue);
                const float speed[3] = {p.f.velocity[0], p.f.velocity[1] - p.f.gravity * born, p.f.velocity[2]};
                const float draw = flying ? 0.018f * (1.0f - u) : 0.0f;
                for (int k = 0; k < 3; ++k) q.v[k] = (rows[k][0] * speed[0] + rows[k][1] * speed[1] + rows[k][2] * speed[2]) * draw + (flying ? 0.0f : rows[k][1] * 0.16f * big);
                (q.p[2] > card_z ? blast_draws.puffs : front).push_back(q);
            }
        }
    }
    blast_draws.behind = static_cast<uint32_t>(std::min<size_t>(blast_draws.puffs.size(), ExplosionFx::kPuffs));
    blast_draws.puffs.insert(blast_draws.puffs.end(), front.begin(), front.end());
}

// A filmed blast stands here: the expanding rings and lights that mark an area of effect are left out (scene_gore_draw.inl).
bool blast_covers(const float p[3], float seconds = 1.0f) const {
    return blast_on && std::any_of(blasts.items().begin(), blasts.items().end(), [&](const Blast& b) {
        const float x = p[0] - b.pos[0], y = p[1] - b.pos[1], z = p[2] - b.pos[2], reach = 2.0f * b.radius;
        const float below = b.ground ? std::max(reach, b.pos[1] - b.floor + 1.0f) : reach;     // the ground under it counts
        return fxr.now - b.born < seconds && x * x + z * z < b.radius * b.radius && y < reach && y > -below;
    });
}

// ---- the pieces themselves, drawn by the mesh pass of the gore (gore_gpu.inl), which asks for them
bool blast_debris_wanted() const { return blast_wanted(); }
void blast_collect_debris(float now, float step) {
    if (!blast_on || blast_debris.empty() || !gore_gpu) return;
    const GoreKit& kit = gore_gpu->kit(kKitDebris);
    if (kit.parts.empty()) return;
    if (blast_parts[0].empty())
        for (size_t s = 0; s < static_cast<size_t>(BlastStuff::kCount); ++s)
            for (size_t i = 0; i < kit.parts.size(); ++i)
                if (std::string_view(kit.parts[i].name).starts_with(kBlastStuffNames[s])) blast_parts[s].push_back(static_cast<uint16_t>(i));
    for (const Blast& b : blasts.items()) {
        const auto found = blast_debris.find(b.seed);
        const float age = now - b.born;
        if (found == blast_debris.end() || age < 0.0f) continue;
        for (const BlastPiece& p : found->second) {
            const auto& parts = blast_parts[static_cast<size_t>(p.stuff)];
            if (parts.empty()) continue;
            const GorePick pick{kKitDebris, parts[std::min(static_cast<size_t>(p.pick * parts.size()), parts.size() - 1)], p.scale, p.mirror};
            const KitRest& rest = gore_gpu->rest(kKitDebris)[pick.part];
            const float radius = kit.parts[pick.part].radius * p.scale;
            const auto path = gdl::scene::gore_fragment_path(p.f);
            gdl::scene::GoreFragmentPose pose;
            if (!blast_piece_pose(p, path, age, pose)) continue;
            const float size = gore_px(pose.position.data(), radius);
            if (size < 0.7f) continue;
            GoreInst i;
            float down = 0.0f, was = 0.0f;
            gore_chunk_rows(p.f, path, pick, rest, pose, age, i.w, down);
            const float before = std::max(0.0f, age - step);
            if (blast_piece_pose(p, path, before, pose)) gore_chunk_rows(p.f, path, pick, rest, pose, before, i.p, was);
            else std::memcpy(i.p, i.w, sizeof i.p);
            const float fade = std::clamp((p.life - age) / kBlastPieceFade, 0.0f, 1.0f);
            const float sink = p.f.fall ? 0.0f : (1.0f - fade) * down * 0.7f;
            i.w[1][3] -= sink; i.p[1][3] -= sink;
            for (int k = 0; k < 4; ++k) i.tint[k] = p.tint[k];
            i.look[2] = p.charred; i.look[3] = p.frost;
            const float hot = p.burn > 0.0f ? std::clamp(1.0f - age / (p.burn + 1.4f), 0.0f, 1.0f) : 0.0f;
            i.fx[0] = hot * (0.80f + 0.20f * std::sin(age * 17.0f + 40.0f * p.pick)); i.fx[2] = std::min(1.0f, fade * 1.6f); i.fx[3] = p.pick;
            i.env[0] = p.f.fall ? -1.0e9f : p.f.floor_y;
            const unsigned lod = size > 60.0f ? 0u : size > 16.0f ? 1u : 2u;
            gore_lists.order.emplace_back(static_cast<uint32_t>(kKitDebris) << 20 | static_cast<uint32_t>(pick.part) << 4 | lod, static_cast<uint32_t>(gore_lists.solids.size()));
            gore_lists.solids.push_back(i);
            if (!p.f.fall && size > 3.0f) {
                const float above = std::max(0.0f, i.w[1][3] - down - p.f.floor_y), k = std::clamp(1.0f - above / 1.4f, 0.0f, 1.0f) * fade;
                if (k > 0.03f) gore_add_shade(i.w[0][3], p.f.floor_y, i.w[2][3], radius * (0.80f + 0.35f * above), k * k * 1.2f);
            }
        }
    }
}

// After the pool's particles. The caller has bound the colour target and made the depth readable.
bool blast_any() const { return blast_on && !blast_draws.empty(); }
void blast_record(const SceneFrame& f, const ViewState& v, float jx, float jy) {
    blast_view = pane_slot;
    blast_fx->draw(cmd.get(), ctx_index, blast_view, fx_constants(f, v, jx, jy), blast_draws, fx_views(), false);
}
void blast_record_mask() { blast_fx->draw(cmd.get(), ctx_index, blast_view, FxConstants{}, blast_draws, fx_views(), true); }
