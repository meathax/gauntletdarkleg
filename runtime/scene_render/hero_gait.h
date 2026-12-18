#pragma once
#include "hero_model.h"
#include <string_view>

namespace gdl::hero::ensemble {
// A reference describes rendered posture, never the guest's movement or attack
// timing. Positions are local to the character, so moving platforms and camera
// turns do not need a special case.
struct Gait {
    using Axes=std::array<Vec,10>;
    struct Sample {
        Axes axes;
        Vec across;
        float height,pitch,support,swing,reach,start,planted;
    };
    static_assert(sizeof(Sample)==40*sizeof(float));
    std::vector<Sample> keys;
    PosePath pathMap;
    unsigned readyEnd=0,guardBegin=0,guardEnd=0;
    unsigned walkBegin=0,runBegin=0,runEnd=0,shieldBegin=0;
    std::array<uint8_t,15> bones{};
    unsigned role=0;
    std::vector<unsigned> soles,robe;

    template<class Vertices>
    void load(std::filesystem::path path,unsigned cls,unsigned colour,uint64_t mask,const Vertices& vertices){
        keys.clear();soles.clear();robe.clear();
        if(!cls||cls>=8)return;
        std::ifstream file(path.replace_extension(".gait"),std::ios::binary);
        if(!file)return;
        char tag[8];
        uint32_t id,slot,n;
        if(!file.read(tag,8)||std::string_view(tag,8)!="GDLGAIT3"||
           !file.read(reinterpret_cast<char*>(&id),4)||id!=cls||
           !file.read(reinterpret_cast<char*>(&slot),4)||slot!=colour||
           !file.read(reinterpret_cast<char*>(&n),4)||n<2||n>8192||
           !file.read(reinterpret_cast<char*>(bones.data()),bones.size()))return;
        for(unsigned b:bones)if(b>=40||!(mask&(1ull<<b)))return;
        std::vector<Sample> samples(n);
        if(!file.read(reinterpret_cast<char*>(samples.data()),n*sizeof(Sample))||
           file.peek()!=std::char_traits<char>::eof())return;
        for(const auto& k:samples){
            for(Vec v:k.axes)if(!finite(v)||std::abs(length(v)-1.f)>.06f)return;
            if(!finite(k.across)||std::abs(length(k.across)-1.f)>.06f)return;
            if(!(std::abs(k.height)<64.f&&k.support>=0&&k.support<=1&&
                 std::abs(k.pitch)<.4f&&std::abs(k.swing)<.16f&&std::abs(k.reach)<.15f))return;
            if((k.start!=0&&k.start!=1)||!(k.planted>=0&&k.planted<=1))return;
        }
        role=cls;
        keys.swap(samples);
        pathMap.build(keys);
        // Same non-empty clip order as PosePath. Only relax the free arm
        // during idle and locomotion, never during a reach or a cast.
        readyEnd=guardBegin=guardEnd=0;
        walkBegin=runBegin=runEnd=shieldBegin=0;
        unsigned clip=0;
        for(unsigned i=0;i<keys.size();++i)if(keys[i].start){
            if(clip==1)readyEnd=i;
            if(clip==4)walkBegin=i;
            if(clip==6)runBegin=i;
            if(clip==8)runEnd=i;
            if(clip==9)shieldBegin=i;
            if(clip==10)guardBegin=i;
            if(clip==11){guardEnd=i;break;}
            ++clip;
        }
        for(unsigned i=0;i<vertices.size();++i){
            const auto& v=vertices[i];
            if((v.bone==bones[7]||v.bone==bones[8])&&v.p.y<.22f)soles.push_back(i);
            if(cls==2&&colour==1&&v.bone==bones[0]&&v.p.y<1.55f)robe.push_back(i);
        }
    }

    struct Contact {
        float floor=0,weight=0,confidence=0,planted=0;
        Vec across{};
        float ready=0,guard=0;
        float cycle=-1;
        bool shield=false;
    };
    static void turn(Matrix& m,Vec pivot,Vec axis,float radians){
        if(std::abs(radians)<1.e-6f)return;
        float c=std::cos(radians),s=std::sin(radians);
        for(int k=0;k<12;k+=3){
            Vec p=k==9?pivot:Vec{};
            Vec v=Vec{m[k],m[k+1],m[k+2]}-p;
            v=p+v*c+cross(axis,v)*s+axis*(dot(axis,v)*(1-c));
            m[k]=v.x;m[k+1]=v.y;m[k+2]=v.z;
        }
    }

