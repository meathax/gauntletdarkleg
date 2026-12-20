#pragma once
#include "hero_cloth.h"

namespace gdl::hero {
// Per-player joint tracking shared by the fitted base cast and alter egos.
// Keep the animated rig separate from the pose used for gameplay.
struct JointRotation {
    struct Frame {
        Vec x,y,z;
        explicit Frame(const Matrix& m):x(unit(rotate(m,{1,0,0}))),y(unit(rotate(m,{0,1,0}))),z(unit(rotate(m,{0,0,1}))){}
        Vec local(Vec v)const{return {dot(x,v),dot(y,v),dot(z,v)};}
        Vec world(Vec v)const{return x*v.x+y*v.y+z*v.z;}
    };
    struct Local { Vec x,y,z; };
    struct Link {
        Local orientation{};
        Vec offset{};
    };
    static void turn(Matrix& mat,Vec pivot,Vec rotation){
        float angle=length(rotation);
        if(angle<1.e-6f)return;
        Vec axis=rotation*(1/angle);
        float s=std::sin(angle),c=std::cos(angle);
        for(int i=0;i<12;i+=3){
            Vec o=i==9?pivot:Vec{};
            Vec v=Vec{mat[i],mat[i+1],mat[i+2]}-o;
            v=o+v*c+cross(axis,v)*s+axis*((1-c)*dot(axis,v));
            mat[i]=v.x;mat[i+1]=v.y;mat[i+2]=v.z;
        }
    }
    static Vec rotation_to(Frame child,Local target){
        Vec prev[]={target.x,target.y,target.z};
        Vec now[]={child.x,child.y,child.z};
        Vec axis{};
        float trace=0;
        for(int i=0;i<3;i++){axis+=cross(now[i],prev[i]);trace+=dot(now[i],prev[i]);}
        float cosine=std::clamp((trace-1)*.5f,-1.f,1.f);
        // The trace rounds to 3 before a slow idle turn is finished. The
        // cross products still resolve those small angles, even at 144 Hz.
        if(cosine>.999f)return axis*.5f;
        if(cosine<-.9999f){
            Vec longest{};
            for(int i=0;i<3;++i){
                Vec v=now[i]+prev[i];
                if(dot(v,v)>dot(longest,longest))longest=v;
            }
            axis=longest*(dot(longest,axis)<0?-1.f:1.f);
        }
        return unit(axis)*std::acos(cosine);
    }

    // A component blend loses an axis halfway through a 180-degree turn.
    // Follow the short arc around the captured joint rather than the origin.
    static void interpolate(Matrix& from,const Matrix& to,Vec pivot,float weight){
        Frame old(from);
        Vec location=mix(transform(from,pivot),transform(to,pivot),weight);
        Vec delta=rotation_to(Frame(to),{old.x,old.y,old.z});
        from=to;
        turn(from,{},delta*(1-weight));
        Vec origin=location-rotate(from,pivot);
        from[9]=origin.x;from[10]=origin.y;from[11]=origin.z;
    }

