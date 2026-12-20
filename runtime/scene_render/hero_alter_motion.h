#pragma once
#include "hero_model.h"
#include <string_view>

namespace gdl::hero::ensemble {
// The four team colours use the same rig, timing and stride references.
// This is a visual correction only. It never changes the guest animation clock.
struct AlterMotion {
    struct Key { Vec axes[7], across; float pitch, start; };
    static_assert(sizeof(Key)==26*sizeof(float));
    std::vector<Key> keys;
    std::vector<unsigned> next;
    unsigned neck=40;
    float freedom=0;
    void load(const std::filesystem::path& path,unsigned cls){
        keys.clear();next.clear();
        if(cls<8||cls>=16)return;
        static constexpr float neckRange[]={.131f,.092f,.125f,.095f,.155f,.133f,.112f,.122f};
        freedom=neckRange[cls-8];
        neck=cls==11||cls==15?18:cls==14?19:40;
        std::ifstream file(path.parent_path()/"yel.motion",std::ios::binary);
        char tag[8];
        uint32_t id,n;
        if(!file.read(tag,8)||std::string_view(tag,8)!="GDLSTEP1"||
           !file.read(reinterpret_cast<char*>(&id),4)||id!=cls||
           !file.read(reinterpret_cast<char*>(&n),4)||n<2||n>512)return;
        std::vector<Key> data(n);
        if(!file.read(reinterpret_cast<char*>(data.data()),n*sizeof(Key))||
           file.peek()!=std::char_traits<char>::eof())return;
        for(const auto& key:data){
            for(auto a:key.axes)if(!finite(a)||std::abs(length(a)-1)>.025f)return;
            if(!finite(key.across)||std::abs(length(key.across)-1)>.025f||
               !(std::abs(key.pitch)<.25f)||(key.start!=0&&key.start!=1))return;
        }
        // The exporter writes WALK1/2, RUN1/2 and SHIELD_RUN. Follow the
        // actual next step when the renderer samples between clip endpoints.
        std::vector<unsigned> starts;
        for(unsigned i=0;i<n;++i)if(data[i].start)starts.push_back(i);
        if(starts.size()!=5||starts.front()!=0)return;
        constexpr unsigned successor[]={1,0,3,2,4};
        starts.push_back(n);
        next.resize(n);
        for(unsigned j=0;j<5;++j)
            for(unsigned i=starts[j];i<starts[j+1];++i)
                next[i]=i+1<starts[j+1]?i+1:starts[successor[j]];
        keys.swap(data);
    }

    using Frame=JointRotation::Frame;
    template<class Model,class Rig>
    Vec incline(const Model& m,const Rig& live)const{
        Frame pelvis(live[m.alterPelvis]);
        unsigned bones[]={m.contacts[2].bone,m.contacts[3].bone,m.contacts[6].bone,m.contacts[7].bone,
                          m.contacts[0].bone,m.contacts[4].bone,m.torso};
        Vec axes[7];
        for(int i=0;i<7;i++)axes[i]=pelvis.local(unit(rotate(live[bones[i]],{0,1,0})));
        float best=.058f;
        Vec result{};
        for(size_t i=0;i<keys.size();++i){
            auto& a=keys[i];auto& b=keys[next[i]];
            float projection=0,len2=0,error=0;
            for(int j=0;j<7;j++){
                Vec p=axes[j]-a.axes[j],d=b.axes[j]-a.axes[j];
                projection+=dot(p,d);len2+=dot(d,d);error+=dot(p,p);
            }
            float t=std::clamp(projection/std::max(1.e-9f,len2),0.f,1.f);
            float distance=error+t*(t*len2-2*projection);
            if(distance>=best)continue;
            best=distance;
            result=unit(pelvis.world(mix(a.across,b.across,t)))*(a.pitch+(b.pitch-a.pitch)*t);
        }
        float w=std::clamp((.058f-best)/.047f,0.f,1.f);
        return result*(w*w*(3-2*w));
    }
};

struct AlterFollow : JointRotation {
    Local relative[3]{};
    Vec correction[3]{};
    Vec pitch{};
    Link arms[4]{},legs[4]{},flight[6]{};

