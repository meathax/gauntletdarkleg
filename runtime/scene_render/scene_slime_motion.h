// Living slime enemies: the motion state of one slime (scene_slime.inl). Pure arithmetic, no includes and no namespace so that
// the same text works inside SceneRenderer::Impl (included by scene_slime.inl) and at namespace scope in the offline test harness
// (include <cmath>, <cstdint>, <algorithm> first).
//
// Time base: the caller passes the slime clock (game time, interpolated between logic ticks by the presenter, held while the game
// pauses, with jumps folded out: scene_slime.inl slime_frame_begin). Every spring is integrated on a fixed absolute grid of
// kRate sub-steps per second (720 = a common multiple of 30, 60, 144 and 240 Hz). The target position of a sub-step is the
// straight line between the positions of the previous and the current rendered frame, so the state at any grid time depends only
// on the motion, not on how often it was rendered. Events (hit, lunge, death) carry their own clock time and are applied at the
// first grid step at or after it.
//
// The state, all in the floor plane (world x, z), lengths in world units unless noted:
//   x, v, a      a critically damped follower of the drawn position: smooth velocity and acceleration (no tick steps)
//   head, turn   heading: an angular spring towards the direction of travel (or the lunge); turn = its angular velocity
//   bend         under-damped: the body swings out behind a turn
//   j            jelly lean (in goo radii): under-damped, pushed by the acceleration (lags on a start, overshoots on a stop)
//   sq           squash (>0 flatter and wider): under-damped, pushed by braking along the heading and by hits
//   hit          ring wobble after a hit: an impulse into a lightly damped spring
//   phase, amp   crawl cycle, advanced by the distance travelled (cycles), and its strength (from the speed)
//   lunge        gather (< 0) then surge (> 0): an under-damped spring following a short target curve
//   emerge       0 flat .. 1 full body (spawn): under-damped spring towards 1, overshoots a little
//   death        0 .. 1 collapse: near-critically damped towards 1 once the slime is dying

struct SlimeMotion {
    static constexpr double kRate = 720.0;
    static constexpr float kH = 1.0f / 720.0f;
    static constexpr int64_t kMaxSteps = 72;            // at most 0.1 s of motion per frame: a longer gap is not replayed

    float R = 1.7f;                                     // goo radius (world units)
    bool init = false;
    int64_t step = 0;                                   // grid index of the state
    double t_prev = 0.0;
    float p_prev[2] = {};
    float x[2] = {}, v[2] = {}, a[2] = {};
    float head[2] = {1.0f, 0.0f}, turn = 0.0f;
    float bend = 0.0f, bendv = 0.0f;
    float j[2] = {}, jv[2] = {};
    float sq = 0.0f, sqv = 0.0f;
    float hit = 0.0f, hitv = 0.0f;
    float phase = 0.0f, amp = 0.0f;
    float lunge = 0.0f, lungev = 0.0f, lunge_t = -1.0f, lunge_dir[2] = {1.0f, 0.0f};
    float emerge = 1.0f, emergev = 0.0f;
    float death = 0.0f, deathv = 0.0f;
    bool dying = false;
    // events waiting for their grid step: kind 1 hit (s = strength, d = push direction), 2 lunge (d = direction), 3 death
    struct Event { double t; int kind; float s; float d[2]; };
    Event ev[4] = {};
    int n_ev = 0;

    void reset(const float p[2], double clock, float radius, bool emerging) {
        *this = SlimeMotion{};
        R = radius;
        init = true;
        step = static_cast<int64_t>(std::floor(clock * kRate + 1e-6));
        t_prev = clock;
        x[0] = p_prev[0] = p[0]; x[1] = p_prev[1] = p[1];
        if (emerging) emerge = 0.0f;
    }
    void push(const Event& e) {
        if (n_ev < 4) ev[n_ev++] = e;
        else ev[3] = e;
    }
    void kick_hit(double t, float strength, float dx, float dz) { push({t, 1, strength, {dx, dz}}); }
    void start_lunge(double t, float dx, float dz) { push({t, 2, 1.0f, {dx, dz}}); }
    void start_death(double t) { push({t, 3, 1.0f, {0.0f, 0.0f}}); }
    float speed() const { return std::sqrt(v[0] * v[0] + v[1] * v[1]); }