    template<class Rig,class Pivots>
    Contact apply(const Rig& live,Rig& rig,const Pivots& pivot,uint64_t mask,float scale,int sequence=-1)const{
        if(keys.empty())return {};
        const auto& hip=live[bones[0]];
        Vec x=unit(rotate(hip,{1,0,0})),y=unit(rotate(hip,{0,1,0})),z=unit(rotate(hip,{0,0,1}));
        Axes axes;
        int j=0;
        for(int k:{3,4,5,6,9,10,11,12,2}){
            Vec up=unit(rotate(live[bones[k]],{0,1,0}));
            axes[j++]={dot(up,x),dot(up,y),dot(up,z)};
        }
        // A rigid somersault can keep every limb fixed relative to the
        // pelvis. Gravity distinguishes the landing from the inverted keys.
        axes[j]={x.y,y.y,z.y};
        // Match continuous segments in pelvis space. No history is required
        // when a player respawns, pauses, changes direction or switches class.
        auto hit=pathMap.project(keys,axes);
        if(!hit.weight)return {};
        // The two Archer cycles have the same twenty transforms. Select
        // the corresponding run sample only on a matched locomotion pose.
        if(role==3&&(sequence==7||sequence==8)&&walkBegin<runBegin&&runBegin<runEnd&&
           runEnd-runBegin==runBegin-walkBegin&&hit.from>=walkBegin&&hit.from<runBegin){
            hit.from+=runBegin-walkBegin;
            hit.to=pathMap.next[hit.from];
        }
        const auto& a=keys[hit.from];const auto& b=keys[hit.to];
        float match=hit.weight,t=hit.blend;
        auto lerp=[&](float v,float w){return v+t*(w-v);};
        Vec axis=unit(rotate(hip,mix(a.across,b.across,t)));
        float pitch=match*lerp(a.pitch,b.pitch);
        float swing=match*lerp(a.swing,b.swing);
        float reach=match*lerp(a.reach,b.reach);
        float support=match*lerp(a.support,b.support);
        Vec pelvis=transform(rig[bones[0]],pivot[bones[0]]);
        // Carry head, sleeves, cuffs and held items with the torso. Leave all
        // lower-body targets in the recorded frame of reference.
        uint64_t upper=mask;
        for(int k:{0,3,4,5,6,7,8})upper&=~(1ull<<bones[k]);
        Vec waist=pelvis+Vec{0,.12f*scale,0};
        for(unsigned k=0;k<rig.size();++k)if(upper&(1ull<<k))turn(rig[k],waist,axis,pitch);
        Vec neck=transform(rig[bones[1]],pivot[bones[1]]);
        turn(rig[bones[1]],neck,axis,-.57f*pitch);
        if(role==6&&(mask&(1ull<<12)))turn(rig[12],neck,axis,-.57f*pitch);
        // Independent arm swing is appropriate for the Sorceress's free
        // arm. Keep the hands together on two-handed equipment.
        if(role==6){
            Vec left=transform(rig[19],pivot[19]),right=transform(rig[22],pivot[22]);
            for(int k:{19,17,15})turn(rig[k],left,axis,swing+reach);
            for(int k:{22,24,26,30})turn(rig[k],right,axis,-swing);
        }
        float floor=transform(hip,pivot[bones[0]]).y-scale*lerp(a.height,b.height);
        float ready=hit.from<readyEnd?match:0;
        float guard=hit.from>=guardBegin&&hit.from<guardEnd?match:0;
        float cycle=-1;
        auto phase=[&](unsigned first,unsigned end){
            if(hit.from>=first&&hit.from<end)cycle=(hit.from-first+t)/(end-first);
        };
        if(support>0){
            phase(walkBegin,runBegin);
            phase(runBegin,runEnd);
            phase(shieldBegin,guardBegin);
        }
        bool shield=hit.from>=shieldBegin&&hit.from<guardBegin;
        return {floor,support,match,match*lerp(a.planted,b.planted),unit({axis.x,0,axis.z}),ready,guard,cycle,shield};
    }

