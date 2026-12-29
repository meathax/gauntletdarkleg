#include "enemy_model.h"
#include "gait.h"
#include "../select3d/hero_rig.h"
#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace gdl::bestiary {
namespace {
constexpr scene::Mat34 identity{1,0,0, 0,1,0, 0,0,1, 0,0,0};

// Stationary bombers have a pile of ammunition baked into the OANIM mesh.
// Leave it behind. Each bank has its own texture indices. Check the bank,
// triangle counts and height so a different asset revision fails open.
void remove_supply_pile(scene::Mesh& m,const Form& f) {
    if(f.key[3]!='B')return;
    struct Prop { Family family; unsigned base,top; };
    static constexpr Prop props[]={{Grunt,4,12},{Troll,4,11},{Skeleton,4,11},{Zombie,42,0},
                                    {Sorcerer,4,13},{Lizard,7,14},{Ice,49,0},{Plague,1,113}};
    for(auto prop:props)if(prop.family==f.family) {
        auto matches=[&](const auto& t) {
            const unsigned texture=t.tex&0xffff;
            return texture==prop.base || (prop.top && texture==prop.top);
        };
        unsigned n=0;
        for(const auto& t:m.tris)if(matches(t)) {
            // The pile is animated with the body and reaches 2.82 (LIZB).
            for(unsigned k:{t.i0,t.i1,t.i2})
                if(k>=m.vertex_count() || m.pos[k*3+1]>3.2f)return;
            ++n;
        }
        if(n==(prop.top?26u:20u) && n<m.tris.size())std::erase_if(m.tris,matches);
        return;
    }
}

// Animated enemy bodies are sequences of whole meshes. Resolve by name,
// never by position in the animation bank (which also contains effect trees).
struct Decoder {
    select3d::HeroStore store;
    select3d::HeroRig rig;
    scene::TextureSource source;
    std::unordered_map<uint32_t,unsigned> indices;
    Model& out;
    std::vector<std::array<float,2>> fallen;
    float shift=0;
    explicit Decoder(scene::FileSource& disk, Model& model) : source(&disk), out(model) {}

    // Lay the end of the fall on its back. A clip that already turns the
    // body needs less, or it would finish on its head.
    void settle() {
        const float tall=out.bottom-out.top;
        float best=1e6f;
        for(int step=0;step<=29;++step) {
            const float angle=.05f*float(step);
            const float s=std::sin(angle),c=std::cos(angle);
            float low=1e6f,high=-1e6f;
            for(const auto& p:fallen) {
                const float y=(p[0]-out.top)*c+p[1]*s;
                low=std::min(low,y);high=std::max(high,y);
            }
            if(step==0 && high<(roster[out.id].big()?.66f:.6f)*tall) {out.lies=true;return;}
            const float cost=high-low+.5f*tall*(1.45f-angle);
            if(cost<best) {best=cost;out.tip=angle;out.lift=-low;}
        }
    }

    unsigned geometry(const scene::SceneObject& obj) {
        auto it = indices.find(obj.lodrec);
        if (it != indices.end()) return it->second;
        scene::Mesh mesh;
        if (!scene::decode_lod(store.guest(),rig.model,obj.lodrec,mesh) || mesh.tris.empty())
            throw std::runtime_error("empty enemy mesh " + std::to_string(obj.obj_id));
        for(const auto& values : {&mesh.pos,&mesh.uv,&mesh.nrm})
            for(float x:*values) if(!(std::abs(x)<1e6f)) throw std::runtime_error("invalid mesh coordinate");
        remove_supply_pile(mesh,roster[out.id]);
        for (const auto& t : mesh.tris) {
            if (std::max({t.i0,t.i1,t.i2}) >= mesh.vertex_count())
                throw std::runtime_error("invalid enemy triangle");
            if (t.tex == scene::kNoTexture || out.textures.count(t.tex)) continue;
            scene::Image img;
            if (!source.load(store.guest(), t.tex, img) || !img.width || !img.height)
                throw std::runtime_error("missing enemy texture " + std::to_string(t.tex));
            out.textures.emplace(t.tex,std::move(img));
        }
        const unsigned index = unsigned(out.meshes.size());
        indices.emplace(obj.lodrec,index);
        out.meshes.push_back(std::move(mesh));
        return index;
    }