    // Move the state to the grid step at `clock`, the drawn position being p there (straight from the last frame's position).
    void advance(const float p[2], double clock) {
        if (!init) { reset(p, clock, R, false); return; }
        const int64_t target = static_cast<int64_t>(std::floor(clock * kRate + 1e-6));
        const float jx = p[0] - p_prev[0], jz = p[1] - p_prev[1];
        if (jx * jx + jz * jz > 12.0f * 12.0f) {         // a teleport: the follower snaps, nothing swings
            x[0] = p_prev[0] = p[0]; x[1] = p_prev[1] = p[1];
            v[0] = v[1] = a[0] = a[1] = 0.0f;
        }
        if (target <= step) {                            // no grid step this frame (or the clock went back: hold)
            if (target < step) step = target;
            p_prev[0] = p[0]; p_prev[1] = p[1]; t_prev = clock;
            return;
        }
        int64_t n = target - step;
        if (n > kMaxSteps) {                             // a long gap: only the last 0.1 s is replayed (the clock never jumps that far)
            step = target - kMaxSteps;
            n = kMaxSteps;
            t_prev = std::max(t_prev, static_cast<double>(step) / kRate);
        }
        const double span = clock - t_prev;
        for (int64_t k = 1; k <= n; ++k) {
            const double tg = static_cast<double>(step + k) / kRate;
            const float f = span > 1e-9 ? static_cast<float>(std::clamp((tg - t_prev) / span, 0.0, 1.0)) : 1.0f;
            const float P[2] = {p_prev[0] + (p[0] - p_prev[0]) * f, p_prev[1] + (p[1] - p_prev[1]) * f};
            for (int e = 0; e < n_ev;) {
                if (ev[e].t <= tg + 1e-9) { apply(ev[e]); ev[e] = ev[--n_ev]; }
                else ++e;
            }
            sub(P);
        }
        step = target;
        p_prev[0] = p[0]; p_prev[1] = p[1]; t_prev = clock;
    }

    void apply(const Event& e) {
        if (e.kind == 1) {
            const float s = std::clamp(e.s, 0.0f, 1.5f);
            hitv += 9.0f * s;
            sqv += 2.6f * s;
            jv[0] += e.d[0] * 1.6f * s; jv[1] += e.d[1] * 1.6f * s;
        } else if (e.kind == 2) {
            const float l = std::sqrt(e.d[0] * e.d[0] + e.d[1] * e.d[1]);
            if (l > 1e-4f) { lunge_dir[0] = e.d[0] / l; lunge_dir[1] = e.d[1] / l; }
            else { lunge_dir[0] = head[0]; lunge_dir[1] = head[1]; }
            lunge_t = 0.0f;
        } else if (e.kind == 3) {
            dying = true;
        }
    }

