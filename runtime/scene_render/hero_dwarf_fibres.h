#pragma once
#include "hero_cloth.h"
#include "hero_workers.h"

namespace gdl::hero::ensemble {

// The fitted beard and hair are ribbons with two vertices per row.
// The Dwarf also has six-sided plaits and individual metal ornaments.
struct DwarfFibres {
    struct Strand {unsigned root,first,end,width;bool beard;};
    unsigned plate=0;
    struct Band {unsigned first,end;Vec center;float radius;unsigned tie=0;};
    std::vector<Strand> strands;
    std::vector<Band> bands;
    std::vector<bool> covered;

    template<class Model>
    void load(const Model& m){
        strands.clear();bands.clear();covered.clear();plate=0;
        if(!m.dwarf)return;
        const auto& v=m.vertices;
        // Find the contiguous islands of the export using triangle spans.
        // Adjacent tips and roots often have exactly the same material.
        std::vector<unsigned> reach(v.size());
        for(unsigned j=0;j<m.indices.size();j+=3){
            auto a=m.indices[j],b=m.indices[j+1],c=m.indices[j+2];
            auto& last=reach[std::min({a,b,c})];
            last=std::max(last,std::max({a,b,c}));
        }
        covered.resize(v.size());
        for(unsigned start=0,end;start<v.size();start=end){
            end=start+1;
            for(unsigned j=start;j<end;++j)end=std::max(end,reach[j]+1);
            if(end-start==20*81&&v[start].bone==31)plate=start;
            unsigned first=start;
            while(first<end&&!v[first].weight[0])++first;
            if(first==end)continue;
            const auto& guide=m.anchors[v[first].guide[0]];
            if((guide.kind!=2&&guide.kind!=3)||guide.bone!=m.contacts[9].bone)continue;
            unsigned count=end-start;
            if(!std::all_of(v.begin()+start,v.begin()+end,[&](const auto& point){
                return point.metal==v[first].metal;
            }))continue;
            if(guide.kind==3&&v[first].metal==1&&count<=256){
                Vec center{};
                for(unsigned i=start;i<end;++i)center+=v[i].p;
                center=center*(1.f/count);
                float radius=0;
                for(unsigned i=start;i<end;++i)radius=std::max(radius,length(v[i].p-center));
                bands.push_back({start,end,center,radius});
            }else{
                unsigned width=v[first].metal==3?2:6;
                if(width==6&&(guide.kind!=3||count!=29*6))continue;
                if(count%width||count<width*3||count>256)continue;
                if(width==2){
                    bool strip=true;
                    for(unsigned i=start;i+3<end;i+=2)
                        if(reach[i]!=i+2||reach[i+1]!=i+3)strip=false;
                    if(!strip)continue;
                }
                first-=(first-start)%width;
                strands.push_back({start,first,end,width,guide.kind==3});
            }
            std::fill(covered.begin()+start,covered.begin()+end,true);
        }
        // The original knot joints and the braids do not share a pivot.
        // Bind each ferrule to the nearest row on the actual braided mesh.
        for(auto& band:bands){
            float best=1.e9f;
            for(auto s:strands)if(s.width==6){
                for(unsigned i=s.first;i<s.end;i+=6){
                    Vec row{};
                    for(unsigned j=i;j<i+6;++j)row+=v[j].p;
                    Vec d=row*(1.f/6)-band.center;
                    if(dot(d,d)<best){best=dot(d,d);band.tie=i;}
                }
            }
        }
    }

