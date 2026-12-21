// Inside SceneRenderer::Impl. Use the guest player's visible joints as the
// visibility mask. Emit one independently animated body for each visible
// player. Leave the original submission available to the shadow proxy pass.
std::array<gdl::bestiary::Body,4> bestiary_bodies{};
std::unordered_map<uint32_t,unsigned> bestiary_joints;
std::unordered_map<uint32_t,Tex> bestiary_textures;
unsigned bestiary_drawn=0;
std::array<float,4> bestiary_arrival{};
struct BeastClock {
    gdl::bestiary::Motion motion=gdl::bestiary::Motion::Idle;
    float stamp=-1,x=0,z=0,phase=0;
    float swing=-1;
    float sample(gdl::bestiary::Motion next,float now,const SceneHero& h,float walk) {
        const float dt=now-stamp;
        if(stamp<0 || dt<0 || dt>.5f || motion!=next)phase=0;
        else if(dt>0 && next==gdl::bestiary::Motion::Move) {
            const float dx=h.feet[0]-x,dz=h.feet[2]-z;
            const float distance=std::sqrt(dx*dx+dz*dz);
            // Wall collisions stop footfalls. A catch-up warp is not a stride.
            if(distance<dt*30.f+.5f)phase+=std::min(distance/walk,dt*2.f);
        } else phase+=dt;
        x=h.feet[0];z=h.feet[2];stamp=now;motion=next;
        return phase;
    }
};
std::array<BeastClock,4> beast_clock{};

struct BeastMissile { unsigned seat; bool drawn=false; };
std::unordered_map<uint32_t,BeastMissile> bestiary_missiles;

void bestiary_begin(const GuestRam& ram,const SceneFrame& f) {
    bestiary_missiles.clear();
    bestiary_drawn=0;
    bestiary_joints.clear();
    for(unsigned i=0;i<4;++i) {
        const auto& h=f.heroes[i];
        auto next=f.heroes_valid && h.present && !(h.weapon_flags&0x400) &&
            h.state!=4 && !opt.exact565 && opt.three_d
            ? gdl::bestiary::party.visible(i) : nullptr;
        if(next==bestiary_bodies[i])continue;
        bestiary_arrival[i]=f.state.game_time;
        beast_clock[i]={};
        // mesh_cache is keyed by address. Remove all entries before dropping
        // our reference, including when a model is changed in the same realm.
        if(auto& old=bestiary_bodies[i]) for(const auto& m:old->meshes) mesh_cache.erase(&m);
        bestiary_bodies[i]=std::move(next);
    }
    if(std::none_of(bestiary_bodies.begin(),bestiary_bodies.end(),[](const auto& b){return bool(b);}))return;
    for(unsigned slot=0;slot<gdl::bestiary::missile_tags.size();++slot) {
        const auto tag=gdl::bestiary::missile_tags[slot].load();
        if(!tag)continue;
        const unsigned e=0x8022d610+slot*0xd8;
        const unsigned seat=ram.u16(e+0xa8)-1;
        if(seat>=4 || !bestiary_bodies[seat] || unsigned(bestiary_bodies[seat]->id)+1!=((tag>>24)&255))continue;
        const auto root=ram.u32(e);
        if(root==(0x80000000u|(tag&0xffffff)) && ram.u32(e+0x54)==(tag>>32))
            bestiary_missiles.emplace(root,BeastMissile{seat});
    }
    for(const auto& p:f.hero_rig)
        if(p.slot<4 && bestiary_bodies[p.slot])bestiary_joints.emplace(p.node,p.slot);
}

static Mat34 bestiary_pose(const SceneHero& h,float scale,float floor) {
    // Both native rigs face local +Z. Follow the player's heading.
    const float a=std::sin(h.heading)*scale,b=std::cos(h.heading)*scale;
    return {b,0,-a,0,scale,0,a,0,b,h.feet[0],h.feet[1]-floor*scale,h.feet[2]};
}

