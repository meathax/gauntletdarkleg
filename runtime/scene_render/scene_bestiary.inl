// Inside SceneRenderer::Impl. Use the guest player's visible joints as the
// visibility mask. Emit one independently animated body for each visible
// player. Leave the original submission available to the shadow proxy pass.
std::array<gdl::bestiary::Body,4> bestiary_bodies{};
std::array<gdl::bestiary::Body,4> bestiary_panels{}; // whose name the panel of a seat carries
std::unordered_map<uint32_t,unsigned> bestiary_joints;
std::unordered_map<uint32_t,Tex> bestiary_textures;
unsigned bestiary_drawn=0;
std::array<float,4> bestiary_arrival{};
struct BeastClock {
    gdl::bestiary::Motion motion=gdl::bestiary::Motion::Idle;
    float stamp=-1,x=0,z=0,phase=0;
    float swing=-1,flinch=-1;
    gdl::bestiary::Pose current{},previous{};
    void advance(gdl::bestiary::Pose pose,float dt) {
        if(dt<0 || dt>.25f)previous={};
        else if(dt>0)previous=current;
        current=pose;
    }
    // `walk` is the ground the feet cover in a second of the clip. Zero for the
    // bodies that hover or glide: their clip runs by the clock.
    float sample(gdl::bestiary::Motion next,float now,const SceneHero& h,float walk) {
        const float dt=now-stamp;
        // A body on the ground stays there while the camera looks away.
        if(stamp<0 || dt<0 || (dt>.5f && next!=gdl::bestiary::Motion::Fall) || motion!=next)phase=0;
        else if(dt>0 && walk>0 && next==gdl::bestiary::Motion::Move) {
            const float dx=h.feet[0]-x,dz=h.feet[2]-z;
            const float distance=std::sqrt(dx*dx+dz*dz);
            // Wall collisions stop footfalls. A catch-up warp is not a stride.
            if(distance<dt*30.f+.5f)phase+=std::min(distance/walk,dt*2.75f);
        } else phase+=dt;
        x=h.feet[0];z=h.feet[2];stamp=now;motion=next;
        return phase;
    }
};
std::array<BeastClock,4> beast_clock{};

struct BeastMissile { unsigned seat; bool strong=false,drawn=false; };
std::unordered_map<uint32_t,BeastMissile> bestiary_missiles;

void bestiary_begin(const GuestRam& ram,const SceneFrame& f) {
    if(!opt.exact565 && opt.three_d)gdl::bestiary::scene_drawn=gdl::bestiary::clock_ms();
    bestiary_missiles.clear();
    bestiary_drawn=0;
    bestiary_joints.clear();
    for(unsigned i=0;i<4;++i) {
        const auto& h=f.heroes[i];
        const bool shown=f.heroes_valid && h.present && !(h.weapon_flags&0x400) &&
            h.state!=4 && !opt.exact565 && opt.three_d;
        auto next=shown ? gdl::bestiary::party.visible(i) : nullptr;
        // The machine runs ahead of this picture. It drops the form for a
        // moment as a death ends: the body on the ground must not get up. And
        // for good as a game ends: its last picture fades out with the form.
        if(shown && !next && (h.state==10 ||
           (!gdl::bestiary::party.playing() && (!f.state.game_state || f.state.game_state==0x400f))))next=bestiary_bodies[i];
        if(next==bestiary_bodies[i])continue;
        bestiary_arrival[i]=f.state.game_time;
        beast_clock[i]={};
        // mesh_cache is keyed by address. Remove entries only when no other seat
        // still references the shared immutable model.
        if(auto& old=bestiary_bodies[i]) {
            bool shared=false;
            for(unsigned k=0;k<4;++k)if(k!=i && bestiary_bodies[k]==old){shared=true;break;}
            if(!shared) for(const auto& m:old->meshes) mesh_cache.erase(&m);
        }
        bestiary_bodies[i]=std::move(next);
    }
    // On the maps and tallies between two levels nobody stands there to draw,
    // but the panels are shown. The select screen names the hero himself: his
    // own strength and speed stand below.
    const unsigned state=f.state.game_state;
    const bool between=(state&0xc000)==0x4000 && state!=0x400a && state!=0x400f && !opt.exact565 && opt.three_d;
    for(unsigned i=0;i<4;++i)
        bestiary_panels[i]=bestiary_bodies[i] || !between ? bestiary_bodies[i] : gdl::bestiary::party.visible(i);
    if(std::none_of(bestiary_bodies.begin(),bestiary_bodies.end(),[](const auto& b){return bool(b);}))return;
    for(unsigned slot=0;slot<gdl::bestiary::missile_tags.size();++slot) {
        const auto tag=gdl::bestiary::missile_tags[slot].load();
        if(!tag)continue;
        const unsigned e=0x8022d610+slot*0xd8;
        const unsigned seat=ram.u16(e+0xa8)-1;
        if(seat>=4 || !bestiary_bodies[seat] || unsigned(bestiary_bodies[seat]->id)+1!=((tag>>24)&127))continue;
        const auto root=ram.u32(e);
        if(root==(0x80000000u|(tag&0xffffff)) && ram.u32(e+0x54)==(tag>>32))
            bestiary_missiles.emplace(root,BeastMissile{seat,(tag>>31&1)!=0});
    }
    for(const auto& p:f.hero_rig)
        if(p.slot<4 && bestiary_bodies[p.slot])bestiary_joints.emplace(p.node,p.slot);
}

