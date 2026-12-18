// Included inside ensemble::State. Corrections affect the drawn pose and
// collision capsules only. The unmodified filtered pose is restored afterwards.
float standing=0,carryWeight=0;
// Keep the two sides of the linen wrap on their own side of a raised
// knee. Nearest-point projection alone can trap the front panel behind
// the thigh, especially on the first frame of a sprint.
void wrap_jackal(const Model& m){
    const auto& belt=smoothed[m.alterPelvis];
    Vec localFront{-.08915f,0,.99602f};
    Vec front=unit(rotate(belt,localFront)),up=unit(rotate(belt,{0,1,0}));
    Vec side=cross(up,front);
    for(auto& batch:m.surfaces){
        if(batch.bone!=m.alterPelvis)continue;
        for(unsigned i=0;i<batch.count;++i){
            unsigned j=batch.vertex[i];
            Vec local=m.vertices[j].p-m.bind_pivot[m.alterPelvis];
            Vec dir=dot(local,localFront)>=0?front:front*(-1.f);
            Vec& p=positions[j];
            float shift=0;
            for(int leg:{2,3,6,7}){
                auto& cap=body[leg];
                Vec ab=cap.b-cap.a;
                float along=dot(ab,up);
                float t=std::abs(along)>.08f*scale?dot(p-cap.a,up)/along:.5f;
                Vec d=p-mix(cap.a,cap.b,std::clamp(t,0.f,1.f));
                float y=dot(d,up),x=dot(d,side),z=dot(d,dir);
                float radius=cap.radius+.054f*scale;
                if(z>=radius||z<-.79f*scale)continue;
                float k=(x*x+y*y)/(radius*radius);
                if(k>=2.25f)continue;
                float w=std::clamp((2.25f-k)/1.5f,0.f,1.f);
                shift=std::max(shift,(radius*std::sqrt(std::max(.05f,1-.73f*k))-z)*w*w*(3-2*w));
            }
            p+=dir*shift;
        }
    }
}
void carry_relics(const Model& m){
    if((!m.jackal&&!m.tigress)||m.torso>=joints||carryWeight<.0001f)return;
    // Ease the wrists towards a supported carry on moving cycles. Rotate
    // each held piece with the corresponding hand about the wrist pivot.
    Vec up{0,1,0};
    Vec side=rotate(smoothed[m.torso],{1,0,0});
    if(m.tigress)side=rotate(smoothed[m.torso],{.725f,0,-.688f});
    side=unit(Vec{side.x,0,side.z});
    if(m.tigress){
        unsigned wrist=m.hands[1];
        unsigned fore=m.contacts[5].bone;
        Vec elbow=transform(smoothed[fore],m.bind_pivot[fore]);
        Vec direction=unit(rotate(smoothed[fore],m.bind_pivot[wrist]-m.bind_pivot[fore]));
        Vec desired=unit(cross(side,up)*.75f+side*.21f-up*.4f);
        Vec axis=cross(direction,desired);
        if(length(axis)>.001f){
            float arc=std::min(.91f,std::atan2(length(axis),dot(direction,desired)));
            for(unsigned j:{fore,wrist,m.item})
                Gait::turn(smoothed[j],elbow,unit(axis),arc*.85f*carryWeight);
        }
    }
    for(int i=0;i<2;++i){
        if(m.tigress&&!i)continue;
        unsigned hand=m.hands[i],joint=i?m.item:hand;
        Vec pivot=transform(smoothed[hand],m.bind_pivot[hand]);
        Vec normal=unit(rotate(smoothed[joint],i?Vec{-.012f,1,-.048f}:Vec{.15f,.887f,-.431f}));
        Vec desired=unit(up+(i?side*.165f:cross(side,up)*(-.24f)));
        if(m.tigress){
            normal=unit(rotate(smoothed[joint],{-.154f,1,0}));
            desired=unit(up+side*.35f);
        }
        Vec axis=cross(normal,desired);
        if(length(axis)<1.e-5f)continue;
        float angle=std::atan2(length(axis),dot(normal,desired));
        angle=std::min(angle,m.tigress?1.42f:i?.61f:1.13f)*carryWeight*(i?.89f:.78f);
        Gait::turn(smoothed[hand],pivot,unit(axis),angle);
        if(i)Gait::turn(smoothed[joint],pivot,unit(axis),angle);
    }
}
Vec plantedCenter{},plantedSide{};
void relax_stance(const Model& m,float baseY,bool cut=false){
    if(cut||standing<=0)plantedSide={};
    if((!m.flightSkirt&&!m.rest.halfWidth)||standing<=0)return;
    const Vec up{0,1,0};
    const auto& belt=smoothed[m.alterPelvis];
    Vec pelvis=transform(belt,m.bind_pivot[m.alterPelvis]);
    Vec ankles[2];
    for(int i=0;i<2;++i){
        unsigned j=m.feet[i].joint;
        ankles[i]=transform(smoothed[j],m.bind_pivot[j]);
    }
    // The arcade idle sways over two planted feet. Derive the stance
    // from those contacts so that the sway never drags a boot sideways.
    Vec rail=ankles[1]-ankles[0];
    rail.y=0;
    auto rest=m.rest;
    Vec side=unit(rotate(belt,{.7055f,0,-.7087f}));
    side=unit(Vec{side.x,0,side.z});
    Vec bindSide=unit(rail*.967f+cross(rail,up)*.255f);
    Vec across=unit(mix(side,bindSide,std::clamp(dot(side,bindSide),0.f,1.f)));
    if(!m.flightSkirt){
        // Keep the angle between the original planted feet and the pelvis.
        // A shorter step in the same direction preserves the character's turn.
        Vec baseline=m.bind_pivot[m.feet[1].joint]-m.bind_pivot[m.feet[0].joint];
        Vec axis=m.bind_pivot[m.contacts[6].bone]-m.bind_pivot[m.contacts[2].bone];
        baseline.y=axis.y=0;
        across=unit(rail*dot(baseline,axis)+cross(rail,up)*dot(cross(baseline,up),axis));
        if(dot(across,across)<.5f)across=unit(rotate(belt,axis));
    }
    Vec forward=cross(across,up);
    Vec center=(ankles[0]+ankles[1])*.5f+forward*(rest.advance*scale);
    across=across*std::cos(rest.turn)-forward*std::sin(rest.turn);
    // The idle clips include weight transfer in the ankle tracks. Let the
    // hips sway over fixed soles, releasing on a turn, displacement or cut.
    float w=standing*standing*(3-2*standing);
    if(standing==1){
        Vec drift=center-plantedCenter;
        drift.y=0;
        float travel=length(drift)/scale;
        float limit=m.tigress?.39f:.109f;
        if(dot(plantedSide,across)<.929f||travel>limit+.35f){
            plantedCenter=center;
            plantedSide=across;
        }else{
            if(travel>limit)plantedCenter+=drift*(1-limit/travel);
            float yaw=std::atan2(dot(cross(plantedSide,across),up),dot(plantedSide,across));
            float excess=yaw-std::clamp(yaw,-.104f,.104f);
            plantedSide=unit(plantedSide*std::cos(excess)-cross(plantedSide,up)*std::sin(excess));
        }
        across=plantedSide;
        center=plantedCenter;
    }else if(dot(plantedSide,plantedSide)>.9f){
        // Blend out of the actual planted position, even if the new action
        // starts with the feet crossed or facing the other way.
        float yaw=std::atan2(dot(cross(across,plantedSide),up),dot(across,plantedSide));
        across=across*std::cos(w*yaw)-cross(across,up)*std::sin(w*yaw);
        center=mix(center,plantedCenter,w);
    }
    Vec front=cross(across,up);
    if(rest.rise||m.tigress){
        float rise=w*rest.rise*scale;
        if(m.tigress)rise+=w*.69f*(baseY+2.774f*scale-pelvis.y);
        for(unsigned j=0;j<joints;++j){
            if(j==m.feet[0].joint||j==m.feet[1].joint||
               j==m.contacts[3].bone||j==m.contacts[7].bone)continue;
            if(m.mask&(1ull<<j))smoothed[j][10]+=rise;
        }
        pelvis.y+=rise;
    }
    if(m.ogre){
        unsigned arm=m.contacts[1].bone;
        Vec old=unit(rotate(smoothed[arm],m.bind_pivot[m.hands[0]]-m.bind_pivot[arm]));
        Vec target=unit(front*.24f+across*.13f-up);
        Vec axis=cross(old,target);
        if(length(axis)>.0001f){
            float angle=std::atan2(length(axis),dot(old,target))*w*.89f;
            for(auto j:{arm,m.hands[0]})Gait::turn(smoothed[j],{},unit(axis),angle);
        }
    }
    for(int i=0;i<2;++i){
        float sign=i?1.f:-1.f;
        const auto& foot=m.feet[i];
        auto& boot=smoothed[foot.joint];
        auto& shin=smoothed[m.contacts[3+4*i].bone];
        Vec knee=m.bind_pivot[m.contacts[3+4*i].bone];
        Vec ankle=m.bind_pivot[foot.joint];
        Vec target=center+(across*(sign*rest.halfWidth)+front*(sign*rest.stagger))*scale;
        float soleHeight=ankle.y;
        for(unsigned j:foot.pad)soleHeight=std::min(soleHeight,m.vertices[j].p.y);
        target.y=baseY+(ankle.y-soleHeight)*scale;
        // Keep the knee above the second toe, slightly flexed. The
        // following two-link solve joins the hip and shin at this pivot.
        Vec hip=pelvis+across*(sign*(m.flightSkirt?.265f:.62f*rest.halfWidth)*scale);
        Vec bend=mix(hip,target,.64f)+front*(rest.bend*scale);
        if(m.ogre)bend+=across*(.094f*sign*scale);
        Vec old=transform(shin,knee);
        bend.y=old.y+.043f*scale;
        Vec delta=(bend-old)*w;
        shin[9]+=delta.x;shin[10]+=delta.y;shin[11]+=delta.z;
        Vec sole=unit(rotate(boot,up)),axis=cross(sole,up);
        if(length(axis)>1.e-6f)
            Gait::turn(boot,{},unit(axis),w*std::atan2(length(axis),dot(sole,up)));
        Vec forward=unit(front+across*(sign*rest.toe));
        Vec toe=rotate(boot,foot.forward);
        Gait::turn(boot,{},up,w*std::atan2(dot(cross(toe,forward),up),dot(toe,forward)));
        Vec shift=mix(ankles[i],target,w)-rotate(boot,ankle);
        boot[9]=shift.x;boot[10]=shift.y;boot[11]=shift.z;
        // Settle the elbows towards the ribs. The arm pass reattaches
        // the forearms and hands, preserving the original wrist angles.
        if(m.flightSkirt){
            auto& arm=smoothed[m.contacts[4*i].bone];
            Gait::turn(arm,{},front,w*(i?-.34f:.22f));
        }
    }
}

