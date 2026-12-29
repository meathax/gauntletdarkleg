// Host-only regression for a level switch, pause or seek with a live particle pool.
#include "gpu_fx.h"
#include <cstdio>

using namespace gdl::scene_render;

#define CHECK(condition) do { if (!(condition)) { std::fprintf(stderr, "failed line %d: %s\n", __LINE__, #condition); return 1; } } while (0)

int main() {
    FxRuntime fx;
    fx.begin_time(90.0f, 1);
    CHECK(fx.reset_pool && fx.dt == 0.0f);
    fx.head = 19;
    fx.live_until = 97.5f;
    fx.torch_age[17] = {90.0f, 1};
    fx.converted_marks.insert(17);
    DecalDesc mark{};
    mark.kind = DecalKind::kScorch;
    mark.radius = 1.0f;
    mark.born = 90.0f;
    mark.life = 10.0f;
    fx.decals.add(mark, 90.0f);
    CHECK(fx.book.first_sight(17, 1));
    fx.begin_time(90.0f, 1);  // another pane or a paused picture
    CHECK(!fx.reset_pool && fx.dt == 0.0f && fx.head == 19);
    CHECK(!fx.book.first_sight(17, 2) && fx.decals.items().size() == 1);
    fx.begin_time(90.25f, 1);
    CHECK(!fx.reset_pool && fx.dt == 0.05f && fx.live_until == 97.5f);

    fx.frame = fx.soot_frame = 57;
    fx.pictures = 28;
    fx.last_weather = 2;
    fx.invalidate_history();
    CHECK(!fx.frame && !fx.soot_frame && !fx.pictures && !fx.last_weather);
    fx.begin_time(90.25f, 1);  // independent capture with the same clock and epoch
    CHECK(fx.reset_pool && fx.dt == 0.0f && fx.head == 0 && fx.live_until == fx.now);
    CHECK(fx.decals.items().empty() && fx.converted_marks.empty() && fx.torch_age.empty());
    CHECK(fx.book.first_sight(17, 3));
    fx.begin_time(90.26f, 2);
    CHECK(fx.reset_pool && fx.book.first_sight(17, 4));
    fx.live_until = 97.76f;
    fx.begin_time(1.0f, 2);
    CHECK(fx.reset_pool && fx.live_until == 1.0f && fx.book.first_sight(17, 5));
    std::puts("effect history tests passed");
}