    // The Archer's fitted legs have a narrower stance and shorter stride
    // than the recorded proxy. Solve on the fitted segments, retaining
    // the ankle's travel and heel lift without inheriting the proxy's splay.
    template<class Rig,class Pivots,class Contacts>
    void archer_stride(Contact contact,Rig& rig,const Pivots& pivot,const Contacts& limbs,float scale)const{
        if(keys.empty()||role!=3||limbs.size()!=10||contact.confidence<=0)return;
        float gait=std::min(1.f,contact.weight*3.f);
        float relative=0;
        for(int i=0;i<9;++i){
            float d=rig[bones[7]][i]-rig[bones[8]][i];
            relative+=d*d;
        }
        float phase=std::clamp(std::sqrt(.5f*relative)/(.22f*scale),0.f,1.f);
        float t=std::max(gait,phase*phase*(3-2*phase)*contact.confidence);
        if(t<.0001f)return;
        Vec up={0,1,0},forward=cross(contact.across,up);
        auto pin=[](Matrix& m,Vec local,Vec target){
            Vec d=target-rotate(m,local);
            m[9]=d.x;m[10]=d.y;m[11]=d.z;
        };
        auto aim=[&](Matrix& m,Vec from,Vec to){
            from=unit(from);to=unit(to);
            Vec axis=cross(from,to);
            float sine=length(axis);
            if(sine>1.e-5f)turn(m,{},unit(axis),std::atan2(sine,dot(from,to))*t);
        };
        auto start=[](const auto& cap){return mix(cap.a,cap.b,-.12f/.76f);};
        for(int side=0;side<2;++side){
            auto& upper=limbs[2+4*side];auto& lower=limbs[3+4*side];
            Vec hip=start(upper),knee=start(lower),ankle=mix(lower.a,lower.b,.88f/.76f);
            auto& thigh=rig[upper.bone];auto& shin=rig[lower.bone];
            unsigned foot=bones[7+side];
            auto& boot=rig[foot];
            Vec a=transform(rig[bones[0]],hip);
            Vec b=transform(shin,pivot[lower.bone]),c=transform(boot,pivot[foot]);
            Vec d=c-a;
            // Limit sideways excursions while keeping the original toe-off.
            float lateral=dot(d,contact.across);
            d+=contact.across*(gait*(.22f*scale*std::tanh(lateral/(.22f*scale))-lateral));
            float l1=length(knee-hip)*scale,l2=length(ankle-knee)*scale;
            const float reachMin=std::abs(l1-l2)+.02f*scale;
            float reach=std::clamp(length(d),reachMin,std::max(reachMin,l1+l2-.009f*scale));
            Vec along=unit(d);
            float distance=(l1*l1-l2*l2+reach*reach)/(2*reach);
            Vec pole=b-a-along*dot(b-a,along);
            Vec bend=unit(forward-along*dot(forward,along));
            Vec guide=unit(pole);
            if(length(pole)<.02f*scale)guide=bend;
            Vec goal=a+along*distance+unit(bend*gait+guide*(1-.55f*gait))*
                      std::sqrt(std::max(0.f,l1*l1-distance*distance));
            Vec oldHip=transform(thigh,hip),oldKnee=transform(shin,knee),oldAnkle=transform(boot,ankle);
            aim(thigh,rotate(thigh,knee-hip),goal-a);
            pin(thigh,hip,mix(oldHip,a,t));
            Vec joint=transform(thigh,knee);
            aim(shin,rotate(shin,ankle-knee),a+along*reach-goal);
            pin(shin,knee,mix(oldKnee,joint,t));
            Vec target=transform(shin,ankle);
            Vec lateralAxis=side?Vec{.86f,0,-.51f}:Vec{.933f,0,-.359f};
            Vec toeOut=unit(contact.across+forward*(side?-.085f:.085f));
            if(gait<1.f){
                Vec stance=unit(rotate(rig[bones[0]],lateralAxis));
                toeOut=unit(mix(stance,toeOut,gait));
            }
            aim(boot,rotate(boot,lateralAxis),toeOut);
            float plant=std::clamp((.63f-(target.y-contact.floor)/scale)/.30f,0.f,1.f);
            Vec normal=unit(rotate(boot,up));
            aim(boot,normal,mix(normal,up,.84f*plant));
            pin(boot,ankle,mix(oldAnkle,target,t));
        }
    }

    float ground(Contact contact,std::vector<Vec>& positions,float scale,float fitted=0)const{
        if(contact.confidence<=0)return 0;
        // The blue Wizard has a full-length robe and no ankle bones. Lift
        // the embroidered edge and its backing together. Fade the adjustment
        // along the folds so the belt, hands and staff stay on their tracks.
        if(soles.empty()){
            if(robe.empty()||contact.cycle<0)return 0;
            float low=positions[robe.front()].y;
            for(auto i:robe)low=std::min(low,positions[i].y);
            float lift=std::max(0.f,contact.floor+.022f*scale-low)*contact.confidence;
            for(auto i:robe){
                float u=std::clamp((contact.floor+1.03f*scale-positions[i].y)/scale,0.f,1.f);
                positions[i].y+=lift*u*u*(3-2*u);
            }
            return 0;
        }
        float low=positions[soles.front()].y;
        for(auto i:soles)low=std::min(low,positions[i].y);
        float gap=(contact.floor-low)/scale;
        // Plant through heel strike and release smoothly into the airborne
        // phase. The Archer's identical walk/run keys have unusually high
        // root travel, so the shorter boots need additional downward reach.
        float amount=gap>0?contact.confidence:std::min(1.f,contact.weight*3.f);
        if(gap<0){
            float release=std::clamp((-gap-.094f)/.145f,0.f,1.f);
            amount+=(contact.weight-amount)*release*release*(3-2*release);
            amount=std::max(amount,contact.planted);
        }
        if(gap<0)amount*=1.f-fitted;
        float dy=std::clamp(gap,role==3?-.48f:-.18f,.64f)*amount*scale;
        for(auto& p:positions)p.y+=dy;
        return dy;
    }
};
} // namespace gdl::hero::ensemble
