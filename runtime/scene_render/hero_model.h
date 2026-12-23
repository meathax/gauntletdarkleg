#pragma once
#include "hero_cloth.h"
#include "hero_workers.h"
#include "hero_file.h"
#include "hero_joint_motion.h"
#include <filesystem>
#include <fstream>

namespace gdl::hero {
struct Point {
    Vec p,n;
    float u,v;
    Vec tint;
    uint8_t bone[4];
    float weight[4];
    uint16_t guide[4];
    float influence[4];
    uint32_t flags;
};
static_assert(sizeof(Point)==92);
struct Map {uint32_t w=0,h=0; std::vector<uint8_t> rgba;};
// Both private reference formats store the non-empty base clips in table
// order. INIT has no keys. The four opening actions include READY, then
// WALK1/2, RUN1/2, SHOVE, SHIELD_RUN and SHIELD_READY follow. Each half
// can have a different length. Never connect unrelated actions.
struct PosePath {
    std::vector<uint16_t> next;
    template<class Samples>
    void build(const Samples& keys){
        std::array<unsigned,12> first{};
        unsigned count=0;
        next.resize(keys.size());
        for(unsigned i=0;i<keys.size();++i){
            if(keys[i].start&&count<first.size())first[count++]=i;
            next[i]=(i+1<keys.size()&&!keys[i+1].start)?i+1:i;
        }
        if(count!=first.size()||first[0]!=0)return;
        auto loop=[&](unsigned begin,unsigned end){
            for(unsigned i=begin+1;i<end;++i)next[first[i]-1]=first[i];
            next[first[end]-1]=first[begin];
        };
        loop(0,1);   // READY
        loop(4,6);   // WALK1 + WALK2
        loop(6,8);   // RUN1 + RUN2
        loop(9,10);  // SHIELD_RUN
        loop(10,11); // SHIELD_READY
    }
    struct Match {
        unsigned from=0,to=0;
        float blend=0,weight=0;
    };
    template<class Samples,class Axes>
    Match project(const Samples& keys,const Axes& axes)const{
        Match hit;
        float best=.12f;
        for(unsigned i=0;i<next.size();++i){
            unsigned target=next[i];
            if(i==target)continue;
            float length2=0,along=0,error=0;
            for(unsigned a=0;a<axes.size();++a){
                Vec origin=keys[i].axes[a],v=axes[a]-origin,d=keys[target].axes[a]-origin;
                length2+=dot(d,d);along+=dot(v,d);error+=dot(v,v);
                // An error on the first three axes bounds the full distance.
                if(a!=2&&a+1!=axes.size())continue;
                float u=std::clamp(along/std::max(1.e-9f,length2),0.f,1.f);
                float distance=error+u*(u*length2-2*along);
                if(distance>=best)break;
                if(a+1==axes.size()){hit={i,target,u,0};best=distance;}
            }
            if(best<1.e-9f)break;
        }
        float t=std::clamp((.12f-best)/.10f,0.f,1.f);
        hit.weight=t*t*(3-2*t);
        return hit;
    }
};
struct Model {
    PosePath pathMap;
    using Axes=std::array<Vec,9>;
    struct Sample {
        Axes axes;
        Vec pitch;
        float lean,right,left,swing,balance,start;
    };
    static_assert(sizeof(Sample)==36*sizeof(float));
    std::vector<Sample> samples;
    bool fitted=false;
    Pose inverse;
    Vec pivot[18]{};
    std::array<std::vector<unsigned>,2> soles;
    Grid grid;
    std::vector<Point> points;
    std::vector<uint32_t> indices;
    std::array<uint32_t,4> sizes{};
    std::array<Map,3> textures;
    std::vector<unsigned> body_skin, face_skin, hem_skin, chin;
    std::vector<unsigned> fabricPoints,fabricTriangles;
    bool load(const std::filesystem::path& path) {
        MeshFile in(path);
        auto read=[&](auto* p,size_t n) {return bool(in.read(reinterpret_cast<char*>(p),n*sizeof(*p)));};
        char tag[8]; uint32_t n;
        if(!read(tag,8)||std::string_view(tag,8)!="GDLHERO2"||!read(&n,1)||n==0||n>175000||
            !read(sizes.data(),4)||!read(inverse.data(),18)||!read(grid.data(),count))return false;
        for(auto& m:inverse)for(float v:m)if(!std::isfinite(v)||std::abs(v)>32)return false;
        for(int j=0;j<18;++j){
            auto& b=inverse[j];
            Vec shift{-b[9],-b[10],-b[11]};
            pivot[j]=JointRotation::Frame(b).local(shift);
        }
        for(Vec p:grid)if(!finite(p)||length(p)>12)return false;
        uint32_t total=0;
        for(uint32_t size:sizes){if(!size||size%3||size>1200000)return false;total+=size;}
        points.resize(n);indices.resize(total);
        if(!read(points.data(),n)||!read(indices.data(),total))return false;
        for(auto& p:points){
            if(!finite(p.p)||!finite(p.n)||!finite(p.tint)||!std::isfinite(p.u)||!std::isfinite(p.v)||
               length(p.p)>12||length(p.n)>2||length(p.tint)>8)return false;
            float skin=0, cloth=0;
            for(int i=0;i<4;++i){
                if(p.bone[i]>=18||p.guide[i]>=count||!(p.weight[i]>=0&&p.weight[i]<=1)||
                   !(p.influence[i]>=0&&p.influence[i]<=1))return false;
                skin+=p.weight[i];cloth+=p.influence[i];
            }
            if(std::abs(skin-1)>.002f||std::abs(cloth-((p.flags&255)?1.f:0.f))>.002f)return false;
        }
        for(uint32_t i:indices)if(i>=n)return false;
        // Only the anatomical surfaces need contact with the two rigid bands.
        auto skin_range=[&](auto& out,unsigned begin,unsigned size){
            out.assign(indices.begin()+begin,indices.begin()+begin+size);
            std::sort(out.begin(),out.end());
            out.erase(std::unique(out.begin(),out.end()),out.end());
        };
        skin_range(body_skin,sizes[0]+sizes[1],sizes[2]);
        skin_range(face_skin,sizes[0]+sizes[1]+sizes[2],sizes[3]);
        soles={};
        chin.clear();
        // The fabric flags and topology never change with the pose. Keep
        // triangle order so the normal sums round exactly as in the mesh.
        fabricPoints.clear();fabricTriangles.clear();
        for(unsigned i=0;i<indices.size();i+=3)
            if(points[indices[i]].flags&3072u)fabricTriangles.push_back(i);
        for(unsigned i=0;i<n;++i){
            auto& v=points[i];
            if(v.flags&3072u)fabricPoints.push_back(i);
            if(v.bone[0]==3&&v.weight[0]==1&&!(v.flags&255)&&v.p.y<4.79f)
                chin.push_back(i);
            if((v.bone[0]==4||v.bone[0]==10)&&v.p.y<.195f)
                soles[v.bone[0]==10].push_back(i);
        }
        hem_skin.clear();
        for(unsigned i:body_skin){
            auto& v=points[i];
            unsigned k=v.bone[0];
            if((k==1&&v.p.y<3.56f)||k==16||k==6||k==7||k==12||k==13)hem_skin.push_back(i);
        }
        for(auto& t:textures){
            if(!read(&t.w,1)||!read(&t.h,1)||!t.w||!t.h||t.w>2048||t.h>2048)return false;
            t.rgba.resize(size_t(t.w)*t.h*4);
            if(!read(t.rgba.data(),t.rgba.size()))return false;
        }
        fitted=false;
        if(in.peek()!=std::char_traits<char>::eof())return false;
        // Optional companion keeps GDLHERO2 usable by earlier renderers.
        auto track=path;
        std::ifstream motion(track.replace_extension(".walk"),std::ios::binary);
        if(!motion)return true;
        uint32_t frames=0;
        if(!motion.read(tag,8)||std::string_view(tag,8)!="GDLPOSE1"||
           !motion.read(reinterpret_cast<char*>(&frames),4)||!frames||frames>8192)return false;
        samples.resize(frames);
        if(!motion.read(reinterpret_cast<char*>(samples.data()),frames*sizeof(Sample))||
           motion.peek()!=std::char_traits<char>::eof())return false;
        for(auto& sample:samples){
            for(Vec v:sample.axes)if(!finite(v)||std::abs(length(v)-1.f)>.06f)return false;
            if(!finite(sample.pitch)||std::abs(length(sample.pitch)-1.f)>.06f)return false;
            for(float a:{sample.lean,sample.right,sample.left,sample.swing,sample.balance})
                if(!(std::abs(a)<=.45f))return false;
            if(sample.start!=0&&sample.start!=1)return false;
        }
        pathMap.build(samples);
        fitted=true;
        return true;
    }
};
inline Matrix compose(const Matrix& a,const Matrix& b){
    Matrix result{};
    for(int k=0;k<12;k+=3){
        Vec v{b[k],b[k+1],b[k+2]};
        Vec r=k==9?transform(a,v):rotate(a,v);
        result[k]=r.x;result[k+1]=r.y;result[k+2]=r.z;
    }
    return result;
}
// Fit a convex section to the *deformed* thighs at each height. This bridges
// the gap between legs, where independent capsules can trap a panel or send
// adjacent vertices to opposite sides of a knee during a deep bend.
struct HemContact {
    static constexpr int directions=20, levels=22;
    static constexpr float base=1.29f;
    float step=.085f;
    struct Slice { alignas(16) float extent[directions]{}; };
    std::array<Slice,levels> slice{};
    std::array<Vec,directions> axes;
    Vec center,up;
    float scale;
    static constexpr int groups=directions/4;
    struct Lanes { F4 x,y,z; };
    std::array<Lanes,groups> rays;   // axes as lanes

