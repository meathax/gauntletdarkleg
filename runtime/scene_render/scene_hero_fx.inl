// Included inside SceneRenderer::Impl. These are light accents on the fitted
// models. World-space smoke and shed embers still use the shared GPU budget.
static hero::Vec hero_magic_colour(unsigned cls,unsigned dye){
    static constexpr hero::Vec element[]={{1,.57f,.067f},{.095f,.54f,1},{1,.085f,.028f},{.03f,1,.38f}};
    switch(cls){
    case 2:  return element[dye];
    case 6:  return {.073f,1,.46f};   // emerald
    case 7:  return {.29f,1,.61f};    // cold witch fire
    case 10: return {.18f,.62f,1};    // moonstone
    case 14: return {.38f,1,.084f};   // venom
    case 15: return {1,.31f,.048f};   // cinder
    default: return {1,1,1};
    }
}

void hero_sparks(const ViewState& v,float wide_dx){
    hero_view_trails(v,wide_dx);                    // behind the blade of the first person (scene_viewmodel.inl)
    using hero::Vec;
    enum Profile { Mist, Star, Seal, Fleck, Orb, Moon, Filament };
    // At most two foci per player. Accumulate only the visible cards and
    // submit all four players together, after opaque surfaces and RT.
    struct Spark {float x,y,inv,r,angle,gain; Vec colour; Profile shape;};
    std::array<Spark,160> cards;
    unsigned count=0;
    auto add=[&](Vec center,float radius,Vec colour,float gain,Profile shape,float angle=0.f){
        if(gain<.003f||count==cards.size())return;
        float p[]={center.x,center.y,center.z},q[3];
        mat_xform(v.view_matrix,p,q);
        if(!(q[2]>std::max(.001f,v.near_z)))return;
        float inv=1.f/q[2];
        float x=q[0]*inv*v.xscale+v.xcenter+wide_dx,y=q[1]*inv*v.yscale+v.ycenter;
        float r=radius*inv*v.xscale;
        if(!(r>.08f)||x+r<0||x-r>512+2*wide_dx||y+r<0||y-r>384)return;
        // Fade subpixel points rather than letting their brightness snap.
        gain*=std::min(1.f,r*.94f);
        cards[count++]={x,y,inv,std::max(.85f,r),angle,gain,colour,shape};
    };
    const bool quiet=spfx.reduced_motion||!spfx.flash;
    const bool rich=(opt.particle_quality>=2||opt.gpu_fx>=2)&&adaptive_scale_>.75f;
    unsigned pane_start[4];
    for(unsigned slot=0;slot<heroes.size();++slot){
        pane_start[slot]=count;
        const auto& h=heroes[slot];
        if(!h.ready||!h.drawn)continue;
        const auto& a=*h.asset;
        const auto* view=hero_view(h);
        const float scale=view?view->unit:h.shown().scale*(h.arm_mask?std::hypot(h.arm_view[0],h.arm_view[3],h.arm_view[6]):1.f);
        const float offset_scale=view?view->offset_unit:scale;
        auto anchor_at=[&](Vec p){
            if(view||!h.arm_mask)return p;
            return transform(v.cam_matrix,transform(h.arm_view,p));
        };
        if(!(scale>0))continue;
        const float phase=1.618f*h.colour+.773f*h.cls;
        const float t=quiet?phase:h.time+phase;
        const float speed=hero::length(h.drift);
        const Vec colour=hero_magic_colour(h.cls,h.colour);
        auto cast=[&](Vec anchor,bool palm){
            const bool lunar=h.cls==10,venom=h.cls==14;
            const bool frost=h.cls==2&&h.colour==1;
            const bool ember=h.cls==15||(h.cls==2&&h.colour==2);
            const bool jade=h.cls==2&&h.colour==3;
            const float radius=palm?.49f:lunar?.67f:h.cls==2?.62f:h.cls==15?.35f:.48f;
            const float size=radius*scale;
            const float reach=radius*offset_scale;
            const float beat=quiet?0.f:std::sin(3.6f*t+std::sin(5.1f*t));
            // Offset only the front sheen. The wider halo is depth-tested
            // at the gemstone, so it can't shine through the player's torso.
            Vec eye=hero::unit(Vec{v.cam_matrix[9],v.cam_matrix[10],v.cam_matrix[11]}-anchor);
            const bool book=palm&&lunar;
            const bool conjured=view&&(book||(palm&&h.cls==2)||h.cls==6);
            if(conjured){
                // The motif stays attached to the physical focus, at its
                // actual depth. Keep reduced-motion casts steady and compact.
                float span=size*(book?.87f:palm?.81f:1.27f);
                add(anchor,span*1.18f,colour,(palm?.23f:.38f)+.04f*beat,Mist);
                if(palm)add(anchor,span,colour,book?.81f:.64f,book?Moon:Orb,book?0.f:t*.62f);
                if(opt.particles&&!quiet){
                    add(anchor,span,colour,.70f,Filament,t*(palm?.55f:-.68f));
                    if(!palm)add(anchor,span*.89f,colour,.57f,Filament,t*.71f+1.57f);
                }
            }
            if(!conjured)add(anchor,size*1.30f,colour,(palm?.49f:.31f)+.047f*beat,Mist);
            auto front=anchor+eye*(reach*(book?0.f:palm?.215f:.32f));
            if(!conjured||!palm)add(front,size*.54f,colour,book?1.f:.19f,Mist);
            if(!opt.particles||quiet)return;
            if(!conjured&&(lunar||h.cls==6||(palm&&h.colour==0)))
                add(anchor,size*.93f,colour,book?1.24f:.64f,Seal,t*(book?-.61f:.48f));
            float pulse=.5f+.5f*std::cos(t*4.2f);
            if(!conjured||!palm)add(front,size*(.36f+.16f*pulse),colour,.18f+.49f*pulse*pulse,Star,t*.36f);
            // Opposed paths for the snakes, a rising ember spiral on the
            // bone wand, a lunar orbit and a drifting shower on the palm.
            unsigned n=rich?(palm?12:9):(palm?7:5);
            for(unsigned j=0;j<n;++j){
                float seed=2.39996f*j;
                float age=t*(.68f+.113f*(j%4))+j*.618034f;
                age-=std::floor(age);
                float fade=4.f*age*(1-age);
                float theta=venom?age*7.8f+(j%2)*3.141593f+t:
                    seed+t*(lunar?1.78f:h.cls==7?-3.46f:2.53f);
                float orbit=venom?.34f:lunar?.64f:ember?.12f+age*.39f:.28f+.39f*age;
                float rise=lunar?.55f*std::sin(theta)+.13f*std::cos(seed):
                    (palm?-.23f:-.43f)+age*(ember?1.63f:1.34f);
                if(frost){
                    // Outward ice crystals break away in six directions.
                    theta=j*1.04719755f-t*.81f;
                    orbit=.24f+.56f*age;
                    rise=.18f+.42f*std::sin(theta*2.f+seed)*age;
                }else if(jade){
                    // Two winding streams tighten towards their apex.
                    theta=t*2.1f+(j%2)*3.141593f+age*5.3f;
                    orbit=.61f-.39f*age;
                }
                Vec offset{orbit*std::cos(theta),rise,orbit*std::sin(theta)};
                Vec p=anchor+offset*reach;
                if(!palm)p-=h.drift*(age*age*.52f*offset_scale);
                float twinkle=.5f+.5f*std::sin(t*8.2f+seed*3);
                float width=(j%3==0?.24f:.125f)*(.65f+.55f*twinkle);
                if(conjured)width*=1.26f;
                add(p,size*width,colour,fade*fade*(.47f+twinkle),j%3==0||frost?Star:Fleck,theta*.47f);
            }
        };
        if(h.spell_node)cast(anchor_at(hero_magic(h)),true);
        if(a.fuse&&(h.present&(1ull<<a.held))){
            const Vec p=anchor_at(hero_fuse(h)),cinder{1,.36f,.054f};
            const float lit=view?view->out.lit:1.f;         // in first person the hands light it and wait
            add(p,.185f*scale,cinder,.46f*lit,Mist);
            if(opt.particles&&!quiet)
                add(p,.092f*scale,cinder,(.68f+.22f*std::sin(t*11.f))*lit,Star,t*1.7f);
        }
        if(h.focus_time<0||(view&&!view->out.show[viewmodel::kGroupMain]))continue;     // thrown: nothing there that could glint
        const Vec focus=anchor_at(hero_focus(h));
        if(a.glow>0){cast(focus,false);continue;}
        if(view&&h.cls==8)continue; // plain steel axe, no red accent
        if(!opt.particles||quiet)continue;
        // Non-casters get brief material highlights, never a persistent orb.
        // Distinguish hide and heavy iron from polished and enchanted edges.
        static constexpr Vec edge[]={
            {1,.53f,.19f},{.62f,.83f,1},{},{.26f,1,.57f},
            {1,.38f,.09f},{.69f,.81f,1},{},{},
            {1,.14f,.042f},{.44f,.82f,1},{},{1,.69f,.19f},
            {.96f,.44f,.14f},{.74f,.44f,1},{},{}
        };
        static_assert(std::size(edge)==std::size(hero_codes));
        const Vec tint=edge[h.cls];
        const float glint=std::max(0.f,std::cos(t*(1.88f+.09f*h.cls)));
        const float power=.66f*std::pow(glint,12.f)+speed;
        const float width=h.cls==3||h.cls==11?.175f:.24f;
        add(focus,width*scale,tint,power,Star,t*.46f);
        if(speed>.08f)for(int j=1;j<=3;++j){
            float f=j*.28f;
            add(focus-h.drift*(offset_scale*f),scale*width*(1-f),tint,
                (speed-.08f)*(1-f),Fleck,phase);
        }
    }
    if(!count||draw_count>=kMaxDraws)return;
    uint32_t first=0;
    auto* vv=dyn(6*count,first);
    if(!vv)return;
    constexpr float corners[6][2]={{-1,-1},{1,-1},{1,1},{-1,-1},{1,1},{-1,1}};
    for(unsigned i=0;i<count;++i){
        auto& s=cards[i];
        float c=std::cos(s.angle)*s.r,b=std::sin(s.angle)*s.r;
        float rgb[]={s.colour.x,s.colour.y,s.colour.z};
        for(auto& q:corners){
            float x=s.x+q[0]*c-q[1]*b,y=s.y+q[1]*c+q[0]*b;
            screen_vertex(*vv++,x,y,s.inv,q[0]+4.f*float(s.shape),q[1],x,y,rgb,s.gain);
        }
    }
    DrawState ds=particle_state(0,0x800000u);
    ds.depth_test=true;ds.zwrite=false;ds.blend_src=1;ds.blend_dst=4;
    DrawCB cb{};cb.flags=F_SCREEN|F_HOST_GLOW;cb.spfx[3]=-1;
    bool was=no_motion;
    no_motion=true;
    bind_vb(1);
    if(submit(ds,cb,nullptr,nullptr,false,false)){
        if(hero_stage_wish.keep){
            // Clip the glow with its weapon, including when the next pane is occupied.
            for(unsigned slot=0;slot<heroes.size();++slot){
                const unsigned end=slot+1<heroes.size()?pane_start[slot+1]:count;
                if(end==pane_start[slot])continue;
                hero_stage_scissor(slot);
                cmd->DrawInstanced(6*(end-pane_start[slot]),1,first+6*pane_start[slot],0);
            }
            cmd->RSSetScissorRects(1,&scissor_cur);
        }else cmd->DrawInstanced(6*count,1,first,0);
        stats.triangles+=2*count;
        if(hero_trace())std::fprintf(stderr,"HD hero accents %u cards\n",count);
    }
    no_motion=was;
}
