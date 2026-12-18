// Unit test of SceneCapture::set_keep_replaced_weapons (hero weapon hidden by a weapon power-up).
//
//   gdl_scene_attach_test
//
// A synthetic guest RAM holds a scene tree with two heroes. PlayerPowersUpdate (0x8001B554) sets node flag 2 on a hero's own
// weapon node (player record +0x638) while a power-up weapon is attached at +0x688; the arcade therefore does not draw it.
// The test checks that
//   - with the switch off the capture is the arcade's (the hidden weapon is not recorded),
//   - with it on exactly the replaced weapon nodes are recorded in addition, in the same order and with unchanged other objects,
//   - nothing else changes: a weapon hidden without an attached power-up, a weapon under a hidden ancestor, a hero that is
//     not playing and any other hidden node stay hidden,
//   - the switch is inert for a frame without hidden weapons (identical object lists on and off).
// Exit code 0 = all checks passed.

#include "scene_capture.h"
#include "scene_interp.h"

#include <cstdio>
#include <cstring>
#include <vector>

using namespace gdl::scene;

namespace {
std::vector<uint8_t> g_ram;
void put32(uint32_t a, uint32_t v) { std::memcpy(g_ram.data() + (a - kGuestBase), &v, 4); }
void putf(uint32_t a, float v) { std::memcpy(g_ram.data() + (a - kGuestBase), &v, 4); }
uint32_t get32(uint32_t a) { uint32_t v; std::memcpy(&v, g_ram.data() + (a - kGuestBase), 4); return v; }

constexpr uint32_t kPlayers = 0x8021E3F0u, kStride = 0x964u;
constexpr uint32_t node_at(unsigned i) { return 0x80400000u + i * 0x100u; }

// node: type, flags, parent, first child, next sibling; local matrix = identity with the given translation x
void make_node(unsigned i, uint8_t type, uint32_t flags, uint32_t parent, float x) {
    const uint32_t n = node_at(i);
    g_ram[n - kGuestBase + 0] = type;
    g_ram[n - kGuestBase + 1] = 0x10;                  // passed the game's frustum cull (stale for a hidden node, as in the game)
    put32(n + 4, flags);
    put32(n + 0x18, parent);
    put32(n + 0x14, 0x80500000u + i * 0x100u);         // object definition (zero LODs: no geometry, still a recorded object)
    for (unsigned k = 0; k < 12; ++k) putf(n + 0x3C + 4 * k, (k == 0 || k == 4 || k == 8) ? 1.0f : 0.0f);
    putf(n + 0x3C + 4 * 9, x);
}
void link(unsigned parent, unsigned child, unsigned previous_sibling_of_child) {
    if (previous_sibling_of_child) put32(node_at(previous_sibling_of_child) + 0x20, node_at(child));
    else put32(node_at(parent) + 0x1C, node_at(child));
}
void player(unsigned p, uint32_t state, uint32_t weapon_node, uint32_t attached) {
    const uint32_t r = kPlayers + p * kStride;
    put32(r + 0xC8, state); put32(r + 0x638, weapon_node); put32(r + 0x688, attached);
}

std::vector<uint32_t> capture_nodes(bool keep, bool through_mask = false) {
    SceneCapture cap;
    if (through_mask) cap.set_enhancements(keep ? (kKeepHeroWeapon | kProjectileFeedback) : kProjectileFeedback);   // the route the game takes
    else cap.set_keep_replaced_weapons(keep);
    SceneFrame f;
    cap.capture(g_ram.data(), f);
    std::vector<uint32_t> nodes;
    for (const SceneObject& o : f.objects) nodes.push_back(o.node);
    return nodes;
}
bool has(const std::vector<uint32_t>& v, uint32_t n) { for (uint32_t x : v) if (x == n) return true; return false; }
int g_fail = 0;
void check(bool ok, const char* what) { if (!ok) { std::printf("FAIL: %s\n", what); ++g_fail; } }
}

