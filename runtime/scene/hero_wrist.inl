// SPDX-License-Identifier: BSD-3-Clause
// Part of hero_perform.cpp. Hands that sit on their arms as hands do, for the classes that keep the arcade's animation.
//
// The arcade's heroes had blobs for fists, so its clips turn them any way the weapon needs: up to a hand bent flat against its forearm.
// Here the weapon keeps its way and the hand gives in: the fist turns on the shaft and leans on it, the forearm takes a part of the roll,
// and only what is left tips the weapon. tools/hero_studio/remaster/wrist.py is the workshop's copy with the measurements: keep the two alike.

struct Wrist {
    float phi = 0, pv = 0, goal = 0, roll = 0, rv = 0;
    bool have = false;

    static constexpr float kDeg = 3.14159265f / 180;
    static constexpr float kEasy = 24, kMore = 20, kLean = 26, kRoll = .55f, kMost = 70;    // degrees: at ease up to 24, never beyond 44
    static constexpr float kTurn = 50, kTurnMore = 25, kBend = 26, kTwist = 62, kHalf = .03f;

    static Q about(V axis, float degrees) { return rotation(axis * (degrees * kDeg)); }
    static float wrap(float x) { return x - 360 * std::floor((x + 180) / 360); }
    static float soft(float x, float free, float more) { return x <= free ? x : free + more * std::tanh((x - free) / more); }
    static float fade_out(float t) {            // of a turn's correction near half a turn, where it has two ways to go
        const float x = std::clamp((180 - std::fabs(t)) / 45, 0.f, 1.f);
        return x * x * (3 - 2 * x);
    }
    static void ease(float to, float off, float& x, float& v, float dt) {
        const float y = 1.3862944f / kHalf, e = std::exp(-y * dt), j = v + off * y;
        x = to + (off + j * dt) * e;
        v = (v - j * y * dt) * e;
    }

    struct Split { float bend; V axis; float twist; };
    // A hand's turn against its forearm: how far it bends, about what that is undone, and how far it is twisted then.
    static Split split(Q r, V a) {
        const V d = turn(r, a), n = cross(d, a);
        Split s;
        s.axis = length(n) > 1e-5f ? unit(n) : unit(cross(a, V{0, 1, 0}), {1, 0, 0});
        s.bend = std::atan2(length(n), dot(d, a)) / kDeg;
        const Q t = about(s.axis, s.bend) * r;
        const V x = unit(cross(a, V{0, 1, .1f}), {1, 0, 0}), y = cross(a, x), g = turn(t, x);
        s.twist = std::atan2(dot(y, g), dot(x, g)) / kDeg;
        return s;
    }
    float cost(Q r, V a, V shaft, float at) const {
        const Split s = split(about(shaft, at) * r, a);
        const float b = s.bend / kBend, t = s.twist / kTwist, p = at / 120, off = have ? wrap(at - goal) / 90 : 0;
        return b * b + t * t + .5f * p * p + .6f * off * off;
    }

    struct Way { Q hand, weapon; };
    // r: the hand in the forearm's frame; a: the forearm's direction there; shaft: of what it holds, in the hand's frame. Afterwards the hand
    // in the rolled forearm's frame, `roll`, and what turns the weapon from the clip's forearm into the rolled one.
    Way move(Q r, V a, const V* shaft, float dt) {
        Q now = r;
        if (shaft) {
            const V s = turn(r, *shaft);
            float best = 1e9f, at = 0;
            const auto look = [&](float x) { if (const float c = cost(r, a, s, x); c < best) { best = c; at = x; } };
            for (int k = -12; k < 12; ++k) look(15.f * float(k));
            for (const float step : {7.f, 3.5f, 1.7f}) { const float mid = at; look(mid - step); look(mid + step); }
            goal = wrap(at);
            if (have) ease(goal, wrap(phi - goal), phi, pv, dt); else phi = goal;
            now = about(s, phi) * r;
            const Split k = split(now, a);
            now = about(k.axis, kLean * std::tanh(std::max(k.bend - kEasy * .5f, 0.f) / kLean)) * now;
        }
        const Split k = split(now, a);
        const Q flat = about(k.axis, k.bend);
        Q over = about(k.axis, k.bend - soft(k.bend, kEasy, kMore));
        const float want = std::clamp(kRoll * k.twist, -kMost, kMost) * fade_out(k.twist);
        if (have) ease(want, roll - want, roll, rv, dt); else roll = want;
        have = true;
        const float left = k.twist - roll, keep = (std::copysign(soft(std::fabs(left), kTurn, kTurnMore), left) - left) * fade_out(left);
        over = over * conj(flat) * about(a, keep) * flat;
        const Q back = about(a, -roll);
        return {unit(back * over * now), unit(back * over)};
    }
};