    // one fixed sub-step towards the target position P
    void sub(const float P[2]) {
        const float h = kH;
        // follower (critically damped, about 0.17 s): smooth velocity and acceleration of the drawn body
        constexpr float wf = 12.0f;
        for (int c = 0; c < 2; ++c) {
            a[c] = wf * wf * (P[c] - x[c]) - 2.0f * wf * v[c];
            v[c] += a[c] * h;
            x[c] += v[c] * h;
        }
        const float spd = speed();
        const float iR = 1.0f / std::max(R, 0.3f);
        // heading: an angular spring towards the travel direction (the lunge's while it lunges); still while it stands
        float tgt[2] = {head[0], head[1]}, wgt = 0.0f;
        if (lunge_t >= 0.0f && lunge_t < 0.55f) { tgt[0] = lunge_dir[0]; tgt[1] = lunge_dir[1]; wgt = 1.0f; }
        else if (spd > 1e-4f) {
            tgt[0] = v[0] / spd; tgt[1] = v[1] / spd;
            const float u = std::clamp((spd - 0.08f) / 0.5f, 0.0f, 1.0f);
            wgt = u * u * (3.0f - 2.0f * u);
        }
        const float err = std::atan2(head[0] * tgt[1] - head[1] * tgt[0], head[0] * tgt[0] + head[1] * tgt[1]);
        constexpr float wh = 9.0f, zh = 0.6f;
        turn += (wh * wh * err * wgt - 2.0f * zh * wh * turn) * h;
        const float ca = std::cos(turn * h), sa = std::sin(turn * h);
        const float h0 = head[0] * ca - head[1] * sa, h1 = head[0] * sa + head[1] * ca;
        const float hl = 1.0f / std::max(std::sqrt(h0 * h0 + h1 * h1), 1e-6f);
        head[0] = h0 * hl; head[1] = h1 * hl;
        // the body swings out behind a turn (under-damped: it settles with a small wag)
        const float bt = std::clamp(turn * 0.10f, -0.6f, 0.6f) * std::min(1.0f, spd * iR * 0.6f + 0.25f);
        constexpr float wb = 9.0f, zb = 0.32f;
        bendv += (wb * wb * (bt - bend) - 2.0f * zb * wb * bendv) * h;
        bend += bendv * h;
        // jelly lean: inertia of the goo against the acceleration (radii)
        constexpr float wj = 11.0f, zj = 0.24f, gj = 1.2f;
        for (int c = 0; c < 2; ++c) {
            jv[c] += (-wj * wj * j[c] - 2.0f * zj * wj * jv[c] - a[c] * iR * gj) * h;
            j[c] += jv[c] * h;
        }
        const float jl = std::sqrt(j[0] * j[0] + j[1] * j[1]);
        if (jl > 0.5f) { j[0] *= 0.5f / jl; j[1] *= 0.5f / jl; }
        // squash: braking along the heading flattens and widens it, a start draws it up a little
        const float along = (a[0] * head[0] + a[1] * head[1]) * iR;
        constexpr float ws = 13.0f, zs = 0.3f, gs = 1.9f;
        sqv += (-ws * ws * sq - 2.0f * zs * ws * sqv - along * gs) * h;
        sq = std::clamp(sq + sqv * h, -0.5f, 0.6f);
        // hit ring
        constexpr float wr = 17.0f, zr = 0.16f;
        hitv += (-wr * wr * hit - 2.0f * zr * wr * hitv) * h;
        hit += hitv * h;
        // crawl: phase by distance (one cycle per 1.7 radii travelled), strength by speed in radii per second
        phase += spd * h * iR / 1.7f;
        phase -= std::floor(phase);
        const float u = std::clamp((spd * iR - 0.05f) / 0.75f, 0.0f, 1.0f);
        amp += (u * u * (3.0f - 2.0f * u) - amp) * std::min(8.0f * h, 1.0f);
        // lunge: gather back, surge, settle (the spring adds the overshoot)
        float lt = 0.0f;
        if (lunge_t >= 0.0f) {
            lunge_t += h;
            lt = lunge_t < 0.28f ? -0.7f : lunge_t < 0.48f ? 1.0f : 0.0f;
            if (lunge_t > 1.4f) lunge_t = -1.0f;
        }
        constexpr float wl = 16.0f, zl = 0.38f;
        lungev += (wl * wl * (lt - lunge) - 2.0f * zl * wl * lungev) * h;
        lunge += lungev * h;
        // emerge and death
        constexpr float we = 8.0f, ze = 0.42f;
        emergev += (we * we * (1.0f - emerge) - 2.0f * ze * we * emergev) * h;
        emerge += emergev * h;
        if (dying) {
            constexpr float wd = 7.5f, zd = 0.85f;
            deathv += (wd * wd * (1.0f - death) - 2.0f * zd * wd * deathv) * h;
            death = std::clamp(death + deathv * h, 0.0f, 1.1f);
        }
    }

