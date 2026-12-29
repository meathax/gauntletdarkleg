#pragma once
#include "enemy_model.h"
#include <map>
#include <numeric>

// Feet for the forms. A companion covers the ground at the speed its seat is
// driven, while the clips were drawn for how the monsters move about: some
// shuffle, and the archers and bombers never walk at all. All of this runs
// once, when a model is loaded. Both rigs face +Z.
namespace gdl::bestiary::gait {
inline float ease(float t) {t=std::clamp(t,0.f,1.f);return t*t*(3.f-2.f*t);}

template<class F> void each_used(const scene::Mesh& mesh,F&& f) {
    std::vector<bool> seen(mesh.vertex_count());
    for(const auto& t:mesh.tris)for(unsigned v:{t.i0,t.i1,t.i2})if(!seen[v]) {seen[v]=true;f(v);}
}
// A part in the space of the model, so that its vertices can be moved.
inline scene::Mesh placed(const Model& m,const Part& part) {
    scene::Mesh mesh=m.meshes[part.mesh];
    for(size_t v=0;v<mesh.vertex_count();++v) {
        float p[3],n[3];
        scene::mat_xform(part.transform,&mesh.pos[v*3],p);
        scene::mat_rotate(part.transform,&mesh.nrm[v*3],n);
        std::copy(p,p+3,&mesh.pos[v*3]);
        std::copy(n,n+3,&mesh.nrm[v*3]);
    }
    return mesh;
}
inline std::vector<scene::Mesh> placed(const Model& m,const Frame& frame) {
    std::vector<scene::Mesh> parts;
    for(const auto& part:frame.parts)parts.push_back(placed(m,part));
    return parts;
}

// Ground covered in a second by the sole that carries the weight, at the
// clip's own rate. Every frame is a whole mesh with the same vertices in the
// same order, so a sole can be followed from one frame to the next. Take its
// typical speed on the floor: an average would also count the foot in the air.
inline float stride(const Model& m,const Clip& clip) {
    std::vector<float> speeds;
    const float low=m.top+.05f*(m.bottom-m.top);
    for(size_t i=0;i+1<clip.frames.size();++i) {
        const auto a=placed(m,clip.frames[i]),b=placed(m,clip.frames[i+1]);
        if(a.size()!=b.size())continue;
        for(size_t k=0;k<a.size();++k) {
            if(a[k].vertex_count()!=b[k].vertex_count())continue;
            each_used(a[k],[&](unsigned v) {
                const float* p=&a[k].pos[v*3];
                const float* q=&b[k].pos[v*3];
                if(p[1]<low && q[1]<low && p[2]>q[2])speeds.push_back((p[2]-q[2])*clip.fps);
            });
        }
    }
    if(speeds.empty())return 0;
    // A tail or a hem that rests on the floor hardly moves: leave it out.
    std::sort(speeds.begin(),speeds.end());
    const auto from=std::lower_bound(speeds.begin(),speeds.end(),.5f*speeds[speeds.size()*9/10]);
    return *(from+(speeds.end()-from)/2);
}

// Where the legs of a pose are. Heights are measured without a raised weapon.
struct Legs {
    float floor=0,tall=0,hip=0;
    float middle[2]{};            // of the trunk, x and z
    float foot[2][2]{};           // where each foot stands, x and z
    bool two=false;               // two feet were found
    // Per part and vertex. Weight: 1 steps, 0 stays with the trunk. Side: a leg
    // or a boot goes with one foot, 0 or 1, and -1 is cloth between the two.
    std::vector<std::vector<float>> weight,side;