bool bestiary_submit(const SceneFrame& f,const gdl::bestiary::Model& model,const gdl::bestiary::Frame& frame,
                     const Mat34& nowPose,const Mat34& wasPose,DrawCB src,DrawState ds,bool fog_on) {
    const auto& def=gdl::bestiary::roster[model.id];
    ds.zwrite=ds.depth_test=true;
    ds.blend_src=4; ds.blend_dst=0; ds.atest_ref=96;
    src.uvx[0]=src.uvx[1]=1;
    src.rtclass=2;
    src.rtmaterial[0]=2;src.rtmaterial[1]=.6f;
    for(const auto& part:frame.parts) {
        const auto& mesh=model.meshes[part.mesh];
        auto entry=mesh_cache.find(&mesh);
        const auto& gm=entry!=mesh_cache.end()?entry->second:upload_mesh(mesh,&mesh);
        if(gm.batches.empty() || draw_count+gm.batches.size()>kMaxDraws)return false;
        auto mv=mat_concat(nowPose,part.transform),pmv=mat_concat(wasPose,part.transform);
        if(part.billboard) {
            apply_billboard(mv,part.billboard,false,f.state.billboard_rot);
            apply_billboard(pmv,part.billboard,false,f.state.billboard_rot);
        }
        rows_from(mv,src.mv);
        rows_from(pmv,src.pmv);
        src.shademode=gm.shade;
        for(const auto& batch:gm.batches) {
            auto cb=src;
            Tex* tex=nullptr;
            if(batch.tex!=kNoTexture) {
                const auto key=(uint32_t(def.family)<<16)|(batch.tex&65535);
                auto& loaded=bestiary_textures[key];
                if(!loaded.valid) {
                    const auto& im=model.textures.at(batch.tex);
                    loaded=upload(im.rgba.data(),im.width,im.height,0,true,false,std::string("/monsters/")+def.type().dir);
                    if(!loaded.valid)return false;
                }
                tex=&loaded;
                const float uv=std::max(tex->w,tex->h)/256.f;
                cb.uvs[0]=uv/tex->w; cb.uvs[1]=uv/tex->h;
            }
            if(!submit(ds,cb,tex,nullptr,false,fog_on))return false;
            bind_vb(0);
            cmd->DrawIndexedInstanced(batch.count,1,batch.first,gm.vbase,0);
            stats.triangles+=batch.count/3;
            if(water_on)remember_mirror_draw(batch.count,batch.first,gm.vbase,0,false);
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
            // Follow the effect root, not the spinning donor weapon.
            Mat34 pose=obj.model_view;
            if(ram.ok(node+0x3c,48)) {
                Mat34 world;
                ram.floats(node+0x3c,world.data(),12);
                pose=mat_concat(v.view_matrix,world);
            }
            shot.drawn=bestiary_submit(f,body,body.projectile.at(f.state.game_time),pose,pose,src,ds,fog_on);
            static const bool trace=std::getenv("GDL_BESTIARY_TRACE")!=nullptr;
            if(trace && shot.drawn)std::fprintf(stderr,"Beast projectile %s rendered\n",gdl::bestiary::roster[body.id].key);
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
    const Motion motion=a==0x62 ? Motion::Enter :
        a==0x6b || a==0x6d ? Motion::Rise :
        h.hit_damage>0 || h.state==10 || a==0x13 || a==0x64 || (a>=0x66 && a<=0x6e) ? Motion::Hurt :
        (a>=9 && a<=12) || a==14 ? Motion::Move :
        a>=0x4a && a<=0x5b ? Motion::Shoot :
        ((a>=0x3d && a<=0x49) || (a>=0x5c && a<=0x5f)) ? Motion::Special :
        a>=0x17 && a<0x3d ? Motion::Strike : Motion::Idle;
    const float speed=60.f*ram.f32(0x80153624+4*def.kind());
    const float time=beast_clock[seat].sample(motion,f.state.game_time,h,speed>0?speed:6.f);
    const float scale=5.6f*def.type().height/(model.bottom-model.top);
    const auto& last=prev && prev->heroes_valid && prev->heroes[seat].node==h.node ? prev->heroes[seat] : h;
    const auto nowPose=mat_concat(v.view_matrix,bestiary_pose(h,scale,model.top));
    const auto wasPose=mat_concat(pv.view_matrix,bestiary_pose(last,scale,model.top));
    const bool own=(motion==Motion::Strike || (motion==Motion::Shoot && a<0x50));
    const auto& attack=model.clip(Motion::Weapon);
    const auto& idle=model.clip(Motion::Idle);
    const auto& clip=model.clip(motion);
    const auto* sampled=&clip.at(time,false);
    if(motion==Motion::Idle || (motion!=Motion::Move && time>=clip.duration()))
        sampled=&idle.at(f.state.game_time+seat*.23f);
    else if(motion==Motion::Move)sampled=&clip.at(time);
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
        const float hit=ram.f32(0x8021e3f0u+seat*0x964u+0x888u);
        const float impact=hit>start && hit<=now ? hit-start : (def.specialist()?.13f:.17f);
        const float windup=(attack.release?attack.release:attack.frames.size()/2)/attack.fps;
        const float pose=std::max(0.f,windup+(now-start)-impact);
        if(pose<attack.duration())sampled=&attack.at(pose,false);
        else {
            sampled=&idle.at(pose-attack.duration());
            swing=-1;
        }
    }
    const auto& frame=*sampled;
    // Keep companions legible among identical hostiles. Fade from
    // the slot colour into a light wash. Incoming hit flashes take priority.
    static constexpr float colours[][3]={{1,.78f,.25f},{.29f,.59f,1},{1,.29f,.18f},{.31f,1,.49f}};
    const float fade=std::clamp(1.f-(f.state.game_time-bestiary_arrival[seat])/.55f,0.f,1.f);
    for(int k=0;k<3;++k)src.tint[k]*=.90f+.23f*colours[seat][k];
    if(fade>0 && spfx.flash && !spfx.reduced_motion && !src.rtpad[1]) {
        for(int k=0;k<3;++k)src.rtpad[0]|=uint32_t(colours[seat][k]*255.f)<<(8*k);
        src.rtpad[1]=uint32_t(fade*165.f);
    }
    if(!bestiary_submit(f,model,frame,nowPose,wasPose,src,ds,fog_on))return false;
    bestiary_drawn|=1u<<seat;
    return true;
}