void fit_alter_stance(const Model& m,float baseY,int sequence=-1){
    const auto& hips=smoothed[m.alterPelvis];
    const Vec up{0,1,0};
    auto ease=[](float t){t=std::clamp(t,0.f,1.f);return t*t*(3-2*t);};
    float upright=ease((unit(rotate(hips,up)).y-.38f)*3.f);

    auto place=[](Matrix& mat,Vec p,Vec q){
        Vec d=q-rotate(mat,p);
        mat[9]=d.x;mat[10]=d.y;mat[11]=d.z;
    };
    auto align=[](Matrix& mat,Vec from,Vec to){
        Vec a=unit(from),b=unit(to),axis=cross(a,b);
        float den=1+dot(a,b);
        if(den<.001f)return;
        for(int i=0;i<9;i+=3){
            Vec v{mat[i],mat[i+1],mat[i+2]};
            v+=cross(axis,v)+cross(axis,cross(axis,v))*(1/den);
            mat[i]=v.x;mat[i+1]=v.y;mat[i+2]=v.z;
        }
    };
    // Independent filtering moves joint origins off the transformed ends of
    // the parent segments. Match both endpoints, preserving radial thickness.
    auto connect=[&](Matrix& mat,Vec p,Vec q,Vec first,Vec last){
        Vec local=q-p;
        float l2=dot(local,local);
        if(l2<1.e-7f)return;
        align(mat,rotate(mat,local),last-first);
        Vec offset=(last-first-rotate(mat,local))*(1/l2);
        for(int j=0;j<9;j+=3){
            Vec d=offset*(j==0?local.x:j==3?local.y:local.z);
            mat[j]+=d.x;mat[j+1]+=d.y;mat[j+2]+=d.z;
        }
        place(mat,p,first);
    };
    // Across the foot remains stable through toe-off, when the forward
    // vector can become vertical. Ease out of the original idle stance.
    Vec facing[2];
    for(int i=0;i<2;++i){
        const auto& foot=m.feet[i];
        Vec across=rotate(smoothed[foot.joint],cross(up,foot.forward));
        facing[i]=unit(cross(across,up));
    }
    const Vec aim=unit(cross(rotate(smoothed[m.contacts[9].bone],{1,0,0}),up));
    const float stride=ease((length(facing[0]-facing[1])-.205f)/.55f);
    const bool walk=sequence==5||sequence==6;
    const bool run=sequence==7||sequence==8||sequence==10;
    // A walking step always has support. The same source poses can be
    // played as a run, where the flight phase must survive. Bring the hips
    // down with the feet on high crossings rather than stretching a shin.
    float support[2]={};
    float drop=0;
    if(walk||run){
        float gap[2]={100,100};
        for(int i=0;i<2;++i){
            auto& foot=m.feet[i];
            auto& boot=smoothed[foot.joint];
            for(unsigned idx:foot.pad){
                Vec v=m.vertices[idx].p;
                float y=boot[1]*v.x+boot[4]*v.y+boot[7]*v.z+boot[10];
                gap[i]=std::min(gap[i],(y-baseY)/scale);
            }
        }
        float lowest=std::min(gap[0],gap[1]);
        float contact=upright*(walk?ease((.49f-lowest)/.152f):ease((.078f-lowest)/.036f));
        drop=std::clamp(lowest-.034f,0.f,.123f)*contact;
        for(int j=0;j<joints;++j)if(m.mask&(1ull<<j))smoothed[j][10]-=drop*scale;
        for(int i=0;i<2;++i)support[i]=contact*ease(1-(gap[i]-lowest)/.065f);
    }
    for(int i=0;i<2;++i){
        auto& foot=m.feet[i];
        auto& boot=smoothed[foot.joint];
        auto& thigh=smoothed[m.contacts[2+4*i].bone];
        auto& shin=smoothed[m.contacts[3+4*i].bone];
        Vec hip=m.bind_pivot[m.contacts[2+4*i].bone];
        Vec knee=m.bind_pivot[m.contacts[3+4*i].bone];
        Vec ankle=m.bind_pivot[foot.joint];
        Vec a=transform(thigh,hip),b=transform(shin,knee),c=transform(boot,ankle);
        if(m.tigress){
            // Reconnect the fitted thigh to the pelvis at the inner
            // socket. Rotating around the outer armour joint kinks the leg.
            hip=m.bind_pivot[m.alterPelvis]+Vec{.44886f,0,-.89360f}*(i?.192f:-.192f);
            a=transform(hips,hip);
        }
        connect(thigh,hip,knee,a,b);
        connect(shin,knee,ankle,b,c);
        if(upright==0)continue;
        auto low=[&](){
            float y=1.e6f;
            for(auto idx:foot.pad){
                Vec v=m.vertices[idx].p;
                y=std::min(y,boot[1]*v.x+boot[4]*v.y+boot[7]*v.z+boot[10]-baseY);
            }
            return y/scale;
        };
        float before=low();
        // A gross discrepancy is a different reference frame or a floor
        // transition. Never drag a character back to the previous platform.
        if(before<-.55f||before>1.6f)continue;
        float weight=upright*ease((before+.55f)/.26f)*ease((1.6f-before)/.35f);
        float turn=dot(facing[i],aim);
        float yaw=std::atan2(dot(cross(facing[i],aim),up),turn);
        float yawLimit=.23f;
        float correction=(yaw-yawLimit*std::tanh(yaw/yawLimit))*stride*weight*
                         ease((turn+.35f)/.75f)*ease((dot(facing[1-i],aim)-.51f)/.34f);
        align(boot,Vec{0,0,1},Vec{std::sin(correction),0,std::cos(correction)});
        Vec soleUp=unit(rotate(boot,up));
        float flat=ease((.079f-before)/.139f)*ease((soleUp.y-.76f)/.196f);
        align(boot,soleUp,mix(soleUp,up,.62f*flat*weight));
        place(boot,ankle,c);
        float depth=low();
        float lift=weight*std::clamp(-depth,-.025f,.264f);
        if(depth>0)lift*=ease((.072f-depth)/.047f);
        if(depth>0)lift=std::min(lift,-std::min(.201f,depth)*support[i]);
        if(std::abs(lift)<1.e-6f)continue;
        // Solve the two rigid links on the recorded knee's bend plane.
        // Near full extension limit the reach and avoid flipping the knee.
        float upper=length(b-a),lower=length(c-b);
        Vec target=c+up*(scale*lift);
        Vec line=unit(target-a);
        float r=length(target-a);
        if(upper<.01f||lower<.01f||r<std::abs(upper-lower)+.001f)continue;
        r=std::min(r,upper+lower);
        Vec old=unit(c-a);
        Vec pole=b-a-old*dot(b-a,old);
        float bend=length(pole);
        if(bend<scale*.04f){
            auto forward=rotate(hips,cross(unit(m.bind_pivot[m.contacts[6].bone]-m.bind_pivot[m.contacts[2].bone]),up));
            pole+=unit(forward-old*dot(forward,old))*(scale*.04f-bend);
        }
        pole=unit(pole-line*dot(line,pole));
        if(dot(pole,pole)<.9f)continue;
        float along=(r*r+upper*upper-lower*lower)/(2*r);
        Vec mid=a+line*along+pole*std::sqrt(std::max(0.f,upper*upper-along*along));
        // A straight supporting leg can run out of reach by a few mm.
        // Keep the sole seated and share this shortfall across both links.
        Vec reach=a+line*r;
        Vec extra=(target-reach)*support[i];
        target=reach+extra;
        mid+=extra*(upper/(upper+lower));
        // Bound bend changes on straight legs. A little compression along
        // the two bones avoids a knee snap at full extension.
        Vec offset=mid-b;
        // Falconess has a shallow bend at heel strike. A small correction
        // at the sole otherwise throws the knee forward on alternating keys.
        // Share the vertical correction across the links in the recorded
        // stride, retaining the arcade knee path and the planted ankle.
        if(m.flightSkirt&&(walk||run))
            offset=mix(target-c,offset,.34f);
        // The paw and hoof pads are wider than the captured feet. Keep
        // their floor correction local to the ankle so it cannot swing
        // the knee forward at the end of a stride.
        if(!m.legFur.empty()&&(walk||run))offset=offset*.24f;
        mid=b+limit(offset,.145f*scale);
        Vec captured=b+up*(drop*scale);
        if(drop>0)mid=captured+limit(mid-captured,.145f*scale);
        connect(thigh,hip,knee,a,mid);
        connect(shin,knee,ankle,mid,target);
        place(boot,ankle,target);
    }
}

