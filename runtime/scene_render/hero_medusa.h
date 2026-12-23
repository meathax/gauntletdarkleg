#pragma once
#include "hero_cloth.h"

namespace gdl::hero::ensemble {
// Alter.belt exports two side panels. Each has four piped edges, two hems,
// two scrolls and a lozenge, all made of five-sided tubes.
struct MedusaFit {
    static constexpr unsigned rows=37,cols=31,cloth=rows*cols;
    static constexpr unsigned rings=4*rows+2*cols+2*27+41,block=cloth+5*rings;
    static constexpr Vec side{.7812f,0,-.6243f},front{.6243f,0,.7812f};
    static constexpr Vec origin{-.03808f,3.28f,-.04765f};
    unsigned panels=0;
    std::vector<unsigned> body,stitch,torso;
    static Vec local(Vec p){Vec d=p-origin;return {dot(d,side),d.y,dot(d,front)};}
    static Vec bind(Vec d){return origin+side*d.x+Vec{0,d.y,0}+front*d.z;}
    static float smooth(float t){
        t=std::clamp(t,0.f,1.f);
        return t*t*(3-2*t);
    }
    // Tuck the old waist and the tops of the thighs under the new lining.
    static Vec tuck(Vec p){
        float t=smooth((p.y+.26f)/.15f);
        float h=std::clamp(p.y,0.f,.41f);
        float z=p.z-(.022f+.36f*h);
        float a=p.x/(.318f-.35f*h),b=z/(.193f-.11f*h);
        float r=std::sqrt(a*a+b*b);
        if(r>1){
            float k=t*(1-1/r);
            p.x-=p.x*k;p.z-=z*k;
        }
        return p;
    }

    template<class Model>
    void load(Model& m,unsigned cls){
        *this={};
        if(cls!=14||m.alterPelvis!=26||m.torso!=27)return;
        auto& v=m.vertices;
        // Match the harness grid and bodice before touching an older pack.
        constexpr unsigned leather=9*81+2*81*7+20*49+4*81; // band, braid, studs, returns
        constexpr unsigned harness=leather+511+84,lining=18*61+13*18*6;
        unsigned belt=0,waist=0;
        for(unsigned i=1;i<v.size();++i){
            if(v[i].bone==26&&v[i-1].bone!=26&&v[i].metal==4&&
               std::abs(v[i].p.y-3.3135f)<.001f)belt=i;
            if(v[i].bone==27&&v[i].second==26&&v[i-1].second!=26&&
               std::abs(v[i].p.y-3.682f)<.001f)waist=i;
        }
        if(!belt||belt+harness+2*block>v.size()||!waist||waist+lining>v.size())return;
        for(unsigned i=0;i<lining;++i)
            if(v[waist+i].bone!=27||v[waist+i].second!=26)return;
        for(unsigned i=0;i<harness+2*block;++i){
            auto& a=v[belt+i];
            if(a.bone!=26)return;
            if(i>=harness&&a.metal!=unsigned((i-harness)%block>=cloth))return;
        }
        panels=belt+harness;
        // Taper the leather, its return, studs and braid together. Keep the
        // centre ornament rigid. The high sides sit above the low front.
        for(unsigned i=belt;i<panels;++i){
            Vec p=local(v[i].p);
            if(i<belt+leather){
                float x=p.x/.404f,z=p.z/.31f;
                float t=std::clamp(.5f+(p.y+.036f*(z*z-x*x)/std::max(.01f,x*x+z*z))/.139f,0.f,1.f);
                p.x*=1.126f-.23f*t;
                p.z=p.z*(1.02f-.19f*t)+.012f+.03f*t;
            }else p.z+=.008f;
            v[i].p=bind(p);
        }
        // The stock lower torso overlaps the hip mesh. Skin both and the
        // stays with one height profile so a turn cannot split the lining.
        for(unsigned i=0;i<v.size();++i){
            auto& a=v[i];
            bool hip=i<belt&&a.bone==26;
            bool chest=i<belt&&a.bone==27;
            bool liningPart=i>=waist&&i<waist+lining;
            if(chest||liningPart)torso.push_back(i);
            if(hip||a.bone==18||a.bone==21||a.bone==16||a.bone==23||a.bone==14||a.bone==25)
                body.push_back(i);
            if(!liningPart&&!hip&&!chest)continue;
            Vec p=local(a.p);
            if(p.y<-.26f||p.y>.48f)continue;
            if(liningPart){
                float t=std::clamp((p.y+.006f)/.408f,0.f,1.f);
                p.x*=1.026f+.076f*t;
                p.z=p.z*(.854f+.146f*t)+.024f;
                p.y-=.032f*(1-t);
            }else if(hip){
                // The closed hip shell originally reached the ribcage.
                // End it inside the fixed part of the lining.
                p.y=std::min(p.y,.12f);
                p=tuck(p);
            }else p=mix(tuck(p),p,smooth((p.y-.33f)/.15f));
            a.p=bind(p);
            float t=smooth((p.y-.11f)/.29f);
            a.second=hip?27:26;
            a.blend=uint16_t((hip?t:1-t)*65535+.5f);
        }
        // Store one fabric attachment per ring, including the curved scrolls.
        for(unsigned b:{panels,panels+block})for(unsigned i=b+cloth;i<b+block;i+=5){
            Vec center{};
            for(unsigned k=0;k<5;++k)center+=v[i+k].p*.2f;
            unsigned best=b;
            float distance=1.e6f;
            for(unsigned j=b;j<b+cloth;++j){
                Vec d=v[j].p-center;
                if(dot(d,d)<distance){distance=dot(d,d);best=j;}
            }
            stitch.push_back(best);
        }
    }

