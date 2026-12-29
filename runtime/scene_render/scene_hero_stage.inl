// The character select stage (runtime/select3d): its heroes are drawn by a renderer of their own, which is told which heroes
// may be asked for next. They are loaded and put on the graphics card before the cursor reaches them, no more of them are
// kept than fits, and no solve runs inside a frame.
    struct HeroStageWish {
        std::vector<HeroChoice> wanted;             // most wanted first; those that are shown lead
        unsigned keep=0;                            // loaded heroes to hold on to, 0: not a select stage
        uint64_t clock=0;
        std::array<uint64_t,4*std::size(hero_codes)> asked{};
    } hero_stage_wish;
    // select3d draws four equal panes into a single texture. A weapon turned
    // sideways can reach the next pane, even past the border the UI crops.
    D3D12_RECT hero_stage_pane(unsigned slot)const{
        D3D12_RECT pane=scissor_cur;
        pane.left=std::max(pane.left,LONG(opt.width*slot/4));
        pane.right=std::min(pane.right,LONG(opt.width*(slot+1)/4));
        return pane;
    }
    void hero_stage_scissor(unsigned slot){
        const auto pane=hero_stage_pane(slot);
        cmd->RSSetScissorRects(1,&pane);
    }
    static constexpr unsigned kStageLoads=4;        // all four select columns can load in parallel
    bool hero_worn(const HeroAsset& a)const{
        for(const auto& h:heroes)if(h.asset==&a&&(h.root||!h.solve.idle()))return true;
        return false;
    }
    // Let go of a hero nobody wears. Earlier frames may still draw him: what they use goes with this frame's uploads.
    void hero_drop_asset(HeroAsset& a){
        auto& later=fx->pending_uploads;
        const auto drop=[&](const std::shared_ptr<PreparedTexture>& t){
            if(!t)return;
            std::erase_if(textures,[&](const Com<ID3D12Resource>& r){return r.get()==t->tex.get();});
            if(t->tex)later.push_back(std::move(t->tex));
            if(t->up)later.push_back(std::move(t->up));
        };
        for(auto& t:a.prepared)drop(t);
        if(a.model)later.push_back(std::move(a.model));
        if(a.dress){
            for(auto& t:a.dress->maps)drop(t);
            if(a.dress->buffer)later.push_back(std::move(a.dress->buffer));
            if(a.dress->upload)later.push_back(std::move(a.dress->upload));
            for(auto& g:dress_gpu){
                if(g.arm_owner==a.dress.get())g.arm_owner=nullptr;
                if(g.drape_owner==a.dress.get()){g.drape.forget();g.drape_owner=nullptr;}
            }
        }
        for(auto& g:hero_gpu)if(g.owner==&a)g.owner=nullptr;
        for(auto& h:heroes)if(h.asset==&a)h.asset=nullptr;
        a=HeroAsset{};
    }
    // Reclaim SRV descriptors before repeated class cycling exhausts the table.
    // Drains previously submitted frames so old descriptors are idle; resident
    // hero textures keep pt.installed = true and only rewrite descriptors.
    void hero_stage_reclaim_srvs(){
        wait();
        for(unsigned i=0;i<kFrameContexts;++i)
            if(&ctx[i]!=fx)retire(ctx[i].pending_uploads);
        tex_cache.clear();world_tex_ptrs.clear();hud_tex_cache.clear();hud_hd_tex_cache.clear();
        hud_alias_cache.clear();lm_cache.clear();character_maps.clear();bestiary_textures.clear();
        material_leases.clear();
        hd_movie_res={};hd_movie_tex=Tex();hd_movie_name.clear();hd_movie_frame=-1;
        if(uploading){
            for(auto& r:textures)fx->pending_uploads.push_back(std::move(r));
            textures.clear();
        }else retire(textures);
        dress_library.table=0;dress_library.strands=Tex{};dress_shadow_srv=0;
        hero_view_forget();
        for(auto& a:wardrobe){
            a.installed=false;
            for(auto& t:a.maps)t=Tex{};
            if(a.dress){a.dress->table=0;a.dress->own={};}
            if(a.view)a.view->installed=a.view->broken=false;
        }
        next_srv=kSrvFirstTexture;
        stats.textures=stats.lightmaps=stats.textures_missing=0;
        const uint8_t white[4]={255,255,255,255};
        Tex t=upload(white,1,1,0);
        if(t.valid&&!textures.empty())device->CreateShaderResourceView(textures.back().get(),nullptr,srv_cpu(kSrvWhite));
        tex_cache.emplace(0xFFFFFFFEu,t);
        for(auto& a:wardrobe)if(a.pack&&hero_worn(a))hero_install(a);
    }
    // Render thread, command list open, before the heroes of the frame are looked at.
    void hero_stage_begin(){
        auto& s=hero_stage_wish;
        if(!s.keep)return;
        if(next_srv+128u>=kSrvHeroEnd)hero_stage_reclaim_srvs();
        ++s.clock;
        const auto reading=[](const HeroAsset& a){return a.loading.valid()&&a.loading.wait_for(std::chrono::seconds(0))==std::future_status::timeout;};
        unsigned busy=0;
        for(auto& a:wardrobe)busy+=reading(a);
        bool installed=false;                       // one a frame: copying a hero to the card is a few milliseconds of its time
        for(const auto& w:s.wanted){
            if(w.cls>=std::size(hero_codes)||w.colour>3)continue;
            const unsigned k=w.cls*4+w.colour;
            s.asked[k]=s.clock;
            if(!wardrobe[k].tried){
                if(busy<kStageLoads){hero_fetch(w.cls,w.colour);++busy;}
                continue;
            }
            bool loading=false;
            if(HeroAsset* a=hero_load(w.cls,w.colour,false,loading);a&&!a->installed&&!installed)installed=hero_install(*a);
        }
        for(;;){
            unsigned count=0;
            HeroAsset* oldest=nullptr;
            for(size_t k=0;k<wardrobe.size();++k){
                auto& a=wardrobe[k];
                if(!a.pack)continue;
                ++count;
                if(s.asked[k]!=s.clock&&!hero_worn(a)&&(!oldest||s.asked[k]<s.asked[size_t(oldest-wardrobe.data())]))oldest=&a;
            }
            if(count<=s.keep||!oldest)break;
            hero_drop_asset(*oldest);
        }
    }
    // The hero of this player was left out of the last picture: his pack or the first solve of his clothes is on its way.
    bool hero_waiting(unsigned slot,unsigned cls,unsigned colour)const{
        if(!opt.character_models||slot>3||cls>=std::size(hero_codes)||colour>3)return false;
        return heroes[slot].pending||wardrobe[cls*4+colour].loading.valid();
    }