    // Call after changing axes.
    void bind_axes(){
        for(int j=0;j<directions;++j){
            auto& r=rays[j/4];
            r.x[j%4]=axes[j].x;r.y[j%4]=axes[j].y;r.z[j%4]=axes[j].z;
        }
    }
    HemContact(const Matrix& pelvis,float s):scale(s){
        center=transform(pelvis,{.052f,base,.102f});
        up=unit(rotate(pelvis,{0,1,0}));
        Vec x=unit(rotate(pelvis,{1,0,0})),z=unit(cross(x,up));
        for(int j=0;j<directions;++j){
            float a=6.28318531f*j/directions;
            axes[j]=x*std::sin(a)+z*std::cos(a);
        }
        bind_axes();
    }
    void sample(Vec p){
        Vec d=(p-center)*(1.f/scale);
        float row=dot(d,up)/step;
        if(!(row>=-2.f && row<=levels+1.f))return;      // a non-finite point is outside too
        int i=int(std::floor(row));
        // The projection onto each direction is the same for every row.
        F4 along[groups];
        const F4 dx=splat(d.x),dy=splat(d.y),dz=splat(d.z);
        for(int j=0;j<groups;++j)along[j]=dx*rays[j].x+dy*rays[j].y+dz*rays[j].z;
        for(int k=std::max(0,i-1);k<=std::min(levels-1,i+2);++k){
            float bias=std::max(0.f,std::abs(k-row)-1.f)*.083f;
            for(int j=0;j<groups;++j){
                float* h=slice[k].extent+4*j;
                store4(h,max4(load4(h),along[j]-splat(bias)));
            }
        }
    }
    // Sample each listed vertex, and the two points `reach` above and below it where cuff(i) holds. The envelope is a
    // maximum, so blocks on separate threads join to the same result in any order.
    template<class Cuff>
    void sample_all(VertexWorkers* workers,const std::vector<unsigned>& list,const std::vector<Vec>& positions,
                    float reach,const Cuff& cuff){
        auto range=[&](HemContact& to,size_t first,size_t end){
            for(size_t k=first;k<end;++k){
                const Vec p=positions[list[k]];
                to.sample(p);
                if(cuff(list[k])){to.sample(p+up*reach);to.sample(p-up*reach);}
            }
        };
        constexpr size_t block=4096;
        if(!workers||list.size()<2*block){range(*this,0,list.size());return;}
        const HemContact blank=*this;
        std::mutex join;
        workers->run(list.size(),[&](size_t first,size_t end){
            HemContact part=blank;
            range(part,first,end);
            std::lock_guard lock(join);
            for(int k=0;k<levels;++k)for(int j=0;j<directions;j+=4){
                float* h=slice[k].extent+j;
                store4(h,max4(load4(h),load4(part.slice[k].extent+j)));
            }
        },block);
    }
    void separate(Vec& p,Vec direction,float thickness,float max_move=.78f) const {
        Vec d=(p-center)*(1.f/scale);
        float row=dot(d,up)/step;
        if(!std::isfinite(row))return;                  // int(NaN) is not a slice
        row=std::clamp(row,0.f,float(levels-1));
        int i=std::min(int(row),levels-2);
        float t=row-i;
        // Any separating direction leaves the point alone, so the order of the tests is free.
        F4 depth[groups];
        const F4 dx=splat(d.x),dy=splat(d.y),dz=splat(d.z),low=splat(1-t),high=splat(t),gap=splat(thickness);
        for(int j=0;j<groups;++j){
            depth[j]=low*load4(slice[i].extent+4*j)+high*load4(slice[i+1].extent+4*j)+gap-
                     (dx*rays[j].x+dy*rays[j].y+dz*rays[j].z);
            if(any4((I4)(depth[j]<=F4{})))return;
        }
        F4 least=splat(max_move);
        const F4 vx=splat(direction.x),vy=splat(direction.y),vz=splat(direction.z);
        for(int j=0;j<groups;++j){
            const F4 projection=vx*rays[j].x+vy*rays[j].y+vz*rays[j].z;
            least=select4((I4)(projection>splat(.04f)),min4(least,depth[j]/projection),least);
        }
        const float move=std::min(std::min(least[0],least[1]),std::min(least[2],least[3]));
        p+=direction*(move*scale);
    }
};
struct Skin {
    Cloth motion;
    JointMotion joints;
    const Model* lastModel=nullptr;
    Pose lastPose{},lastDisplayed{};
    float lastBaseY=0;
    int lastSequence=-1;
    float standing=0;
    Vec planted{},across{};
    std::vector<Vec> positions,normals;
    // Pose matching keeps the guest rig and its hit timing untouched. Compare
    // segment projections rather than snapping fractional poses to keyframes.
    static void stride(const Model& m,Pose& pose){
        if(!m.fitted)return;
        const auto& hip=pose[16];
        Vec x=unit(rotate(hip,{1,0,0})),y=unit(rotate(hip,{0,1,0})),z=unit(rotate(hip,{0,0,1}));
        Model::Axes live;
        unsigned i=0;
        for(int j:{6,7,12,13,1,8,5,14,11}){
            Vec v=unit(rotate(pose[j],{0,1,0}));
            live[i++]={dot(v,x),dot(v,y),dot(v,z)};
        }
        auto hit=m.pathMap.project(m.samples,live);
        if(!hit.weight)return;
        const auto& a=m.samples[hit.from];
        const auto& b=m.samples[hit.to];
        float match=hit.weight,blend=hit.blend;
        auto angle=[&](float u,float v){return (u+(v-u)*blend)*match;};
        Vec axis=unit(rotate(hip,mix(a.pitch,b.pitch,blend)));
        auto turn=[&](Matrix& mat,Vec center,float radians){
            if(radians==0)return;
            const float s=std::sin(radians),c=std::cos(radians);
            for(int j=0;j<12;j+=3){
                Vec origin=j==9?center:Vec{};
                Vec v=Vec{mat[j],mat[j+1],mat[j+2]}-origin;
                v=origin+v*c+cross(axis,v)*s+axis*(dot(axis,v)*(1-c));
                mat[j]=v.x;mat[j+1]=v.y;mat[j+2]=v.z;
            }
        };
        float lean=angle(a.lean,b.lean),swing=angle(a.swing,b.swing);
        Vec waist=transform(hip,{0,2.94f,.12f});
        for(int j:{1,3,5,8,9,11,14,15,17})turn(pose[j],waist,lean);
        // Keep a level gaze and rotate the held prop with the gripping hand.
        turn(pose[3],transform(pose[1],{.181f,4.60f,.306f}),-.64f*lean);
        Vec right=transform(pose[8],{-.36f,4.20f,.672f});
        Vec left=transform(pose[14],{.692f,4.216f,-.179f});
        for(int j:{8,5,9})turn(pose[j],right,swing);
        for(int j:{14,11,15,17})turn(pose[j],left,angle(a.balance,b.balance)-swing);
        auto raise=[&](int thigh,int shin,int foot,Vec pivot,Vec knee,float lift){
            if(lift==0)return;
            Vec before=transform(pose[thigh],knee);
            turn(pose[thigh],transform(pose[thigh],pivot),lift);
            Vec delta=transform(pose[thigh],knee)-before;
            for(int j:{shin,foot}){
                auto& mat=pose[j];
                turn(mat,before,-lift*.69f);
                mat[9]+=delta.x;mat[10]+=delta.y;mat[11]+=delta.z;
            }
        };
        raise(6,7,4,{-.254f,2.737f,.20f},{-.441f,1.59f,.889f},angle(a.right,b.right));
        raise(12,13,10,{.255f,2.737f,-.156f},{.703f,1.473f,-.093f},angle(a.left,b.left));
    }
    static void seat_head(const Model& m,Pose& pose){
        // The low-poly neck pivot can dip well inside the chest on a roll.
        // Keep the skull, eyes and groom rigidly together at the new jawline.
        auto& head=pose[3];
        Vec up=unit(rotate(pose[1],{0,1,0}));
        Vec pivot={.181f,4.60f,.306f};
        Vec joint=transform(pose[1],pivot),at=transform(head,pivot);
        float scale=std::max(.001f,length(rotate(pose[1],{0,1,0})));
        Vec shift=limit(at-joint,.061f*scale)-(at-joint);
        Vec collar=transform(pose[1],{.181f,4.425f,.259f});
        float lift=0;
        for(auto i:m.face_skin){
            Vec v=m.points[i].p;
            if(v.y<4.553f||v.y>4.91f)continue;
            Vec d=transform(head,v)+shift-collar;
            float h=dot(d,up);
            if(h>=.09f*scale-lift)continue;
            float outside=std::max(0.f,length(d-up*h)-.25f*scale);
            lift=std::max(lift,.09f*scale-h-outside);
        }
        shift+=up*lift;
        head[9]+=shift.x;head[10]+=shift.y;head[11]+=shift.z;
    }
    void fit_bands(const Model& m,const Pose& pose,float scale){
        // The arcade rig can fold one limb completely through another. Keep the
        // skin under a band attached and displace only approaching surfaces.
        const Vec up=unit(rotate(pose[1],{0,1,0}));
        const Vec throat=transform(pose[1],{.181f,4.425f,.259f});
        const Vec gem=transform(pose[1],{.376f,4.258f,.537f});
        const Vec arm={-.444f,4.20f,.726f},span={-.356f,-.81f,.148f};
        const Vec bind=arm+span*.479f,dir=unit(span);
        const Vec center=transform(pose[8],bind),axis=unit(rotate(pose[8],dir));
        const float inv=1.f/scale;
        auto outside=[&](Vec& p,Vec origin,float r){
            Vec d=p-origin;
            if(dot(d,d)<r*r*scale*scale)p=origin+unit(d)*(r*scale);
        };
        auto sleeve=[&](Vec& p,Vec rest,bool chest){
            Vec d=(p-center)*inv;
            float t=dot(d,axis);
            if(std::abs(t)>.31f)return;
            Vec radial=d-axis*t;
            // Rounded disk around the leather, including the raised studs.
            float a=std::max(0.f,std::abs(t)-.095f);
            float r=std::max(0.f,.344f-a*a*7.5f);
            if(dot(radial,radial)>=r*r)return;
            // A folded limb can cross the axis. Retain its outside direction
            // through the center instead of splitting adjacent skin triangles.
            // The chest stays on the inside of the arm. Other limbs may pass
            // on either side of it so their contact follows the incoming pose.
            float bias=std::max(0.f,(chest?.29f:.18f)-length(radial));
            Vec away=unit(rotate(pose[8],rest-dir*dot(rest,dir)));
            Vec n=unit(radial+away*(bias*(chest?2.5f:1.8f)));
            p+=(n*r-radial)*scale;
        };
        for(auto i:m.body_skin){
            const auto& v=m.points[i];
            auto& p=positions[i];
            Vec q=v.p-bind;
            float along=dot(q,dir);
            Vec radial=q-dir*along;
            if((v.bone[0]==8||dot(radial,radial)<.31f*.31f) && std::abs(along)<.39f){
                // Limit the shoulder crease before it reaches the upper lip.
                float t=dot(p-center,axis)*inv;
                if(along<-.08f&&t>-.122f)p+=axis*((std::max(-.122f,along)-t)*scale);
            }else sleeve(p,q,v.bone[0]==1);
            if(v.bone[0]!=1&&length(v.p-Vec{.181f,4.425f,.259f})>.45f){
                outside(p,throat,.3f);
                outside(p,gem,.185f);
            }
        }
        for(auto i:m.face_skin){
            const auto& v=m.points[i];
            auto& p=positions[i];
            // Blend the neck into the moving jaw above the top of the rim.
            float floor=std::min(.092f,v.p.y-4.425f);
            float height=dot(p-throat,up)*inv;
            Vec d=(p-throat)*inv;
            float falloff=std::max(0.f,length(d-up*height)-.275f);
            if(height<floor-falloff)p+=up*((floor-falloff-height)*scale);
            sleeve(p,v.p-bind,false);
        }
        // The beard grows past the chin. Comb the lower strands over the
        // rolled collar and pendant, leaving the ends free outside the rim.
        for(unsigned i:m.chin){
            auto& p=positions[i];
            Vec d=(p-throat)*inv;
            float y=dot(d,up);
            float outside=std::max(0.f,length(d-up*y)-.324f);
            p+=up*(std::max(0.f,.105f-y-outside)*scale);
            if(length(p-gem)<.19f*scale)p=gem+unit(p-gem)*(.19f*scale);
        }
    }
    void stance(const Model& model,Pose& pose,float floor,int seq,float dt,bool cut,float size){
        if(!std::isfinite(floor)||model.soles[0].empty()||model.soles[1].empty())return;
        bool rest=seq==0||seq==11,walk=seq==5||seq==6;
        float target=rest?1.f:0.f;
        standing=cut?target:standing+std::clamp(target-standing,-6*dt,5*dt);
        if(!standing&&!walk&&seq!=7&&seq!=8&&seq!=10)return;
        Vec up{0,1,0};
        Vec ankle[]={{-.661f,.43f,.77f},{.416f,.43f,-.53f}};
        Vec a[]={transform(pose[4],ankle[0]),transform(pose[10],ankle[1])};
        Vec rail=a[1]-a[0];rail.y=0;
        Vec side=unit(rail*.91f+cross(rail,up)*.414f);
        Vec center=(a[0]+a[1])*.5f+cross(side,up)*(.11f*size);
        if(cut||!standing||length(center-planted)>.35f*size||dot(side,across)<.95f){
            planted=center;across=side;
        }
        float w=standing*standing*(3-2*standing);
        float low[2]={100,100};
        for(int i=0;i<2;++i){
            auto& boot=pose[i?10:4];
            if(w>0){
                float sign=i?1.f:-1.f;
                Vec face=cross(across,up);
                Vec desired=planted+(across*(.544f*sign)-face*(sign*.106f))*size;
                desired.y=floor+.437f*size;
                a[i]=mix(a[i],desired,w);
                Vec sole=unit(rotate(boot,up)),axis=cross(sole,up);
                JointMotion::turn(boot,{},unit(axis)*(w*std::atan2(length(axis),dot(sole,up))));
                Vec toe=rotate(boot,i?Vec{.888f,0,.459f}:Vec{.126f,0,.992f});
                Vec aim=face+across*(sign*.186f);
                JointMotion::turn(boot,{},up*(w*std::atan2(dot(cross(toe,aim),up),dot(toe,aim))));
                JointMotion::place(boot,ankle[i],a[i]);
            }
            for(unsigned v:model.soles[i])low[i]=std::min(low[i],(transform(boot,model.points[v].p).y-floor)/size);
        }
        for(int i=0;i<2;i++){
            auto& thigh=pose[i?12:6];auto& shin=pose[i?13:7];
            Vec knee=i?Vec{.703f,1.473f,-.093f}:Vec{-.441f,1.59f,.889f};
            Vec hip=i?Vec{.255f,2.737f,-.156f}:Vec{-.254f,2.737f,.20f};
            float lift=0;
            if(low[i]>-.35f&&low[i]<.225f&&(low[i]<.039f||(walk&&low[i]<=low[1-i])))lift=-low[i];
            Vec end=a[i]+up*(lift*size);
            Vec root=transform(thigh,hip),bend=transform(thigh,knee);
            Vec relaxed=mix(root,end,.56f)+cross(across,up)*(.134f*size)+across*((i?.039f:-.039f)*size);
            relaxed.y=bend.y+.05f*size;
            bend=mix(bend,relaxed,w)+up*(lift*.48f*size);
            JointMotion::aim(thigh,hip,knee,root,bend);
            JointMotion::aim(shin,knee,ankle[i],bend,end);
            JointMotion::place(pose[i?10:4],ankle[i],end);
        }
    }
    void animate(const Model& model,Pose pose,float now,Vec wind,float baseY=0,int seq=-1,Pose* displayed=nullptr,VertexWorkers* workers=nullptr) {
        // Reuse the world-space mesh across panes of the same picture.
        if(lastModel!=&model)motion.time=-1;
        if(motion.time>=0&&now==motion.time&&seq==lastSequence&&baseY==lastBaseY&&pose==lastPose){
            if(displayed)*displayed=lastDisplayed;
            return;
        }
        lastModel=&model;lastPose=pose;lastBaseY=baseY;lastSequence=seq;
        float dt=now-motion.time,size=length(rotate(pose[16],{1,0,0}));
        bool cut=motion.time<0||dt<0||dt>.1f||std::abs(size-motion.scale)>.16f*size;
        stride(model,pose);
        if(model.fitted){
            stance(model,pose,baseY,seq,dt,cut,size);
            // During a twisting combo the captured shoulder can retract
            // through the ribcage. Carry the arm and its fittings together.
            for(int shoulder:{8,14}){
                Vec pivot=model.pivot[shoulder];
                Vec error=transform(pose[shoulder],pivot)-transform(pose[1],pivot);
                Vec shift=limit(error,.061f*size)-error;
                for(int j:{shoulder,shoulder-3,shoulder+1,17}){
                    if(j==17&&shoulder==8)continue;
                    pose[j][9]+=shift.x;pose[j][10]+=shift.y;pose[j][11]+=shift.z;
                }
            }
            auto& p=model.pivot;
            joints.arm(0,pose,{p[8],p[5],p[9]},1,8,5,9,18,dt,cut);
            joints.arm(1,pose,{p[14],p[11],p[15]},1,14,11,15,17,dt,cut);
            joints.follow(joints.neck,pose[1],pose[3],transform(pose[3],model.pivot[3]),dt,cut,JointMotion::Joint::Head);
        }
        seat_head(model,pose);
        lastDisplayed=pose;
        if(displayed)*displayed=pose;
        motion.update(model.grid,pose,now,wind);
        positions.resize(model.points.size()); normals.resize(model.points.size());
        const auto body=colliders(pose,motion.scale);
        const ClearTest<10> legs(body,0,5),head(body,5,10);
        HemContact hem(pose[16],motion.scale);
        for(auto i:model.hem_skin){
            const Point& v=model.points[i];
            Vec q{};
            for(int j=0;j<4;++j)
                if(v.weight[j])q+=transform(pose[v.bone[j]],v.p)*v.weight[j];
            hem.sample(q);
        }
        std::array<Matrix4,18> bones;
        for(size_t j=0;j<bones.size();++j)bones[j]=Matrix4(pose[j]);
        for_vertices(workers,model.points.size(),[&](size_t i){
            const Point& v=model.points[i];
            const auto& first=pose[v.bone[0]];
            F4 at=bones[v.bone[0]].transform(v.p),facing=bones[v.bone[0]].rotate(v.n);
            if(v.weight[0]!=1.f){
                at=at*splat(v.weight[0]);facing=facing*splat(v.weight[0]);
                for(int k=1;k<4;++k){
                    if(!v.weight[k])continue;
                    const auto& m=bones[v.bone[k]];
                    at+=m.transform(v.p)*splat(v.weight[k]);
                    facing+=m.rotate(v.n)*splat(v.weight[k]);
                }
            }
            Vec p=narrow(at);
            const Vec n=narrow(facing);
            if(v.weight[0]!=1.f){
                // Linear skinning collapses the outer elbow when the forearm
                // twists. Recover radius around the blended joint, with a
                // bounded correction so the inside crease can still fold.
                int a=v.bone[0],b=v.bone[1];
                if(a>b)std::swap(a,b);
                if(model.fitted&&((a==5&&b==8)||(a==11&&b==14))){
                    Vec elbow=a==5?Vec{-.716f,3.39f,.82f}:Vec{.78f,3.414f,-.654f};
                    Vec r=v.p-elbow;
                    float radius=length(r)*motion.scale;
                    Vec d=rotate(first,r)*v.weight[0]+rotate(pose[v.bone[1]],r)*v.weight[1];
                    float gain=std::clamp(radius-length(d),0.f,.054f*motion.scale);
                    p+=unit(d)*(gain*.76f);
                }
            }
            unsigned patch=v.flags&255;
            if(patch){
                Vec delta{};
                for(unsigned j=0;j<4;++j)delta+=motion.offset[v.guide[j]]*v.influence[j];
                Vec rest=p;p+=delta;
                if(patch<=3){
                    // Per-render-vertex safety pass between guide samples. Trims share the panel's displacement.
                    Vec axis = patch==3?Vec{v.p.x+.04f,0,v.p.z-.16f}:Vec{.574f,0,.819f}*(patch==1?1.f:-1.f);
                    Vec outward=unit(rotate(pose[16],axis));
                    // Pull the top of the kilt in beneath the belt, releasing
                    // the lower pleats and the free tabard to the wind.
                    float waist=std::clamp((v.p.y-2.35f)/.39f,0.f,1.f);
                    if(model.fitted)p-=outward*(waist*(patch==3?.047f:.032f)*motion.scale);
                    hem.separate(p,outward,patch==3?.038f:.058f);
                    if(!legs.clear(p,(patch==3?.024f:.042f)*motion.scale))
                        clear_surface(p,rest,outward,body,0,5,(patch==3?.024f:.042f)*motion.scale);
                }else if(patch==4&&v.p.y<4.88f){
                    if(!head.clear(p,.018f*motion.scale))
                        clear_surface(p,rest,unit(rotate(pose[3],v.p-Vec{.19f,4.94f,.4f})),body,5,10,.018f*motion.scale);
                }
            }
            positions[i]=p;normals[i]=unit(n);
        });
        fit_bands(model,pose,motion.scale);
        // Recompute the bending fabric's normals without flattening sculpted skin or hard fittings.
        for(unsigned i:model.fabricPoints)normals[i]=normals[i]*.00001f;
        for(unsigned i:model.fabricTriangles){
            unsigned a=model.indices[i],b=model.indices[i+1],c=model.indices[i+2];
            Vec n=cross(positions[b]-positions[a],positions[c]-positions[a]);
            normals[a]+=n;normals[b]+=n;normals[c]+=n;
        }
        for(unsigned i:model.fabricPoints)normals[i]=unit(normals[i]);
    }
};
} // namespace gdl::hero
