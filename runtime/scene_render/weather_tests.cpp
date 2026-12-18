#include "scene_shelter.h"
#include "scene_weather.h"
#include <cstdio>

using namespace gdl::scene_render::weather;

int main() {
    int errors = 0;
    auto check = [&](bool ok, const char* test) {
        if (!ok) { std::fprintf(stderr, "FAIL %s\n", test); ++errors; }
    };
    for (int id : {0x101,0x102,0x103,0x104,0x202,0x203,0x204,0x301,0x303,0x304,
                   0x403,0x500,0x501,0x703,0x704,0x802,0x902,0x903,0x904}) {
        Profile p = profile_for(id >> 8, id & 255, 2);
        advance_front(p, id >> 8, id & 255, 5, 1);
        check(p.kind == kDry && !p.intensity && !p.lightning, "indoor profile");
    }
    check(profile_for(1,0,2).kind == kRain && profile_for(9,0,1).kind == kBlizzard &&
          profile_for(2,5,2).kind == kEmbers && profile_for(3,2,1).kind == kSandstorm, "outdoor profiles");
    check(profile_for(7,2,0).kind == kDry, "weather off");
    float peak = 0;
    for (int i = 0; i < 435; ++i) {
        const float t = i / 30.f;
        auto p = profile_for(7,2,2);
        advance_front(p, 7, 2, t, 1);
        check(p.intensity > 0 && p.intensity <= 1 && p.rain_ripples <= 1, "bounded front");
        peak = std::max(peak, lightning_pulse(t, p.lightning));
        check(lightning_pulse(t, 0) == 0, "dry lightning");
    }
    check(peak > 0.6f && peak <= 1, "visible discharge at 30 Hz");

    Shelter s;
    s.begin(-8, 3);
    check(!s.exposed(-8,2,3), "unknown geometry");
    const float a[] = {-12,4,0}, b[] = {-4,4,0}, c[] = {-4,4,6}, d[] = {-12,4,6};
    s.triangle(a,b,c);
    s.triangle(d,c,a);
    for (int j = 0; j <= 60; ++j) for (int i = 0; i <= 80; ++i) {
        const float x = -12 + i * .1f, z = j * .1f;
        check(!s.exposed(x,1,z) && s.exposed(x,4,z), "both windings, deck and shared diagonal");
    }
    check(s.exposed(-2,0,2) && !s.exposed(100,0,2), "open and out of bounds");
    const float apex[] = {-8,8,6};
    s.triangle(a,apex,b);
    check(!s.exposed(-8,5.9f,3) && s.exposed(-8,7,3), "overlapping sloped roof");
    s.begin(0,0);
    const float e[] = {0,2,.01f}, f[] = {10,2,.01f}, g[] = {10,2,.02f};
    s.triangle(e,f,g);
    check(!s.exposed(5,1,.012f) && s.exposed(-8,0,3), "thin beam and reset");
    std::printf("weather tests: %d failures\n", errors);
    return errors != 0;
}