    template<class State,class Model>
    void fit(State& state,const Model& m)const{
        auto& pos=state.positions;
        const auto& bone=state.smoothed[26];
        Vec o=transform(bone,origin),x=rotate(bone,side),y=rotate(bone,{0,1,0}),z=rotate(bone,front);
        float inv=1.f/std::max(1.e-12f,dot(y,y));
        auto relative=[&](Vec p){Vec d=(p-o)*inv;return Vec{dot(d,x),dot(d,y),dot(d,z)};};
        // In a deep forward bend, gather the lower torso above the rim.
        for(unsigned i:torso){
            Vec p=relative(pos[i]);
            if(p.y<.145f){
                float blend=smooth((m.vertices[i].p.y-3.405f)/.11f);
                float nearBelt=smooth((.64f-std::sqrt(p.x*p.x+p.z*p.z))/.19f);
                pos[i]+=y*((.145f-p.y)*blend*nearBelt);
            }
        }
        // Bound the actual skinned legs and feet from five directions per
        // side. A sideways correction cannot send a panel between the legs.
        constexpr int bands=44;
        constexpr float slopes[]={-1.6f,-.65f,0,.65f,1.6f};
        struct Slice { float extent[2][5]{}; };
        Slice slices[bands]{};
        float lift[2]{};
        // this order gives band 0 for a non-finite height (clamp would keep it, and int(NaN) is no band)
        auto band=[](float h){return std::min(float(bands-2),std::max(0.f,(.12f-h)*10.f));};
        for(unsigned i:body){
            Vec p=relative(pos[i]);
            auto& a=m.vertices[i];
            bool thigh=a.bone==18||a.bone==21;
            if((thigh||a.bone==16||a.bone==23)&&p.y>-.26f){
                // When a knee rises, let the thigh turn under the braid
                // instead of pulling the knee end into the waistband.
                float root=thigh?smooth((a.p.y-2.55f)/.26f):0.f;
                float nearBelt=smooth((1.04f-std::sqrt(p.x*p.x+p.z*p.z))/.24f);
                float ceiling=-.204f+.249f*smooth((a.p.y-2.82f)/.43f);
                p.y-=std::max(0.f,p.y-ceiling)*std::max(root,nearBelt);
                p=mix(p,tuck(p),root);
                pos[i]=o+x*p.x+y*p.y+z*p.z;
                // In an inverted roll the knee can clear the belt on
                // the outside. Carry the panel over it from the seam.
                unsigned k=p.x>0;
                float reach=smooth((std::abs(p.x)-.62f)/.19f)*smooth((.6f-std::abs(p.z))/.23f);
                lift[k]=std::max(lift[k],(p.y+.16f)*reach);
            }
            // Cross-fade support at a slice boundary so the edge does
            // not jump when a moving knee enters the next height band.
            float u=band(p.y);
            int h=int(u);
            int neighbour=u-h<.5f?std::max(0,h-1):h+1;
            float falloff=.26f*(.5f-std::abs(u-h-.5f));
            for(int j=0;j<5;++j){
                float d=p.z*slopes[j];
                for(int k=0;k<2;++k){
                    float edge=d+(k?p.x:-p.x);
                    auto& a=slices[h].extent[k][j];
                    auto& b=slices[neighbour].extent[k][j];
                    a=std::max(a,edge);
                    b=std::max(b,edge-falloff);
                }
            }
        }
        // Cover the spans between samples (shin edges reach .20). Taper
        // each support into neighbouring slices to avoid steps at the knee.
        for(auto k:{0,1})for(int j=0;j<5;++j){
            float last=0;
            for(auto& s:slices){
                float& v=s.extent[k][j];
                last=v=std::max(v,last-.13f);
            }
            last=0;
            for(int r=bands-1;r>=0;--r){
                float& v=slices[r].extent[k][j];
                last=v=std::max(v,last-.13f);
            }
        }
        unsigned ring=0;
        for(unsigned k=0;k<2;++k){
            float sign=k?1.f:-1.f;
            unsigned b=panels+k*block;
            for(unsigned i=b;i<b+cloth;++i){
                Vec p=relative(pos[i]);
                unsigned row=(i-b)/cols;
                if(row<2){
                    // Hide the stitched edge inside the leather. The next
                    // row emerges just under the lower gold braid.
                    float a=(std::abs(p.x)-.006f)/.404f;
                    p.x=sign*a*(row?.463f:.419f);
                    p.z=p.z*(row?1.06f:.929f)+.012f;
                    p.y=(row?-.145f:-.087f)+.072f*a*a;
                }
                if(row){
                    float rise=(lift[k]+.17f*smooth(lift[k]/.12f))*smooth((10.f-row)/5.f);
                    p.y+=rise;
                    float u=band(p.y);
                    int h=int(u);
                    auto edgeAt=[&](int r){
                        float edge=1.e6f;
                        for(int j=0;j<5;++j)
                            edge=std::min(edge,slices[r].extent[k][j]-p.z*slopes[j]);
                        return edge;
                    };
                    float a=edgeAt(std::max(0,h-2)),mid=edgeAt(std::max(0,h-1)),c=edgeAt(h),d=edgeAt(h+1);
                    float bound=std::max({a,mid,c})*(1-(u-h))+std::max({mid,c,d})*(u-h);
                    p.x=sign*std::max(sign*p.x,bound+(row<6?.043f:.062f));
                    if(row==1)p.x+=smooth(lift[k]/.12f)*(sign*.531f-p.x);
                }
                pos[i]=o+x*p.x+y*p.y+z*p.z;
            }
            for(unsigned i=b+cloth;i<b+block;i+=5){
                unsigned s=stitch[ring++];
                for(unsigned j=i;j<i+5;++j)
                    pos[j]=pos[s]+rotate(bone,m.vertices[j].p-m.vertices[s].p);
            }
        }
    }
};
} // namespace gdl::hero::ensemble