int main() {
    g_ram.assign(kGuestRamSize, 0);
    // tree: root group 0 -> hero0 body 1 -> weapon0 2 (hidden 0x812), sibling bow0 3 (visible extra); hero1 body 4 -> weapon1 5
    // (hidden 0x812, but its power-up node is missing); hero2 body 6 -> weapon2 7 (hidden; hero not playing);
    // hero3 body 8 (hidden) -> weapon3 9 (hidden + power-up attached: under a hidden ancestor); other hidden prop 10
    make_node(0, 1, 0, 0, 0);
    make_node(1, 2, 0x800, node_at(0), 1);
    make_node(2, 2, 0x812, node_at(1), 2);
    make_node(3, 2, 0x800, node_at(1), 3);
    make_node(4, 2, 0x800, node_at(0), 4);
    make_node(5, 2, 0x812, node_at(4), 5);
    make_node(6, 2, 0x800, node_at(0), 6);
    make_node(7, 2, 0x812, node_at(6), 7);
    make_node(8, 2, 0x802, node_at(0), 8);
    make_node(9, 2, 0x812, node_at(8), 9);
    make_node(10, 2, 0x802, node_at(0), 10);
    link(0, 1, 0); link(1, 2, 0); link(1, 3, 2);
    link(0, 4, 1); link(4, 5, 0);
    link(0, 6, 4); link(6, 7, 0);
    link(0, 8, 6); link(8, 9, 0);
    link(0, 10, 8);
    put32(0x80157298u, node_at(0));
    player(0, 1, node_at(2), node_at(3));        // playing, weapon hidden, power-up weapon attached
    player(1, 1, node_at(5), 0);                  // playing, weapon hidden by something else
    player(2, 5, node_at(7), node_at(3));         // not playing (state 5)
    player(3, 1, node_at(9), node_at(3));         // under a hidden ancestor

    const auto off = capture_nodes(false), on = capture_nodes(true);
    check(has(off, node_at(1)) && has(off, node_at(3)) && has(off, node_at(4)) && has(off, node_at(6)), "visible objects are recorded");
    check(!has(off, node_at(2)) && !has(off, node_at(5)) && !has(off, node_at(7)) && !has(off, node_at(9)) && !has(off, node_at(10)), "arcade: hidden nodes not recorded");
    check(on.size() == off.size() + 1, "keep: exactly one more object");
    check(capture_nodes(true, true) == on && capture_nodes(false, true) == off, "GDL_SCENE_ENHANCEMENTS bit 256 selects the same captures");
    check(has(on, node_at(2)), "keep: replaced weapon of the playing hero is recorded");
    check(!has(on, node_at(5)), "keep: weapon hidden without an attached power-up stays hidden");
    check(!has(on, node_at(7)), "keep: hero not playing stays hidden");
    check(!has(on, node_at(9)) && !has(on, node_at(10)), "keep: hidden ancestor / other hidden node stay hidden");
    // order: the extra object sits between its parent and the sibling that follows it (tree order)
    size_t at_parent = 0, at_weapon = 0, at_bow = 0;
    for (size_t i = 0; i < on.size(); ++i) { if (on[i] == node_at(1)) at_parent = i; if (on[i] == node_at(2)) at_weapon = i; if (on[i] == node_at(3)) at_bow = i; }
    check(at_parent < at_weapon && at_weapon < at_bow, "keep: tree order");
    std::vector<uint32_t> without;
    for (uint32_t n : on) if (n != node_at(2)) without.push_back(n);
    check(without == off, "keep: all other objects unchanged");

    // no replaced weapon: the switch changes nothing
    player(0, 1, node_at(2), 0);
    check(capture_nodes(true) == capture_nodes(false), "inert without an attached power-up weapon");
    // the power-up ends: the game clears flag 2 again; both modes record the weapon
    player(0, 1, node_at(2), node_at(3)); put32(node_at(2) + 4, 0x810);
    check(has(capture_nodes(false), node_at(2)) && capture_nodes(true) == capture_nodes(false), "weapon returns when the game shows it again");
    // a power-up node address of 0 with the hidden weapon on a record that is out of range is not read
    check(get32(kPlayers) == 0, "fixture sanity");

    // A continuously visible node can be reassigned when its owner changes
    // character. The previous flipbook must end with its original model.
    SceneCapture cap;
    SceneFrame a, b, out;
    const auto body = node_at(1);
    put32(kPlayers + 0xC, body);
    putf(kPlayers + 0xE4, 1.25f);
    putf(kPlayers + 0x85C, 12.f);
    put32(body + 0x10, 0x10001);
    put32(get32(body + 0x14) + 8, 1);
    cap.capture(g_ram.data(), a);
    check(a.heroes[0].hit_damage == 12.f, "capture incoming damage independently of attack power");
    put32(body + 0x14, 0x80502000u);
    put32(get32(body + 0x14) + 8, 1);
    put32(body + 0x10, 0x10002);
    cap.capture(g_ram.data(), a);
    check(a.objects.front().key_prev_lodrec != 0, "same-model flipbook retains previous key");
    put32(body + 0x10, 0x20001);
    put32(body + 0x14, 0x80503000u);
    put32(get32(body + 0x14) + 8, 1);
    cap.capture(g_ram.data(), b);
    check(!b.objects.front().key_prev_lodrec, "new model discards previous key");

    SceneInterpolator interp;
    a.view.active = b.view.active = true;
    a.view.cam_matrix = b.view.cam_matrix = {1,0,0,0,1,0,0,0,1,0,0,0};
    a.heroes[0].feet[0] = 1.f;
    b.heroes[0].feet[0] = 51.f;
    for (float t : {.25f, .5f, .75f}) {
        const auto r = interp.interpolate(a, b, t, out);
        check(!r.cut, "model switch does not cut the whole scene");
        unsigned found = 0;
        for (const auto& o : out.objects) if (o.node == body) {
            ++found;
            check(o.obj_id == (t < .5f ? 0x10002u : 0x20001u), "model changes at midpoint");
        }
        check(found == 1, "reused node appears once per view");
        check(out.heroes[0].feet[0] == (t < .5f ? 1.f : 51.f), "hero effects do not cross the map on teleport");
    }
    b.heroes[0].feet[0] = 3.f;
    interp.interpolate(a, b, .5f, out);
    check(out.heroes[0].feet[0] == 2.f, "ordinary hero movement remains smooth");
    a = b;
    ++b.serial;
    a.objects.front().transparency = 128;
    a.objects.front().deferred = 1;
    interp.interpolate(a, b, .5f, out);
    check(out.objects.front().transparency == 64 && out.objects.front().deferred &&
          out.draw_order.back() == 0, "a fading object remains alpha sorted until opaque");

    // An absent Glide context during a scene change must not retain the
    // fog colour and blend settings from the last use of this frame.
    put32(0x8025821Cu, 0x80504000u);
    put32(0x8050427Cu, 0xBBCCDDu);
    put32(0x80504268u, 3);
    cap.capture(g_ram.data(), out);
    check(out.state.fog_colour == 0xBBCCDDu && out.state.glide_alpha_mode == 3, "read current Glide context");
    put32(0x8025821Cu, 0);
    cap.capture(g_ram.data(), out);
    check(!out.state.fog_colour && !out.state.glide_alpha_mode, "discard stale Glide state between scenes");

    std::printf("RESULT: %s\n", g_fail ? "FAIL" : "PASS");
    return g_fail ? 1 : 0;
}
