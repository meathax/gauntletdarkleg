// Resolve the fitted thigh and shin as one chain even outside the step
// cycles. Retain the recorded knee plane, biasing near-straight legs in
// the direction of the boot. Never stretch a link to reach a distant toe.
void dwarf_leg(const Model& m,unsigned i,Vec hip,Vec& knee,Vec& ankle){
    const auto& leg=m.legs[i];
    float upper=scale*length(leg.hip-leg.knee),lower=scale*length(leg.knee-leg.ankle);
    Vec along=unit(ankle-hip);
    if(length(along)<.5f)along=unit(rotate(smoothed[30],{0,-1,0}));
    float d=std::clamp(length(ankle-hip),.74f*scale,std::max(.74f*scale,upper+lower-.009f*scale));
    float x=(d*d+upper*upper-lower*lower)/(2*d);
    Vec guide=knee-hip-along*dot(knee-hip,along);
    Vec forward=rotate(smoothed[i?28:9],cross(leg.across,{0,1,0}));
    Vec bend=unit(forward-along*dot(forward,along));
    float support=std::max(0.f,.086f*scale-length(guide));
    guide+=bend*support;
    if(length(guide)<.0001f)guide=bend;
    knee=hip+along*x+unit(guide)*std::sqrt(std::max(0.f,upper*upper-x*x));
    ankle=hip+along*d;
    // Keep folded knees outside the tunic and stop a tucked heel from
    // rising through the waist. Only intervene beyond the usable hip arc.
    Vec down=unit(rotate(smoothed[30],{0,-1,0}));
    Vec outward=unit(rotate(smoothed[30],leg.across))*(i?1.f:-1.f);
    Vec thigh=unit(knee-hip);
    Vec calf=unit(ankle-knee);
    float up=-dot(thigh,down);
    if(up>-.57f){
        Vec axis=unit(thigh+down*up);
        if(length(axis)<.5f)axis=unit(cross(down,outward))*(i?1.f:-1.f);
        float a=std::asin(std::clamp(up,-1.f,1.f));
        float limit=-.60f+.33f*std::tanh((a+.60f)/.33f);
        thigh=axis*std::cos(limit)-down*std::sin(limit);
    }
    thigh=unit(thigh+outward*std::max(0.f,-.22f-dot(thigh,outward)));
    knee=hip+thigh*upper;
    Vec heel=thigh*upper+calf*lower;
    float clearance=.81f*scale-dot(heel,down);
    if(clearance>0)calf=unit(calf+down*std::min(1.f,clearance/(.48f*scale)));
    ankle=knee+calf*lower;
}

