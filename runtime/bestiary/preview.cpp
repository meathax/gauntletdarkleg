#include "preview.h"
#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace gdl::bestiary {
namespace {
// The larger texture dimension spans 256 Glide units, regardless of HD scale.
inline uint32_t sample(const scene::Image* tex, float u, float v, float light) {
    static constexpr uint8_t white[]={255,255,255,255};
    const uint8_t* p=white;
    if (tex) {
        float scale=std::max(tex->width,tex->height)/256.f;
        const int x=int(std::floor(u*scale)) & (tex->width-1);
        const int y=int(std::floor(v*scale)) & (tex->height-1);
        p=tex->rgba.data()+4*(y*tex->width+x);
    }
    if (p[3]<96) return 0;
    auto channel=[&](int k){return uint32_t(std::clamp(p[k]*light,0.f,255.f));};
    return 0xff000000u | channel(0) | (channel(1)<<8) | (channel(2)<<16);
}
}

void Preview::render(const Model& model, Motion motion, float seconds, float yaw, float zoom, int w, int h) {
    if (w<=0 || h<=0 || w>4096 || h>4096 || !std::isfinite(yaw) || !std::isfinite(zoom))
        throw std::invalid_argument("Invalid Bestiary view");
    colour_.assign(size_t(w)*h,0);
    depth_.assign(colour_.size(),1e9f);
    const float height=model.bottom-model.top;
    if (!(height>0.f) || !(model.radius>0.f) || !std::isfinite(height) || !std::isfinite(model.radius)) return;
    const auto& clip=model.clip(motion);
    if (clip.frames.empty()) return;
    const float scale=std::min(.76f*h/height,.94f*w/(2*model.radius))*std::clamp(zoom,.5f,3.f);
    // The rigs share the player's forward axis. Face the camera at zero yaw.
    const float c=-std::cos(yaw),s=std::sin(yaw);
    const scene::Mat34 turn{c,0,-s, 0,1,0, s,0,c, 0,0,0};
    for (const auto& part : clip.at(seconds).parts) {
        const auto& mesh=model.meshes[part.mesh];
        auto mat=scene::mat_concat(turn,part.transform);
        vertices_.resize(mesh.vertex_count());
        for (size_t i=0;i<vertices_.size();++i) {
            float p[3],n[3];
            scene::mat_xform(mat,&mesh.pos[i*3],p);
            scene::mat_rotate(mat,&mesh.nrm[i*3],n);
            const float key=std::clamp(-.43f*n[0]+.65f*n[1]-.62f*n[2],0.f,1.f);
            const float rim=std::max(0.f,.8f*n[0]+.6f*n[2]);
            const float light=(mesh.vflags[i]&scene::kVertexHasNormal)
                ? .60f+.65f*key+.54f*rim : .9f+std::max(0,int(mesh.shade[i]))/1024.f;
            vertices_[i]={w*.5f+p[0]*scale,h*.825f-(p[1]-model.top)*scale,
                          p[2],mesh.uv[i*2],mesh.uv[i*2+1],light};
        }
        for (const auto& tri : mesh.tris) {
            const auto& a=vertices_[tri.i0];
            const auto& b=vertices_[tri.i1];
            const auto& d=vertices_[tri.i2];
            const float bx=b.x-a.x,by=b.y-a.y,dx=d.x-a.x,dy=d.y-a.y;
            const float det=bx*dy-by*dx;
            if (!std::isfinite(det) || std::abs(det)<1e-5f) continue;
            const float inv=1/det;
            const int left=std::max(0,int(std::min({a.x,b.x,d.x})));
            const int right=std::min(w-1,int(std::max({a.x,b.x,d.x})));
            const int top=std::max(0,int(std::min({a.y,b.y,d.y})));
            const int bottom=std::min(h-1,int(std::max({a.y,b.y,d.y})));
            const auto tex=model.textures.find(tri.tex);
            const auto* image=tex==model.textures.end()?nullptr:&tex->second;
            for (int y=top;y<=bottom;++y) for(int x=left;x<=right;++x) {
                const float u=x+.5f-a.x, v=y+.5f-a.y;
                const float wb=(u*dy-v*dx)*inv, wd=(v*bx-u*by)*inv, wa=1-wb-wd;
                if (wa<0 || wb<0 || wd<0) continue;
                const float z=a.z*wa+b.z*wb+d.z*wd;
                const int at=y*w+x;
                if (z>=depth_[at]) continue;
                const uint32_t pixel=sample(image,a.u*wa+b.u*wb+d.u*wd,a.v*wa+b.v*wb+d.v*wd,
                                            a.light*wa+b.light*wb+d.light*wd);
                if (!pixel) continue;
                depth_[at]=z;
                colour_[at]=pixel;
            }
        }
    }
}
}