// Drape all eight gores over the same moving thigh envelope. Keep seams
// and embroidery on the fabric and retain the integrated particle motion.
void fit_flight_skirt(const Model& m){
    const auto& belt=smoothed[m.alterPelvis];
    Vec up=unit(rotate(belt,{0,1,0}));
    Vec side=unit(rotate(belt,{.705f,0,-.709f}));
    Vec front=cross(side,up);
    Vec top=transform(belt,{-.0644f,2.909f,.0072f});
    float still=standing*standing*(3-2*standing);
    // Use the belt socket and the final shin pivot. The original upper-leg
    // pivot is on the outside of the hip, far beyond the fitted waist.
    // Swing whole cross sections onto this line instead of blending the
    // skin towards a point during the transition from idle to a stride.
    std::array<Capsule,32> layers{};
    int used=0;
    for(int k=0;k<10;++k)if(k!=2&&k!=6)layers[used++]=body[k];
    // Keep the rear seam outside the pelvis as both knees swing forward.
    layers[used++]={top,top-up*(.24f*scale),.294f*scale};
    Vec hem[2];
    float fold[2]{};
    for(int i=0;i<2;++i){
        unsigned shin=m.contacts[3+4*i].bone;
        Vec knee=transform(smoothed[shin],m.bind_pivot[shin]);
        unsigned bone=m.contacts[2+4*i].bone;
        auto it=std::find_if(m.upperLegs.begin(),m.upperLegs.end(),
            [&](unsigned j){return m.vertices[j].bone==bone;});
        constexpr unsigned rings=32,width=45;
        if(it==m.upperLegs.end()||*it+rings*width>m.vertices.size()||
           m.vertices[*it+rings*width-1].bone!=bone){
            layers[used++]=body[2+i*4];
            hem[i]=mix(top,knee,.35f);
            continue;
        }
        const unsigned start=*it;
        auto center=[&](unsigned row){
            const auto* v=m.vertices.data()+start+row*width;
            return (v[0].p+v[11].p+v[22].p+v[33].p)*.25f;
        };
        Vec socket=center(0),endPoint=center(rings-1);
        Vec root=transform(belt,socket);
        // In a deep landing the knee can rise above the belt. Seat the
        // hip lower and let the upper leg curve out from under the yoke.
        fold[i]=std::clamp((dot(knee-root,up)/scale+.64f)/1.02f,0.f,1.f);
        fold[i]*=std::clamp(dot(knee-root,front)/scale,0.f,1.f);
        root-=up*(fold[i]*.137f*scale);
        Vec mid[rings];
        float radius[rings]{};
        Vec down=unit(knee-root);
        // Rotate the belt plane into the thigh without losing area to
        // foreshortening. Keep the uppermost section inside the belt.
        Vec axis=cross(down,up);
        float angle=length(axis)>.0001f?std::atan2(length(axis),-dot(up,down)):0.f;
        axis=unit(axis);
        for(unsigned j=0;j<rings;++j){
            auto ring=positions.data()+start+j*width;
            auto bind=m.vertices.data()+start+j*width;
            Vec origin=center(j);
            float t=float(j)/(rings-1);
            float turn=angle*std::min(1.f,t*3.f);
            float s=std::sin(turn),c=std::cos(turn);
            Vec curve=origin-mix(socket,endPoint,t);
            mid[j]=mix(root,knee,t)+rotate(belt,curve);
            mid[j]-=up*(fold[i]*.153f*scale*std::sin(3.14159265f*t));
            for(unsigned k=0;k<width;++k){
                Vec ray=rotate(belt,bind[k].p-origin);
                ray=ray*c+cross(axis,ray)*s+axis*((1-c)*dot(axis,ray));
                ring[k]=mid[j]+ray;
                radius[j]=std::max(radius[j],length(ray));
            }
        }
        // Derivatives of the posed surface keep the highlights continuous
        // across the duplicated UV seam, including during deep flexion.
        for(unsigned j=0;j<rings;++j){
            unsigned row=start+j*width;
            for(unsigned k=0;k<width;++k){
                Vec around=positions[row+(k+1)%44]-positions[row+(k+43)%44];
                Vec along=positions[row+k+(j+1<rings?width:0)]-positions[row+k-(j?width:0)];
                normals[row+k]=unit(cross(along,around));
            }
        }
        hem[i]=mid[11];
        for(unsigned j=0;j+1<rings;j+=3){
            unsigned end=std::min(j+3,rings-1);
            float r=0;
            for(unsigned k=j;k<=end;++k)
                r=std::max(r,radius[k]+length(mid[k]-mix(mid[j],mid[end],float(k-j)/(end-j))));
            layers[used++]={mid[j],mid[end],r};
        }
    }
    constexpr int rows=24,cols=31;
    const ClearTest<32> clearance(layers,0,used);
    // The hem follows the upper third of both moving thighs.
    Vec span=(hem[1]-hem[0])*.5f;
    Vec horizontal=unit(span-up*dot(span,up));
    Vec acrossRow[rows],aheadRow[rows];
    for(int row=0;row<rows;++row){
        float t=float(row)/(rows-1);
        acrossRow[row]=unit(mix(side,horizontal,.68f*t*t*(3-2*t)));
        aheadRow[row]=cross(acrossRow[row],up);
    }
    // The stitching of the pleats is fixed.
    static const auto pleats=[]{
        std::array<std::array<float,rows>,cols> table;
        for(int col=0;col<cols;++col)for(int row=0;row<rows;++row){
            float u=2.f*col/(cols-1)-1,t=float(row)/(rows-1);
            table[col][row]=t*(.014f*std::cos(11*u+t*1.37f)+.006f*std::cos(20*u-t));
        }
        return table;
    }();
    for_groups(team,8,1,[&](size_t gore){
        const int panel=int(gore);
        unsigned base=m.flightSkirt+panel*(rows*cols+4*rows*5+2*cols*5);
        for(int col=0;col<cols;++col){
            float u=2.f*col/(cols-1)-1;
            float angle=(panel-4)*.78539816f+u*.447f;
            float x=std::sin(angle),z=std::cos(angle);
            for(int row=0;row<rows;++row){
                unsigned index=base+row*cols+col;
                auto& v=m.vertices[index];
                float t=float(row)/(rows-1);
                // Preserve the tailored waist and the sewn pleats in belt
                // space. Follow the stride progressively towards the hem.
                float follow=t*t*(3-2*t);
                float h=2.909f-v.p.y;
                Vec across=acrossRow[row],ahead=aheadRow[row];
                Vec waist=transform(belt,v.p);
                Vec center=(hem[0]+hem[1])*.5f;
                float folds=pleats[col][row];
                Vec rim=center+span*x+
                    (across*(x*(.344f+folds))+ahead*(z*(.401f+folds))+up*(.55f-h))*scale;
                Vec p=mix(waist,rim,follow);
                float swing=follow*(.32f-.2f*still);
                for(int k=0;k<4&&v.weight[k]>0;k++)p+=particles[v.guide[k]].offset*(swing*v.weight[k]);
                // Carry the front panel over a raised quad before nearest
                // point collision can trap the silk on the underside.
                float left=std::clamp(.5f-x,0.f,1.f);
                float lift=(left*fold[0]+(1-left)*fold[1])*std::max(0.f,z);
                p+=up*(lift*scale*.53f*t);
                if(z<0){
                    float back=dot(p-top,front)+(.338f+.024f*t)*scale*(-z);
                    if(back>0)p-=front*(back*std::min(1.f,-3.f*z));
                }
                // The stitched edge has no free swing. Allow a contact
                // correction there too when a crouch folds over the belt.
                if(!clearance.clear(p,.021f*scale))
                    clear_surface(p,waist,across*x+ahead*z,layers,0,used,.021f*scale);
                positions[index]=p;
            }
        }
        unsigned edge=base+rows*cols;
        auto trim=[&](unsigned source){
            for(int j=0;j<5;++j,++edge)
                positions[edge]=positions[source]+rotate(belt,m.vertices[edge].p-m.vertices[source].p);
        };
        for(int col:{0,30,3,27})for(int row=0;row<rows;++row)trim(base+row*cols+col);
        for(int row:{23,21})for(int col=0;col<cols;++col)trim(base+row*cols+col);
    });
}