static Mat34 bestiary_pose(const SceneHero& h,const gdl::bestiary::Model& model,float scale,float fallen) {
    // Both native rigs face local +Z. Follow the player's heading.
    const float a=std::sin(h.heading),b=std::cos(h.heading);
    return mat_concat({b,0,-a, 0,1,0, a,0,b, h.feet[0],h.feet[1],h.feet[2]},
        gdl::bestiary::stance(model,scale,fallen));
}

bool bestiary_submit(const SceneFrame& f,const gdl::bestiary::Model& model,const gdl::bestiary::Pose& pose,
                     const Mat34& nowPose,const Mat34& wasPose,DrawCB src,DrawState ds,bool fog_on,
                     const gdl::bestiary::Pose* previous=nullptr) {
    const auto& def=gdl::bestiary::roster[model.id];
    // The ranks of a family share a bank. Each realm's golem has its own, and
    // they count their textures from the same number.
    unsigned bank=0;
    while(std::string_view(gdl::bestiary::roster[bank].dir())!=def.dir())++bank;
    ds.zwrite=ds.depth_test=true;
    ds.blend_src=4; ds.blend_dst=0; ds.atest_ref=96;
    src.uvx[0]=src.uvx[1]=1;
    src.rtclass=2;
    src.rtmaterial[0]=2;src.rtmaterial[1]=.6f;
    auto resident=[&](unsigned id)->const GpuMesh& {
        const auto& mesh=model.meshes[id];
        auto entry=mesh_cache.find(&mesh);
        if(entry!=mesh_cache.end())return entry->second;
        const Mesh* round=round_creature(mesh);      // the same round shape as the enemy it is (scene_round.inl)
        return round?upload_mesh(*round,&mesh,true):upload_mesh(mesh,&mesh);
    };
    auto transform=[](const gdl::bestiary::Part& part,const gdl::bestiary::Part* next,float weight) {
        return next && part.transform!=next->transform ?
            mat_interpolate(part.transform,next->transform,weight):part.transform;
    };
    for(size_t i=0;i<pose.frame->parts.size();++i) {
        const auto& part=pose.frame->parts[i];
        const auto* next=smooth_keys?pose.match(i):nullptr;
        const auto& gm=resident(part.mesh);
        if(gm.batches.empty() || draw_count+gm.batches.size()>kMaxDraws)return false;
        // Some banks animate a joint, others swap the entire mesh.
        // Apply both channels with the same fractional animation clock.
        const auto local=transform(part,next,pose.weight);
        auto prior=local;
        if(previous && previous->frame && i<previous->frame->parts.size()) {
            const auto& old=previous->frame->parts[i];
            if(old.joint==part.joint)
                prior=transform(old,smooth_keys?previous->match(i):nullptr,previous->weight);
        }
        auto mv=mat_concat(nowPose,local),pmv=mat_concat(wasPose,prior);
        int32_t base=static_cast<int32_t>(gm.vbase);
        if(next && next->mesh!=part.mesh && !gm.cpu.empty())
            base=blend_keys(gm,resident(next->mesh),pose.weight);
        const int buffer=base==static_cast<int32_t>(gm.vbase)?0:1;
        if(part.billboard) {
            apply_billboard(mv,part.billboard,false,f.state.billboard_rot);
            apply_billboard(pmv,part.billboard,false,f.state.billboard_rot);
        }
        rows_from(mv,src.mv);
        rows_from(pmv,src.pmv);
        src.shademode=gm.shade;
        auto state=ds;
        if(part.glow) { // the halo of a fireball
            state.zwrite=false;state.blend_src=1;state.blend_dst=5;state.atest_ref=1;
        }
        for(const auto& batch:gm.batches) {
            auto cb=src;
            Tex* tex=nullptr;
            if(batch.tex!=kNoTexture) {
                const auto key=(bank<<16)|(batch.tex&65535);
                auto& loaded=bestiary_textures[key];
                if(!loaded.valid) {
                    const auto& im=model.textures.at(batch.tex);
                    loaded=upload(im.rgba.data(),im.width,im.height,0,true,false,std::string("/monsters/")+def.dir());
                    if(!loaded.valid)return false;
                }
                tex=&loaded;
                const float uv=std::max(tex->w,tex->h)/256.f;
                cb.uvs[0]=uv/tex->w; cb.uvs[1]=uv/tex->h;
            }
            if(!submit(state,cb,tex,nullptr,false,fog_on))return false;
            bind_vb(buffer);
            cmd->DrawIndexedInstanced(batch.count,1,batch.first,base,0);
            stats.triangles+=batch.count/3;
            if(water_on)remember_mirror_draw(batch.count,batch.first,base,buffer,false);
        }
    }
    return true;
}

