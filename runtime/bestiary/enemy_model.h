#pragma once
#include "enemy_roster.h"
#include "../scene/scene_geometry.h"
#include <memory>
#include <cmath>
#include <algorithm>

namespace gdl::bestiary {
enum class Motion { Idle, Move, Strike, Shoot, Special, Hurt, Rise, Enter, Weapon, Count };
struct Part {
    unsigned mesh;
    scene::Mat34 transform;
    unsigned billboard=0;
};
struct Frame { std::vector<Part> parts; };
struct Clip {
    std::vector<Frame> frames;
    std::string sequence;
    unsigned release=0;
    // AnimState multiplies the 1/30 s tick by the ROM field / 30.
    // A 60 in a sequence header therefore plays at 15 frames per second.
    static constexpr float rate(int field) {return field>0?900.f/field:30.f;}
    float fps=30, recovery_fps=30;
    float duration() const {
        return release ? release/fps+(frames.size()-release)/recovery_fps : frames.size()/fps;
    }
    const Frame& at(float seconds, bool loop = true) const {
        float t=std::isfinite(seconds)?std::max(0.f,seconds):0.f;
        t=loop?std::fmod(t,duration()):std::min(t,duration());
        const float n=release && t>=release/fps ? release+(t-release/fps)*recovery_fps : t*fps;
        return frames[std::min(frames.size()-1,size_t(n))];
    }
};

// A decoded form owns its geometry and textures. It holds no pointers into
// either the running machine or the short-lived private animation store.
// Multiple seats may sample different poses of one immutable model.
struct Model {
    int id = -1;
    std::vector<scene::Mesh> meshes;
    std::unordered_map<uint32_t, scene::Image> textures;
    scene::Image nameplate;
    Clip projectile;
    std::array<Clip, size_t(Motion::Count)> clips;
    float top = 1e6f, bottom = -1e6f, radius = 0;
    const Clip& clip(Motion m) const { return clips[size_t(m)]; }
};
std::shared_ptr<Model> load(scene::FileSource& disk, int id, std::string& error);
std::shared_ptr<const Model> load_playable(scene::FileSource& disk, int id, std::string& error);
} // namespace gdl::bestiary