    // Separate the direction of a limb from its rotation about that line.
    // A noisy roll key can otherwise throw the next joint across the body.
    // The two-link leg solve owns both endpoints, so legs only filter roll.
    static void soften_roll(Link& memory,Frame parent,Matrix& joint,Vec pivot,Vec end,
                            float dt,bool cut){
        Vec axis=unit(end-pivot);
        if(cut)memory.offset={};
        else if(dt>0){
            Frame f(joint);
            auto& last=memory.orientation;
            Vec now[]={f.x,f.y,f.z};
            Vec old[]={parent.world(last.x),parent.world(last.y),parent.world(last.z)};
            float sine=0,cosine=0;
            for(int i=0;i<3;++i){
                sine+=dot(cross(now[i],old[i]),axis);
                cosine+=dot(now[i],old[i])-dot(now[i],axis)*dot(old[i],axis);
            }
            float roll=std::atan2(sine,cosine);
            float lag=std::exp(-42.f*dt);
            float travel=std::min(.69f,19.f*dt);
            float excess=roll-std::clamp(roll,-travel,travel);
            memory.offset=axis*(std::abs(excess)>std::abs(roll)*lag?excess:roll*lag);
        }
        turn(joint,pivot,memory.offset);
        Frame result(joint);
        memory.orientation={parent.local(result.x),parent.local(result.y),parent.local(result.z)};
    }

    template<class Model,class Rig>
    void fit_legs(const Model& m,Rig& rig,float dt,bool cut,float floor,float size,unsigned pelvis){
        for(unsigned i=0;i<2;++i){
            unsigned thigh=m.contacts[2+4*i].bone,shin=m.contacts[3+4*i].bone;
            unsigned foot=m.feet[i].joint;
            auto at=[&](unsigned j){return transform(rig[j],m.bind_pivot[j]);};
            Vec hip=at(thigh);
            if(m.tigress)hip=transform(rig[m.alterPelvis],m.bind_pivot[m.alterPelvis]+
                                     Vec{.44886f,0,-.89360f}*(i?.192f:-.192f));
            soften_roll(legs[i*2],Frame(rig[pelvis]),rig[thigh],hip,at(shin),dt,cut);
            soften_roll(legs[i*2+1],Frame(rig[thigh]),rig[shin],at(shin),at(foot),dt,cut);
            // Fast kicks and landings can reverse a whole leg in one key.
            // Only trim the excess rotation in open air. The sum of the arc
            // lengths bounds how far even the furthest toe can descend.
            unsigned chain[]={thigh,shin,foot};
            float available=-1;
            for(unsigned j=0;j<3;++j){
                auto& link=flight[i*3+j];
                Frame parent(rig[j?chain[j-1]:pelvis]);
                Frame child(rig[chain[j]]);
                Vec pivot=j?at(chain[j]):hip;
                if(cut)link.offset={};
                else if(dt>0){
                    auto& last=link.orientation;
                    Vec delta=rotation_to(child,{parent.world(last.x),parent.world(last.y),parent.world(last.z)});
                    float excess=length(delta)-std::min(.992f,29.f*dt);
                    link.offset={};
                    if(excess>0){
                        if(available<0){
                            float low=100.f*size;
                            for(unsigned v:m.feet[i].pad)
                                low=std::min(low,transform(rig[foot],m.vertices[v].p).y-floor);
                            available=std::max(0.f,low-.19f*size)*.75f;
                        }
                        float radius=length(at(foot)-pivot)+m.feet[i].radius*size;
                        float angle=std::min({j?1.49f:.85f,excess,available/std::max(.001f,radius)});
                        link.offset=unit(delta)*angle;
                        available=std::max(0.f,available-angle*radius);
                    }
                }
                for(unsigned k=j;k<3;++k)turn(rig[chain[k]],pivot,link.offset);
                Frame result(rig[chain[j]]);
                link.orientation={parent.local(result.x),parent.local(result.y),parent.local(result.z)};
            }
        }
    }


    // Medusa's gorget rises from the breastplate to the back of the neck.
    // Work in the chest frame so leaning the whole body remains unrestricted.
    static void clear_gorget(Matrix& head,const Matrix& chest,Vec pivot,float size){
        Frame frame(chest);
        Vec base=transform(chest,pivot);
        Vec displacement=transform(head,pivot)-base;
        // Preserve some of the captured neck compression during a deep nod.
        float lift=std::max(0.f,-dot(displacement,frame.y)-.029f*size);
        head[9]+=frame.y.x*lift;head[10]+=frame.y.y*lift;head[11]+=frame.y.z*lift;
        Vec hinge=transform(head,pivot);
        // Keep the sideways rolls in the combo from inverting the head.
        // This limits inclination, leaving yaw free to track the action.
        Vec up=Frame(head).y;
        float lean=std::acos(std::clamp(dot(up,frame.y),-1.f,1.f));
        if(lean>.78f){
            Vec straighten=cross(up,frame.y);
            if(length(straighten)<.0001f)straighten=frame.x;
            turn(head,hinge,unit(straighten)*(lean-.78f));
        }
        Vec chin=transform(head,{.020f,4.590f,.345f})-hinge;
        Vec local=frame.local(hinge+chin-base)*(1/size)+pivot;
        float slope=std::clamp((local.z-.193f)/.158f,0.f,1.f);
        float floor=4.613f-.070f*slope+.078f*std::abs(dot(Frame(head).x,frame.y));
        if(local.y>=floor)return;
        Vec axis=cross(chin,frame.y);
        if(length(axis)<.0001f*size)axis=frame.x*(-1.f);
        float radius=std::max(length(chin),.001f*size);
        float from=std::clamp(dot(chin,frame.y)/radius,-1.f,1.f);
        float to=std::clamp(from+(floor-local.y)*size/radius,-1.f,1.f);
        turn(head,hinge,unit(axis)*(std::asin(to)-std::asin(from)));
    }

