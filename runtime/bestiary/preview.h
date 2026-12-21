#pragma once
#include "enemy_model.h"

namespace gdl::bestiary {
// Orthographic turntable. Output is straight-alpha RGBA for both presenter
// backends. Reuse the scratch buffers between frames.
class Preview {
public:
    void render(const Model& model, Motion motion, float seconds, float yaw, float zoom, int width, int height);
    const std::vector<uint32_t>& pixels() const { return colour_; }
private:
    struct Vertex { float x,y,z,u,v,light; };
    std::vector<Vertex> vertices_;
    std::vector<float> depth_;
    std::vector<uint32_t> colour_;
};
}
