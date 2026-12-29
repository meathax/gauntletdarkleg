// Optional private character packs. Original draws remain gameplay and ray-tracing proxies.
    static constexpr const char* hero_codes[]={"war","val","wiz","arc","dwf","kni","sor","jes",
                                               "min","fal","jac","tig","ogr","uni","med","hye"};
    static constexpr const char* hero_names[]={"Warrior","Valkyrie","Wizard","Archer","Dwarf","Knight","Sorceress","Jester",
                                               "Minotaur","Falconess","Jackal","Tigress","Ogre","Unicorn","Medusa","Hyena"};
    static constexpr const char* hero_colours[]={"yel","blu","red","gre"};
    // The arcade can hide or exchange the held model independently during a
    // cast, throw or strike. These are the attachment IDs on the starter rigs.
    static unsigned hero_attachment(unsigned cls,unsigned colour){
        static constexpr unsigned joint[]={17,25,1,26,33,30,30,29,17,25,26,26,31,30,29,31};
        return cls==3&&colour==3?20:joint[cls];
    }
    // The higher outfits of some heroes have more or fewer strips of cloth than the first one, and every joint behind them has
    // another number than the packs know (hero_joints.h). Strips the packs do not know get numbers no body has.
    struct HeroJoints { uint32_t model=~0u; const std::array<uint8_t,40>* known=nullptr; };
    std::array<HeroJoints,4> hero_joints{};
    void hero_joints_set(unsigned slot,uint32_t model,unsigned cls,unsigned colour,char level){
        for(auto& s:hero_joints)if(s.model==model)s={};
        for(const auto& t:hero::joint_tables)
            if(t.cls==cls&&t.colour==colour&&(t.levels>>(level-'0')&1))hero_joints[slot]={model,&t.joint};
    }
    uint32_t hero_part(uint32_t obj_id)const{
        const uint32_t part=obj_id&65535u;
        for(const auto& s:hero_joints)if(s.known&&s.model==(obj_id>>16))return part<s.known->size()?(*s.known)[part]:part;
        return part;
    }