    // Shape parameters the shader reads (and the bounds it is drawn in): one formula on both sides (scene_slime_shaders.h
    // slime_bounds). sn: slide stretch 0..1.
    float stretch() const { return std::clamp(speed() / std::max(R * 3.0f, 1.0f), 0.0f, 1.0f); }
    // radius and height multipliers of the whole body (emerge, death, squash, lunge gather / surge)
    static void body_scale(float sq_, float L, float E, float D, float& rk, float& hk) {
        const float Ec = std::max(E, 0.0f);
        rk = (0.35f + 0.65f * std::min(Ec, 1.0f)) * (1.0f + 0.18f * std::max(Ec - 1.0f, 0.0f)) * (1.0f + 0.22f * sq_) * (1.0f + 0.5f * D);
        hk = std::pow(std::min(Ec, 1.3f), 1.5f) * (1.0f - 0.45f * sq_) * (1.0f - 0.5f * std::min(L, 0.0f) - 0.25f * std::max(L, 0.0f)) * (1.0f - 0.88f * D);
        hk = std::max(hk, 0.0f);
    }
    // bounding cylinder of the dome (radius Rb, height Hb) for base radius R and height H
    static void bounds(float R_, float H_, float sn, float hs, float amp_, float jl, float bend_, float sq_, float L, float E, float D, float& Rb, float& Hb) {
        float rk, hk;
        body_scale(sq_, L, E, D, rk, hk);
        Rb = R_ * (std::max(rk, 1.0f) * (1.85f + 0.9f * sn + 0.35f * amp_ + 1.9f * std::max(L, 0.0f) + 0.15f * std::abs(hs)) + 0.3f * jl + 1.2f * std::abs(bend_));
        Hb = H_ * (hk * (1.0f + 0.3f * sn + 0.25f * std::max(L, 0.0f)) * (1.0f + 0.3f * amp_) * 1.1f * (1.0f + 0.5f * std::abs(hs)) * (1.0f + 1.4f * jl) + 0.45f);
    }
};

// Offline scripted motion (GDL_SCENE_SLIME_ANIM and the frame-rate test): the world displacement of a slime at scenario time t
// along the screen-right floor axis rt and the camera-forward floor axis fw, and the events of the scenario. The displacement
// is piecewise linear with its corners on 60 Hz logic ticks, as the presenter's interpolated positions are.
struct SlimeScript {
    enum Kind { kIdle, kCrawl, kStartStop, kTurn, kHit, kLunge, kEmerge, kDeath, kCount };
    static int parse(const char* name) {
        static const char* const names[kCount] = {"idle", "crawl", "startstop", "turn", "hit", "lunge", "emerge", "death"};
        for (int k = 0; k < kCount; ++k) {
            const char* a = name; const char* b = names[k];
            while (*a && *a == *b) { ++a; ++b; }
            if (!*b && (!*a || *a == ',')) return k;
        }
        return -1;
    }
    static constexpr float kV = 3.2f;                    // crawl speed (world units per second)
    static double start(int kind) { return kind == kCrawl || kind == kTurn || kind == kLunge ? -1.5 : 0.0; }
    static void disp(int kind, double t, const float rt[2], const float fw[2], float out[2]) {
        float r = 0.0f, f = 0.0f;
        const float tt = static_cast<float>(t);
        switch (kind) {
        case kCrawl: r = kV * (tt - 0.5f); break;
        case kStartStop: r = kV * (std::clamp(tt, 0.25f, 1.05f) - 0.25f) - kV * 0.4f; break;
        case kTurn: r = kV * (std::min(tt, 0.5f) - 0.25f); f = -kV * std::max(tt - 0.5f, 0.0f); break;   // turns towards the camera
        case kLunge: r = 1.0f * (std::min(tt, 0.25f) - 0.25f); break;
        default: break;
        }
        out[0] = rt[0] * r + fw[0] * f;
        out[1] = rt[1] * r + fw[1] * f;
    }
    // events: hit at 0.25 s; lunge at 0.25 s towards screen right; death (health crosses 0) at 0.25 s, the record goes at 0.75 s
    static constexpr double kEventAt = 0.25, kVanishAt = 0.75;
    static void events(int kind, SlimeMotion& m, const float rt[2]) {
        if (kind == kHit) m.kick_hit(kEventAt, 1.0f, rt[0], rt[1]);
        if (kind == kLunge) m.start_lunge(kEventAt, rt[0], rt[1]);
        if (kind == kDeath) m.start_death(kEventAt);
    }
};