    template<class State,class Model>
    void fit(State& state,const Model& m,const std::array<Capsule,13>& limbs,Vec front)const{
        auto& pos=state.positions;
        float scale=state.scale;
        // Keep the long locks just above the breastplate and buckle.
        // A single large pelvis capsule projected the entire beard far
        // out from the ribs even when the Dwarf was standing upright.
        std::array<Capsule,15> body;
        std::copy(limbs.begin(),limbs.end(),body.begin());
        auto panel=[&](Vec d){return transform(state.smoothed[30],m.bind_pivot[30]+d);};
        auto chest=[&](Vec p){return transform(state.smoothed[31],p);};
        body[13]={chest({.108f,2.10f,.158f}),chest({.118f,2.41f,.187f}),.362f*scale};
        body[14]={panel({.112f,.42f,.177f}),panel({.156f,.12f,.253f}),.345f*scale};
        const ClearTest<15> clearance(body,0,int(body.size()));
        // Sample the dressed sternum after skinning. Its depth changes
        // with the waist twist, especially on the downswing. Adjacent
        // height bins cover the space between the rows and piping.
        Vec origin=chest({.032f,2.676f,.1f});
        Vec up=unit(rotate(state.smoothed[31],{0,1,0}));
        Vec side=cross(up,front);
        float depth[32]={};
        auto row=[&](Vec d){return (1.51f+dot(d,up)/scale)*16.f;};
        if(plate)for(unsigned y=0;y<20;++y)for(unsigned x=20;x<=60;++x){
            Vec d=pos[plate+y*81+x]-origin;
            int k=int(std::min(30.f,std::max(1.f,row(d))));   // a non-finite point: row 1, not int(NaN)
            float z=dot(d,front)/scale;
            for(int i=k-1;i<=k+1;++i)depth[i]=std::max(depth[i],z);
        }
        auto drape=[&](Vec& p,float radius){
            Vec d=p-origin;
            float f=row(d);
            if(!(f>0&&f<31))return;
            int k=int(f);
            float lateral=dot(d,side)/scale;
            float surface=depth[k]+(depth[k+1]-depth[k])*(f-k);
            if(surface<=0||std::abs(lateral)>.65f)return;
            float gap=(surface+.036f-.33f*lateral*lateral)*scale+radius-dot(d,front);
            if(gap>0)p+=front*std::min(gap,.26f*scale);
        };
        // Strands are separate islands of the mesh.
        for_groups(state.team,strands.size(),16,[&](size_t strand){
            const auto [root,first,end,width,beard]=strands[strand];
            Vec last{};
            for(unsigned i=first;i<end;i+=width){
                Vec center{};
                for(unsigned j=i;j<i+width;++j)center+=pos[j];
                center=center*(1.f/width);
                Vec p=center;
                // Both edges must leave a collider on the same side.
                // Preserve the taper even if the guides pull apart.
                float r=width==2?.5f*length(m.vertices[i].p-m.vertices[i+1].p):.023f;
                r*=scale;
                float step=i==first?0:scale*(length(m.vertices[i].p-m.vertices[i-width].p)*1.32f+.008f);
                if(i!=first)p=last+limit(p-last,step);
                if(beard)drape(p,r);
                if(!clearance.clear(p,r+.008f*scale))
                    clear_surface(p,p,front,body,0,int(body.size()),r+.008f*scale);
                if(i!=first&&length(p-last)>step*1.2f){
                    // At a pinch between limbs, stay with the previous
                    // row instead of tunnelling through to the far side.
                    Vec target=p;
                    p=last;
                    for(float t:{1.f,.65f,.35f}){
                        Vec trial=last+limit(target-last,t*step);
                        bool clear=true;
                        for(const auto& c:body){
                            Vec d=trial-c.nearest(trial);
                            float distance=c.radius+r+.002f*scale;
                            if(dot(d,d)<distance*distance){clear=false;break;}
                        }
                        if(clear){p=trial;break;}
                    }
                }
                if(i==first&&i>root){
                    // Spread a contact immediately below the jaw across
                    // the pinned rows without detaching the root.
                    for(unsigned j=root+width;j<i;j+=width){
                        Vec shift=(p-center)*(float(j-root)/(i-root));
                        for(unsigned k=j;k<j+width;++k)pos[k]+=shift;
                    }
                }
                if(width==2){
                    Vec half=unit(pos[i+1]-pos[i])*r;
                    pos[i]=p-half;pos[i+1]=p+half;
                }else{
                    for(unsigned j=i;j<i+width;++j)pos[j]=p+limit(pos[j]-center,r);
                }
                last=p;
            }
        });
        // Carry a whole ferrule around a contact, preserving the ring
        // profile even when the lock underneath is bending sharply.
        for(auto& band:bands){
            Vec center{};
            for(unsigned j=band.first;j<band.end;++j)center+=pos[j];
            center=center*(1.f/(band.end-band.first));
            if(band.tie){
                center={};
                for(unsigned i=band.tie;i<band.tie+6;++i)center+=pos[i];
                center=center*(1.f/6);
            }
            drape(center,band.radius*scale);
            if(!clearance.clear(center,(band.radius+.008f)*scale))
                clear_surface(center,center,front,body,0,int(body.size()),(band.radius+.008f)*scale);
            for(unsigned j=band.first;j<band.end;++j){
                auto& v=m.vertices[j];
                pos[j]=center+rotate(state.smoothed[7],v.p-band.center);
                state.normals[j]=unit(rotate(state.smoothed[7],v.n));
            }
        }
    }
};
} // namespace gdl::hero::ensemble