bool bestiary_draw(const GuestRam& ram,const SceneFrame& f,const SceneFrame* prev,const SceneObject& obj,
                   const ViewState& v,const ViewState& pv,DrawCB src,DrawState ds,bool fog_on) {
    using gdl::bestiary::Motion;
    if(obj.first_person_arm)return false;
    if(!bestiary_missiles.empty()) {
        unsigned node=obj.node;
        for(int depth=0;depth<8 && node && ram.ok(node,0x1c);++depth,node=ram.u32(node+0x18)) {
            auto missile=bestiary_missiles.find(node);
            if(missile==bestiary_missiles.end())continue;
            auto& shot=missile->second;
            if(shot.drawn)return true;
            const auto& body=*bestiary_bodies[shot.seat];
            // Follow the effect root, not the spinning donor weapon. The game
            // scales the effect with the power of the shot. Draw the missile in
            // proportion to the body, and only a Turbo's volley larger.
            Mat34 pose=obj.model_view;
            if(ram.ok(node+0x3c,48)) {
                Mat34 world;
                ram.floats(node+0x3c,world.data(),12);
                const float size=gdl::bestiary::body_scale(body)*(shot.strong?1.4f:1.f);
                for(int row=0;row<3;++row) {
                    const float len=std::hypot(world[row*3],world[row*3+1],world[row*3+2]);
                    if(len>1e-4f)for(int k=0;k<3;++k)world[row*3+k]*=size/len;
                }
                pose=mat_concat(v.view_matrix,world);
            }
            shot.drawn=bestiary_submit(f,body,body.projectile.sample(f.state.game_time),pose,pose,src,ds,fog_on);
            if(gdl::bestiary::trace() && shot.drawn)std::fprintf(stderr,"Beast projectile %s rendered\n",gdl::bestiary::roster[body.id].key);
            return shot.drawn;
        }
    }
    if(bestiary_joints.empty())return false;
    const auto it=bestiary_joints.find(obj.node);
    if(it==bestiary_joints.end())return false;
    const unsigned seat=it->second;
    if(!bestiary_bodies[seat])return false;
    if(bestiary_drawn&(1u<<seat))return true;
    const auto& model=*bestiary_bodies[seat];
    const auto& def=gdl::bestiary::roster[model.id];
    const auto& h=f.heroes[seat];
    const int a=h.action;
    // Stunned, webbed, held by Death or by a golem: for as long as it lasts.
    const bool held=a==0x60 || a==0x66 || a==0x67 || (a>=0x14 && a<=0x16) || a==0x7b;
    // A hero killed by a knockdown gets up to die. The donor stays down.
    // 0x6f to 0x7a are the Turbos of two heroes together, 0x61 is the cheer.
    Motion motion=h.state==10 ? Motion::Fall :
        a==0x62 ? Motion::Enter :
        a==0x6b || a==0x6d ? Motion::Rise :
        a==0x64 || a==0x6a || a==0x6c || a==0x6e ? Motion::Fall :
        a==0x13 || a==0x68 || a==0x69 || held ? Motion::Hurt :
        (a>=9 && a<=12) || a==14 ? Motion::Move :
        a>=0x4a && a<=0x5b ? Motion::Shoot :
        ((a>=0x3d && a<=0x49) || (a>=0x5c && a<=0x5f) || a==0x61 || (a>=0x6f && a<=0x7a)) ? Motion::Special :
        a>=0x17 && a<0x3d ? Motion::Strike : Motion::Idle;
    // Damage is pending for a single game frame. Let the hit play through
    // on a body at rest. It must not restart a stride or cut off a swing,
    // and the health countdown (one point a second) is not a hit.
    const auto& hurt=model.clip(Motion::Hurt);
    auto& flinch=beast_clock[seat].flinch;
    if(motion!=Motion::Idle || beast_clock[seat].swing>=0 || flinch>f.state.game_time)flinch=-1;
    else {
        const auto* was=prev && prev->heroes_valid && prev->heroes[seat].node==h.node ? &prev->heroes[seat] : &h;
        if(gdl::spfx::hero_took_hit(h.health,was->health,h.hit_damage,was->hit_damage) &&
           f.state.game_time-flinch>=hurt.duration())flinch=f.state.game_time;
        if(flinch>=0 && f.state.game_time-flinch<hurt.duration())motion=Motion::Hurt;
    }
    const float dt=f.state.game_time-beast_clock[seat].stamp;
    if(gdl::bestiary::trace() && motion!=beast_clock[seat].motion)
        std::fprintf(stderr,"Beast P%u motion %d action %02x state %d hit %.1f at %.3f\n",seat+1,int(motion),a,h.state,h.hit_damage,f.state.game_time);
    // A larger body covers more ground with each stride.
    const float scale=gdl::bestiary::body_scale(model);
    const float time=beast_clock[seat].sample(motion,f.state.game_time,h,scale*model.stride);
    const auto& last=prev && prev->heroes_valid && prev->heroes[seat].node==h.node ? prev->heroes[seat] : h;
    // Forms whose own knockdown leaves them upright tip over as a whole.
    // They land when the clip ends. Getting up is quicker.
    const float topple=motion==Motion::Fall?std::max(.45f,model.clip(motion).duration()):.45f;
    auto tip=[&](float t) {
        t=std::clamp(t/topple,0.f,1.f);
        return model.lies?0.f:motion==Motion::Fall?t*t:motion==Motion::Rise?1.f-t*(2.f-t):0.f;
    };
    const auto nowPose=mat_concat(v.view_matrix,bestiary_pose(h,model,scale,tip(time)));
    const auto wasPose=mat_concat(pv.view_matrix,bestiary_pose(last,model,scale,tip(time-std::max(0.f,dt))));
    const bool own=(motion==Motion::Strike || (motion==Motion::Shoot && a<0x50));
    const auto& attack=model.clip(Motion::Weapon);
    const auto& idle=model.clip(Motion::Idle);
    const auto& clip=model.clip(motion);
    auto sampled=clip.sample(time,motion==Motion::Move);
    if(motion==Motion::Special && !model.attacks.empty())
        sampled=gdl::bestiary::rage(model,time,gdl::bestiary::turbo_beats(def.turbo_hero(),a));
    else if(held && time>=.6f*clip.duration()) // sway in the blow until it lets go
        sampled=clip.sample(clip.duration()*(.6f+.25f*std::sin(5.f*(time-.6f*clip.duration()))),false);
    else if(motion==Motion::Idle || (motion!=Motion::Move && motion!=Motion::Fall && time>=clip.duration()))
        sampled=idle.sample(f.state.game_time+seat*.23f);
    auto& swing=beast_clock[seat].swing;
    if(own && gdl::bestiary::weapon_pose[seat].load()==unsigned(model.id)+1)
        swing=gdl::bestiary::weapon_start[seat].load();
    else if(!own && motion!=Motion::Idle)swing=-1;
    const float now=f.state.game_time;
    if(swing>now)swing=-1;
    if(own || swing>=0) {
        // Only show the final part of a long enemy wind-up when the
        // native contact window is short. Never fast-forward the entire
        // throw. Let the original recovery finish through a neutral pose.
        const float start=swing>=0?swing:now-time;
        // Fixed for the whole swing. A late correction would step the pose back.
        const float contact=gdl::bestiary::weapon_contact[seat].load();
        const float impact=contact>0?contact:.17f;
        const float windup=(attack.release?attack.release:attack.frames.size()/2)/attack.fps;
        const float pose=std::max(0.f,windup+(now-start)-impact);
        if(pose<attack.duration())sampled=attack.sample(pose,false);
        else {
            sampled=idle.sample(pose-attack.duration());
            swing=-1;
        }
    }
    beast_clock[seat].advance(sampled,dt);
    // Keep companions legible among identical hostiles. Fade from
    // the slot colour into a light wash. Incoming hit flashes take priority.
    static constexpr float colours[][3]={{1,.78f,.25f},{.29f,.59f,1},{1,.29f,.18f},{.31f,1,.49f}};
    const float fade=std::clamp(1.f-(f.state.game_time-bestiary_arrival[seat])/.55f,0.f,1.f);
    for(int k=0;k<3;++k)src.tint[k]*=.90f+.23f*colours[seat][k];
    if(fade>0 && spfx.flash && !spfx.reduced_motion && !src.rtpad[1]) {
        for(int k=0;k<3;++k)src.rtpad[0]|=uint32_t(colours[seat][k]*255.f)<<(8*k);
        src.rtpad[1]=uint32_t(fade*165.f);
    }
    if(!bestiary_submit(f,model,sampled,nowPose,wasPose,src,ds,fog_on,&beast_clock[seat].previous))return false;
    bestiary_drawn|=1u<<seat;
    return true;
}