// The Dwarf's stock ready pose has a deep stagger and a long forward
// sway. Keep the weight shift between the planted boots, opening the
// knees towards the toes. All directions are in player space.
void dwarf_ready(const Model& m,Gait::Contact ground){
    const float w=ground.ready;
    if(w<=0||length(ground.across)<.99f)return;
    const Vec up{0,1,0},side=ground.across,front=cross(side,up);
    const Vec x=side*scale,y=up*scale,z=front*scale;
    Vec base=(transform(smoothed[9],m.bind_pivot[9])+transform(smoothed[28],m.bind_pivot[28]))*.5f;
    base.y=ground.floor;
    base-=x*.06f+z*.11f;
    const Vec original=transform(smoothed[30],m.bind_pivot[30]);
    float transfer=std::clamp(dot(original-base,front)/scale-.065f,-.09f,.09f);
    Vec hips=base+x*(.036f-.46f*transfer)+y*(1.462f-.10f*transfer)+z*(.028f+.32f*transfer);
    auto aim=[&](Matrix& joint,Vec local,Vec dir){
        Vec from=unit(rotate(joint,local)),to=unit(dir);
        Vec axis=cross(from,to);
        if(length(axis)>.00001f)Gait::turn(joint,{},unit(axis),w*std::atan2(length(axis),dot(from,to)));
    };
    auto seat=[&](Matrix& joint,Vec local,Vec target){
        Vec move=(target-transform(joint,local))*w;
        joint[9]+=move.x;joint[10]+=move.y;joint[11]+=move.z;
    };
    auto orient=[&](Matrix& joint,Vec local,Vec target,float yaw,float pitch){
        Vec old=transform(joint,local);
        aim(joint,up,up);
        aim(joint,{1,0,0},side*std::cos(yaw)-front*std::sin(yaw));
        Gait::turn(joint,{},side,pitch*w);
        Vec t=mix(old,target,w)-rotate(joint,local);
        joint[9]=t.x;joint[10]=t.y;joint[11]=t.z;
    };
    orient(smoothed[30],m.bind_pivot[30],hips,-.29f,0);
    for(unsigned i=0;i<2;++i){
        float sign=i?1.f:-1.f;
        auto& leg=m.legs[i];
        Vec hip=transform(smoothed[30],leg.hip);
        Vec ankle=base+x*(sign*.474f)+z*(-.07f-sign*.14f)+y*leg.ankle.y;
        Vec direction=unit(ankle-hip);
        float l=length(leg.knee-leg.hip)*scale,r=length(leg.ankle-leg.knee)*scale;
        float reach=std::max(length(ankle-hip),.001f*scale);
        float along=(l*l-r*r+reach*reach)/(2*reach);
        float toe=i?.36f:-.10f;
        Vec bend=front*std::cos(toe)+side*std::sin(toe);
        Vec knee=hip+direction*along+unit(bend-direction*dot(bend,direction))*std::sqrt(std::max(0.f,l*l-along*along));
        auto& thigh=smoothed[m.contacts[2+4*i].bone];
        auto& shin=smoothed[m.contacts[3+4*i].bone];
        aim(thigh,leg.knee-leg.hip,knee-hip);
        seat(thigh,leg.hip,hip);
        aim(shin,leg.ankle-leg.knee,ankle-knee);
        seat(shin,leg.knee,knee);
        orient(smoothed[i?28:9],leg.ankle,ankle,toe-(i?.633f:.350f),0);
    }
    // Stack the neck over the hips. Leave one shoulder slightly higher
    // and retain the breath in the recorded weight transfer.
    Vec shoulder=hips+x*.002f+y*(1.252f-.09f*transfer)+z*(.076f+.28f*transfer);
    orient(smoothed[31],{.032f,2.676f,.1f},shoulder,-.27f+.14f*transfer,.028f);
    Vec head=shoulder+x*.031f+y*.49f+z*(.032f+.07f*transfer);
    orient(smoothed[7],{.24f,3.18f,.271f},head,.023f+.36f*transfer,.031f+.12f*transfer);
    // Keep the elbow below the raised fist and let the forearm carry
    // the weight. Both parts of the grip stay in their shared frame.
    auto& a=m.contacts[4];auto& b=m.contacts[5];
    aim(smoothed[a.bone],a.b-a.a,side*.772f-up*.398f-front*.49f);
    aim(smoothed[b.bone],b.b-b.a,up*.936f+front*(.33f+.22f*transfer)-side*.215f);
    for(int j:{27,33})orient(smoothed[j],m.bind_pivot[27],head,-.17f,-.01f);
}

// In the deepest landings the recorded chest points between the
// knees. Open the hip angle about the fitted pelvis without moving
// either leg or changing the timing of the impact.
void fit_dwarf_crouch(const Model& m){
    const auto& pelvis=smoothed[30];
    Vec axis=unit(rotate(pelvis,m.legs[0].hip-m.legs[1].hip));
    Vec thigh{};
    for(unsigned j:{2u,6u}){
        const auto& c=m.contacts[j];
        thigh+=rotate(smoothed[c.bone],c.b-c.a);
    }
    Vec spine=rotate(smoothed[31],{0,1,0});
    thigh=unit(thigh);
    float bend=std::atan2(dot(axis,cross(thigh,spine)),dot(thigh,spine));
    if(dot(thigh,spine)<.18f||bend>=1.37f)return;
    float pitch=std::min(.91f,.76f*(1.37f-bend))*std::clamp((dot(thigh,spine)-.18f)*5.f,0.f,1.f);
    Vec pivot=transform(pelvis,mix(m.legs[0].hip,m.legs[1].hip,.5f));
    for(unsigned j:{0u,1u,4u,5u,8u,9u,12u,13u})
        Gait::turn(smoothed[m.contacts[j].bone],pivot,axis,pitch);
    Gait::turn(smoothed[33],pivot,axis,pitch);
}

// The captured pivot is behind the fitted skull. Seat the ear line on
// the collar in chest space before fitting the hammer and beard. Retain
// the original nod, side turn and some reach in a lunge.
void seat_dwarf_head(){
    const auto& torso=smoothed[31];
    auto& head=smoothed[7];
    Vec forward=unit(rotate(torso,{.578f,0,.816f}));
    Vec socket=transform(torso,{.032f,2.676f,.100f});
    Vec skull=transform(head,{.192f,3.198f,.497f});
    float lead=dot(skull-socket,forward)/scale;
    float tuck=std::clamp((lead-.059f)*.86f,0.f,.205f);
    Vec delta=rotate(torso,{0,.046f,0})-forward*(scale*tuck);
    head[9]+=delta.x;head[10]+=delta.y;head[11]+=delta.z;
}

