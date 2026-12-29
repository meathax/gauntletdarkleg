// SPDX-License-Identifier: BSD-3-Clause
#pragma once
#include <limits>
#include "hero_drape.h"

namespace gdl::hero {
// The arcade floor is measured against the original figure. Its replacement
// can have a thicker heel, snout or helmet, especially during a fall.
// Cache extreme points per rigid bone once. Never lift the body on a trailing
// garment or a weapon striking the ground, nor pull a jumping hero down.
class Support {
    struct Sample { Vec point; unsigned joint; };
    std::vector<Sample> samples_;
    std::vector<Vec> tips_;
public:
    // Support and floor tests operate in the same world space as the
    // visible skeleton. Simulate loose pieces against the corresponding
    // local floor so a planted hem need not stretch away from its pins.
    template<class Skin> float landing(Skin skin, float scale, float ground) const {
        if (!(scale>0.f) || !std::isfinite(ground)) return 0.f;
        unsigned previous=~0u;
        Matrix bone{};
        float low=ground;
        for (const auto& point : samples_) {
            if (previous!=point.joint) {
                previous=point.joint;
                bone=skin(previous);
            }
            low=std::min(low,transform(bone,point.point).y);
        }
        return std::min(ground-low,.82f*scale);
    }

    unsigned item = ~0u;

    template<class Figure> void prepare(unsigned held, const Figure& figure) {
        samples_.clear();
        tips_.clear();
        item = held;
        struct Peak { float distance = -1.e20f; unsigned index = ~0u; };
        std::array<std::array<Peak,26>,ensemble::joints> hull{};
        for (unsigned i=0;i<figure.size();++i) {
            const auto& v = figure[i];
            const unsigned j = v.node[0];
            if (j >= hull.size() || v.weight[0] != 255) continue;
            const Vec p{v.place[0],v.place[1],v.place[2]};
            unsigned k=0;
            for (int x=-1;x<=1;++x) for (int y=-1;y<=1;++y) for (int z=-1;z<=1;++z) {
                if (!x && !y && !z) continue;
                const float d = p.x*x+p.y*y+p.z*z;
                auto& a=hull[j][k++];
                if (d>a.distance) a={d,i};
            }
        }
        for (auto& peaks : hull) {
            std::sort(peaks.begin(),peaks.end(),[](Peak a, Peak b) { return a.index<b.index; });
            unsigned last=~0u;
            for (auto peak : peaks) if (peak.index!=~0u && peak.index!=last) {
                const auto& v=figure[peak.index];
                if (v.node[0] == held) tips_.push_back({v.place[0],v.place[1],v.place[2]});
                else samples_.push_back({{v.place[0],v.place[1],v.place[2]},v.node[0]});
                last=peak.index;
            }
        }
    }

    // Re-evaluate independently using only the submitted GPU matrices.
    float lift(const Mover* bone, float scale, float ground) const {
        if (!(scale>0.f) || !std::isfinite(ground)) return 0.f;
        float low=ground;
        for (const auto& s : samples_) {
            const auto& p=s.point;
            const auto* m=bone[s.joint].row[1];
            low=std::min(low,p.x*m[0]+p.y*m[1]+p.z*m[2]+m[3]);
        }
        return std::min(ground-low, .82f*scale);
    }

    float lowest(const Matrix& weapon) const {
        float low=std::numeric_limits<float>::infinity();
        for (const auto& tip : tips_) low=std::min(low,transform(weapon,tip).y);
        return low;
    }

    // Fit the striking edge against the floor about its grip. Average
    // tangents of the penetrating points to avoid snapping when the
    // lowermost corner changes. An upright staff has no preferred roll.
    template<class Skin> Vec roll(Skin skin, Vec pivot, float scale, float ground) const {
        const Matrix weapon=skin(item);
        Vec tangent{};
        float weight=0.f, deepest=0.f;
        for (const auto& tip : tips_) {
            const Vec p=transform(weapon,tip);
            const float depth=(ground-p.y)/scale;
            if (!(depth>0.f)) continue;
            const Vec lever=(p-pivot)*(1.f/scale);
            const float w=depth*depth;
            tangent += Vec{-lever.z,0,lever.x}*w;
            weight+=w;
            deepest=std::max(deepest,depth);
        }
        if (!(weight>0.f)) return {};
        tangent=tangent*(1.f/std::max(weight,1.e-18f));
        const float arm=length(tangent);
        return tangent*std::min(.21f/std::max(.55f,arm), deepest/(arm*arm+.045f));
    }

    // Keep the workshop replay in step with CSFigure's soft surface.
    static float contact(float y, float ground, float scale) {
        const float t=.004f*scale, h=y-ground;
        return h<t ? ground+t*t/(2.f*t-h) : y;
    }
};
} // namespace gdl::hero