    Legs(const Model& m,const std::vector<scene::Mesh>& parts) {
        floor=m.top;
        const float full=m.bottom-m.top;
        unsigned n=0;
        auto trunk=[&](float from,float to) {
            float x=0,z=0;n=0;
            for(const auto& mesh:parts)each_used(mesh,[&](unsigned v) {
                const float* p=&mesh.pos[v*3];
                if(p[1]>floor+from && p[1]<floor+to) {x+=p[0];z+=p[2];++n;}
            });
            if(n) {middle[0]=x/n;middle[1]=z/n;}
        };
        trunk(.35f*full,.65f*full);
        float head=floor;
        for(const auto& mesh:parts)each_used(mesh,[&](unsigned v) {
            const float* p=&mesh.pos[v*3];
            if(std::hypot(p[0]-middle[0],p[2]-middle[1])<.2f*full)head=std::max(head,p[1]);
        });
        tall=std::max(.5f*full,head-floor);
        hip=.47f*tall;
        trunk(.4f*tall,.7f*tall);
        for(const auto& mesh:parts)stepping(mesh);
        stand(parts);
    }
private:
    std::vector<std::vector<unsigned>> shell; // the piece of the mesh a vertex belongs to
    // The legs, a robe or a skirt step. What hangs down beside them does not:
    // a bow, a quiver, a hand with a bomb. Those are shells of their own that
    // neither touch the floor nor end below the waist.
    void stepping(const scene::Mesh& mesh) {
        const size_t n=mesh.vertex_count();
        std::vector<unsigned> root(n);
        std::iota(root.begin(),root.end(),0u);
        auto find=[&](unsigned v) {
            while(root[v]!=v)v=root[v]=root[root[v]];
            return v;
        };
        std::map<std::array<int,3>,unsigned> welded;
        each_used(mesh,[&](unsigned v) {
            const std::array<int,3> at{int(std::lround(mesh.pos[v*3]*64)),int(std::lround(mesh.pos[v*3+1]*64)),
                                       int(std::lround(mesh.pos[v*3+2]*64))};
            root[find(v)]=find(welded.emplace(at,v).first->second);
        });
        for(const auto& t:mesh.tris) {
            root[find(t.i1)]=find(t.i0);
            root[find(t.i2)]=find(t.i0);
        }
        std::vector<std::array<float,2>> span(n,{1e6f,-1e6f});
        each_used(mesh,[&](unsigned v) {
            auto& s=span[find(v)];
            const float y=mesh.pos[v*3+1]-floor;
            s={std::min(s[0],y),std::max(s[1],y)};
        });
        auto& out=weight.emplace_back(n);
        for(unsigned v=0;v<n;++v) {
            const auto& s=span[find(v)];
            const float aside=std::hypot(mesh.pos[v*3]-middle[0],mesh.pos[v*3+2]-middle[1])/tall;
            out[v]=s[0]<.15f*tall || s[1]<.56f*tall?1.f-ease((aside-.36f)/.12f):0.f;
        }
        for(unsigned v=0;v<n;++v)root[v]=find(v);
        shell.push_back(std::move(root));
    }
    void stand(const std::vector<scene::Mesh>& parts) {
        std::vector<std::array<float,2>> soles;
        for(size_t k=0;k<parts.size();++k)each_used(parts[k],[&](unsigned v) {
            const float* p=&parts[k].pos[v*3];
            if(p[1]<floor+.05f*tall && weight[k][v]>.5f)soles.push_back({p[0],p[2]});
        });
        if(soles.size()<6)return;
        // The two ends that are furthest apart, then the mean of each half.
        float best=-1;
        for(const auto& a:soles)for(const auto& b:soles) {
            const float d=std::hypot(a[0]-b[0],a[1]-b[1]);
            if(d>best) {best=d;foot[0][0]=a[0];foot[0][1]=a[1];foot[1][0]=b[0];foot[1][1]=b[1];}
        }
        for(int turn=0;turn<6;++turn) {
            float sum[2][2]{};
            unsigned n[2]{};
            for(const auto& s:soles) {
                const int i=std::hypot(s[0]-foot[1][0],s[1]-foot[1][1])<std::hypot(s[0]-foot[0][0],s[1]-foot[0][1]);
                sum[i][0]+=s[0];sum[i][1]+=s[1];++n[i];
            }
            if(!n[0] || !n[1])return;
            for(int i=0;i<2;++i)for(int k=0;k<2;++k)foot[i][k]=sum[i][k]/n[i];
        }
        if(foot[0][0]>foot[1][0])std::swap(foot[0],foot[1]);
        two=std::hypot(foot[0][0]-foot[1][0],foot[0][1]-foot[1][1])>.08f*tall;
        for(size_t k=0;k<parts.size();++k) {
            const auto& mesh=parts[k];
            std::map<unsigned,std::array<unsigned,2>> soles_at; // by shell
            std::map<unsigned,float> top;
            each_used(mesh,[&](unsigned v) {
                const float* p=&mesh.pos[v*3];
                const float a=std::hypot(p[0]-foot[0][0],p[2]-foot[0][1]),b=std::hypot(p[0]-foot[1][0],p[2]-foot[1][1]);
                auto& high=top.emplace(shell[k][v],p[1]).first->second;
                high=std::max(high,p[1]);
                if(p[1]<floor+.12f*tall)++soles_at[shell[k][v]][b<a];
            });
            auto& out=side.emplace_back(mesh.vertex_count(),-1.f);
            for(size_t v=0;v<out.size();++v) {
                const auto it=soles_at.find(shell[k][v]);
                if(it==soles_at.end() || top[shell[k][v]]>floor+.6f*tall)continue;
                const float share=float(it->second[1])/float(it->second[0]+it->second[1]);
                if(share<.2f || share>.8f)out[v]=share>.5f?1.f:0.f;
            }
        }
    }
};

// The arcade's archers and bombers never walk: their trees hold a stance and
// throws, nothing else. As companions they slid over the floor with planted
// feet. Step the legs of the stance instead: a foot on the ground moves back
// at an even speed, the other one is lifted forward.
inline bool stroll(Model& m) {
    const Frame rest=m.clip(Motion::Idle).frames.front();
    const auto parts=placed(m,rest);
    const Legs legs(m,parts);
    if(!legs.two)return false;
    constexpr int steps=20;
    constexpr float down=.56f;               // share of the cycle a foot is down
    const float length=1.05f*legs.hip;       // ground covered by one foot
    const float ankle=.09f*legs.tall,hip=legs.floor+legs.hip;
    const float apart=std::max(.5f*std::fabs(legs.foot[1][0]-legs.foot[0][0])*.8f,.11f*legs.tall);
    const float ax=legs.foot[1][0]-legs.foot[0][0],az=legs.foot[1][1]-legs.foot[0][1];
    const float gap=.5f*std::hypot(ax,az);
    const float mx=.5f*(legs.foot[0][0]+legs.foot[1][0]),mz=.5f*(legs.foot[0][1]+legs.foot[1][1]);
    Clip clip;
    clip.sequence="STEP";
    clip.fps=float(steps);
    for(int step=0;step<steps;++step) {
        const float phase=float(step)/steps;
        float go[2][3],bend[2],toe[2],along[2];
        for(int i=0;i<2;++i) {
            const float p=std::fmod(phase+.5f*float(i),1.f);
            const float q=p<down?0.f:(p-down)/(1.f-down);
            const float up=std::sin(3.14159265f*q);
            along[i]=p<down?.5f*length-length*p/down:-.5f*length+length*ease(q);
            go[i][0]=legs.middle[0]+(i?apart:-apart)-legs.foot[i][0];
            go[i][1]=.24f*legs.hip*up;
            go[i][2]=legs.middle[1]+along[i]-legs.foot[i][1];
            bend[i]=.2f*legs.hip*up;
            toe[i]=.4f*std::sin(6.2831853f*q);
        }
        // The hips sink a little while both feet are down, far apart.
        const float spread=(along[0]-along[1])/length;
        const float sink=.07f*legs.hip*spread*spread;
        const float turn=-.1f*spread;
        Frame frame;
        for(size_t k=0;k<parts.size();++k) {
            scene::Mesh mesh=parts[k];
            for(size_t v=0;v<mesh.vertex_count();++v) {
                float* p=&mesh.pos[v*3];
                float* n=&mesh.nrm[v*3];
                const float x=p[0],y=p[1],z=p[2];
                // Above the hips the shoulders turn against the legs.
                const float a=turn*ease((y-hip)/(.25f*legs.tall));
                const float dx=x-legs.middle[0],dz=z-legs.middle[1];
                const float c=std::cos(a),s=std::sin(a);
                p[0]=legs.middle[0]+dx*c+dz*s;
                p[2]=legs.middle[1]-dx*s+dz*c+.07f*std::max(0.f,y-hip);
                p[1]=y-sink;
                const float nx=n[0]*c+n[2]*s,nz=n[2]*c-n[0]*s;
                n[0]=nx;n[2]=nz;
                const float u=std::clamp((hip-y)/(legs.hip-ankle),0.f,1.f)*legs.weight[k][v];
                if(u<=0)continue;
                const float own=legs.side[k][v];
                const float side=own>=0?own:ease(.5f+.5f*((x-mx)*ax+(z-mz)*az)/(gap*gap)/.8f);
                float move[3],knee=0,pitch=0;
                for(int d=0;d<3;++d)move[d]=go[0][d]*(1-side)+go[1][d]*side;
                knee=bend[0]*(1-side)+bend[1]*side;
                pitch=toe[0]*(1-side)+toe[1]*side;
                const float fz=legs.foot[0][1]*(1-side)+legs.foot[1][1]*side;
                p[0]+=u*move[0];
                // Heel first up, toe last down, and nothing through the floor.
                const float sole=std::clamp(z-fz,-.16f*legs.tall,.16f*legs.tall)*(1.f-ease((y-legs.floor-ankle)/ankle));
                p[1]=std::max(p[1]+u*(move[1]+sink)-pitch*sole,std::min(y,legs.floor+.01f));
                p[2]+=u*move[2]+4.f*u*(1.f-u)*knee;
                // The leg leans: so does its skin.
                const float per=-1.f/(legs.hip-ankle);
                if(u<1)n[1]-=per*(move[0]*n[0]+move[1]*n[1]+move[2]*n[2])/std::max(.3f,1.f+per*move[1]);
                const float len=std::sqrt(n[0]*n[0]+n[1]*n[1]+n[2]*n[2]);
                if(len>1e-4f)for(int d=0;d<3;++d)n[d]/=len;
            }
            frame.parts.push_back({unsigned(m.meshes.size()),{1,0,0, 0,1,0, 0,0,1, 0,0,0},0,rest.parts[k].joint});
            m.meshes.push_back(std::move(mesh));
        }
        clip.frames.push_back(std::move(frame));
    }
    m.clips[size_t(Motion::Move)]=std::move(clip);
    m.stride=length/down;
    return true;
}

// Some ranks shuffle: their soles cover three units a second where the
// monsters move at six. Swing the legs wider, about the middle of the step.
inline void widen(Model& m,float gain) {
    auto& clip=m.clips[size_t(Motion::Move)];
    std::vector<std::vector<scene::Mesh>> frames;
    for(const auto& f:clip.frames)frames.push_back(placed(m,f));
    for(const auto& f:frames) {
        if(f.size()!=frames[0].size())return;
        for(size_t k=0;k<f.size();++k)if(f[k].vertex_count()!=frames[0][k].vertex_count())return;
    }
    const Legs legs(m,frames[0]);
    const float hip=legs.floor+legs.hip;
    for(size_t k=0;k<frames[0].size();++k)for(size_t v=0;v<frames[0][k].vertex_count();++v) {
        float y=0,z=0;
        for(const auto& f:frames) {y+=f[k].pos[v*3+1];z+=f[k].pos[v*3+2];}
        y/=float(frames.size());z/=float(frames.size());
        const float more=(gain-1.f)*legs.weight[k][v]*ease(.5f+(hip-y)/(.16f*legs.tall));
        if(more>0)for(auto& f:frames)f[k].pos[v*3+2]+=more*(f[k].pos[v*3+2]-z);
    }
    for(size_t i=0;i<frames.size();++i)for(size_t k=0;k<frames[i].size();++k) {
        auto& part=clip.frames[i].parts[k];
        part.mesh=unsigned(m.meshes.size());
        part.transform={1,0,0, 0,1,0, 0,0,1, 0,0,0};
        m.meshes.push_back(std::move(frames[i][k]));
    }
}

// Give every form a Move clip whose feet hold the ground.
inline void fit(Model& m,float scale) {
    const Form& f=roster[m.id];
    auto& move=m.clips[size_t(Motion::Move)];
    if(f.family==Reaper)return; // hovers
    if(f.family==Imp) { // they fly, and their throwers have no clip for it: lean into it
        if(f.specialist()) {
            move=m.clip(Motion::Idle);
            const float c=std::cos(.2f),s=std::sin(.2f),y=.5f*(m.top+m.bottom);
            for(auto& frame:move.frames)for(auto& part:frame.parts)
                part.transform=scene::mat_concat({1,0,0, 0,c,s, 0,-s,c, 0,y-y*c,-y*s},part.transform);
        }
        return;
    }
    if(f.specialist() && stroll(m))return;
    m.stride=stride(m,move);
    if(m.stride<1.2f) {m.stride=0;return;} // the High Sorcerer's robe glides
    // A run is twice as fast as a walk. Shorter steps than this would have to
    // spin to keep up.
    // The bear among the golems plods. The other big ones step out as they are.
    const float cycle=m.stride*scale*move.duration(),gain=std::min(f.big()?2.05f:1.6f,(f.big()?7.2f:4.6f)/cycle);
    if(gain>1.08f) {
        widen(m,gain);
        m.stride=stride(m,move);
    }
}
} // namespace gdl::bestiary::gait
