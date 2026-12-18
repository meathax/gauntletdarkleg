#pragma once
#include "hero_cloth.h"

namespace gdl::hero::ensemble {
// The Medusa export ends with nine ordered hair chains. Keep the dynamic
// positions in State::particles so each player has independent motion.
struct SerpentRig {
    static constexpr unsigned snakes=9, stride=19, count=snakes*stride;
    static constexpr unsigned rings=65, sides=25, skull=16;
    struct Span { unsigned begin=0,end=0; };
    struct Pair { unsigned i,j; float distance,share; };
    std::array<Span,snakes> parts{};
    std::array<float,snakes> extension{};
    std::array<float,count> radii{};
    std::vector<Pair> pairs;
    unsigned first=~0u;

    template<class Model>
    void load(const Model& m,unsigned cls){
        *this={};
        if(cls!=14||m.anchors.size()<count||m.contacts.size()!=10||m.torso>=m.inverse.size())return;
        const unsigned start=unsigned(m.anchors.size())-count;
        // Older packs used unordered hair lattices. Only match the explicit
        // pinned roots and ordered ring weights of the new centreline layout.
        for(unsigned i=0;i<count;++i){
            const auto& a=m.anchors[start+i];
            unsigned j=i%stride;
            if(a.kind!=2||a.bone!=11||(a.free==0)!=(j<3))return;
            float r=m.anchors[start+i-j].range;
            if(r<.03f||r>.065f)return;
            radii[i]=r*(j==18?.92f:j==17?1.43f:1.06f-.017f*j);
        }
        for(unsigned i=0;i<m.vertices.size();++i){
            const auto& v=m.vertices[i];
            if(!v.weight[0]||v.guide[0]<start)continue;
            unsigned g=v.guide[0]-start;
            auto& group=parts[g/stride];
            if(!group.end)group.begin=i;
            else if(group.end!=i)return;
            unsigned row=std::min((i-group.begin)/sides,rings-1);
            if(v.bone!=11||g%stride!=row/4||v.weight[1]!=(row%4)*.25f)return;
            group.end=i+1;
        }
        for(unsigned s=0;s<snakes;++s){
            auto span=parts[s];
            if(span.end-span.begin<=rings*sides)return;
            // Measure the reach beyond the snout, including forked tongues.
            Vec tip=m.anchors[start+s*stride+18].p;
            Vec axis=tip-m.anchors[start+s*stride+17].p;
            if(dot(axis,axis)<1.e-8f)return;
            for(unsigned j=span.begin+rings*sides;j<span.end;++j)
                extension[s]=std::max(extension[s],dot(m.vertices[j].p-tip,axis)/dot(axis,axis));
        }
        first=start;
        // Broad phase in rest space. Reach is a hard bound, so pairs outside
        // their combined travel cannot meet, even in a fast head turn.
        for(unsigned i=0;i<count;++i)for(unsigned j=i+1;j<count;++j){
            if(i/stride==j/stride&&j-i<5)continue;
            const auto& a=m.anchors[first+i];
            const auto& b=m.anchors[first+j];
            float rest=length(a.p-b.p);
            float gap=std::min(rest,radii[i]+radii[j]+.014f);
            if(a.free+b.free==0||rest>gap+a.free*a.range+b.free*b.range)continue;
            pairs.push_back({i,j,gap,a.free/(a.free+b.free)});
        }
    }

    template<class Particles,class Model>
    void project(Particles& particles,const Model& m,const Matrix& chest,
                 const std::array<Vec,2>& previous,const std::array<Capsule,32>& body,
                 float scale,float alpha)const{
        if(first==~0u)return;
        const auto& anchors=m.anchors;
        std::array<Capsule,2> pads;
        for(unsigned j=0;j<2;++j){
            Vec pivot=mix(previous[j],transform(chest,m.bind_pivot[m.contacts[4*j].bone]),alpha);
            pads[j]={pivot,pivot,.292f*scale};
        }
        // Smooth differences in displacement along the spine, preserving the
        // authored curls. The head stays stiffer than the rest of the neck.
        auto goal=[&](unsigned i){
            auto& p=particles[first+i];
            return mix(p.last,p.target,alpha);
        };
        for(unsigned i=0;i<count;++i){
            unsigned j=i%stride;
            if(j<3)continue;
            Vec ref=goal(i);
            auto& p=particles[first+i];
            const Vec base=goal(i-1);
            const Vec previous=particles[first+i-1].x;
            Vec delta=p.x-ref;
            if(j<stride-1){
                Vec average=(previous-base+particles[first+i+1].x-goal(i+1))*.5f;
                delta=mix(delta,average,.24f);
            }
            Vec rest=ref-base;
            Vec link=rest+limit(delta-(previous-base),length(rest)*(j>skull?.22f:.32f));
            // Bend preferentially instead of lengthening the skin between rings.
            p.x=previous+unit(link)*length(rest);
            // Face and shoulders, including the raised armour outside the
            // standard upper arm capsules. Leave the woven roots embedded.
            if(j>=4){
                // The stock head capsule includes the original headdress.
                // Only its base corresponds to the skull under the coils.
                Capsule skullBase{body[9].a,body[9].a,.271f*scale};
                if(j>=8)skullBase.separate(p.x,ref,radii[i]*scale);
                for(const auto& pad:pads)pad.separate(p.x,ref,(radii[i]+.017f)*scale);
            }
        }
        for(const auto& pair:pairs){
            auto& a=particles[first+pair.i].x;
            auto& b=particles[first+pair.j].x;
            Vec delta=b-a;
            float gap=pair.distance*scale;
            if(dot(delta,delta)>=gap*gap)continue;
            if(length(delta)<1.e-6f)delta=unit(goal(pair.j)-goal(pair.i))*1.e-6f;
            Vec push=unit(delta)*gap-delta;
            a-=push*pair.share;
            b+=push*(1-pair.share);
        }
        for(unsigned i=0;i<count;++i){
            auto& p=particles[first+i];
            const auto& a=anchors[first+i];
            Vec ref=goal(i);
            p.x=ref+limit(p.x-ref,a.range*a.free*scale);
        }
    }