#include "scene_hero_dress.inl"
#include "scene_viewmodel.inl"
    // What a loading thread makes of one pack for this renderer.
    struct HeroStage {
        std::shared_ptr<const hero::Pack> pack;
        std::array<std::shared_ptr<PreparedTexture>,3> maps;
        Com<ID3D12Resource> model;          // upload buffer: CarryFixed of every vertex, then the sorted indices
        std::array<unsigned,4> body_sizes{};
        std::shared_ptr<DressStage> dress;
        std::shared_ptr<ViewStage> view;
    };
    struct HeroAsset {
        std::shared_ptr<const hero::Pack> pack;
        const hero::Model* warrior=nullptr;             // of pack
        const hero::ensemble::Model* outfit=nullptr;
        bool tried=false,installed=false;
        unsigned failures=0;                            // loads that went wrong although the pack is there
        std::chrono::steady_clock::time_point retry{};
        uint64_t used=0;                                // hero_flushes when a hero last wore it
        std::future<HeroStage> loading;
        unsigned held=0;
        std::array<unsigned,4> body_sizes{};
        std::array<std::shared_ptr<PreparedTexture>,3> prepared;    // kept over level changes
        Com<ID3D12Resource> model;
        std::array<Tex,3> maps;
        std::shared_ptr<DressStage> dress;              // null: the look of the pack
        std::shared_ptr<ViewStage> view;                // null: a first-person camera shows the arms of the body
        float glow=0;
        unsigned focus_bone=0;
        std::array<unsigned,2> focus{};
        bool has_focus=false;
        unsigned book=0;
        unsigned fuse=0;
        uint64_t mask()const{return warrior?0x3fffaull:outfit->mask;}
        uint64_t body_mask()const{return mask()&~(1ull<<held);}
    };
    // One finished full solve (hero_physics_signal.h: they run kSolveInterval game seconds apart), as everything outside
    // the solver sees it. What is shown blends two of them, each carried to the rig of the picture by its bones.
    struct HeroMesh {
        std::vector<hero::Vec> solved;
        hero::ensemble::Rig pose{};
        float time=-1,scale=1;
        int sequence=-1;
        bool rigid=false;
        hero::Vec magic{},focus{},flow{};   // flow: how the held focus moved, for its trail
        float focus_time=-1;
        uint64_t steps=0;
        float peak_cloth=0,peak_hair=0;
        unsigned upload=0;
        double ms=0;                        // what the solve took (GDL_HERO_COST)
    };
    struct HeroInstance {
        // The solver (skin for the Warrior, fabric for the others) and mesh[ask.into] belong to the solve while one is in
        // flight (solve.idle() is false). The render thread reads only mesh[older] and mesh[newer] (-1: none).
        hero::Skin skin;
        hero::ensemble::State fabric;
        HeroMesh mesh[3];
        int older=-1,newer=-1;
        hero::SolveLanes::Job solve;
        struct Ask {                        // what the solve in flight was asked for
            hero::ensemble::Rig pose{};
            hero::Vec gust{};
            float time=0,baseY=0;
            int sequence=-1;
            bool rigid=false,item_returned=false,spell=false,item=false;
            hero::CarrySolved* out=nullptr;
            hero::VertexWorkers* team=nullptr;
            HeroAsset* asset=nullptr;
            unsigned cls=0,into=0;
        } ask;
        struct Carry {                      // the picture shown now
            float now=-1,step=0,lag=0,shape=-1;   // hero_advance
            float mix=1;                    // of older (0) and newer (1)
            bool spell=false;
            unsigned colour=~0u;
            hero::ensemble::Rig shown{},delta[2]{};
            hero::ensemble::Rig cleared{};
            float clear_lift=0.f,clear_baseY=0.f;
            uint64_t clear_arm_mask=~0ull;
            const DressStage* clear_owner=nullptr;
            bool has_cleared=false;
        } carry;
        uint64_t asked=0;                   // the joints the last solve was asked with (present of its capture)
        bool ease=false;                    // nothing is shown yet: the first solve may run in the background
        float clock=0;                      // game time of the picture, between two captures too
        hero::ensemble::Rig pose{};
        HeroAsset* asset=nullptr;
        uint32_t root=0,first=0,model=0;                // first: node of the first body joint
        unsigned cls=0,colour=0;
        bool ready=false,drawn=false;
        bool pending=false;                 // the pack is loading or the first solve runs: draw nothing, not the arcade model
        std::chrono::steady_clock::time_point pending_since{};
        uint64_t joints=0;                  // every joint of the body in `nodes` (pending)
        uint64_t swallowed=0;               // arcade parts a figure of its own takes the place of (ribbons, scarves): not drawn
        float aura[3]{};
        float health=0,hit_damage=0,hit_time=-1,cast_time=-1;
        float rage=0;
        unsigned invulnerable=0;
        bool battle=false;
        int last_action=-1;
        hero::Vec hit_from{};
        uint64_t present=0;
        uint64_t arm_mask=0;
        Mat34 arm_view{},last_arm_view{};
        float time=0,baseY=0;
        int sequence=-1;
        uint32_t spell_node=0;
        hero::Vec focus{},drift{};
        float focus_time=-1;
        std::array<uint32_t,hero::ensemble::joints> nodes{};
        bool solved()const{return newer>=0;}
        const HeroMesh& shown()const{return mesh[std::max(newer,0)];}
    };
    std::array<HeroAsset,4*std::size(hero_codes)> wardrobe{};
    std::array<HeroInstance,4> heroes{};
    hero::VertexWorkers hero_workers;
    // The graphics memory of each player's hero. A solve is written once to an upload buffer and copied to `solved`; a
    // compute pass then writes the vertices that every pass, pane and reflection of the frame draws (hero_carry.h). The
    // graphics queue runs frames in order, so one set serves all frame contexts.
    struct HeroGpu {
        struct Upload {
            Com<ID3D12Resource> buffer;
            uint8_t* data=nullptr;
            size_t capacity=0;
            uint64_t serial=0;              // hero_serial of the frame that copied it; 0: never
            bool busy=false;                // from the solve that fills it until it is copied
        };
        std::array<Upload,kFrameContexts+2> uploads;
        Com<ID3D12Resource> fixed,indices,solved[3];    // solved: as HeroInstance::mesh
        Com<ID3D12Resource> arm_indices;
        uint64_t arm_mask=0;
        std::array<unsigned,4> arm_sizes{};
        // The vertices of the picture being drawn (`now`) and, with `moved`, of the picture before it in the other
        // buffer: the motion vectors need both, or temporal upscalers mix the ground into a moving hero.
        Com<ID3D12Resource> vertices[2];
        unsigned now=0;
        bool moved=false;
        uint64_t picture=0;                 // hero_picture that `now` was last shown in
        size_t capacity=0,index_capacity=0; // vertices, indices
        const HeroAsset* owner=nullptr;
        unsigned colour=0;
    };
    HeroGpu hero_gpu[4];
    std::unique_ptr<hero::HeroCarryGpu> hero_carry_gpu;
    Com<ID3D12Resource> hero_constants;
    uint8_t* hero_constants_p=nullptr;
    bool hero_history=false;                // hero_begin
    gdl::spfx::SpfxFrameMap hero_root_cache; // per-frame node -> player slot (1..4) or miss (5) memo for hero_begin
    uint64_t hero_picture=1;                // displayed pictures; the panes of a split screen share one
    uint64_t hero_flushes=1;                // hero_forget calls, for HeroAsset::used
    uint64_t hero_serial=kFrameContexts;    // rendered frames; a buffer used kFrameContexts of them ago is idle (render() waited)
    hero::SolveLanes hero_lanes;            // last: joined before the solver state and buffers its jobs use go away
    static bool hero_trace(){return std::getenv("GDL_HERO_TRACE")!=nullptr;}
    void hero_reset(HeroInstance& h){
        hero_drop_solves(h);
        h.asked=0;
        h.root=0;h.ready=false;h.present=0;h.focus_time=h.hit_time=h.cast_time=-1;h.last_action=-1;
        h.skin.motion.time=-1;h.fabric.reset();h.carry={};
        const size_t slot=&h-heroes.data();
        hero_gpu[slot].picture=0;
        dress_gpu[slot].shadow_valid=false;
    }
    // Forget every solve of h, the one in flight too.
    void hero_drop_solves(HeroInstance& h){
        hero_lanes.cancel(h.solve);
        h.older=h.newer=-1;
        for(auto& u:hero_gpu[&h-heroes.data()].uploads)u.busy=false;
    }
    void hero_forget(){
        for(auto& h:heroes){hero_reset(h);h.ease=false;h.pending_since={};}
        // flush_caches has waited for all contexts before retiring these.
        for(auto& g:hero_gpu)g=HeroGpu{};
        hero_dress_forget();
        hero_view_forget();
        ++hero_flushes;
        for(auto& a:wardrobe){
            a.installed=false;
            for(auto& t:a.maps)t=Tex{};
            if(a.dress){a.dress->table=0;a.dress->own={};}
            if(a.view)a.view->installed=a.view->broken=false;
            // The picture and vertices of a model stay in memory for the next level. Two levels without its hero: let go.
            if(a.tried&&a.used+2<=hero_flushes&&
               (!a.loading.valid()||a.loading.wait_for(std::chrono::seconds(0))!=std::future_status::timeout))a=HeroAsset{};
        }
    }
    // The body joint nearest to the held item at rest.
    static unsigned hero_grip(const HeroAsset& a){
        const auto pivot=[&](unsigned j){return a.warrior?a.warrior->pivot[j]:a.outfit->bind_pivot[j];};
        unsigned best=a.held;
        float nearest=1.e12f;
        for(unsigned j=0;j<hero::ensemble::joints;++j)if(a.body_mask()>>j&1){
            const auto d=pivot(j)-pivot(a.held);
            if(hero::dot(d,d)<nearest){nearest=hero::dot(d,d);best=j;}
        }
        return best;
    }
    // Where the pack of a class and colour is.
    static std::filesystem::path hero_path(unsigned cls,unsigned colour){
        auto file=std::string(hero_colours[colour])+".gdh";
        if(cls==0&&colour==2)file="Warrior.gdh";
        std::filesystem::path folder=gdl::textures::program_folder();
        std::filesystem::path heroes_dir=gdl::packs::asset_folder(folder,"heroes");
        std::filesystem::path path=heroes_dir/hero_names[cls]/file;
        std::error_code ec;
        if(auto root=gdl::env_path("GDL_HERO_DIR");!root.empty()){
            path=root/hero_names[cls]/file;
            if(cls==0&&!std::filesystem::is_regular_file(path,ec))path=root/file;
        }else if(!std::filesystem::is_regular_file(path,ec)){
            auto legacy=heroes_dir/file;
            // READY sits under the checkout, while the candidate and
            // offline scene tools sit one level deeper under build/.
            auto project=folder.parent_path();
            if(project.filename()=="build")project=project.parent_path();
            path=(cls==0&&std::filesystem::is_regular_file(legacy,ec))?legacy:
                 project/"art-local"/"characters"/hero_names[cls]/file;
        }
        return path;
    }
    // Any thread: read and bake the pack, prepare its textures and fill the upload buffer of its vertices and indices.
    HeroStage hero_stage(const std::filesystem::path& path,unsigned cls,unsigned colour){
        HeroStage out;
        out.pack=hero::PackStore::shared().get(path,cls,colour,hero_attachment(cls,colour));
        if(!out.pack)return out;
        const auto& a=*out.pack;
        for(unsigned i=0;i<(a.warrior?3u:1u);++i){
            const auto& src=a.warrior?a.warrior->textures[i]:a.outfit->atlas;
            out.maps[i]=prepare(src.rgba.data(),src.w,src.h,0);
        }
        out.model=hero_model_upload(a,colour,out.body_sizes);
        out.dress=hero_dress_stage(path,a,cls);
        out.view=hero_view_stage(path,cls,colour,out.dress.get());
        return out;
    }
    // The asset of a class and colour, its loading started. Render thread (and the constructor).
    HeroAsset& hero_fetch(unsigned cls,unsigned colour){
        auto& a=wardrobe[cls*4+colour];
        a.used=hero_flushes;
        if(a.tried){
            // A pack that is there but could not be read (a file held by another program, no memory at that moment).
            if(a.warrior||a.outfit||a.loading.valid()||!a.failures||a.failures>5||std::chrono::steady_clock::now()<a.retry)return a;
        }
        a.tried=true;
        auto load=[this,path=hero_path(cls,colour),cls,colour]{return hero_stage(path,cls,colour);};
        try{a.loading=std::async(std::launch::async,[load]{gdl::perf::name_thread("hero_animation");return load();});}
        catch(const std::system_error&){a.loading=std::async(std::launch::deferred,load);}
        return a;
    }
    // Null without a usable pack, and while it loads (`loading`) unless `wait`.
    HeroAsset* hero_load(unsigned cls,unsigned colour,bool wait,bool& loading){
        auto& a=hero_fetch(cls,colour);
        const auto failed=[&]{++a.failures;a.retry=std::chrono::steady_clock::now()+std::chrono::seconds(2);};
        if(a.loading.valid()){
            if(!wait&&a.loading.wait_for(std::chrono::seconds(0))==std::future_status::timeout){loading=true;return nullptr;}
            try{
                HeroStage stage=a.loading.get();
                if(stage.pack){
                    const auto& p=*stage.pack;
                    a.warrior=p.warrior.get();a.outfit=p.outfit.get();
                    a.held=p.held;a.glow=p.glow;a.focus_bone=p.focus_bone;a.focus=p.focus;a.has_focus=p.has_focus;
                    a.book=p.book;a.fuse=p.fuse;
                    a.body_sizes=stage.body_sizes;a.prepared=std::move(stage.maps);a.model=std::move(stage.model);
                    a.pack=std::move(stage.pack);a.dress=std::move(stage.dress);a.view=std::move(stage.view);
                    a.failures=0;
                }else{
                    std::error_code ec;
                    if(std::filesystem::is_regular_file(hero_path(cls,colour),ec))failed();
                    if(hero_trace())std::fprintf(stderr,"Hero pack unavailable: %s\n",hero_path(cls,colour).string().c_str());
                }
            }catch(const std::exception& e){
                failed();
                std::fprintf(stderr,"scene renderer: hero model %s %s could not be loaded (%s)\n",hero_names[cls],hero_colours[colour],e.what());
            }
        }
        if(cls==0&&!a.warrior&&colour!=2)return hero_load(0,2,wait,loading);
        return a.warrior||a.outfit?&a:nullptr;
    }
    // A renderer made for changed options: the heroes of the last one are ready with it. Its construction is off the
    // render thread and nothing of theirs is read from disk again.
    void hero_warm(){
        if(hero_async_mode()!=1||!tsrc||opt.exact565||!opt.three_d||!opt.character_models)return;
        for(auto key:hero::PackStore::shared().recent())hero_fetch(key.cls,key.colour);
        for(auto& a:wardrobe)if(a.loading.valid())a.loading.wait();
    }
    void hero_close(){                      // before the members a loading thread uses go away
        for(auto& a:wardrobe)if(a.loading.valid())a.loading.wait();
    }
    static bool hero_held_vertex(const HeroAsset& a,unsigned i){
        return a.pack->held_vertex(i);
    }
    void hero_replace(Com<ID3D12Resource>& r,uint64_t bytes,D3D12_RESOURCE_FLAGS flags,const char* what){
        if(r)fx->pending_uploads.push_back(std::move(r));   // earlier frames may still read it
        auto d=buffer_desc(bytes);
        d.Flags=flags;
        r=committed(d,D3D12_HEAP_TYPE_DEFAULT,D3D12_RESOURCE_STATE_COMMON,nullptr,what);
    }
    // Any thread: an upload buffer with everything of a model that does not change with its pose.
    Com<ID3D12Resource> hero_model_upload(const hero::Pack& a,unsigned colour,std::array<unsigned,4>& body_sizes){
        const size_t count=a.size();
        std::vector<hero::CarryFixed> fixed(count);
        for(size_t i=0;i<count;++i){
            auto& v=fixed[i];
            v={};
            float w[4]{1,0,0,0};
            if(a.warrior){
                const auto& pt=a.warrior->points[i];
                std::copy_n(pt.bone,4,v.bone);
                std::copy_n(pt.weight,4,w);
                v.uv[0]=pt.u;v.uv[1]=pt.v;v.uv2[0]=pt.tint.x;v.uv2[1]=pt.tint.y;
                const bool ivory=colour==0&&(pt.flags&1280u)==1280u;
                v.shade=pt.tint.z+((pt.flags&255)==4?20.f:ivory?12.f:(pt.flags&256u)?4.0f:(pt.flags&512u)?8.0f:0.0f);
            }else{
                const auto& pt=a.outfit->vertices[i];
                const auto& s=a.outfit->skin[i];
                v.bone[0]=s.bone;v.bone[1]=uint8_t(pt.second); // rigid CPU skin records reuse this byte for run length
                w[1]=s.kind&&s.blend>0?s.blend:0.f;
                v.uv[0]=pt.u;v.uv[1]=pt.v;v.uv2[0]=pt.colour.x;v.uv2[1]=pt.colour.y;
                // Four units per surface type leave room for highlights in the blue tint.
                constexpr float surface[]={0.f,8.f,16.f,20.f,24.f,28.f};
                v.shade=pt.colour.z+surface[pt.metal];
                if(!a.outfit->spell.empty()&&pt.bone==19&&pt.metal==2)v.flags|=hero::HeroCarryGpu::kPalmLight;
            }
            for(int k=0;k<3;++k)v.weight[k]=uint16_t(std::clamp(w[k+1],0.f,1.f)*65535.f+.5f);
            // Five low bits carry the original surface and tint. Unpack in
            // the vertex shader before interpolating the ambient term.
            if(!a.cavity.empty())v.shade+=32.f*a.cavity[i];
        }
        if(a.outfit)for(unsigned i:a.outfit->spell)fixed[i].flags|=hero::HeroCarryGpu::kSpellQuad;
        // Store the optional triangles last in each material pass. Their visibility
        // then changes the draw length without rebuilding any buffers or poses.
        const auto& indices=a.indices();
        std::vector<uint32_t> sorted(indices.size());
        unsigned begin=0;
        for(unsigned pass=0;pass<(a.warrior?4u:1u);++pass){
            unsigned end=begin+(a.warrior?a.warrior->sizes[pass]:unsigned(indices.size()));
            unsigned front=begin,back=end;
            for(unsigned j=begin;j<end;j+=3){
                const bool item=a.held_vertex(indices[j])&&a.held_vertex(indices[j+1])&&a.held_vertex(indices[j+2]);
                unsigned dst=item?(back-=3):front;
                if(!item)front+=3;
                std::copy_n(indices.data()+j,3,sorted.data()+dst);
            }
            body_sizes[pass]=front-begin;
            begin=end;
        }
        const size_t fixed_bytes=count*sizeof(hero::CarryFixed),index_bytes=sorted.size()*sizeof(uint32_t);
        Com<ID3D12Resource> upload;
        uint8_t* data=map_buffer(upload,fixed_bytes+index_bytes,"hero model upload");
        std::memcpy(data,fixed.data(),fixed_bytes);
        std::memcpy(data+fixed_bytes,sorted.data(),index_bytes);
        return upload;
    }
    void hero_model_buffers(HeroInstance& h,HeroGpu& g){
        HeroAsset& a=*h.asset;
        if(g.owner==&a&&g.colour==h.colour)return;
        g.arm_mask=0;
        g.moved=false;
        const size_t count=a.pack->size(),index_count=a.pack->indices().size();
        if(count>g.capacity){
            hero_replace(g.fixed,count*sizeof(hero::CarryFixed),D3D12_RESOURCE_FLAG_NONE,"hero model");
            for(auto& r:g.solved)hero_replace(r,count*sizeof(hero::CarrySolved),D3D12_RESOURCE_FLAG_NONE,"hero solve");
            for(auto& r:g.vertices)hero_replace(r,count*sizeof(Vertex),D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS,"hero vertices");
            g.capacity=count;
        }
        if(index_count>g.index_capacity){
            hero_replace(g.indices,index_count*sizeof(uint32_t),D3D12_RESOURCE_FLAG_NONE,"hero indices");
            g.index_capacity=index_count;
        }
        // The asset keeps its buffer: the next level copies from it again. Only a yellow Warrior in the red pack (no pack
        // of his own) marks his vertices differently.
        Com<ID3D12Resource> own;
        if(a.warrior&&h.colour==0&& &a!=&wardrobe[0]){
            std::array<unsigned,4> sizes{};
            own=hero_model_upload(*a.pack,h.colour,sizes);
        }
        ID3D12Resource* upload=own?own.get():a.model.get();
        const size_t fixed_bytes=count*sizeof(hero::CarryFixed),index_bytes=index_count*sizeof(uint32_t);
        // Buffers decay to COMMON between submissions and are promoted by their first use, so only the changes within
        // this command list need a barrier.
        cmd->CopyBufferRegion(g.fixed.get(),0,upload,0,fixed_bytes);
        cmd->CopyBufferRegion(g.indices.get(),0,upload,fixed_bytes,index_bytes);
        const D3D12_RESOURCE_BARRIER ready[]={
            transition(g.fixed.get(),D3D12_RESOURCE_STATE_COPY_DEST,D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE),
            transition(g.indices.get(),D3D12_RESOURCE_STATE_COPY_DEST,D3D12_RESOURCE_STATE_INDEX_BUFFER)};
        cmd->ResourceBarrier(2,ready);
        if(own)fx->pending_uploads.push_back(std::move(own));
        g.owner=&a;g.colour=h.colour;
    }
    void hero_carry_init(){                 // with the renderer's other pipelines (scene_pipeline_init.inl)
        if(tsrc&&!opt.exact565&&opt.three_d&&opt.character_models)
            hero_carry_gpu=std::make_unique<hero::HeroCarryGpu>(device.get(),opt.shader_cache_dir),hero_dress_init();
    }
    bool hero_install(HeroAsset& a){
        if(!hero_carry_gpu||!hero_carry_gpu->ok())return false;
        if(a.installed)return true;
        unsigned maps=a.warrior?3u:1u;
        if(next_srv+maps>kSrvHeroEnd)return false;
        for(unsigned i=0;i<maps;++i){
            if(a.maps[i].valid)continue; // Kept from an attempt that failed on a later map.
            a.maps[i]=install(*a.prepared[i],0,kSrvHeroEnd);
            if(!a.maps[i].valid)return false;
        }
        if(a.dress&&!hero_dress_install(*a.dress))a.dress.reset();     // no room or no pipeline: the look of the pack
        a.installed=true;
        return true;
    }

    // Complete a rig whose body joints are not all drawn: from the captured joints of the body, else from where a joint was
    // against the others in `before` (the last picture of this body, or null), else from the nearest joint. Joints that the
    // game culls but does not hide count as present. The fitted model is one mesh, so it never depends on single joints.
    void hero_complete(const HeroAsset& a,const SceneFrame& f,unsigned slot,uint32_t model,uint64_t& mask,
                       hero::ensemble::Rig& pose,const hero::ensemble::Rig* before,uint32_t* nodes=nullptr){
        const uint64_t drawn=mask&a.body_mask();
        if(!drawn||drawn==a.body_mask())return;
        uint64_t have=mask;
        for(const auto& part:f.hero_rig){
            const unsigned j=hero_part(part.obj_id);
            if(part.slot!=slot||(part.obj_id>>16)!=model||j>=hero::ensemble::joints||!(a.body_mask()&(1ull<<j))||(have&(1ull<<j)))continue;
            const auto m=hero::compose(part.world,a.warrior?a.warrior->inverse[j]:a.outfit->inverse[j]);
            if(!std::all_of(m.begin(),m.end(),[](float x){return std::isfinite(x);}))continue;
            pose[j]=m;have|=1ull<<j;
            if(!part.hidden)mask|=1ull<<j;
            if(nodes)nodes[j]=part.node;
        }
        const auto pivot=[&](unsigned j){return a.warrior?a.warrior->pivot[j]:a.outfit->bind_pivot[j];};
        const uint64_t known=have&a.body_mask();
        for(unsigned j=0;j<hero::ensemble::joints;++j)if((a.body_mask()&~known)>>j&1){
            unsigned close=0;
            float best=1.e12f;
            for(unsigned k=0;k<hero::ensemble::joints;++k)if(known>>k&1){
                const auto d=pivot(k)-pivot(j);
                if(hero::dot(d,d)<best){best=hero::dot(d,d);close=k;}
            }
            auto m=before?hero::compose(pose[close],hero::compose(hero_inverse((*before)[close]),(*before)[j])):pose[close];
            if(!std::all_of(m.begin(),m.end(),[](float x){return std::isfinite(x);}))m=pose[close];
            pose[j]=m;
        }
    }

    // Use this pane's previous frame. Other panes draw this hero in full.
    void hero_begin(const GuestRam& ram,const SceneFrame& f,const SceneFrame* prev){
        hero_history=prev!=nullptr;
        hero_cost_report();
        HeroTimer timer(hero_cost_now);
        hero_light_begin(f);
        for(auto& h:heroes)h.ready=h.drawn=h.pending=false;
        const bool wait=hero_async_mode()!=1;   // repeatable pictures: a pack is there in the first one
        if(!tsrc||opt.exact565||!opt.three_d||!opt.character_models)return;
        hero_stage_begin();
        struct SlotScan {
            bool active=false,known=false,loading=false,done=false,spell_seen=false;
            uint32_t address=0,root=0,cls=0,model=~0u,spell_want=0;
            uint64_t mask=0,joints=0,swallowed=0;
            hero::ensemble::Rig before{};
            HeroAsset* asset=nullptr;
        } scan[4];
        bool any_active=false;
        hero_root_cache.clear();
        for(unsigned slot=0;slot<4;++slot){
            auto& h=heroes[slot];
            h.arm_mask=0;
            if(bestiary_bodies[slot])continue;
            const uint32_t address=kCharPlayerBase+slot*kCharPlayerSize;
            const uint32_t playing=ram.u32(address+0xc8),root=ram.u32(address+12),cls=ram.u32(address+8);
            // Any player with a body: the dying and the dead too. On the character select screen only chosen heroes matter,
            // so that their packs are ready when the level starts.
            const bool selecting=playing>=2&&playing<=5;
            if(selecting&&playing==5&&cls<std::size(hero_codes)&&!wait)hero_fetch(cls,slot);
            if(!root||cls>=std::size(hero_codes)||!playing||playing>11||(selecting&&f.state.game_state==0x400Au)){
                hero_reset(h);h.ease=false;h.pending_since={};continue;
            }
            SlotScan& s=scan[slot];
            s.active=true;s.address=address;s.root=root;s.cls=cls;
            s.known=h.root==root&&h.cls==cls&&h.asset;
            s.before=h.pose;
            if(cls==2||cls==10)s.spell_want=ram.u32(address+0x630);
            hero_root_cache.emplace(root,static_cast<uint16_t>(slot+1u));
            any_active=true;
        }
        if(any_active){
            // Single pass over f.objects + f.water_world for all 4 heroes using node->slot parent memoization.
            const auto hidden=f.water_world.get();
            const size_t count=f.objects.size()+(hidden?hidden->size():0);
            for(size_t i=0;i<count;++i){
                const bool offscreen=i>=f.objects.size();
                const auto& o=offscreen?(*hidden)[i-f.objects.size()]:f.objects[i];
                if(!offscreen){
                    for(unsigned slot=0;slot<4;++slot)
                        if(scan[slot].spell_want&&o.node==scan[slot].spell_want)scan[slot].spell_seen=true;
                }
                if(offscreen&&mirror_visible.count(o.node))continue;
                if(!o.lodrec||o.limb_piece||!o.parent||(o.obj_id&65535u)>=hero::ensemble::joints)continue;
                uint32_t visited[24];
                unsigned nvis=0;
                uint16_t tag=5u;
                uint32_t parent=o.parent;
                for(unsigned depth=0;parent&&depth<24;++depth){
                    if(const uint16_t hit=hero_root_cache.find(parent);hit!=gdl::spfx::SpfxFrameMap::kNone){
                        tag=hit;break;
                    }
                    visited[nvis++]=parent;
                    if(!ram.ok(parent,0x1c))break;
                    parent=ram.u32(parent+0x18);
                }
                if(parent&&tag==5u)if(const uint16_t hit=hero_root_cache.find(parent);hit!=gdl::spfx::SpfxFrameMap::kNone)tag=hit;
                for(unsigned vi=0;vi<nvis;++vi)hero_root_cache.emplace(visited[vi],tag);
                if(tag<1u||tag>4u)continue;
                const unsigned slot=tag-1u;
                SlotScan& s=scan[slot];
                if(s.done)continue;
                auto& h=heroes[slot];
                uint32_t part=hero_part(o.obj_id);
                if(part>=h.nodes.size()||(offscreen&&(s.mask&(1ull<<part))))continue;
                if(s.model!=~0u&&s.model!=(o.obj_id>>16))continue;
                if(s.model==~0u){
                    auto dir=tsrc->model_dir(ram,o.obj_id>>16);
                    // While the game swaps its model files the name can be missing for a moment.
                    if(dir.empty()&&s.known&&h.model==(o.obj_id>>16)&&(h.asset->body_mask()>>part&1)){
                        s.asset=h.asset;s.model=h.model;
                    }else{
                        // Base classes have level suffixes. Alter egos are colour-only.
                        // Keep secret costume directories on the stock path.
                        if(dir.size()!=(s.cls<8?18u:16u)||dir.compare(0,9,"/players/")||
                           dir.compare(9,3,hero_codes[s.cls])||dir[12]!='/')continue;
                        if(s.cls<8&&(dir[17]!='0'||dir[16]<'0'||dir[16]>'9'))continue;
                        unsigned col=0;
                        while(col<4&&dir.compare(13,3,hero_colours[col]))++col;
                        if(col==4)continue;
                        if(s.cls<8)hero_joints_set(slot,o.obj_id>>16,s.cls,col,dir[16]);
                        part=hero_part(o.obj_id);
                        s.asset=hero_load(s.cls,col,wait,s.loading);
                        if(!s.asset&&!s.loading){s.done=true;continue;}
                        h.colour=col;
                        s.model=o.obj_id>>16;
                    }
                }
                if(!s.asset){h.nodes[part]=o.node;s.joints|=1ull<<part;continue;}
                if(!(s.asset->mask()&(1ull<<part))){
                    if(!offscreen&&s.asset->dress&&s.asset->dress->data.own){h.nodes[part]=o.node;s.swallowed|=1ull<<part;}
                    continue;
                }
                const auto& bind=s.asset->warrior?s.asset->warrior->inverse[part]:s.asset->outfit->inverse[part];
                const auto m=hero::compose(o.world,bind);
                if(!std::all_of(m.begin(),m.end(),[](float x){return std::isfinite(x);}))continue;
                h.nodes[part]=o.node;s.mask|=1ull<<part;
                h.pose[part]=m;
                if(o.first_person_arm&&int(slot)==f.first_person_slot)h.arm_mask|=1ull<<part;
            }
        }
        for(unsigned slot=0;slot<4;++slot){
            SlotScan& s=scan[slot];
            if(!s.active)continue;
            auto& h=heroes[slot];
            const uint32_t address=s.address,root=s.root,cls=s.cls,model=s.model;
            uint64_t mask=s.mask;
            const uint64_t joints=s.joints,swallowed=s.swallowed;
            HeroAsset* asset=s.asset;
            if(int(slot)==f.first_person_slot){
                if(!h.arm_mask)continue;
                h.last_arm_view=prev&&prev->first_person_slot==int(slot)?prev->first_person_view:f.first_person_view;
                h.arm_view=f.first_person_view;
            }
            if(asset&&(mask&asset->body_mask()))
                hero_complete(*asset,f,slot,model,mask,h.pose,s.known&&h.model==model&&h.asset==asset?&s.before:nullptr,h.nodes.data());
            // No part of this hero is on screen yet. Players wear the colour of their place: have the pack ready.
            if(model==~0u&&!wait)hero_fetch(cls,slot);
            if(s.loading){
                h.ease=true;
                hero_reset(h);h.model=model;h.joints=joints;
                hero_hold(h);
                continue;
            }
            if(!asset||!asset->body_mask()||!(mask&asset->body_mask())||!std::isfinite(f.state.game_time)||!hero_install(*asset)){
                if(asset&&hero_trace())std::fprintf(stderr,"HD hero incomplete %s mask=%llx expected=%llx\n",
                  hero_codes[cls],(unsigned long long)mask,(unsigned long long)asset->mask());
                hero_reset(h);continue;
            }
            const uint32_t first=h.nodes[std::countr_zero(asset->body_mask())];
            if(h.root!=root||h.model!=model||h.first!=first||h.asset!=asset)hero_reset(h);
            if(hero_stage_wish.keep&&!h.solved())h.ease=true;
            // The solver still reads the joint of an item that has not been seen since the reset: no joint of an earlier
            // hero and no zero matrix, but the body joint nearest to its grip.
            if(!h.root&&!(mask&(1ull<<asset->held)))h.pose[asset->held]=h.pose[hero_grip(*asset)];
            h.present=mask;h.swallowed=swallowed;
            h.asset=asset;h.cls=cls;h.root=root;h.model=model;h.first=first;
            // The pose follows the displayed frame. Raw RAM is the newer
            // capture and would move boots ahead of stairs and rising lifts.
            const auto& player=f.heroes[slot];
            h.baseY=f.heroes_valid&&player.present&&player.node==root&&std::isfinite(player.feet[1])
                ?player.feet[1]:ram.f32(address+0x38);
            if(!std::isfinite(h.baseY))h.baseY=h.pose[std::countr_zero(asset->body_mask())][10];
            // All fitted rigs use the same AnimState as the animation audit.
            // In particular, the Sorceress must distinguish running from
            // deep action poses when fitting the thighs under the skirt.
            // A performance of the port (scene/hero_perform.h) has no clip of the arcade to correct.
            h.sequence=f.heroes_valid&&player.performed&&player.node==root?-1:ram.s16(address+0x6e);
            h.time=f.state.game_time;h.ready=true;
            std::fill_n(h.aura,3,0.f);
            h.spell_node=0;
            if(((cls==2&&!asset->outfit->spell.empty())||(cls==10&&asset->book))&&s.spell_want&&s.spell_seen)
                h.spell_node=s.spell_want;
            hero_light_update(h,slot,ram,f);
        }
        // Light and GPU particle gathering precede the draws and read the
        // fitted pose, so every hero advances here, once per picture.
        hero_advance(f);
        hero_view_advance(ram,f);
    }
    // Nothing is drawn for a hero whose fitted model is a moment away. A disk that needs longer shows the arcade model.
    void hero_hold(HeroInstance& h){
        const auto now=std::chrono::steady_clock::now();
        if(h.pending_since==std::chrono::steady_clock::time_point{})h.pending_since=now;
        h.pending=now-h.pending_since<std::chrono::seconds(4);
    }
    bool hero_pending(const SceneObject& o)const{
        const unsigned j=hero_part(o.obj_id);
        if(j>=hero::ensemble::joints)return false;
        for(const auto& h:heroes)if(h.pending&&h.model==(o.obj_id>>16)&&(h.joints>>j&1)&&h.nodes[j]==o.node)return true;
        return false;
    }
    HeroInstance* hero_instance(const SceneObject& o){
        for(auto& h:heroes)if(h.ready&&h.spell_node&&o.node==h.spell_node)return &h;
        const unsigned j=hero_part(o.obj_id);
        if(j>=hero::ensemble::joints)return nullptr;
        for(auto& h:heroes)if(h.ready&&h.model==(o.obj_id>>16)&&((h.present|h.swallowed)&(1ull<<j))&&h.nodes[j]==o.node)return &h;
        return nullptr;
    }

    // The wind on this hero now. Read on the render thread only.
    static hero::Vec hero_gust(const HeroAsset& a,const hero::ensemble::Rig& pose,float time){
        const auto& wind=scene_wind();
        const auto& root=pose[a.warrior?16:a.outfit->anchors[0].bone];
        float speed=wind.speed*(.65f+scene_wind_gust(time,root[9],root[11]));
        return {wind.dir[0]*speed,0,wind.dir[1]*speed};
    }
    // Inverse of an affine bone matrix (column-major 3x3, translation in [9..11]); identity when it is degenerate.
    static hero::Matrix hero_inverse(const hero::Matrix& m){
        const hero::Vec a{m[0],m[1],m[2]},b{m[3],m[4],m[5]},c{m[6],m[7],m[8]};
        const hero::Vec r0=hero::cross(b,c),r1=hero::cross(c,a),r2=hero::cross(a,b);
        const float det=hero::dot(a,r0);
        if(!(std::abs(det)>1.e-12f)||!std::isfinite(det))return {1,0,0,0,1,0,0,0,1,0,0,0};
        const float s=1.f/det;
        hero::Matrix inv{r0.x*s,r1.x*s,r2.x*s,r0.y*s,r1.y*s,r2.y*s,r0.z*s,r1.z*s,r2.z*s,0,0,0};
        const hero::Vec t=hero::rotate(inv,{m[9],m[10],m[11]});
        inv[9]=-t.x;inv[10]=-t.y;inv[11]=-t.z;
        return inv;
    }
    // The motion of every joint of the captured rig from one pose to another.
    static void hero_bone_motion(const HeroAsset& a,const hero::ensemble::Rig& from,const hero::ensemble::Rig& to,hero::ensemble::Rig& delta){
        constexpr hero::Matrix still{1,0,0,0,1,0,0,0,1,0,0,0};
        const size_t n=a.warrior?std::tuple_size<hero::Pose>::value:hero::ensemble::joints;
        delta.fill(still);
        for(size_t j=0;j<n;++j){
            if(from[j]==to[j])continue;
            delta[j]=hero::compose(to[j],hero_inverse(from[j]));
            for(float x:delta[j])if(!std::isfinite(x)){delta[j]=still;break;}
        }
    }
    // A solved vertex (or a point that rides with it) carried by its skinning bones' motion.
    static hero::Vec hero_carry_point(const HeroAsset& a,const hero::ensemble::Rig& d,size_t i,hero::Vec p){
        if(a.warrior){
            const auto& v=a.warrior->points[i];
            if(v.weight[0]==1.f)return hero::transform(d[v.bone[0]],p);
            hero::Vec r{};
            for(int k=0;k<4;++k)if(v.weight[k])r+=hero::transform(d[v.bone[k]],p)*v.weight[k];
            return r;
        }
        const auto& v=a.outfit->vertices[i];
        const hero::Vec r=hero::transform(d[v.bone],p);
        return v.blend?hero::mix(r,hero::transform(d[v.second],p),v.blend*(1.f/65535.f)):r;
    }
    // Vertex i as it is shown now.
    hero::Vec hero_point(const HeroInstance& h,size_t i)const{
        if(!h.solved()||i>=h.shown().solved.size())return {};
        const auto& c=h.carry;
        const hero::Vec p=hero_carry_point(*h.asset,c.delta[1],i,h.shown().solved[i]);
        return c.mix<1?hero::mix(hero_carry_point(*h.asset,c.delta[0],i,h.mesh[h.older].solved[i]),p,c.mix):p;
    }
    // The spell orb rides with its own triangles, the Jackal's seal with the book's centre fold.
    hero::Vec hero_magic(const HeroInstance& h)const{
        if(const auto* view=hero_view(h))return view->palm;
        const auto& a=*h.asset;
        const size_t rider=a.warrior?0:a.book?a.book:a.outfit->spell.empty()?0:a.outfit->spell.front();
        if(!rider)return h.shown().magic;
        if(const auto* d=hero_dressed(h);d&&!a.book&&d->palm_joint<hero::ensemble::joints)
            return hero::transform(h.carry.shown[d->palm_joint],hero::transform(d->data.drape.back[d->palm_joint],d->palm));
        const hero::Vec p=hero_carry_point(a,h.carry.delta[1],rider,h.shown().magic);
        return h.carry.mix<1?hero::mix(hero_carry_point(a,h.carry.delta[0],rider,h.mesh[h.older].magic),p,h.carry.mix):p;
    }
    // The light of a staff (or of a bomb's fuse) where the figure's own model has it; false: the pack knows.
    bool hero_own_point(const HeroInstance& h,bool tip,hero::Vec& out)const{
        const auto* d=hero_dressed(h);
        if(!d||!h.solved())return false;
        const unsigned joint=tip?d->data.tip_joint:d->data.fuse_joint;
        if(joint>=hero::ensemble::joints)return false;
        const float* p=tip?d->data.tip:d->data.fuse;
        const auto local=hero::transform(d->data.drape.back[joint],hero::Vec{p[0],p[1],p[2]});
        if(!h.arm_mask&&d->data.own){
            // Keep the emitter on the same prop as the vertices in hero_dress (reuse cached cleared pose from hero_advance).
            if(h.carry.has_cleared&&h.carry.clear_owner==d&&h.carry.clear_baseY==h.baseY&&h.carry.clear_arm_mask==h.arm_mask){
                out=hero::transform(h.carry.cleared[joint],local);
                out.y+=h.carry.clear_lift;
            }else{
                auto adjusted=h.carry.shown;
                const float lift=d->clearance.apply(adjusted,d->data.drape,std::max(h.shown().scale,1.e-6f),h.baseY);
                out=hero::transform(adjusted[joint],local);
                out.y+=lift;
            }
        }else out=hero::transform(h.carry.shown[joint],local);
        return true;
    }
    hero::Vec hero_fuse(const HeroInstance& h)const{
        if(const auto* view=hero_view(h))return view->fuse;
        hero::Vec p;
        return hero_own_point(h,false,p)?p:hero_point(h,h.asset->fuse);
    }
    // The glowing hand / orb point, or the tip that glints.
    hero::Vec hero_focus(const HeroInstance& h)const{
        const auto& a=*h.asset;
        if(const auto* view=hero_view(h))return view->tip;
        if(hero::Vec p;hero_own_point(h,true,p))return p;
        if(!a.has_focus)return {};
        return hero::mix(hero_point(h,a.focus[0]),hero_point(h,a.focus[1]),.5f);
    }

    // GDL_HERO_COST=1 (diagnostics): what the fitted heroes cost the render thread per picture, every 240 pictures.
    static bool hero_cost_on(){static const bool on=std::getenv("GDL_HERO_COST")!=nullptr;return on;}
    double hero_cost_now=0;
    std::vector<double> hero_costs;
    double hero_solve_ms=0;
    uint64_t hero_solves=0;
    float hero_lag=0;
    struct HeroTimer {
        double& sum;
        std::chrono::steady_clock::time_point start;
        explicit HeroTimer(double& s):sum(s){if(hero_cost_on())start=std::chrono::steady_clock::now();}
        ~HeroTimer(){if(hero_cost_on())sum+=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-start).count();}
    };
    void hero_cost_report(){
        if(!hero_cost_on())return;
        if(hero_cost_now>0)hero_costs.push_back(hero_cost_now);
        hero_cost_now=0;
        if(hero_costs.size()<240)return;
        auto& v=hero_costs;
        double sum=0;for(double x:v)sum+=x;
        std::sort(v.begin(),v.end());
        std::fprintf(stderr,"HERO COST render thread ms: mean %.3f p50 %.3f p95 %.3f p99 %.3f max %.3f; %llu solves of %.2f ms, cloth lag %.1f ms\n",
                     sum/v.size(),v[v.size()/2],v[v.size()*95/100],v[v.size()*99/100],v.back(),
                     (unsigned long long)hero_solves,hero_solve_ms/std::max<uint64_t>(1,hero_solves),hero_lag*1000.f);
        v.clear();hero_solve_ms=0;hero_solves=0;hero_lag=0;
    }
    // When solves run. Offline tools (opt.sync) solve inside the frame, so that equal input gives equal pictures. The game
    // solves in the background. GDL_HERO_ASYNC overrides it: 0 in the frame, 1 in the background, 2 in the background but
    // each result is taken exactly one picture later (repeatable).
    int hero_async_mode()const{
        static const int choice=[]{const char* v=std::getenv("GDL_HERO_ASYNC");return v&&*v?std::atoi(v):-1;}();
        return choice>=0?choice:opt.sync?0:1;
    }
    // Whether a solve for this time is worth it after the last one. step: the usual distance between such times.
    static bool hero_solve_due(const HeroInstance& h,float time,float step){
        const auto& m=h.shown();
        const float interval=herophys::solve_interval(),since=time-m.time;
        if(m.rigid==herophys::g_on.load(std::memory_order_relaxed)||since<-.25f||since>.1f)return true;
        return since>1.e-4f&&(since+.5f*step>=interval||h.sequence!=m.sequence);
    }
    // Render thread: gather everything the next solve of h needs. No solve of it is in flight. With `next`, it is for that
    // capture, which the picture is approaching, else for the rig of this frame. False: the hero is not all there.
    bool hero_ask(HeroInstance& h,hero::VertexWorkers* team,const SceneFrame* next){
        const unsigned slot=unsigned(&h-heroes.data());
        auto& q=h.ask;
        const auto& a=*h.asset;
        q.pose=h.pose;q.time=h.time;q.baseY=h.baseY;
        uint64_t present=h.present;
        if(next){
            uint64_t mask=0;
            const auto hidden=next->water_world.get();
            auto take=[&](const SceneObject& o){
                const uint32_t part=hero_part(o.obj_id);
                if(part>=h.nodes.size()||(o.obj_id>>16)!=h.model||o.node!=h.nodes[part]||!o.lodrec||o.limb_piece||
                   !(a.mask()&(1ull<<part))||(mask&(1ull<<part)))return;
                const auto m=hero::compose(o.world,a.warrior?a.warrior->inverse[part]:a.outfit->inverse[part]);
                for(float x:m)if(!std::isfinite(x))return;
                q.pose[part]=m;mask|=1ull<<part;
            };
            for(const auto& o:next->objects)take(o);
            if(hidden)for(const auto& o:*hidden)take(o);
            if(!(mask&a.body_mask()))return false;
            hero_complete(a,*next,slot,h.model,mask,q.pose,&h.pose);
            present=mask;
            q.time=next->state.game_time;
            const auto& player=next->heroes[slot];
            if(next->heroes_valid&&player.present&&player.node==h.root&&std::isfinite(player.feet[1]))q.baseY=player.feet[1];
        }
        q.gust=hero_gust(a,q.pose,q.time);q.sequence=h.sequence;
        q.rigid=!herophys::g_on.load(std::memory_order_relaxed);
        // A returning item must appear at today's grip, never interpolate from the last position it occupied before being
        // hidden. Compare with the last solve: the picture reaches a capture after its solve was asked for.
        q.item_returned=((present&~h.asked)&(1ull<<a.held))!=0;h.asked=present;
        q.spell=h.spell_node!=0;q.item=(present&(1ull<<a.focus_bone))!=0;
        // At most one buffer waits for its copy and one is being filled, and a copied one is idle kFrameContexts frames
        // later, so one is always free.
        HeroGpu& g=hero_gpu[slot];
        const size_t count=a.warrior?a.warrior->points.size():a.outfit->vertices.size();
        unsigned buffer=0;
        while(buffer+1<g.uploads.size()&&(g.uploads[buffer].busy||g.uploads[buffer].serial+kFrameContexts>hero_serial))++buffer;
        auto& u=g.uploads[buffer];
        if(u.capacity<count*sizeof(hero::CarrySolved)){
            u.capacity=count*sizeof(hero::CarrySolved);
            u.data=map_buffer(u.buffer,u.capacity,"hero solve upload");
        }
        u.busy=true;
        q.out=reinterpret_cast<hero::CarrySolved*>(u.data);q.team=team;q.asset=h.asset;q.cls=h.cls;
        q.into=0;
        while(int(q.into)==h.older||int(q.into)==h.newer)++q.into;
        h.mesh[q.into].upload=buffer;
        h.solve.data=&h;
        h.solve.run=[](void* p){hero_solve(*static_cast<HeroInstance*>(p));};
        return true;
    }
    // One full solve, on any thread: it touches only h's solver, h.ask, the mesh being filled and read-only data.
    static void hero_solve(HeroInstance& h){
        const auto& q=h.ask;
        const auto& a=*q.asset;
        HeroMesh& m=h.mesh[q.into];
        m.ms=0;
        HeroTimer timer(m.ms);
        const HeroMesh* last=h.newer<0||(a.warrior?h.skin.motion.time<0:h.fabric.time<0)?nullptr:&h.mesh[h.newer];
        if(a.warrior){
            h.skin.motion.rigid=q.rigid;
            hero::Pose pose;
            std::copy_n(q.pose.begin(),pose.size(),pose.begin());
            h.skin.animate(*a.warrior,pose,q.time,q.gust,q.baseY,q.sequence,nullptr,q.team);
        }else{
            h.fabric.rigid=q.rigid;
            if(q.item_returned)h.fabric.smoothed[a.held]=q.pose[a.held];
            h.fabric.animate(*a.outfit,q.pose,q.time,q.gust,q.baseY,q.sequence,q.team);
            if(q.cls==10&&q.spell){
                // The Jackal's CFGLOW card sits across his open book. Replace
                // it with a seal hovering above the animated centre fold.
                auto up=hero::unit(hero::rotate(h.fabric.smoothed[17],{.15f,.89f,-.44f}));
                h.fabric.magic=h.fabric.positions[a.book]+up*(.27f*h.fabric.scale);
            }
        }
        const auto& positions=a.warrior?h.skin.positions:h.fabric.positions;
        const auto& normals=a.warrior?h.skin.normals:h.fabric.normals;
        hero::keep_solved(q.team,positions,normals,m.solved,q.out);
        m.scale=a.warrior?h.skin.motion.scale:h.fabric.scale;
        m.pose=q.pose;m.time=q.time;m.sequence=q.sequence;m.rigid=q.rigid;
        m.steps=a.warrior?h.skin.motion.steps:h.fabric.steps;
        m.peak_cloth=a.warrior?hero::length(h.skin.motion.offset[148]):h.fabric.peak_cloth;
        m.peak_hair=a.warrior?hero::length(h.skin.motion.offset[893]):h.fabric.peak_hair;
        if(a.outfit)m.magic=h.fabric.magic;
        m.focus=last?last->focus:hero::Vec{};m.flow=last?last->flow:hero::Vec{};
        m.focus_time=last?last->focus_time:-1;
        if(!a.has_focus||!q.item){m.focus_time=-1;return;}
        const auto p=hero::mix(positions[a.focus[0]],positions[a.focus[1]],.5f);
        const float dt=q.time-m.focus_time;
        if(!hero::finite(p)||!(m.scale>1.e-5f)){m.focus_time=-1;return;}
        if(m.focus_time<0||dt<0||dt>.12f||hero::length(p-m.focus)>2.4f*m.scale)m.flow={};
        else if(dt>.0001f){
            auto step=hero::limit((p-m.focus)*(.037f/(dt*m.scale)),.68f);
            m.flow=hero::mix(m.flow,step,1.f-std::exp(-dt*23));
        }
        m.focus=p;
        m.focus_time=q.time;
    }
    // Render thread: take the finished solve. Its mesh still has to be copied (hero_build_vertices).
    const HeroMesh* hero_publish(HeroInstance& h){
        hero_lanes.release(h.solve);
        const float apart=h.newer<0?0:h.mesh[h.ask.into].time-h.mesh[h.newer].time;
        h.older=apart>1.e-4f&&apart<=.1f?h.newer:-1;        // only neighbours are blended
        h.newer=int(h.ask.into);
        hero_solve_ms+=h.shown().ms;++hero_solves;hero_lag=std::max(hero_lag,h.carry.lag);
        return &h.shown();
    }
    // Advance every hero of this frame to its captured pose and have the graphics card build its vertices.
    //
    // The picture moves from one capture to the next, so the next rig is known early: its solve starts in the background
    // when the picture begins to approach it and is normally done well before it is reached. The mesh shown is a blend of
    // the two solves around a shape clock, each carried to the shown rig by its bones: the body is exact in every picture,
    // and cloth and hair move evenly at any frame rate. The shape clock trails the picture by `lag`, as much as the solves
    // turn out to need on this machine, and never runs ahead of the newest solve.
    void hero_advance(const SceneFrame& f){
        ++hero_serial;
        if(pane_slot<=1)++hero_picture;
        const int mode=hero_async_mode();
        const auto& ahead=look_ahead;
        const HeroMesh* upload[4]{};
        bool same[4]{};
        float step[4]{};
        HeroInstance* now[4];
        size_t count=0;
        for(size_t i=0;i<4;++i){
            auto& h=heroes[i];
            if(!h.ready)continue;
            auto& c=h.carry;
            h.clock=mode&&ahead.next[0]?ahead.clock:h.time;
            // Nothing was drawn for a while but the game went on (the stock arcade view, F10): the solves from before belong
            // to another moment.
            if(mode&&h.solved()&&c.now>=0&&(h.clock<c.now-.25f||h.clock>c.now+.25f)){
                hero_drop_solves(h);
                c.now=-1;
                hero_gpu[i].picture=0;
            }
            // Panes and a paused game show the same picture again.
            same[i]=h.solved()&&h.clock==c.now&&c.spell==(h.spell_node!=0)&&c.colour==h.colour&&h.pose==c.shown;
            if(same[i])continue;
            step[i]=c.now>=0&&h.clock>c.now?h.clock-c.now:0;
            if(step[i]>0)c.step=step[i];
            // The arcade model was shown while the pack loaded: it stays for the few pictures the first solve takes.
            if(!h.solved()&&h.ease&&mode==1&&!h.solve.finished()){
                if(h.solve.idle()&&hero_ask(h,nullptr,nullptr))hero_lanes.post(h.solve);
                h.ready=false;
                h.joints=h.present;hero_hold(h);
                continue;
            }
            h.ease=false;h.pending_since={};
            if(h.solve.finished()){
                upload[i]=hero_publish(h);
                if(h.older>=0){
                    // The shape clock has waited at the older of the two since it got there.
                    const float need=std::clamp(h.clock-h.mesh[h.older].time-step[i],0.f,.1f);
                    c.lag+=(need-c.lag)*(need>c.lag?.5f:.05f);
                }
            }
            // Nothing to show yet, or no background: solve now, together with the others.
            if((!h.solved()||(mode==0&&hero_solve_due(h,h.time,c.step)))&&hero_ask(h,&hero_workers,nullptr))now[count++]=&h;
        }
        if(count){
            const auto cost=[](const HeroInstance* h){return h->asset->warrior?2*h->asset->warrior->points.size():h->asset->outfit->vertices.size();};
            std::sort(now,now+count,[&](const HeroInstance* x,const HeroInstance* y){return cost(x)!=cost(y)?cost(x)>cost(y):x<y;});
            hero_workers.for_each(count,[&](size_t k){hero_solve(*now[k]);});
            for(size_t k=0;k<count;++k)upload[now[k]-heroes.data()]=hero_publish(*now[k]);
        }
        bool dirty[4]{};
        for(size_t i=0;i<4;++i){
            auto& h=heroes[i];
            if(!h.ready)continue;
            auto& c=h.carry;
            if(auto& g=hero_gpu[i];g.picture!=hero_picture){
                g.moved=!same[i]&&g.picture+1==hero_picture;
                if(!same[i])g.now^=1;
                g.picture=hero_picture;
            }
            if(!same[i]){
                const auto& m=h.shown();
                c.mix=1;
                if(mode&&h.older>=0){
                    const float from=h.mesh[h.older].time,want=std::min(h.clock-c.lag,m.time);
                    c.shape=want-c.shape>.1f||c.shape>m.time?want:std::clamp(want,c.shape,c.shape+2*step[i]);
                    c.shape=std::clamp(c.shape,from,m.time);
                    c.mix=(c.shape-from)/(m.time-from);
                }else c.shape=m.time;
                c.now=h.clock;c.shown=h.pose;c.spell=h.spell_node!=0;c.colour=h.colour;
                if(c.mix<1)hero_bone_motion(*h.asset,h.mesh[h.older].pose,h.pose,c.delta[0]);
                hero_bone_motion(*h.asset,m.pose,h.pose,c.delta[1]);
                dirty[i]=true;
                ++dress_gpu[i].pose_gen;
            }else if(dress_gpu[i].for_hands&&!h.arm_mask&&h.asset->view){
                // Split screen: his own first-person pane built the figure without clearance and ground, the others show all of it.
                // (Without hands of their own the first-person view draws this figure's arms, and their motion needs both pictures alike.)
                dirty[i]=true;
                ++dress_gpu[i].pose_gen;
            }
            // Cache cleared pose once per frame so hero_dress_prepare() and hero_own_point() never copy 40 bones or rerun clearance.
            const auto* d=hero_dressed(h);
            if(d&&d->data.own&&!h.arm_mask){
                if(dirty[i]||!c.has_cleared||c.clear_owner!=d||c.clear_baseY!=h.baseY||c.clear_arm_mask!=h.arm_mask){
                    c.cleared=c.shown;
                    c.clear_lift=d->clearance.apply(c.cleared,d->data.drape,std::max(h.shown().scale,1.e-6f),h.baseY);
                    c.clear_owner=d;c.clear_baseY=h.baseY;c.clear_arm_mask=h.arm_mask;c.has_cleared=true;
                }
            }else{
                c.has_cleared=false;c.clear_lift=0.f;c.clear_owner=nullptr;
            }
        }
        hero_build_vertices_batch(dirty,upload);
        for(size_t i=0;i<4;++i){
            auto& h=heroes[i];
            if(!h.ready)continue;
            auto& c=h.carry;
            h.drift=h.shown().flow;
            h.focus_time=h.asset->has_focus&&(h.present&(1ull<<h.asset->focus_bone))?h.shown().focus_time:-1;
            if(!mode||!h.solve.idle())continue;
            // The first capture ahead that is due; without one (a cut, no interpolation) the rig of this frame.
            bool asked=false;
            for(const SceneFrame* next:ahead.next)
                if(next&&!asked&&hero_solve_due(h,next->state.game_time,next->state.dt))
                    asked=hero_ask(h,nullptr,next);
            if(!asked&&(!ahead.next[0]||h.time-h.shown().time>.1f)&&hero_solve_due(h,f.state.game_time,c.step))
                asked=hero_ask(h,nullptr,nullptr);
            if(asked){
                hero_lanes.post(h.solve);
                if(mode==2)hero_lanes.wait(h.solve);
            }
        }
        hero_dress_shadows(f);
    }
    // Batched vertex compute across all dirty heroes: groups solved copies, carry UAV transitions,
    // dress UAV transitions, and final VB|SRV transitions so all heroes overlap in GPU compute.
    void hero_build_vertices_batch(const bool dirty[4],const HeroMesh* const fresh[4]){
        using Gpu=hero::HeroCarryGpu;
        D3D12_RESOURCE_BARRIER pre[8]{};
        UINT npre=0;
        bool any_dirty=false;
        for(size_t slot=0;slot<4;++slot){
            if(!dirty[slot])continue;
            any_dirty=true;
            auto& h=heroes[slot];
            auto& g=hero_gpu[slot];
            const UINT count=UINT(h.shown().solved.size());
            hero_model_buffers(h,g);
            if(fresh[slot]){
                auto& u=g.uploads[fresh[slot]->upload];
                auto* to=g.solved[h.newer].get();
                cmd->CopyBufferRegion(to,0,u.buffer.get(),0,count*sizeof(hero::CarrySolved));
                pre[npre++]=transition(to,D3D12_RESOURCE_STATE_COPY_DEST,D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
                u.busy=false;u.serial=hero_serial;
            }
            pre[npre++]=transition(g.vertices[g.now].get(),D3D12_RESOURCE_STATE_COMMON,D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
        }
        if(!any_dirty)return;
        if(npre)cmd->ResourceBarrier(npre,pre);
        if(!hero_constants)hero_constants_p=map_buffer(hero_constants,uint64_t(kFrameContexts)*4*Gpu::kCbStride,"hero constants");
        for(size_t slot=0;slot<4;++slot){
            if(!dirty[slot])continue;
            auto& h=heroes[slot];
            auto& g=hero_gpu[slot];
            const auto& a=*h.asset;
            const auto& m=h.shown();
            const UINT count=UINT(m.solved.size());
            const auto& c=h.carry;
            hero::CarryConstants cb{};
            for(int s=c.mix<1?0:1;s<2;++s)for(size_t j=0;j<hero::ensemble::joints;++j)for(int r=0;r<3;++r)for(int k=0;k<4;++k)
                cb.bone[s][3*j+r][k]=c.delta[s][j][3*k+r];
            cb.count=count;cb.mix=c.mix;
            cb.spell=a.warrior||a.outfit->spell.empty()?Gpu::kNoSpell:h.spell_node?Gpu::kSpellLit:Gpu::kSpellHidden;
            const auto magic=hero_magic(h);
            cb.magic[0]=magic.x;cb.magic[1]=magic.y;cb.magic[2]=magic.z;cb.perScale=1.f/std::max(m.scale,1.e-6f);
            const uint64_t at=(uint64_t(ctx_index)*4+slot)*Gpu::kCbStride;
            std::memcpy(hero_constants_p+at,&cb,sizeof cb);
            hero_carry_gpu->run(cmd.get(),hero_constants->GetGPUVirtualAddress()+at,g.fixed->GetGPUVirtualAddress(),
                                g.solved[c.mix<1?h.older:h.newer]->GetGPUVirtualAddress(),g.solved[h.newer]->GetGPUVirtualAddress(),
                                g.vertices[g.now]->GetGPUVirtualAddress(),count);
            bound_pso=nullptr;
        }
        ID3D12Resource* dress_out[4]{};
        D3D12_RESOURCE_BARRIER mid[8]{};
        UINT nmid=0;
        for(size_t slot=0;slot<4;++slot){
            if(!dirty[slot])continue;
            auto& h=heroes[slot];
            auto& g=hero_gpu[slot];
            mid[nmid++]=transition(g.vertices[g.now].get(),D3D12_RESOURCE_STATE_UNORDERED_ACCESS,
                                   D3D12_RESOURCE_STATE_VERTEX_AND_CONSTANT_BUFFER|D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
            if((dress_out[slot]=hero_dress_prepare(h,g)))
                mid[nmid++]=transition(dress_out[slot],D3D12_RESOURCE_STATE_COMMON,D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
        }
        if(nmid)cmd->ResourceBarrier(nmid,mid);
        D3D12_RESOURCE_BARRIER post[4]{};
        UINT npost=0;
        for(size_t slot=0;slot<4;++slot){
            if(!dress_out[slot])continue;
            hero_dress_dispatch(heroes[slot],hero_gpu[slot]);
            post[npost++]=transition(dress_out[slot],D3D12_RESOURCE_STATE_UNORDERED_ACCESS,D3D12_RESOURCE_STATE_VERTEX_AND_CONSTANT_BUFFER);
        }
        if(npost)cmd->ResourceBarrier(npost,post);
    }
    // Index the original fitted mesh by the visible arm joints. Reuse the
    // character's skinned vertices, material passes and motion history.
    void hero_arm_indices(HeroGpu& gpu,const HeroInstance& h){
        const auto& a=*h.asset;
        if(gpu.arm_mask==h.arm_mask)return;
        const auto& indices=a.pack->indices();
        auto visible=[&](unsigned i){
            const unsigned bone=a.warrior?a.warrior->points[i].bone[0]:a.outfit->vertices[i].bone;
            return (h.arm_mask>>bone)&1;
        };
        std::vector<uint32_t> selected;
        size_t at=0;
        for(unsigned pass=0;pass<(a.warrior?4u:1u);++pass){
            const size_t begin=selected.size(),end=a.warrior?at+a.warrior->sizes[pass]:indices.size();
            for(;at<end;at+=3)
                if(visible(indices[at])&&visible(indices[at+1])&&visible(indices[at+2]))
                    selected.insert(selected.end(),indices.data()+at,indices.data()+at+3);
            gpu.arm_sizes[pass]=unsigned(selected.size()-begin);
        }
        if(gpu.arm_indices)fx->pending_uploads.push_back(std::move(gpu.arm_indices));
        if(!selected.empty()){
            size_t bytes=selected.size()*sizeof(uint32_t);
            std::memcpy(map_buffer(gpu.arm_indices,bytes,"hero arm indices"),selected.data(),bytes);
        }
        gpu.arm_mask=h.arm_mask;
    }
    bool hero_draw(HeroInstance& h,const ViewState& v,const ViewState& pv,DrawCB src,const DrawState& state,bool fog_on,bool mirror_only=false){
        if(h.drawn)return true;
        HeroTimer timer(hero_cost_now);
        auto& a=*h.asset;
        unsigned passes=a.warrior?4u:1u;
        if(draw_count+passes>kMaxDraws){h.ready=false;return false;}
        const size_t count=h.shown().solved.size();
        auto& gpu=hero_gpu[&h-heroes.data()];
        if(h.arm_mask){
            hero_arm_indices(gpu,h);
            if(!gpu.arm_indices)return false;
        }
        const UINT vertex_bytes=UINT(count*sizeof(Vertex));
        const UINT index_bytes=UINT((a.warrior?a.warrior->indices.size():a.outfit->indices.size())*sizeof(uint32_t));
        rows_from(v.view_matrix,src.mv);rows_from(pv.view_matrix,src.pmv);
        src.uvx[0]=src.uvx[1]=src.uvs[0]=src.uvs[1]=1;
        src.uvx[2]=src.uvx[3]=src.uvs[2]=src.uvs[3]=0;
        // First-person viewmodels use a distorted depth lens (g.lens): exclude them from RT G-buffer shading/AO/reflections.
        src.rtclass=(!mirror_only&&hero_view(h))?0u:2u;
        src.rtmaterial[0]=2;src.rtmaterial[1]=.51f;
        src.flags=0;
        static constexpr float dye[]={2,1,0,3};
        src.particle[0]=a.warrior?dye[h.colour]:0.f;
        // The dedicated Warrior packs share the portrait and torso wash.
        // Legacy red-only packs retain their existing skin and dye behaviour.
        src.particle[1]=(a.warrior && h.colour!=2 && &a==&wardrobe[h.colour])?1.f:0.f;
        // Woven roughness and grazing sheen for hide, satin, velvet, wool,
        // silk, tabard, brocade and motley, followed by the eight fitted
        // alter egos in class order. A negative y enables crystal emission.
        constexpr float finish[][2]={{.69f,.10f},{.42f,.24f},{.78f,.34f},{.66f,.19f},
                                      {.52f,.18f},{.61f,.16f},{.45f,.31f},{.54f,.28f},
                                      {.72f,.13f},{.43f,.28f},{.57f,.29f},{.55f,.20f},
                                      {.81f,.10f},{.47f,.27f},{.39f,.32f},{.53f,.26f}};
        static_assert(std::size(finish)==std::size(hero_codes));
        src.particle[2]=finish[h.cls][0];
        src.particle[3]=finish[h.cls][1];
        if(a.glow>0){
            src.particle[0]=(spfx.reduced_motion||!spfx.flash)?0.f:h.time;
            src.particle[1]=-a.glow;
        }
        DrawState ds=state;
        ds.zwrite=ds.depth_test=true;ds.blend_src=1;ds.blend_dst=5;ds.atest_ref=0;
        // Fitted surfaces bypass the arcade colour combiner. Carry the
        // active aura in its unused colour register.
        std::copy_n(h.aura,3,ds.c0);
        ds.c1[3]=1;
        hero_light_bind(h,v,src);
        const D3D12_VERTEX_BUFFER_VIEW vb{gpu.vertices[gpu.now]->GetGPUVirtualAddress(),vertex_bytes,sizeof(Vertex)};
        // Without a previous view (a cut) nothing moved.
        const D3D12_VERTEX_BUFFER_VIEW streams[]={vb,{gpu.vertices[hero_history&&gpu.moved?gpu.now^1:gpu.now]->GetGPUVirtualAddress(),vertex_bytes,sizeof(Vertex)}};
        auto* indices=h.arm_mask?gpu.arm_indices.get():gpu.indices.get();
        const D3D12_INDEX_BUFFER_VIEW ib{indices->GetGPUVirtualAddress(),h.arm_mask?UINT(indices->GetDesc().Width):index_bytes,DXGI_FORMAT_R32_UINT};
        const bool show_item=(h.present&(1ull<<a.held))!=0;
        if(hero_stage_wish.keep)hero_stage_scissor(unsigned(&h-heroes.data()));
        const bool dressed=!mirror_only&&(hero_view(h)?hero_view_draw(h,src,ds,fog_on):hero_dress_draw(h,src,ds,fog_on,show_item));
        uint32_t idx=0;
        bool submitted=true;
        if(!dressed){
            cmd->IASetVertexBuffers(0,2,streams);
            bound_vb=-1;
            cmd->IASetIndexBuffer(&ib);
            for(unsigned pass=0;pass<passes;++pass){
                unsigned total=a.warrior?a.warrior->sizes[pass]:unsigned(a.outfit->indices.size());
                unsigned n=show_item?total:a.body_sizes[pass];
                if(h.arm_mask)n=total=gpu.arm_sizes[pass];
                if(!n){idx+=total;continue;}
                DrawCB cb=src;
                if(h.arm_mask){
                    rows_from(h.arm_view,cb.mv);
                    rows_from(h.last_arm_view,cb.pmv);
                }
                cb.shademode=a.warrior?5u+pass:6u;
                Tex* tex=a.warrior?(pass?&a.maps[pass-1]:nullptr):&a.maps[0];
                if(!submit(ds,cb,tex,nullptr,false,fog_on)){submitted=false;break;}
                if(water_on&&!mirror_only)remember_mirror_draw(n,idx,0,-1,false,vb,ib);
                cmd->DrawIndexedInstanced(n,1,idx,0,0);stats.triangles+=n/3;
                idx+=total;
            }
        }else if(water_on&&!mirror_only){
            // A dressed hero is already drawn; record only the mirror replay CB + metadata without PSO/descriptor state churn.
            const uint32_t srv1=char_map_srv?char_map_srv:kSrvWhite;
            const uint32_t room_srv=bound_root_srv[4];
            for(unsigned pass=0;pass<passes;++pass){
                unsigned total=a.warrior?a.warrior->sizes[pass]:unsigned(a.outfit->indices.size());
                unsigned n=show_item?total:a.body_sizes[pass];
                if(h.arm_mask)n=total=gpu.arm_sizes[pass];
                if(!n){idx+=total;continue;}
                if(draw_count>=kMaxDraws){++stats.draws_dropped;submitted=false;break;}
                DrawCB cb=src;
                if(h.arm_mask){
                    rows_from(h.arm_view,cb.mv);
                    rows_from(h.last_arm_view,cb.pmv);
                }
                cb.shademode=a.warrior?5u+pass:6u;
                cb.fbz=ds.fbz;cb.atest=ds.atest_ref;cb.blend_src=ds.blend_src;cb.blend_dst=ds.blend_dst;
                std::memcpy(cb.c0,ds.c0,16);std::memcpy(cb.c1,ds.c1,16);
                Tex* tex=a.warrior?(pass?&a.maps[pass-1]:nullptr):&a.maps[0];
                if(tex&&tex->valid)cb.flags|=F_TEX0|(tex->clamp_s?F_CLAMP_S0:0)|(tex->clamp_t?F_CLAMP_T0:0);
                if(ds.fog)cb.flags|=F_FOG;
                if(fog_on)cb.flags|=F_FOG_ON;
                std::memcpy(fx->cb_draw_p+static_cast<size_t>(draw_count)*kDrawStride,&cb,sizeof cb);
                const uint32_t srv0=tex&&tex->valid?tex->srv:kSrvWhite;
                mirror_draws.push_back({draw_count++,n,idx,0,-1,false,srv0,srv1,room_srv,vb,ib});
                idx+=total;
            }
        }
        if(hero_stage_wish.keep)cmd->RSSetScissorRects(1,&scissor_cur);
        const D3D12_INDEX_BUFFER_VIEW scene_ib{ib_static->GetGPUVirtualAddress(),UINT(kStaticIb),DXGI_FORMAT_R32_UINT};
        cmd->IASetIndexBuffer(&scene_ib);
        bind_still_vertices();
        if(src.slime[0][2]>0.f)set_graphics_root_descriptor_table(4,kSrvDst);
        if(!submitted)return false;
        if(hero_trace())std::fprintf(stderr,"HD hero %s %s root=%08X t=%.4f steps=%llu cloth=%.4f hair=%.4f held=%u vertices=%zu\n",
                hero_names[h.cls],hero_colours[h.colour],h.root,h.time,
                (unsigned long long)h.shown().steps,h.shown().peak_cloth,h.shown().peak_hair,unsigned(show_item),count);
        if(!mirror_only)h.drawn=true;
        return true;
    }
#include "scene_hero_fx.inl"
