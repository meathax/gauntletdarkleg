#pragma once
#include "hero_cloth.h"

namespace gdl::hero::ensemble {
// The last 70 chains in the fitted Falconess are paired fans. The inner
// sockets stay on the scapula, while the outer rails can flex under load.
struct FlightRig {
    static constexpr unsigned stride=9, feathers=35, side=stride*feathers, count=2*side;
    struct Span { unsigned begin=0,end=0; };
    std::array<Span,2> spans{};
    unsigned first=~0u, chest=0;
    template<class Model>
    void load(const Model& m,unsigned cls){
        *this={};
        if(cls!=9||!m.flightSkirt||m.anchors.size()<count||m.torso>=40)return;
        chest=m.torso;
        unsigned start=unsigned(m.anchors.size())-count;
        for(unsigned i=0;i<count;++i){
            const auto& a=m.anchors[start+i];
            if(a.kind!=2||a.bone!=m.torso)return;
            unsigned feather=(i%side)/stride;
            if(i%stride==0){
                if((feather==0||feather==13||feather==25)&&a.free!=0)return;
                if(feather==12&&a.free<.3f)return; // Older, fully pinned arch.
            }
        }
        for(unsigned i=0;i<m.vertices.size();++i){
            const auto& v=m.vertices[i];
            if(!v.weight[0]||v.guide[0]<start)continue;
            auto& group=spans[(v.guide[0]-start)/side];
            if(!group.end)group.begin=i;
            if(v.bone!=m.torso||(group.end&&group.end!=i))return;
            group.end=i+1;
        }
        if(spans[0].end&&spans[1].end)first=start;
    }

    // Integrate relative to the translating shoulder so a quick turn flexes
    // the feathers without stretching the entire span to its travel limit.
    template<class Particle,class Anchor>
    static void flex(const Particle& p,const Anchor& a,Vec& accel,float& damping,
                     Vec goal,Vec wind,float scale){
        accel=(goal-p.x)*(83.f+132.f*(1-a.free))+
              (wind*4.2f+Vec{0,-5.2f,0})*(scale*a.free);
        damping=.911f+.036f*a.free;
    }