    // Work relative to the parent so turning the entire character doesn't
    // twist the wrist or leave the head behind.
    enum class Joint { Head,Wrist,HyenaWrist,Arm,Reach,Grip };
    static Vec recovery(Frame child,Frame parent,Local last,float dt,Joint joint){
        Vec delta=rotation_to(child,{parent.world(last.x),parent.world(last.y),parent.world(last.z)});
        float gap=length(delta);
        if(gap<1.e-6f)return {};
        // A handful of source keys turn nearly 180 degrees then reverse
        // on the very next frame. Limit relative travel in radians/second
        // through these spikes. Leave normal action timing responsive.
        bool arm=joint==Joint::Arm||joint==Joint::Reach,head=joint==Joint::Head;
        // Keep breathing and small idle gestures damped. Catch up faster
        // during deliberate reaches, without changing the angular stops.
        float response=arm?42.f:31.f;
        if(head||joint==Joint::Reach||joint==Joint::Grip||joint==Joint::HyenaWrist){
            // The gap includes last frame's lag. Estimate how much of it
            // the joint would actually cover this frame. Dividing the
            // entire gap by dt makes a slow gesture look fast at high Hz.
            float rest=arm?32.f:head?23.f:24.f;
            float speed=gap*(-std::expm1(-rest*dt))/std::max(1.e-6f,dt);
            float u=std::clamp((speed-1.6f)/6.4f,0.f,1.f);
            response=rest+((arm?66.f:head?39.f:62.f)-rest)*u*u*(3.f-2.f*u);
        }
        float lag=std::min(head?.394f:.295f,gap*std::exp(-response*dt));
        // Low-rate throw and casting keys can still snap the wrist by
        // over 60 degrees. Bound the step as well as the angular speed.
        float travel=(arm?26.f:head?17.f:28.f)*dt;
        if(!head)travel=std::min(travel,joint==Joint::HyenaWrist?.95f:1.019f);
        return delta*(std::max(lag,gap-travel)/gap);
    }

    static void follow(Link& link,const Matrix& parent,Matrix& child,Vec pivot,
                       float dt,bool cut,Joint kind){
        Frame p(parent);
        if(cut)link.offset={};
        else if(dt>0)link.offset=recovery(Frame(child),p,link.orientation,dt,kind);
        turn(child,pivot,link.offset);
        Frame f(child);
        link.orientation={p.local(f.x),p.local(f.y),p.local(f.z)};
    }

};

struct JointMotion : JointRotation {
    Link neck{},limb[2][3]{};
    // Rotate through the shoulder and elbow. Propagate the swing down the
    // chain, keeping sleeve twist local and the held item rigid in the hand.
    template<class Rig>
    void arm(unsigned side,Rig& rig,std::array<Vec,3> bind,unsigned chest,unsigned upper,
             unsigned fore,unsigned hand,unsigned held,float dt,bool cut,bool fist=false,float shoulderStep=.1f){
        for(int j=0;j<2;++j){
            unsigned joint=j?fore:upper;
            Vec pivot=transform(rig[joint],bind[j]);
            Vec line=bind[j+1]-bind[j];
            Vec before=unit(rotate(rig[joint],line));
            // Keep the loaded Dwarf arm on its slower arc past the hips.
            Joint response=shoulderStep<.1f?Joint::Arm:Joint::Reach;
            follow(limb[side][j],rig[j?upper:chest],rig[joint],pivot,
                   j?dt:std::min(dt,shoulderStep),cut,response);
            Vec after=unit(rotate(rig[joint],line));
            Vec axis=cross(before,after);
            Vec swing=unit(axis)*std::atan2(length(axis),dot(before,after));
            if(!j)turn(rig[fore],pivot,swing);
            if(!fist)turn(rig[hand],pivot,swing);
            if(held<rig.size())turn(rig[held],pivot,swing);
        }
        // A closed gauntlet shares the forearm twist and has no free wrist.
        if(fist){
            rig[hand]=rig[fore];
            limb[side][2]={{{1,0,0},{0,1,0},{0,0,1}},{}};
            return;
        }
        Vec wrist=transform(rig[hand],bind[2]);
        auto& link=limb[side][2];
        follow(link,rig[fore],rig[hand],wrist,dt,cut,Joint::Grip);
        if(held<rig.size())turn(rig[held],wrist,link.offset);
    }

    static void place(Matrix& mat,Vec pivot,Vec target){
        Vec d=target-rotate(mat,pivot);
        mat[9]=d.x;mat[10]=d.y;mat[11]=d.z;
    }
    static void aim(Matrix& mat,Vec a,Vec b,Vec from,Vec to){
        Vec u=rotate(mat,b-a),v=to-from;
        Vec axis=cross(u,v);
        turn(mat,{},unit(axis)*std::atan2(length(axis),dot(u,v)));
        place(mat,a,from);
    }
};
} // namespace gdl::hero