// Forearm and hand of the right and the left arm in the order of the animation file. The alter egos stand on the rigs of the base heroes.
struct WristNodes { uint8_t fore[2], hand[2]; };
constexpr WristNodes kWristNodes[8] = {
    {{20, 15}, {21, 16}}, {{20, 15}, {21, 16}}, {{21, 15}, {22, 16}}, {{20, 15}, {21, 16}},
    {{19, 15}, {20, 16}}, {{18, 14}, {19, 15}}, {{18, 14}, {19, 15}}, {{16, 12}, {17, 13}}};
constexpr uint8_t kWristClass[16] = {0, 1, 2, 3, 4, 5, 6, 7, 0, 1, 2, 3, 4, 5, 6, 7};

// Every shaft lies along Z of its node; so does the stick that is one with the left hand of the Jester and the Hyena, whose right hand throws.
template <class Put> bool natural_hands(const GuestRam& s, const HeroTree& tree, Wrist* hands, float dt, Put&& put) {
    const int rig = kWristClass[tree.cls];
    const WristNodes& at = kWristNodes[rig];
    const auto local = [&](uint32_t node, Mat34& m) {
        if (!s.ok(node, 0x6C)) return false;
        s.floats(node + 0x3C, m.data(), 12);
        for (const float v : m) if (!std::isfinite(v)) return false;
        return true;
    };
    const auto turned = [](Q q, const Mat34& m, bool place) {       // the matrix keeps its size, whatever that is
        Mat34 o = m;
        for (int k = 0; k < (place ? 4 : 3); ++k) { const V v = turn(q, {m[k * 3], m[k * 3 + 1], m[k * 3 + 2]}); o[k * 3] = v.x; o[k * 3 + 1] = v.y; o[k * 3 + 2] = v.z; }
        return o;
    };
    if (!(dt >= 0) || dt > .2f) { hands[0] = hands[1] = Wrist{}; dt = 0; }
    for (int side = 0; side < 2; ++side) {
        if (at.hand[side] >= tree.count) return false;
        const uint32_t fore = tree.nodes[at.fore[side]], hand = tree.nodes[at.hand[side]];
        Mat34 f, h, w;
        if (!local(fore, f) || !local(hand, h) || s.u32(hand + 0x18) != fore) return false;
        const V a = unit(V{h[9], h[10], h[11]}, {0, -1, 0});
        const Q r = quaternion(h);
        const bool stick = rig == 7 && side == 1, holds = rig != 7 && side == 0 && tree.weapon && s.ok(tree.weapon, 0x6C) &&
                           s.u32(tree.weapon + 0x18) == hand && local(tree.weapon, w);
        const V shaft = stick ? V{0, 0, 1} : holds ? unit(V{w[6], w[7], w[8]}, {0, 0, 1}) : V{};
        const Wrist::Way way = hands[side].move(r, a, stick || holds ? &shaft : nullptr, dt);
        const V x{f[0], f[1], f[2]}, y{f[3], f[4], f[5]}, z{f[6], f[7], f[8]};
        Mat34 rolled = f;
        const Q roll = Wrist::about(a, hands[side].roll);
        const V col[3] = {turn(roll, {1, 0, 0}), turn(roll, {0, 1, 0}), turn(roll, {0, 0, 1})};
        for (int k = 0; k < 3; ++k) { const V v = x * col[k].x + y * col[k].y + z * col[k].z; rolled[k * 3] = v.x; rolled[k * 3 + 1] = v.y; rolled[k * 3 + 2] = v.z; }
        put(fore, rolled);
        put(hand, turned(way.hand * conj(r), h, false));
        if (holds) put(tree.weapon, turned(unit(conj(way.hand) * way.weapon * r), w, true));
    }
    return true;
}