// Turn the whole fitted chain around its shoulder when the original
// swing crosses the broader cheeks. This preserves elbow flexion and
// keeps the fist, cuff and any rigid attachment in the same frame.
void clear_dwarf_face(const Model& m,unsigned side,Vec root){
    Vec eye=m.bind_pivot[30]+Vec{.209f,1.826f,.411f};
    Vec cheek=transform(smoothed[7],eye+Vec{0,-.155f,.138f})-root;
    Vec jaw=transform(smoothed[7],eye+Vec{0,-.255f,.352f})-root;
    unsigned upper=m.contacts[side*4].bone,lower=m.contacts[side*4+1].bone,hand=side?27:8;
    Vec forward=unit(rotate(smoothed[31],{.578f,0,.816f}));
    // The raised elbow clears the legs to the outside. Sending it
    // forward like the cheek correction flips it across a bent knee.
    Vec hipEscape=side?unit(rotate(smoothed[31],{.816f,0,-.578f})):forward;
    for(int pass=0;pass<5;++pass){
        Vec axis{};
        float angle=0;
        for(unsigned j:{4*side,4*side+1,12+side}){
            const auto& c=m.contacts[j];
            auto& t=smoothed[c.bone];
            Capsule link{transform(t,c.a)-root,transform(t,c.b)-root,c.radius*scale};
            auto clear=[&](Vec center,float radius,Vec away){
                Vec point=link.nearest(center);
                float r=radius*scale+link.radius;
                if(length(point-center)>=r)return;
                float a=length(point),b=length(center);
                if(a*b<.0001f)return;
                float wanted=std::clamp((a*a+b*b-r*r)/(2*a*b),-1.f,1.f);
                Vec along=center*(1.f/b);
                Vec tangent=point-along*dot(point,along);
                // Around the face the shortest escape can alternate
                // between the chin and the temple on adjacent frames.
                // Prefer the forward arc through the deepest crossings.
                Vec bias=away-along*dot(away,along);
                tangent+=bias*(1.55f*(r-length(point-center)));
                Vec to=along*wanted+unit(tangent)*std::sqrt(1-wanted*wanted);
                float change=std::acos(std::clamp(dot(point,to)/a,-1.f,1.f));
                if(change>angle){
                    angle=change;
                    axis=unit(cross(point,to));
                }
            };
            Vec hip=transform(smoothed[30],m.bind_pivot[30])-root;
            Vec thigh=(rotate(smoothed[m.contacts[2].bone],m.contacts[2].b-m.contacts[2].a)+
                       rotate(smoothed[m.contacts[6].bone],m.contacts[6].b-m.contacts[6].a))*.5f;
            clear(hip,.653f,hipEscape);
            clear(hip+thigh*.71f,.765f,hipEscape);
            clear(hip+thigh+unit(rotate(smoothed[30],{0,-1,0}))*(.14f*scale),.815f,hipEscape);
            clear(cheek,.365f,forward);
            clear(jaw,.225f,forward);
        }
        if(angle<.0001f||length(axis)<.99f)break;
        for(unsigned j:{upper,lower,hand})Gait::turn(smoothed[j],root,axis,angle);
        if(side)Gait::turn(smoothed[33],root,axis,angle);
    }
    // Clear the complete raised hand silhouette, including the carried
    // mesh. Roll the hand about the wrist without pulling the elbow away.
    if(side){
        Vec wrist=transform(smoothed[27],m.bind_pivot[27]);
        Vec center=transform(smoothed[7],eye-Vec{0,.018f,.057f});
        Vec offset=center-wrist;
        float r=(m.variant==1?.58f:.51f)*scale;
        for(int pass=0;pass<4;++pass){
            float worst=r*r;
            Vec closest{};
            for(unsigned i:m.held){
                Vec p=transform(smoothed[33],m.vertices[i].p);
                if(dot(p-center,p-center)<worst){
                    closest=p-wrist;
                    worst=dot(p-center,p-center);
                }
            }
            float d=length(closest)*length(offset);
            if(d<.0001f)break;
            Vec axis=unit(cross(offset,closest));
            if(length(axis)<.99f)break;
            float t=std::clamp((dot(offset,offset)+dot(closest,closest)-r*r)/(2.f*d),-1.f,1.f);
            float turn=std::acos(t)-std::acos(std::clamp(dot(closest,offset)/d,-1.f,1.f));
            if(turn<=.0001f)break;
            for(int j:{27,33})Gait::turn(smoothed[j],wrist,axis,turn);
        }
    }
}