    // A small body is one mesh for each frame. The big ones hang together from
    // joints of any kind, with the fire in a gargoyle's mouth and the haze about
    // the dream golem as effect nodes between them.
    static bool body(const Form& f,int kind,uint32_t flags) {
        return f.big()?kind<=2 && !(flags&0x80080):kind==2 && !(flags&0x1000);
    }
    int find(std::initializer_list<const char*> names) const {
        for (const char* name : names) {
            const int q=rig.find_seq(name);
            if (q>=0 && rig.seqs[size_t(q)].frames>0) return q;
        }
        return -1;
    }
    void sequence(Motion motion, std::initializer_list<const char*> names) {
        const int q = find(names);
        if (q<0) throw std::runtime_error("missing motion " + std::to_string(int(motion)));
        append(out.clips[size_t(motion)],q,motion);
    }
    void append(Clip& clip, int q, Motion motion) {
        const auto& seq = rig.seqs[size_t(q)];
        if (seq.frames<=0 || seq.frames>512 || seq.fps>240) throw std::runtime_error("invalid sequence " + seq.name);
        if(clip.frames.empty()) {
            clip.sequence=seq.name;
            clip.fps=Clip::rate(seq.fps);
        } else {
            clip.release=unsigned(clip.frames.size());
            clip.recovery_fps=Clip::rate(seq.fps);
        }
        std::vector<scene::SceneObject> objs;
        for (int n=0; n<seq.frames; ++n) {
            store.pose(rig,q,float(n),identity);
            objs.clear();
            store.collect(rig,identity,identity,objs);
            Frame f;
            for (auto& obj : objs) {
                obj.world[11]+=shift;
                // The extra glow and particle nodes use the game's billboard
                // system. Only the OANIM body belongs to the solid mesh.
                const auto node = std::find_if(rig.nodes.begin(),rig.nodes.end(),
                    [&](const auto& x) { return x.mbnode==obj.node; });
                if (node==rig.nodes.end() || !body(roster[out.id],node->kind,obj.flags)) continue;
                const unsigned index = geometry(obj);
                for(float x:obj.world) if(!(std::abs(x)<1e4f)) throw std::runtime_error("invalid bone transform");
                f.parts.push_back({index,obj.world,0,unsigned(node-rig.nodes.begin())});
                const auto& mesh = out.meshes[index];
                if (motion==Motion::Fall && n+1==seq.frames)
                    for (const auto& tri:mesh.tris)for(unsigned v:{tri.i0,tri.i1,tri.i2}) {
                        float p[3];
                        scene::mat_xform(obj.world,mesh.pos.data()+3*v,p);
                        fallen.push_back({p[1],p[2]});
                    }
                if (motion!=Motion::Idle) continue;
                for (const auto& tri:mesh.tris)for(unsigned v:{tri.i0,tri.i1,tri.i2}) {
                    float p[3];
                    scene::mat_xform(obj.world,mesh.pos.data()+3*v,p);
                    out.top=std::min(out.top,p[1]);
                    out.bottom=std::max(out.bottom,p[1]);
                    out.radius=std::max(out.radius,std::hypot(p[0],p[2]));
                    out.front=std::max(out.front,p[2]);
                }
            }
            if (f.parts.empty()) throw std::runtime_error("no body in "+seq.name+" frame "+std::to_string(n));
            clip.frames.push_back(std::move(f));
        }
    }
    // The monsters come out of a generator beside the spot they fight on. A
    // companion arrives where its seat stands: keep only the height.
    void arrive() {
        auto& clip=out.clips[size_t(Motion::Enter)];
        auto middle=[&](const Frame& f) {
            std::array<float,2> low{1e6f,1e6f},high{-1e6f,-1e6f};
            for(const auto& part:f.parts)gait::each_used(out.meshes[part.mesh],[&](unsigned v) {
                float p[3];
                scene::mat_xform(part.transform,&out.meshes[part.mesh].pos[v*3],p);
                for(int k=0;k<2;++k) {low[k]=std::min(low[k],p[2*k]);high[k]=std::max(high[k],p[2*k]);}
            });
            return std::array{(low[0]+high[0])*.5f,(low[1]+high[1])*.5f};
        };
        const auto there=middle(out.clip(Motion::Idle).frames.front());
        for(auto& f:clip.frames) {
            const auto here=middle(f);
            // An arm or a weapon that reaches out is no way travelled.
            const float dx=there[0]-here[0],dz=there[1]-here[1],off=std::hypot(dx,dz);
            if(off<1.2f)continue;
            for(auto& part:f.parts) {part.transform[9]+=dx*(1-1.2f/off);part.transform[11]+=dz*(1-1.2f/off);}
        }
    }
    // An attack of a gargoyle is one sequence, the way back included. It lands
    // where the body reaches out the furthest.
    void split(Clip& clip) const {
        if(clip.release || clip.frames.size()<4)return;
        float most=-1e6f;
        for(size_t n=1;n+1<clip.frames.size();++n) {
            float far=-1e6f;
            for(const auto& part:clip.frames[n].parts)gait::each_used(out.meshes[part.mesh],[&](unsigned v) {
                float p[3];
                scene::mat_xform(part.transform,&out.meshes[part.mesh].pos[v*3],p);
                far=std::max(far,p[2]);
            });
            if(far>most+.01f) {most=far;clip.release=unsigned(n);}
        }
        clip.recovery_fps=clip.fps;
    }
    // The beasts on four legs are rigged about their hind feet. A companion
    // stands, turns and strikes about the middle of its body.
    void centre() {
        const auto parts=gait::placed(out,out.clip(Motion::Idle).frames.front());
        const float z=gait::Legs(out,parts).middle[1];
        if(std::abs(z)<1.5f)return;
        shift=-z;
        out.clips[size_t(Motion::Idle)]={};
        out.top=1e6f;out.bottom=-1e6f;out.radius=out.front=0;
        sequence(Motion::Idle,{"READY"});
    }
    // Death is one stiff mesh that the game moves about as a whole. Do the
    // same: hover and sway, lean into its way, reach out, and sink on defeat.
    void hover() {
        const int q=rig.find_seq("READY");
        if(q<0)throw std::runtime_error("missing READY");
        auto& rest=out.clips[size_t(Motion::Idle)];
        rig.seqs[size_t(q)].frames=1;
        append(rest,q,Motion::Idle);
        const Frame still=rest.frames.front();
        const float tall=out.bottom-out.top;
        struct Move { float lean=0,yaw=0,up=0,ahead=0; };
        auto make=[&](Clip& clip,const char* name,int frames,float fps,unsigned release,auto&& at) {
            clip={};
            clip.sequence=name;clip.fps=clip.recovery_fps=fps;clip.release=release;
            for(int n=0;n<frames;++n) {
                const Move m=at(float(n)/float(frames),n);
                const float c=std::cos(m.lean),s=std::sin(m.lean),a=std::cos(m.yaw),b=std::sin(m.yaw),y=out.top+.2f*tall;
                const auto turn=scene::mat_concat({a,0,-b, 0,1,0, b,0,a, 0,m.up,m.ahead},
                                                  {1,0,0, 0,c,s, 0,-s,c, 0,y-y*c,-y*s});
                auto& frame=clip.frames.emplace_back(still);
                for(auto& part:frame.parts)part.transform=scene::mat_concat(turn,part.transform);
            }
        };
        auto clip=[&](Motion m)->Clip& {return out.clips[size_t(m)];};
        constexpr float round=6.2831853f;
        make(rest,"HOVER",48,24,0,[&](float t,int) {return Move{.03f*std::sin(round*t),.05f*std::sin(round*t+1),.12f+.12f*std::sin(round*t),0};});
        make(clip(Motion::Move),"GLIDE",36,30,0,[&](float t,int) {return Move{.2f+.03f*std::sin(round*t),.07f*std::sin(round*t),.14f+.1f*std::sin(round*t),0};});
        // Draws back, throws itself forward, and floats back into place.
        auto blow=[&](Clip& to,const char* name,float twist) {
            constexpr int back=6,all=18;
            make(to,name,all,30,back,[&](float,int n) {
                if(n<back) {
                    const float t=gait::ease(float(n)/float(back-1));
                    return Move{-.22f*std::sin(1.5707963f*t),-twist*t,.12f+.25f*t,-.35f*t};
                }
                const float t=1.f-gait::ease(float(n-back)/float(all-1-back));
                return Move{.42f*t,twist*t,.12f,1.15f*t};
            });
        };
        blow(out.attacks.emplace_back(),"REAP",.65f);
        blow(out.attacks.emplace_back(),"GRASP",0);
        blow(out.attacks.emplace_back(),"REAP2",-.65f);
        clip(Motion::Weapon)=clip(Motion::Strike)=out.attacks[0];
        clip(Motion::Shoot)=clip(Motion::Special)=out.attacks[1];
        make(clip(Motion::Hurt),"FLINCH",10,30,0,[&](float t,int) {const float s=std::sin(.5f*round*t);return Move{-.3f*s,.12f*s,.12f,-.4f*s};});
        make(clip(Motion::Fall),"SINK",30,30,0,[&](float t,int) {t=gait::ease(t*30.f/29.f);return Move{.35f*t,.9f*t,.12f-.66f*tall*t,0};});
        clip(Motion::Rise)=clip(Motion::Fall);
        std::reverse(clip(Motion::Rise).frames.begin(),clip(Motion::Rise).frames.end());
        clip(Motion::Enter)=clip(Motion::Rise);
        out.lies=true;
    }
    // The bank draws the first Treefolk's ATTACK1 and ATTACK2 with the body of
    // another tree. ATTACK3 is its own.
    bool other_tree() const {return std::string_view(roster[out.id].key)=="TRE1";}
    void weapon_move() {
        const auto& f=roster[out.id];
        if(f.specialist()) {
            if(f.shot==Arrow)sequence(Motion::Weapon,{"THROW1","THROW2","ATTACK1"});
            else sequence(Motion::Weapon,{"THROW2","THROW1","ATTACK1"});
        } else if(f.family==Gargoyle)sequence(Motion::Weapon,{f.rank()==0?"CLAW":"BITE"});
        else if(f.rank()==2 || other_tree())sequence(Motion::Weapon,{"ATTACK3","ATTACK2","ATTACK1","RUNATTACK1"});
        else if(f.rank()==1)sequence(Motion::Weapon,{"ATTACK2","ATTACK1","ATTACK3","RUNATTACK1"});
        else sequence(Motion::Weapon,{"ATTACK1","ATTACK2","ATTACK3","RUNATTACK1"});
        auto& clip=out.clips[size_t(Motion::Weapon)];
        auto recovery=f.specialist()?std::string("THROWF"):clip.sequence+"R";
        if(f.family==Gargoyle)split(clip);
        const int q=rig.find_seq(recovery.c_str());
        if(q>=0 && rig.seqs[q].frames>0)sequence(Motion::Weapon,{recovery.c_str()});
        // All of them, for the Turbos.
        for(const char* name:{"ATTACK2","ATTACK3","ATTACK1","ATTACK4","ATTACK5","THROW2","THROW1","CLAW","BITE","FIRE"}) {
            const int blow=find({name}),after=find({name[0]=='T'?"THROWF":(std::string(name)+"R").c_str()});
            if(blow<0 || (other_tree() && std::string_view(name)!="ATTACK3"))continue;
            auto& c=out.attacks.emplace_back();
            append(c,blow,Motion::Special);
            if(after>=0)append(c,after,Motion::Special);
            if(f.family==Gargoyle)split(c);
        }
    }
};
}