    template<class Model,class Rig>
    void apply(const Model& m,const Rig& live,Rig& rig,float dt,bool cut,float size){
        unsigned head=m.contacts[9].bone;
        Vec desired=m.motion.incline(m,live);
        pitch=cut?desired:mix(pitch,desired,1-std::exp(-24.f*dt));
        Vec center=transform(rig[m.alterPelvis],m.bind_pivot[m.alterPelvis]);
        Vec origin=transform(rig[head],m.bind_pivot[head]);
        Vec offset=origin-transform(rig[m.torso],m.bind_pivot[head]);
        // Constrain forward translation in the chest frame, independently
        // of the muzzle length or the angle of a deliberate head turn.
        Vec forward=unit(rotate(rig[m.torso],{0,0,1}));
        float reach=std::max(0.f,dot(offset,forward));
        Vec seat=limit(offset-forward*(.42f*reach),m.motion.freedom*size)-offset;
        for(unsigned k=0;k<rig.size();k++){
            if(!(m.mask&(1ull<<k)))continue;
            if(k==head||k==m.motion.neck){
                float fraction=k==head?1.f:.5f;
                rig[k][9]+=seat.x*fraction;rig[k][10]+=seat.y*fraction;rig[k][11]+=seat.z*fraction;
            }
            if(k==m.torso||k==head||k==m.motion.neck||k==m.item||
               k==m.contacts[0].bone||k==m.contacts[1].bone||k==m.hands[0]||
               k==m.contacts[4].bone||k==m.contacts[5].bone||k==m.hands[1])
                turn(rig[k],center,pitch);
        }
        // Preserve the grip as a rigid assembly during the follow-through.
        // Twist remains local to the sleeve, swing carries the whole chain.
        for(unsigned i=0;i<2;++i){
            unsigned upper=m.contacts[i*4].bone,fore=m.contacts[i*4+1].bone;
            for(unsigned j=0;j<2;++j){
                unsigned bone=j?fore:upper;
                unsigned tip=j?m.hands[i]:fore;
                Vec pivot=transform(rig[bone],m.bind_pivot[bone]);
                Vec axis=m.bind_pivot[tip]-m.bind_pivot[bone];
                Vec from=unit(rotate(rig[bone],axis));
                auto& link=arms[i*2+j];
                Frame parent(rig[j?upper:m.torso]);
                if(cut)link.offset={};
                else if(dt>0)
                    link.offset=recovery(Frame(rig[bone]),parent,link.orientation,dt,
                                         !j&&m.ogre?Joint::Arm:Joint::Reach);
                turn(rig[bone],pivot,link.offset);
                Frame result(rig[bone]);
                link.orientation={parent.local(result.x),parent.local(result.y),parent.local(result.z)};
                Vec to=unit(rotate(rig[bone],axis)),bend=cross(from,to);
                Vec swing=unit(bend)*std::atan2(length(bend),dot(from,to));
                if(!j)turn(rig[fore],pivot,swing);
                turn(rig[m.hands[i]],pivot,swing);
                if(i)turn(rig[m.item],pivot,swing);
            }
        }
        for(int i=0;i<3;i++){
            unsigned joint=i?m.hands[i-1]:head;
            Frame parent(rig[i?m.contacts[i==1?1:5].bone:m.torso]);
            Matrix& child=rig[joint];
            if(!i&&m.motion.neck==19&&head==11)
                clear_gorget(child,rig[m.torso],m.bind_pivot[head],size);
            if(cut)correction[i]={};
            else{
                Vec pivot=transform(child,m.bind_pivot[joint]);
                auto kind=!i?Joint::Head:m.bells.empty()?Joint::Grip:Joint::HyenaWrist;
                if(dt>0)correction[i]=recovery(Frame(child),parent,relative[i],dt,kind);
                turn(child,pivot,correction[i]);
                if(i==2)turn(rig[m.item],pivot,correction[i]);
            }
            Frame finalFrame(child);
            relative[i]={parent.local(finalFrame.x),parent.local(finalFrame.y),parent.local(finalFrame.z)};
        }
    }
};
} // namespace gdl::hero::ensemble