    // A fast arm may sweep through the entire crown between two keys.
    // Resolve the displayed pose too, after residual time and head rotation.
    // A correction moves the whole jaw, fading down its neck to pinned roots.
    template<class State>
    void clearCrown(State& state,std::array<Vec,count>& q)const{
        std::array<Vec,snakes> shifts{};
        const float scale=state.scale;
        auto weight=[](unsigned j){
            float t=std::clamp((float(j)-3)/13,0.f,1.f);
            return t*t*(3-2*t);
        };
        auto move=[&](unsigned s,Vec delta){
            shifts[s]+=delta;
            for(unsigned j=4;j<stride;++j)q[s*stride+j]+=delta*weight(j);
        };
        for(int pass=0;pass<9;++pass){
            bool moved=false;
            for(unsigned s=0;s<snakes;++s){
                for(int k=0;k<9;++k){
                    const auto& c=state.body[k];
                    Vec push{};
                    float depth=0;
                    for(unsigned j=9;j<=stride;++j){
                        if(j==stride&&extension[s]<.5f)break;
                        unsigned i=s*stride+std::min(j,stride-1);
                        Vec centre=q[i];
                        if(j==stride)centre+=(q[i]-q[i-1])*extension[s];
                        Vec d=centre-c.nearest(centre);
                        float r=c.radius+(j==stride?.041f:radii[i]+.021f)*scale;
                        if(dot(d,d)>=r*r)continue;
                        float h=(r-length(d))/weight(j);
                        if(h>depth){depth=h;push=unit(d)*h;}
                    }
                    if(depth>0){move(s,push);moved=true;}
                }
            }
            for(const auto& pair:pairs){
                unsigned a=pair.i/stride,b=pair.j/stride;
                if(a==b)continue;
                float u=weight(pair.i%stride),v=weight(pair.j%stride);
                if(u+v<.45f)continue;
                Vec d=q[pair.j]-q[pair.i];
                float gap=(pair.distance-.005f)*scale;
                if(dot(d,d)>=gap*gap)continue;
                Vec push=(unit(d)*gap-d)*(1/(u*u+v*v));
                move(a,push*(-u));
                move(b,push*v);
                moved=true;
            }
            if(!moved)break;
        }
        for(unsigned s=0;s<snakes;++s){
            if(dot(shifts[s],shifts[s])==0)continue;
            auto span=parts[s];
            for(unsigned i=span.begin+12*sides;i<span.end;++i){
                float t=std::min(1.f,((i-span.begin)/sides-12)/52.f);
                state.positions[i]+=shifts[s]*(t*t*(3-2*t));
            }
        }
    }

    template<class State>
    void bend(State& state)const{
        if(first==~0u)return;
        std::array<Vec,count> q;
        for(unsigned s=0;s<snakes;++s){
            auto* p=state.particles.data()+first+s*stride;
            for(unsigned j=0;j<stride;++j)q[s*stride+j]=p[j].target+p[j].offset;
            // Each cross section turns with the tangent of the moving spine.
            // All head details share one transform about the final neck ring.
            for(unsigned row=0;row<rings;++row){
                unsigned j=row/4;
                float t=(row%4)*.25f;
                auto direction=[&](unsigned k){
                    unsigned lo=k==skull?k:k==0?0:k-1;
                    unsigned hi=k==skull?18:k+1;
                    Vec axis=p[hi].target-p[lo].target;
                    return cross(unit(axis),unit(axis+p[hi].offset-p[lo].offset));
                };
                Vec v=direction(j);
                if(t>0)v=mix(v,direction(j+1),t);
                float d=dot(v,v);
                if(d<1.e-12f)continue;
                float b=1/(1+std::sqrt(std::max(0.f,1-d)));
                auto tilt=[&](Vec q){Vec r=cross(v,q);return q+r+cross(v,r)*b;};
                Vec centre=mix(p[j].target,p[j+1].target,t);
                Vec offset=mix(p[j].offset,p[j+1].offset,t);
                if(j==skull)for(unsigned k=17;k<stride;++k)
                    q[s*stride+k]=centre+offset+tilt(p[k].target-centre);
                unsigned begin=parts[s].begin+row*sides;
                unsigned end=j==skull?parts[s].end:begin+sides;
                for(unsigned i=begin;i<end;++i){
                    auto& pos=state.positions[i];
                    pos=centre+offset+tilt(pos-(centre+offset));
                    state.normals[i]=tilt(state.normals[i]);
                }
            }
        }
        clearCrown(state,q);
    }
};
} // namespace gdl::hero::ensemble
