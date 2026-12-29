// Inside SceneRenderer::Impl. A 32x33 tile per player and view holds one
// smoothed background reading and a depth-tested bright pass. Alternating
// two small atlases keeps the entire feedback loop on the graphics queue.
    static constexpr unsigned hero_tile=32, hero_rows=hero_tile+1;
    struct HeroView {
        struct Sample {
            uint32_t root=0,first=0;
            float chest[3]{},feet[3]{},height=0,weight=1;
            float colour[3]{},power=0;
        };
        std::array<Sample,4> samples{};
        unsigned read=0;
        float time=-1;
        Mat34 camera{};
    };
    std::array<HeroView,5> hero_views{};
    struct HeroLighting {
        Com<ID3D12RootSignature> root;
        Com<ID3D12PipelineState> meter,air;
        Com<ID3D12Resource> atlas[2],constants;
        uint8_t* mapped=nullptr;
    } portrait_gpu;

    void hero_light_init(){
        if(!opt.character_lighting)return;
        namespace post = gdl::spfx::post;
        auto& g=portrait_gpu;
        static constexpr const char* shader =
#include "scene_hero_meter.inl"
        ;
        *g.root.put()=post::make_root(device.get());
        auto pipeline=[&](Com<ID3D12PipelineState>& dest,const char* vs,const char* ps,
                          post::Blend blend,DXGI_FORMAT fmt,unsigned samples){
            Com<ID3DBlob> vertex,pixel;
            *vertex.put()=post::compile(shader,"hero",vs,"vs_5_0",opt.msaa,opt.shader_cache_dir);
            *pixel.put()=post::compile(shader,"hero",ps,"ps_5_0",opt.msaa,opt.shader_cache_dir);
            *dest.put()=post::make_pso(device.get(),g.root.get(),vertex.get(),pixel.get(),blend,fmt,samples,blend==post::Blend::kNone);
        };
        pipeline(g.meter,"VSMeter","PSMeter",post::Blend::kNone,kAccum,1);
        pipeline(g.air,"VSVolume","PSVolume",post::Blend::kPremulAdd,kColour,opt.msaa);
        for(unsigned i=0;i<2;++i){
            g.atlas[i]=committed(tex_desc(4*hero_tile,5*hero_rows,kAccum,1,1,D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET),
                                 D3D12_HEAP_TYPE_DEFAULT,D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE,nullptr,"hero light meter");
            device->CreateRenderTargetView(g.atlas[i].get(),nullptr,rtv(kRtvHeroMeter+i));
            device->CreateShaderResourceView(g.atlas[i].get(),nullptr,srv_cpu(kSrvHeroMeter+i));
        }
        device->CreateShaderResourceView(colour.get(),nullptr,srv_cpu(kSrvHeroMeter+2));
        g.mapped=map_buffer(g.constants,kFrameContexts*post::kCbBytes,"hero light constants");
    }

    void hero_light_begin(const SceneFrame& f){
        if(!opt.character_lighting)return;
        auto& view=hero_views[exposure_key];
        const auto& cam=f.view.cam_matrix;
        const float dt=f.state.game_time-view.time;
        const float alignment=cam[6]*view.camera[6]+cam[7]*view.camera[7]+cam[8]*view.camera[8];
        float travel=0;
        for(int i=9;i<12;++i)travel+=std::abs(cam[i]-view.camera[i]);
        if(!f.heroes_valid||dt<0||dt>.25f||alignment<.8f||travel>12.f)view.samples={};
        view.camera=cam;
        view.time=f.state.game_time;
        for(auto& s:view.samples){
            s.weight=1.f-std::exp(-std::clamp(dt,0.f,.25f)*7.f);
            s.height=0;
        }
    }

    void hero_light_update(HeroInstance& h,unsigned slot,const GuestRam& ram,const SceneFrame& f){
        h.battle=false;
        if(!opt.character_lighting||!f.heroes_valid)return;
        const auto& player=f.heroes[slot];
        if(!player.present||player.node!=h.root||player.transport_fade)return;
        auto& s=hero_views[exposure_key].samples[slot];
        const auto* feet=player.feet;
        if(!std::isfinite(feet[0]+feet[1]+feet[2]))return;
        const bool cut=s.root!=h.root||s.first!=h.first||
            std::abs(feet[0]-s.feet[0])+std::abs(feet[2]-s.feet[2])>12.f;
        if(cut)s.weight=1;
        s.root=h.root;s.first=h.first;
        std::copy_n(feet,3,s.feet);
        s.height=player.height>.5f&&player.height<10.f?player.height:2.5f;
        const bool animate=(opt.enhancements&kDamageReactions)&&spfx.flash&&!spfx.reduced_motion;
        if(!animate)h.hit_time=-1;
        if(h.time<h.hit_time||h.time<h.cast_time)h.hit_time=h.cast_time=-1;
        bool directed=false;
        if(animate)for(const auto& hit:f.gore.hits){
            if(hit.node!=h.root||hit.born<h.hit_time||hit.born>h.time||h.time-hit.born>.18f)continue;
            h.hit_time=hit.born;h.hit_from={-hit.dir[0],0,-hit.dir[1]};
            directed=true;
        }
        if(animate&&!directed&&h.last_action>=0&&
           gdl::spfx::hero_took_hit(player.health,h.health,player.hit_damage,h.hit_damage)){
            // Most player hits only expose the health transition. Estimate
            // the incoming side from the nearest live enemy in that case.
            float best=100.f;
            h.hit_from={};
            const unsigned count=std::min(48u,ram.u32(kCharCreatureCount));
            for(unsigned i=0;i<count;++i){
                const uint32_t a=kCharCreatures+i*kCharCreatureSize;
                if(!ram.ok(a,0x1e8u))continue;
                const auto state=ram.u32(a+0x9cu);
                if((state!=1&&state!=8)||!(ram.f32(a+0x1e4u)>0.f))continue;
                // EN_CR_POS starts at +0x2c, eight bytes before EN_PL_POS.
                const float dx=ram.f32(a+0x2cu)-feet[0], dz=ram.f32(a+0x34u)-feet[2];
                const float r=dx*dx+dz*dz;
                if(r>.001f&&r<best){best=r;h.hit_from=hero::unit({dx,0,dz});}
            }
            h.hit_time=h.time;
        }
        gdl::spfx::Category category;
        gdl::spfx::action_weight(player.action,&category);
        const bool casting=category==gdl::spfx::Category::kMagic||
            (category==gdl::spfx::Category::kShot&&(h.asset->glow>0||h.spell_node));
        if(casting&&h.last_action!=player.action)h.cast_time=h.time;
        h.health=player.health;h.hit_damage=player.hit_damage;h.last_action=player.action;
        h.rage=std::clamp(player.rage*.01f,0.f,1.f);
        h.invulnerable=(player.flags_f8&0x100000u)?2:(player.flags_f8&0x10000u)?1:0;
        h.battle=casting||category==gdl::spfx::Category::kTurbo||category==gdl::spfx::Category::kCombo;
    }

    void hero_light_bind(const HeroInstance& h,const ViewState& v,DrawCB& cb){
        using hero::Vec;
        // Fitted draws never use the procedural slime card. Reuse that
        // constant storage without growing the 768-byte draw stride.
        auto& p=cb.slime;
        std::memset(p,0,sizeof(p));
        const unsigned slot=unsigned(&h-heroes.data());
        auto& view=hero_views[exposure_key];
        auto& s=view.samples[slot];
        if(!opt.character_lighting||s.height<=0||s.root!=h.root)return;
        // The fitted shader owns directional damage response. Retain any
        // unrelated flags in the upper bytes of the arcade effect word.
        if(h.hit_time>=0&&h.time-h.hit_time<.18f)cb.rtpad[1]&=~255u;
        const auto& a=*h.asset;
        const auto& points=h.shown().solved;
        float top=h.baseY;
        for(unsigned i=0;i<points.size();i+=97)
            if(!hero_held_vertex(a,i))top=std::max(top,hero_point(h,i).y);
        const float height=std::clamp(top-h.baseY,.7f*s.height,2.1f*s.height);
        s.height=height;
        const float mid[]={s.feet[0],s.feet[1]+height*.5f,s.feet[2]};
        mat_xform(v.view_matrix,mid,s.chest);
        const auto* vm=hero_view(h);
        const bool eyes=vm!=nullptr;          // his body is behind the lens: the meter reads the place ahead (scene_viewmodel.inl)
        if(eyes)hero_view_meter(v,s.chest,s.height);
        if(!(s.chest[2]>std::max(.001f,v.near_z))){s.height=0;return;}
        const float span=height*v.yscale/s.chest[2];
        const bool quiet=spfx.reduced_motion||!spfx.flash;
        constexpr Vec primary[]={{1,.47f,.075f},{.055f,.34f,1},{1,.055f,.036f},{.025f,.83f,.27f}};
        constexpr Vec secondary[]={{1,.83f,.47f},{.42f,.88f,1},{1,.41f,.14f},{.38f,1,.76f}};
        auto put=[](float* row,Vec c,float w){row[0]=c.x;row[1]=c.y;row[2]=c.z;row[3]=w;};
        const Vec team=primary[h.colour];
        const float time=quiet?0.f:h.time;
        const float pulse=!quiet&&h.rage>=.999f?.09f*std::sin(time*3.6f):0.f;
        p[0][0]=1.f;p[0][1]=std::clamp((89.f-span)/59.f,0.f,1.f);
        p[0][2]=s.weight<1.f?1.f:0.f;p[0][3]=float(exposure_key*hero_rows);
        if(p[0][2]>0)set_graphics_root_descriptor_table(4,kSrvHeroMeter+view.read);
        p[1][0]=float(slot*hero_tile);p[1][1]=h.rage+pulse;p[1][2]=time;
        unsigned busy=0;
        for(const auto& other:heroes)if(other.ready&&other.battle)++busy;
        p[1][3]=std::min(1.f,.32f*busy+(h.battle?.38f:0.f));
        const Vec from=h.hit_from;
        const auto& m=v.view_matrix;
        Vec impact{m[0]*from.x+m[6]*from.z,m[1]*from.x+m[7]*from.z,m[2]*from.x+m[8]*from.z};
        if(hero::length(impact)<.1f)impact={-.65f,.55f,-.5f};
        put(p[2],impact,quiet||h.hit_time<0?0.f:std::clamp(1.f-(h.time-h.hit_time)/.18f,0.f,1.f));
        if(eyes){
            // Viewmodel shading position P is in isotropic eye space (p * kViewScale); bind palm/tip directly in that space.
            const auto pt=(h.spell_node||h.focus_time<0)?vm->out.palm:vm->out.tip;
            p[3][0]=pt.x*kViewScale;p[3][1]=pt.y*kViewScale;p[3][2]=pt.z*kViewScale;
        }else{
            Vec focus=h.spell_node?hero_magic(h):hero_focus(h);
            if(!h.spell_node&&h.focus_time<0)focus={mid[0],mid[1]+height*.26f,mid[2]};
            const float xyz[]={focus.x,focus.y,focus.z};
            mat_xform(m,xyz,p[3]);
        }
        p[3][3]=h.cast_time<0?0.f:std::clamp(1.f-(h.time-h.cast_time)/.52f,0.f,1.f)*(quiet?.28f:1.f);
        put(p[4],a.glow>0?hero_magic_colour(h.cls,h.colour):secondary[h.colour],float(h.invulnerable));
        mat_xform(m,s.feet,p[5]);p[5][3]=height;
        put(p[6],team,0);put(p[7],secondary[h.colour],0);
        const Vec spill=hero::mix(team,secondary[h.colour],.32f);
        s.colour[0]=spill.x;s.colour[1]=spill.y;s.colour[2]=spill.z;
        s.power=1.f+.32f*h.rage+.35f*p[3][3];
        if(eyes){hero_view_place(p[5]);s.power=0;}      // no air to light around him
    }

    void hero_light_finish(const FrameCB& fc,const D3D12_VIEWPORT& vp,
                           const D3D12_CPU_DESCRIPTOR_HANDLE* targets,const D3D12_CPU_DESCRIPTOR_HANDLE& dsv){
        if(!opt.character_lighting)return;
        namespace post=gdl::spfx::post;
        auto& g=portrait_gpu;
        auto& view=hero_views[exposure_key];
        struct Data {post::PreludeCB base;float p[59][4];} cb{};
        static_assert(sizeof(Data)==post::kCbBytes);
        unsigned mask=0;
        for(unsigned i=0;i<4;++i){
            auto& s=view.samples[i];
            if(!heroes[i].drawn||s.height<=0){s.root=0;continue;}
            mask|=1u<<i;
            auto* rows=&cb.p[4*i];
            std::copy_n(s.chest,3,rows[0]);rows[0][3]=s.height;
            std::copy_n(s.colour,3,rows[1]);rows[1][3]=s.power;
            std::copy_n(s.chest,3,rows[2]);
            for(int k=0;k<3;++k)rows[2][k]-=.5f*s.height*fc.world_y[k];
            rows[2][3]=s.weight;
            // The light pass draws all four heroes together. Give each stage
            // light the same horizontal limits as its model.
            if(hero_stage_wish.keep){
                const auto pane=hero_stage_pane(i);
                rows[3][0]=float(pane.left);rows[3][1]=float(pane.right);
            }
        }
        if(!mask)return;
        std::copy_n(fc.world_y,3,cb.p[16]);
        const unsigned y=exposure_key*hero_rows;
        cb.p[16][3]=float(y);
        auto& c=cb.base;
        std::copy_n(fc.viewp,4,c.vproj);std::copy_n(fc.screen,3,c.scr);c.scr[3]=fc.jit[2];
        c.tgt[0]=fc.rt[0];c.tgt[1]=fc.rt[1];c.tgt[2]=1.f/fc.rt[0];c.tgt[3]=1.f/fc.rt[1];
        c.tm[0]=fc.jit[0];c.tm[1]=fc.jit[1];
        const auto sc=scissor_cur;
        c.win[0]=float(sc.left);c.win[1]=float(sc.top);c.win[2]=float(sc.right);c.win[3]=float(sc.bottom);
        if(sc.right<=sc.left||sc.bottom<=sc.top)return;
        const auto offset=ctx_index*post::kCbBytes;
        std::memcpy(g.mapped+offset,&cb,sizeof cb);
        const unsigned next=1-view.read;
        const auto read=D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
        const auto target=D3D12_RESOURCE_STATE_RENDER_TARGET;
        D3D12_RESOURCE_BARRIER barriers[]={transition(colour.get(),target,read),transition(g.atlas[next].get(),read,target),
                                            transition(depth.get(),D3D12_RESOURCE_STATE_DEPTH_WRITE,read)};
        cmd->OMSetRenderTargets(0,nullptr,FALSE,nullptr);
        cmd->ResourceBarrier(3,barriers);
        cmd->SetGraphicsRootSignature(g.root.get());
        cmd->SetGraphicsRootConstantBufferView(0,g.constants->GetGPUVirtualAddress()+offset);
        cmd->SetGraphicsRootDescriptorTable(1,srv_gpu(kSrvDepth));
        cmd->SetGraphicsRootDescriptorTable(2,srv_gpu(kSrvHeroMeter+2));
        cmd->SetGraphicsRootDescriptorTable(3,srv_gpu(kSrvHeroMeter+view.read));
        cmd->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        const D3D12_VIEWPORT tile{0,float(y),float(4*hero_tile),float(hero_rows),0,1};
        const D3D12_RECT area{0,LONG(y),LONG(4*hero_tile),LONG(y+hero_rows)};
        cmd->RSSetViewports(1,&tile);cmd->RSSetScissorRects(1,&area);
        const auto atlas=rtv(kRtvHeroMeter+next);
        cmd->OMSetRenderTargets(1,&atlas,FALSE,nullptr);
        cmd->SetPipelineState(g.meter.get());
        cmd->DrawInstanced(3,1,0,0);
        view.read=next;
        for(auto& bar:barriers)std::swap(bar.Transition.StateBefore,bar.Transition.StateAfter);
        cmd->OMSetRenderTargets(0,nullptr,FALSE,nullptr);
        cmd->ResourceBarrier(2,barriers);
        cmd->RSSetViewports(1,&vp);cmd->RSSetScissorRects(1,&sc);
        cmd->SetGraphicsRootDescriptorTable(2,srv_gpu(kSrvWhite));
        cmd->SetGraphicsRootDescriptorTable(3,srv_gpu(kSrvHeroMeter+next));
        cmd->OMSetRenderTargets(1,targets,FALSE,nullptr);
        cmd->SetPipelineState(g.air.get());
        cmd->DrawInstanced(6,4,0,0);
        cmd->ResourceBarrier(1,&barriers[2]);
        fx_restore_main(targets,dsv);
    }