std::shared_ptr<Model> load(scene::FileSource& disk, int id, std::string& error) {
    error.clear();
    const Form* def = form(id);
    if (!def) { error="Unknown enemy"; return {}; }
    try {
        auto out = std::make_shared<Model>();
        out->id=id;
        Decoder d(disk,*out);
        if (!d.store.monster(disk,d.rig,def->dir(),def->tree())) throw std::runtime_error(d.rig.error);
        const bool big=def->big();
        if(def->family==Reaper)d.hover();
        else {
        d.sequence(Motion::Idle,{"READY"});
        if(big)d.centre();
        // Throwers have no WALK. Use the longer running phase so we
        // never loop the two-frame transition at the start of a charge.
        const int a=d.rig.find_seq("RUNATTACK1"), b=d.rig.find_seq("RUNATTACK2");
        const bool second=b>=0 && (a<0 || d.rig.seqs[b].frames>d.rig.seqs[a].frames);
        d.sequence(Motion::Move,{"WALK","RUN",second?"RUNATTACK2":"RUNATTACK1"});
        d.sequence(Motion::Strike,{d.other_tree()?"ATTACK3":"ATTACK1","RUNATTACK2","THROW1","CLAW"});
        d.sequence(Motion::Shoot,{"THROW2","THROW1","ATTACK3","FIRE"});
        d.sequence(Motion::Special,{d.other_tree()?"ATTACK3":"ATTACK2","THROW2","ATTACK3","BITE"});
        d.sequence(Motion::Hurt,{"HIT1"});
        // HIT2 is the knockdown the game also uses for a kill.
        // The big ones have a death of their own.
        d.sequence(Motion::Fall,{big?"DEATH":"HIT2","HIT1"});
        d.settle();
        const int up=d.rig.find_seq("GETUP");
        if(out->lies && (up<0 || d.rig.seqs[size_t(up)].frames<=0)) {
            auto& rise=out->clips[size_t(Motion::Rise)];
            rise=out->clip(Motion::Fall);
            std::reverse(rise.frames.begin(),rise.frames.end());
        } else d.sequence(Motion::Rise,{"GETUP","READY"});
        d.sequence(Motion::Enter,{"START","READY"});
        d.arrive();
        d.weapon_move();
        }
        if (!(out->bottom>out->top && out->radius>0 && out->radius<1000))
            throw std::runtime_error("invalid enemy bounds");
        gait::fit(*out,body_scale(*out));
        if(def->specialist() || def->casts()) {
            // Resolve the projectile from the same private bank, independent
            // of which enemy families the current level loaded into RAM.
            const auto tree=std::string(def->key,3)+(def->casts()?"_FBALL":def->shot==Arrow?"_ARROW":"_BOMB");
            if(!d.store.monster(disk,d.rig,def->dir(),tree))throw std::runtime_error(d.rig.error);
            const auto& active=d.rig.seqs[d.rig.idle_seq];
            auto& clip=out->projectile;
            clip.fps=Clip::rate(active.fps);
            if(active.frames>512)throw std::runtime_error("invalid projectile "+tree);
            // Static arrows have an ACTIVE sequence with zero animation frames.
            for(int n=0;n<std::max(1,int(active.frames));++n) {
                d.store.pose(d.rig,d.rig.idle_seq,float(n),identity);
                std::vector<scene::SceneObject> parts;
                d.store.collect(d.rig,identity,identity,parts);
                auto& frame=clip.frames.emplace_back();
                for(const auto& part:parts)
                    if(part.path==scene::kPathMesh)
                        frame.parts.push_back({d.geometry(part),part.world,(part.flags>>24)&15,0,(part.flags&0x80)!=0});
                if(frame.parts.empty())throw std::runtime_error("missing projectile mesh "+tree);
            }
        }
        return out;
    } catch (const std::exception& e) {
        error = std::string(def->key)+" "+e.what();
        return {};
    }
}
} // namespace gdl::bestiary