    // Each side has its own spring-loaded shoulder. Ground contact folds the
    // fan upwards as one piece, retaining the secondary bend of each shaft.
    struct Hinge { float angle=0,speed=0; Vec axis{}; };
    template<class State,class Model>
    void fold(State& state,const Model& model,float floor,float dt,bool cut)const{
        if(first==~0u||!std::isfinite(floor))return;
        for(unsigned wing=0;wing<2;++wing){
            auto& hinge=state.hinges[wing];
            if(cut)hinge={};
            auto p=state.particles.data()+first+wing*side;
            Vec pivot=p[0].target;
            Vec trend{};
            const unsigned base=first+wing*side;
            for(unsigned i=stride-1;i<13*stride;i+=stride)
                trend+=p[i].target+p[i].offset-pivot;
            trend.y=0;
            Vec across=rotate(state.smoothed[chest],Vec{.63f,0,-.776f})*(wing?1.f:-1.f);
            across.y=0;
            // When lying low, splay clear of the hip instead of swinging
            // a long primary forward across the legs.
            float low=std::clamp(1-(pivot.y-floor)/(2.6f*state.scale),0.f,1.f);
            Vec dir=unit(unit(trend)+across*((1.35f+2.1f*low)/state.scale));
            if(dot(dir,dir)<.5f)dir={wing?1.f:-1.f,0,0};
            float stop=0;
            for(unsigned i=0;i<side;++i){
                Vec r=p[i].target+p[i].offset-pivot;
                float h=floor-pivot.y+(i%stride==stride-1?.036f:.174f)*state.scale;
                if(r.y>=h)continue;
                float run=dot(r,dir);
                float radius=std::max(.001f,std::sqrt(run*run+r.y*r.y));
                // Ignore the close side of a rolled shoulder where a small
                // ground contact would otherwise flip the entire wing.
                if(run<.08f*state.scale||i%stride<2)continue;
                float target=std::asin(std::clamp(h/radius,-1.f,1.f))-std::atan2(r.y,run);
                stop=std::max(stop,std::min(1.62f,target));
            }
            if(dt>0&&!cut){
                int steps=std::max(1,int(std::ceil(120*dt)));
                float h=dt/steps;
                for(int i=0;i<steps;++i){
                    hinge.speed+=(178.f*(stop-hinge.angle)-23.f*hinge.speed)*h;
                    hinge.angle+=hinge.speed*h;
                }
            }
            if(hinge.angle<=stop){hinge.angle=stop;hinge.speed=0;}
            if(hinge.angle<.0001f)hinge={};
            if(stop>0||dot(hinge.axis,hinge.axis)<.5f)hinge.axis=dir;
            dir=hinge.axis;
            float c=std::cos(hinge.angle),s=std::sin(hinge.angle);
            auto tilt=[&](Vec v){
                float x=dot(dir,v),y=v.y;
                v+=dir*((c-1)*x-s*y);
                v.y=x*s+y*c;
                return v;
            };
            // Project contacts on each spine before interpolating back to
            // the visible feather. Share the load along the shaft instead
            // of stretching one strip of barbs through an arm or the ground.
            std::array<Vec,side> rest,current;
            bool contact=false;
            std::array<bool,feathers> active{};
            for(unsigned i=0;i<side;++i){
                rest[i]=current[i]=pivot+tilt(p[i].target+p[i].offset-pivot);
            }
            const float ground=floor+.063f*state.scale;
            // A limb can cross a shaft between arcade keys. Choose one
            // escape direction per contact and distribute the displacement
            // along the feather, so neighbouring controls stay on the same side.
            for(unsigned j=0;j<side;j+=stride){
                for(int k=0;k<10;++k){
                    if(k==8)continue;
                    const auto& capsule=state.body[k];
                    float depth=0;
                    Vec escape{};
                    unsigned at=0;
                    for(unsigned i=2;i<stride;++i){
                        Vec pt=current[j+i];
                        Vec diff=pt-capsule.nearest(pt);
                        float radius=capsule.radius+.126f*state.scale;
                        if(dot(diff,diff)>=radius*radius)continue;
                        float h=radius-length(diff);
                        if(h>depth){depth=h;escape=unit(diff);at=i;}
                    }
                    if(!at)continue;
                    active[j/stride]=contact=true;
                    for(unsigned i=1;i<stride;++i){
                        if(!model.anchors[base+j+i].free)continue;
                        float weight=std::min(1.f,float(i)/at);
                        current[j+i]+=escape*(weight*depth);
                    }
                }
            }
            for(int pass=0;pass<18;++pass){
                if(pass){
                    for(unsigned i=1;i<side;++i){
                        if(i%stride==0||!active[i/stride])continue;
                        float a=model.anchors[base+i-1].free,b=model.anchors[base+i].free;
                        if(a+b<=0)continue;
                        Vec link=current[i]-current[i-1];
                        float target=length(p[i].target-p[i-1].target);
                        Vec shift=(link-unit(link)*target)*(.85f/(a+b));
                        current[i-1]+=shift*a;
                        current[i]-=shift*b;
                    }
                }
                for(unsigned i=0;i<side;++i){
                    Vec& point=current[i];
                    if((pass&&!active[i/stride])||!model.anchors[base+i].free)continue;
                    Vec before=point;
                    float r=(i%stride==stride-1?.044f:.094f)*state.scale;
                    for(int k=0;k<10;++k){
                        if(k==8)continue;
                        state.body[k].separate(point,rest[i],r);
                    }
                    if(point.y<ground){
                        point+=dir*((ground-point.y)*.42f);
                        point.y=ground;
                    }
                    if(dot(point-before,point-before)>0)active[i/stride]=contact=true;
                }
                if(!contact)break;
            }
            if(!contact&&hinge.angle==0)continue;
            auto span=spans[wing];
            for(unsigned i=span.begin;i<span.end;++i){
                auto& v=model.vertices[i];
                Vec& x=state.positions[i];
                x=pivot+tilt(x-pivot);
                for(int j=0;j<2&&v.weight[j]>0;++j){
                    unsigned g=v.guide[j]-base;
                    if(g<side)x+=(current[g]-rest[g])*v.weight[j];
                }
                state.normals[i]=tilt(state.normals[i]);
            }
        }
    }

    // A last body contact can push a vane below the floor. Project up
    // through the union of the nearby capsules on that same vertical ray.
    template<class State>
    void clear_floor(State& state,float floor)const{
        if(first==~0u||!std::isfinite(floor))return;
        float height=floor+.008f*state.scale;
        for(auto span:spans)for(unsigned i=span.begin;i<span.end;++i){
            auto& x=state.positions[i];
            if(x.y>=height)continue;
            x.y=height;
            for(int pass=0;pass<9;++pass){
                bool clear=true;
                for(int j=0;j<10;++j){
                    if(j==8)continue;
                    auto& c=state.body[j];
                    float r=c.radius+.01f*state.scale;
                    Vec diff=x-c.nearest(x);
                    if(dot(diff,diff)>=r*r)continue;
                    float lo=x.y,hi=std::max(c.a.y,c.b.y)+r;
                    for(int it=0;it<10;++it){
                        Vec mid{x.x,(lo+hi)*.5f,x.z};
                        Vec d=mid-c.nearest(mid);
                        if(dot(d,d)<r*r)lo=mid.y;else hi=mid.y;
                    }
                    x.y=hi;
                    clear=false;
                }
                if(clear)break;
            }
        }
    }
};
} // namespace gdl::hero::ensemble
