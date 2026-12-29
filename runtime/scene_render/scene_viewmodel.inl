// The first-person viewmodels (viewmodel.h, docs/viewmodels.md): the hands of the player whose eyes the camera is. Part of
// scene_hero.inl. They take the place of the third-person hero's arms in this view only and share nothing with him but the code
// that lights him (scene_shaders_view.inl says what they add to it). Without a file, with GDL_VIEWMODEL=0 or without the heroes'
// pipelines the old arms are drawn.
    static constexpr float kViewScale=.5f;              // of a metre in the hand; the whole of it shrinks towards the eye, so nothing meets a wall
    static constexpr float kViewUnit=.33f;              // metres of a unit of the game
    static constexpr unsigned kViewShadowSize=2048,kViewLamps=6,kViewCapsules=52,kViewLook=21+2*kViewCapsules;   // rows of view_look
    static bool hero_view_wanted(){static const bool on=[]{const char* v=std::getenv("GDL_VIEWMODEL");return !v||*v!='0';}();return on;}
    struct ViewStage {                                  // of a class; the four colours share it
        struct Bone {int node=0;viewmodel::V a{},b{};float radius=.01f;};
        viewmodel::Model model;
        viewmodel::Moves moves;
        std::vector<hero::DressPart> parts;
        std::array<std::vector<Bone>,2> bones;          // what hides the light between fingers, grip and forearm; rest pose
        Com<ID3D12Resource> upload,buffer;              // DressFigure, DressLook, indices
        uint64_t look=0,index=0,bytes=0;
        bool copied=false;
        std::array<std::array<std::shared_ptr<PreparedTexture>,3>,2> maps;      // of the arms, of the things: albedo, normal, surface
        std::array<std::array<Tex,3>,2> own;
        bool installed=false;                           // in this level
        bool broken=false;                              // a picture did not reach the card: do not try again with every picture
    };
    struct ViewGpu {                                    // of a player
        viewmodel::Animator hands;
        viewmodel::Output out;
        const ViewStage* owner=nullptr;
        Com<ID3D12Resource> vertices[2],look;           // look: what the shader is told (view_look)
        size_t capacity=0;
        unsigned now=0;
        bool moved=false,on=false,placed=false;
        uint64_t picture=0;
        Mat34 lens{},last_lens{};
        Mat34 extra{},extra_hand{},last_extra{};        // from the world to the hand, for a weapon the arcade puts there
        bool has_extra=false,has_last_extra=false;
        viewmodel::Frame calm{};                        // the crossbow of the super shot: how the weapon's hand is turned when nothing happens,
        Mat34 bow{},last_bow{};uint32_t bow_node=0,bow_play=0;     // from its own space to the pixels, its node, the clip that shot last
        bool has_last_bow=false;
        float recoil=0,bow_clock=-1;
        hero::Vec tip{},palm{},fuse{};                  // in the world, where the eye sees them
        float unit=1,offset_unit=1;                     // screen radius scale (FOV-invariant) and isotropic 3D offset scale
        std::array<uint32_t,2> table{};                 // t3..t6 of each set of pictures; 0: not in this level
        const ViewStage* tabled=nullptr;
        float shadow[4][4]{};
        viewmodel::V point{};                           // of the blade, a picture ago
        viewmodel::V reach[2]{},nod{},nod_speed{};      // the hands a picture ago; how far the head went along with a swing: up, right, roll (radians)
        float clock=-1,swing=0,glint=0,blow=-1;         // blow: when the last hit that was counted was born
        uint32_t blows=0;
        struct Wake{hero::Vec guard,point;float clock,power;};      // where the blade was, as the eye sees it: the sheet of light behind a swing
        std::array<Wake,10> wake{};
        unsigned wakes=0;
    } view_gpu[4];
    std::array<std::weak_ptr<ViewStage>,16> view_stages;
    std::array<std::mutex,16> view_locks;
    Com<ID3D12Resource> view_constants,view_movers,view_looks,view_shadow;
    uint8_t *view_constants_p=nullptr,*view_movers_p=nullptr,*view_looks_p=nullptr;
    Com<ID3D12DescriptorHeap> view_shadow_heap;
    D3D12_RESOURCE_STATES view_shadow_state=D3D12_RESOURCE_STATE_DEPTH_WRITE;
    uint32_t view_shadow_srv=0;
    bool view_ok=false;

    // The heroes' shader with the hands' own part in it. GDL_VIEW_SHADER: that part from the disk, for work on it.
    static std::string hero_view_shader(std::string s){
        static constexpr const char* built_in=
#include "scene_shaders_view.inl"
        ;
        std::string own=built_in;
        std::vector<uint8_t> file;
        if(const auto path=gdl::env_path("GDL_VIEW_SHADER");!path.empty()&&hero::read_bytes(path,file)){
            own.assign(file.begin(),file.end());
            for(const char* quote:{"R\"HLSL(",")HLSL\""})
                for(size_t q;(q=own.find(quote))!=std::string::npos;)own.erase(q,std::strlen(quote));
        }
        // The library of surfaces is never reached from the hands (their light is in the picture); t3 is theirs.
        for(const char* head:{"Texture2DArray lib_normal","Texture2DArray lib_look"}){
            const size_t at=s.find(head);
            if(at==std::string::npos)return {};
            const size_t end=s.find(';',at),from=at+std::strlen(head);
            s.erase(from,end-from);
        }
        const size_t at=s.find("#ifndef HERO_MATTER");
        if(at==std::string::npos)return {};
        return s.insert(at,own);
    }
    void hero_view_init(){                              // with the heroes' pipelines (hero_dress_init)
        if(!hero_view_wanted()||!dress_pipes.view||!dress_pipes.view_rt)return;
        const auto d=tex_desc(kViewShadowSize,kViewShadowSize,DXGI_FORMAT_R32_TYPELESS,1,1,D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL);
        D3D12_CLEAR_VALUE far_{};
        far_.Format=kDepth;far_.DepthStencil.Depth=1.f;
        view_shadow=committed(d,D3D12_HEAP_TYPE_DEFAULT,view_shadow_state,&far_,"viewmodel shadow");
        D3D12_DESCRIPTOR_HEAP_DESC hd{D3D12_DESCRIPTOR_HEAP_TYPE_DSV,1,D3D12_DESCRIPTOR_HEAP_FLAG_NONE,0};
        check(device->CreateDescriptorHeap(&hd,__uuidof(ID3D12DescriptorHeap),reinterpret_cast<void**>(view_shadow_heap.put())),"viewmodel shadow view");
        D3D12_DEPTH_STENCIL_VIEW_DESC v{};
        v.Format=kDepth;v.ViewDimension=D3D12_DSV_DIMENSION_TEXTURE2D;
        device->CreateDepthStencilView(view_shadow.get(),&v,view_shadow_heap->GetCPUDescriptorHandleForHeapStart());
        view_constants_p=map_buffer(view_constants,uint64_t(kFrameContexts)*4*hero::HeroDressGpu::kCbStride,"viewmodel constants");
        view_movers_p=map_buffer(view_movers,uint64_t(kFrameContexts)*4*viewmodel::kNodes*sizeof(hero::Mover),"viewmodel movers");
        view_looks_p=map_buffer(view_looks,uint64_t(kFrameContexts)*4*(kDrawStride+kViewLook*16),"viewmodel light");
        hero_dress_pipe(8);hero_dress_pipe(9);
        view_ok=true;
    }

    static bool hero_view_text(const std::string& name,std::string& out){
        static const std::vector<std::filesystem::path> folders=[]{
            std::vector<std::filesystem::path> f;
            if(auto own=gdl::env_path("GDL_VIEWMODEL_MOVES");!own.empty())f.push_back(own);
            f.push_back(executable_folder()+"/fx/viewmodels");
            f.push_back("assets/fx/viewmodels");
            return f;
        }();
        for(const auto& folder:folders){
            std::vector<uint8_t> d;
            if(!hero::read_bytes(folder/(name+".txt"),d))continue;
            out.assign(d.begin(),d.end());
            return true;
        }
        return false;
    }
    // Radii of the bones from the skin about them.
    static void hero_view_bones(ViewStage& s){
        using viewmodel::V;
        const auto& m=s.model;
        for(int side=0;side<2;++side){
            const int arm=side*viewmodel::kArm;
            const auto at=[&](int k){return m.rest[size_t(arm+k)].o;};
            auto& out=s.bones[size_t(side)];
            const V elbow=at(viewmodel::kFore),wrist=at(viewmodel::kHand),mid=viewmodel::mix(elbow,wrist,.5f);
            out.push_back({arm+viewmodel::kFore,elbow,mid});out.push_back({arm+viewmodel::kTwist,mid,wrist});
            for(int i=1;i<5;++i)out.push_back({arm+viewmodel::kHand,wrist,at(viewmodel::kFinger+3*i)});
            for(int i=0;i<5;++i)for(int j=0;j<3;++j){
                const int k=viewmodel::kFinger+3*i+j;
                // the last bone of a finger lies along its own axis: a thumb is bent there, and the line of the bone before leaves it by the nail
                const V a=at(k),b=j<2?at(k+1):a+m.rest[size_t(arm+k)].y*(viewmodel::length(a-at(k-1))*.85f);
                out.push_back({arm+k,a,b});
            }
        }
        std::array<std::vector<std::vector<float>>,2> away;
        std::array<std::vector<float>,2> reach;             // how far the skin goes along the bone
        for(size_t side=0;side<2;++side){away[side].resize(s.bones[side].size());reach[side].resize(s.bones[side].size());}
        for(uint32_t i=0;i<m.points;++i){
            hero::DressFigure f;
            std::memcpy(&f,m.geometry.data()+m.figure_at()+i*sizeof f,sizeof f);
            const size_t k=size_t(std::max_element(f.weight,f.weight+4)-f.weight);
            if(f.weight[k]<160||f.node[k]>=2*viewmodel::kArm)continue;
            const size_t side=f.node[k]>=viewmodel::kArm;
            const V p{f.place[0],f.place[1],f.place[2]};
            float best=1;size_t which=~size_t(0);
            for(size_t b=0;b<s.bones[side].size();++b){
                const auto& bone=s.bones[side][b];
                if(bone.node!=int(f.node[k]))continue;
                const V ab=bone.b-bone.a;
                const float t=std::clamp(viewmodel::dot(p-bone.a,ab)/std::max(viewmodel::dot(ab,ab),1e-9f),0.f,1.f),l=viewmodel::length(p-bone.a-ab*t);
                if(l<best){best=l;which=b;}
            }
            if(which>=away[side].size())continue;
            away[side][which].push_back(best);
            const auto& bone=s.bones[side][which];
            reach[side][which]=std::max(reach[side][which],viewmodel::dot(p-bone.a,viewmodel::unit(bone.b-bone.a)));
        }
        for(size_t side=0;side<2;++side)for(size_t b=0;b<s.bones[side].size();++b){
            auto& l=away[side][b];
            if(l.size()<8)continue;
            std::nth_element(l.begin(),l.begin()+ptrdiff_t(l.size()/2),l.end());
            auto& bone=s.bones[side][b];
            bone.radius=std::clamp(l[l.size()/2]*.94f,.003f,.09f);
            const int k=bone.node-int(side)*viewmodel::kArm-viewmodel::kFinger;
            if(k<0||k%3!=2)continue;                        // the round end of a finger stays inside the skin
            const float whole=viewmodel::length(bone.b-bone.a);
            bone.b=bone.a+(bone.b-bone.a)*(std::clamp(reach[side][b]-bone.radius,.2f*whole,whole)/std::max(whole,1e-6f));
        }
    }
    // Any thread. `path`: of the hero's pack.
    std::shared_ptr<ViewStage> hero_view_stage(const std::filesystem::path& path,unsigned cls,unsigned,const DressStage*){
        if(!hero_view_wanted()||cls>=view_stages.size())return {};
        const std::lock_guard one(view_locks[cls]);
        if(auto had=view_stages[cls].lock())return had;
        auto folder=gdl::env_path("GDL_VIEWMODEL_DIR");
        if(folder.empty())folder=path.parent_path().parent_path()/"viewmodels";
        const auto file=folder/(std::string(hero_codes[cls])+".gdv");
        std::error_code ec;
        if(!std::filesystem::is_regular_file(file,ec))return {};
        auto out=std::make_shared<ViewStage>();
        auto& m=out->model;
        if(!m.read(file))return {};
        if(m.cls!=cls||!m.sets){
            std::fprintf(stderr,"scene renderer: %s is %s\n",file.string().c_str(),m.sets?"another hero's":"of the old format");
            return {};
        }
        std::string text;
        if(!hero_view_text(hero_codes[cls],text)||!out->moves.parse(text,hero_view_text)){
            std::fprintf(stderr,"scene renderer: moves of the %s viewmodel: %s\n",hero_names[cls],out->moves.error.empty()?"missing":out->moves.error.c_str());
            return {};
        }
        out->moves.fit(m);
        for(uint32_t k=0;k<m.sets;++k)for(size_t i=0;i<3;++i){
            hero::HeroTexture t;
            const auto& at=m.picture[k][i];
            if(!t.parse(m.geometry.data()+at.at,at.bytes)||t.layers!=1){
                std::fprintf(stderr,"scene renderer: a picture of %s is damaged\n",file.string().c_str());
                return {};
            }
            out->maps[k][i]=hero_dress_texture(t);
        }
        hero_view_bones(*out);
        out->parts.resize(m.parts);
        std::memcpy(out->parts.data(),m.part_data(),m.parts*sizeof(hero::DressPart));
        out->look=m.points*sizeof(hero::DressFigure);
        out->index=out->look+m.points*sizeof(hero::DressLook);
        out->bytes=out->index+m.indices*sizeof(uint32_t);
        std::memcpy(map_buffer(out->upload,out->bytes,"viewmodel upload"),m.geometry.data()+m.figure_at(),out->bytes);
        out->buffer=committed(buffer_desc(out->bytes),D3D12_HEAP_TYPE_DEFAULT,D3D12_RESOURCE_STATE_COMMON,nullptr,"viewmodel");
        m.geometry.clear();m.geometry.shrink_to_fit();
        view_stages[cls]=out;
        return out;
    }
    void hero_view_forget(){for(auto& g:view_gpu)g=ViewGpu{};view_shadow_srv=0;}       // the descriptors of the last level are gone
    // Pictures and tables of a player's hands in this level (render thread, command list open).
    bool hero_view_install(ViewStage& s,ViewGpu& g){
        if(!view_ok||!dress_library.ok||s.broken)return false;
        if(s.installed&&g.tabled==&s&&g.table[0]&&view_shadow_srv)return true;
        if(next_srv+16>kSrvHeroEnd)return false;
        if(!view_shadow_srv){
            view_shadow_srv=next_srv++;
            D3D12_SHADER_RESOURCE_VIEW_DESC v{};
            v.Format=DXGI_FORMAT_R32_FLOAT;v.ViewDimension=D3D12_SRV_DIMENSION_TEXTURE2DARRAY;
            v.Shader4ComponentMapping=D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
            v.Texture2DArray.MipLevels=1;v.Texture2DArray.ArraySize=1;
            device->CreateShaderResourceView(view_shadow.get(),&v,srv_cpu(view_shadow_srv));
        }
        if(!s.installed){
            for(uint32_t k=0;k<s.model.sets;++k)for(size_t i=0;i<3;++i){
                s.own[k][i]=install(*s.maps[k][i],0,kSrvHeroEnd);
                if(!s.own[k][i].valid){s.broken=true;return false;}
            }
            s.installed=true;
        }
        if(!g.look)g.look=committed(buffer_desc(kViewLook*16),D3D12_HEAP_TYPE_DEFAULT,D3D12_RESOURCE_STATE_COMMON,nullptr,"viewmodel light");
        for(uint32_t k=0;k<s.model.sets;++k){
            const uint32_t at=next_srv++;
            D3D12_SHADER_RESOURCE_VIEW_DESC v{};
            v.Format=DXGI_FORMAT_R32G32B32A32_FLOAT;v.ViewDimension=D3D12_SRV_DIMENSION_BUFFER;
            v.Shader4ComponentMapping=D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
            v.Buffer.NumElements=kViewLook;
            device->CreateShaderResourceView(g.look.get(),&v,srv_cpu(at));
            for(auto* t:{dress_library.maps[1].get(),dress_library.maps[2].get(),s.maps[k][1].get()})
                if(!install(*t,0,kSrvHeroEnd).valid){s.broken=true;return false;}
            g.table[k]=at;
        }
        g.tabled=&s;
        return true;
    }
    ViewGpu* hero_view(const HeroInstance& h){
        auto& g=view_gpu[&h-heroes.data()];
        return h.arm_mask&&g.on?&g:nullptr;
    }
    const ViewGpu* hero_view(const HeroInstance& h)const{
        const auto& g=view_gpu[&h-heroes.data()];
        return h.arm_mask&&g.on?&g:nullptr;
    }
    static Mat34 hero_view_matrix(const viewmodel::Frame& f){return {{f.x.x,f.x.y,f.x.z,f.y.x,f.y.y,f.y.z,f.z.x,f.z.y,f.z.z,f.o.x,f.o.y,f.o.z}};}

    // Once per picture, before anything is lit or drawn: the player's hands move on and their points are placed.
    void hero_view_advance(const GuestRam& ram,const SceneFrame& f){
        for(unsigned slot=0;slot<4;++slot){
            auto& h=heroes[slot];
            auto& g=view_gpu[slot];
            g.on=false;
            if(int(slot)!=f.first_person_slot||!h.ready||!h.arm_mask||!h.solved()||!h.asset||!h.asset->view||!dress_compute||!hero_view_install(*h.asset->view,g)){
                if(g.picture+1<hero_picture){g.has_last_extra=g.has_last_bow=false;}
                continue;
            }
            auto& s=*h.asset->view;
            const auto& m=s.model;
            const auto& me=f.heroes[slot];
            if(g.owner!=&s){g.hands.reset();g.owner=&s;g.placed=false;g.clock=-1;g.has_extra=g.has_last_extra=g.has_last_bow=false;g.bow_node=0;}
            const bool consecutive=g.placed&&g.picture+1==hero_picture;
            const bool had_extra=g.has_extra;
            const Mat34 prev_hand=g.extra_hand;
            const uint32_t prev_bow_node=g.bow_node;
            const Mat34 prev_bow=g.bow;
            // ---- what the hands are told
            viewmodel::Input in;
            in.clip=me.clip;in.play=me.clip_play;in.clip_end=me.clip_end;in.clock=f.state.game_time;
            const auto& eye=f.view.cam_matrix;
            const float lx=std::hypot(eye[6],eye[7],eye[8]);
            in.yaw=std::atan2(eye[6],eye[8]);in.pitch=std::asin(std::clamp(eye[7]/std::max(lx,1.e-6f),-1.f,1.f));
            auto& nod=FirstPersonCamera::nods[slot&3u];
            in.yaw-=nod.applied[1];in.pitch-=nod.applied[0];    // the eye's own start at a blow is no turn of his
            in.feet={me.feet[0]*kViewUnit,me.feet[1]*kViewUnit,me.feet[2]*kViewUnit};
            in.health=me.health;in.reduced_motion=spfx.reduced_motion;
            const Mat34* held=nullptr;
            // The projectile joint disappears on release. Its transform still
            // anchors pickups, but its visibility is independent of the hands.
            for(const auto& part:f.hero_rig)if(part.slot==slot&&(part.obj_id>>16)==h.model&&hero_part(part.obj_id)==h.asset->held)held=&part.world;
            const bool bomber=m.cls%8==7;
            // The super shot puts a crossbow on the wrist (player_powers.c, +0x688), the hammer its own shaft into the hand: never both weapons
            // in one fist. With a crossbow nobody throws: the hand stays and takes the recoil.
            const uint32_t player=0x8021E3F0u+slot*0x964u,given=ram.ok(player,0x964u)?ram.u32(player+0xF4u):0u;
            g.bow_node=given&0x100000u?ram.u32(player+0x688u):0u;
            in.weapon=(given&0x10100000u)==0;
            if(g.bow_node&&in.clip.rfind("THROW",0)==0&&in.clip.rfind("THROWPOTION",0)!=0){
                if(in.clip.back()>='0'&&in.clip.back()<='9'&&g.bow_play!=in.play){g.bow_play=in.play;g.recoil=1;}
                in.clip="READY";in.play=0x7B0Bu;
            }
            // A blow of his that met a body in front of him since the last picture: the hands feel it.
            for(const auto& hit:f.gore.hits){
                if(hit.source!=BlowSource::kMelee||!(hit.born>g.blow)||hit.born>f.state.game_time||f.state.game_time-hit.born>.15f)continue;
                const float dx=hit.pivot[0]-me.feet[0],dz=hit.pivot[2]-me.feet[2];
                if(dx*dx+dz*dz>81.f||dx*eye[6]+dz*eye[8]<0)continue;
                g.blow=hit.born;++g.blows;
                in.blow_strength=std::clamp(.45f+hit.strength,0.f,1.f);
            }
            if(g.blow>f.state.game_time)g.blow=-1;      // another game
            in.blow=g.blows;
            g.hands.step(m,s.moves,in,g.out);
            nod.kick[0]=g.out.kick.x;nod.kick[1]=g.out.kick.y;nod.kick[2]=g.out.kick.z;
            nod.lean[0]=g.out.lean.x/kViewUnit;nod.lean[1]=g.out.lean.y/kViewUnit;nod.lean[2]=g.out.lean.z/kViewUnit;
            nod.stride=g.out.stride;++nod.serial;
            if(bomber&&!g.out.show[viewmodel::kGroupOff])g.out.lit=0;
            // ---- the lens: its own angle, whatever the player's field of view is
            const float half=std::tan(std::clamp(s.moves.number("lens",0,58),20.f,110.f)*.00872664626f);
            const float focal=192.f/half*(f.first_person_zoom>0?f.first_person_zoom:1.f);
            const float sx=focal/f.view.xscale*kViewScale,sy=focal/f.view.yscale*kViewScale;
            g.last_lens=g.placed?g.lens:Mat34{};
            const float up=192.f*f.first_person_lift/f.view.yscale*kViewScale;      // as if the lens were moved up on its plate
            g.lens={{sx,0,0,0,sy,0,0,up,kViewScale,0,0,0}};
            if(!g.placed)g.last_lens=g.lens;
            // ---- points for lights and sparks
            // A conjured light sits above the palm. The grimoire follows its
            // own animated frame, with +X emerging from the open pages.
            // Let the orb rise from the hand when it opens. A palm brought
            // across the body during an attack retains the tighter anchor.
            if(m.cls==2){
                auto& hand=g.out.hand[1];
                const float lift=std::clamp((-hand.o.x-.08f)*7.f,0.f,1.f);
                g.out.palm=hand.at({.005f,.045f,-.140f})+viewmodel::V{0,.069f*lift,0};
            }
            if(m.cls==10)g.out.palm=(g.out.node[viewmodel::kOff]*m.rest[viewmodel::kOff]).at({.105f,0,.039f});
            const auto back=hero_inverse(f.view.view_matrix);
            const auto world=[&](viewmodel::V p){return hero::transform(back,hero::Vec{p.x*sx,p.y*sy+p.z*up,p.z*kViewScale});};
            g.tip=world(g.out.tip);g.palm=world(g.out.palm);g.fuse=world(g.out.fuse);
            g.unit=kViewUnit*sx;
            g.offset_unit=kViewUnit*kViewScale;
            // ---- a weapon of the arcade's own in this hand (a power-up): it goes where the hero's weapon would be
            g.has_extra=false;
            g.has_last_extra=false;
            if(held){
                const auto bind=h.asset->warrior?h.asset->warrior->inverse[h.asset->held]:h.asset->outfit->inverse[h.asset->held];
                const auto pose=hero::compose(*held,bind);
                const auto inv_pose=hero_inverse(pose);
                const auto hand=hero::compose(g.lens,hero::compose(hero_view_matrix(g.out.main),hero_view_matrix(m.bind)));
                g.extra=hero::compose(hand,inv_pose);
                g.has_extra=std::all_of(g.extra.begin(),g.extra.end(),[](float x){return std::isfinite(x);});
                if(g.has_extra){
                    g.extra_hand=hand;
                    if(consecutive&&had_extra){
                        g.last_extra=hero::compose(prev_hand,inv_pose);
                        g.has_last_extra=std::all_of(g.last_extra.begin(),g.last_extra.end(),[](float x){return std::isfinite(x);});
                    }
                }
            }
            g.has_last_bow=false;
            if(g.bow_node){
                using viewmodel::V;
                g.out.show[viewmodel::kGroupArrow]=false;
                const auto& fist=g.out.hand[0];
                const float dt=g.bow_clock<0||!g.placed?1.f:std::clamp(f.state.game_time-g.bow_clock,0.f,1.f),follow=-std::expm1(-dt*1.6f);
                g.bow_clock=f.state.game_time;
                g.recoil*=std::exp(-dt*9.f);
                for(V viewmodel::Frame::*axis:{&viewmodel::Frame::x,&viewmodel::Frame::y,&viewmodel::Frame::z})g.calm.*axis=dt>=1?fist.*axis:g.calm.*axis+(fist.*axis-g.calm.*axis)*follow;
                const V turn=(viewmodel::cross(g.calm.x,fist.x)+viewmodel::cross(g.calm.y,fist.y)+viewmodel::cross(g.calm.z,fist.z))*.5f;
                // It lies on the fist and looks where the eye looks, a little inwards; of the hand's turns it takes a third.
                const auto go=[&](V v){return viewmodel::unit(v+viewmodel::cross(turn*.35f,v));};
                const V ahead=go(viewmodel::unit(V{-.10f,.03f+.10f*g.recoil,1})),right=viewmodel::unit(viewmodel::cross(go(V{.05f,1,0}),ahead)),up=viewmodel::cross(ahead,right);
                constexpr float size=.62f*kViewUnit;    // its own axes: x to the side, the point at -y, z up
                viewmodel::Frame at{right*size,ahead*-size,up*size,{}};
                at.o=fist.at({0,.085f,-.035f})+up*.075f-ahead*(.055f*g.recoil)-at.dir({0,-.25f,.05f});
                g.bow=hero::compose(g.lens,hero_view_matrix(at));
                if(consecutive&&prev_bow_node==g.bow_node){
                    g.last_bow=prev_bow;
                    g.has_last_bow=true;
                }
            }else g.bow_clock=-1;
            hero_view_build(slot,s,g);
            g.on=g.placed;
            if(!g.on)continue;
            hero_view_light(slot,s,g,ram,f);
            hero_view_shade(slot,s,g,f);
            if(pass_on)gpu_mark("viewmodel_build");
        }
    }
    // What the light has to know: the colour of the player, lamps near him, what glows in his hand, the swing of the blade and where
    // fingers, grip and forearms are.
    void hero_view_light(unsigned slot,const ViewStage& s,ViewGpu& g,const GuestRam& ram,const SceneFrame& f){
        const auto& h=heroes[slot];
        const auto& m=s.model;
        const bool quiet=spfx.reduced_motion||!spfx.flash;
        float row[kViewLook][4]{};
        const auto put=[](float* to,float x,float y,float z,float w){to[0]=x;to[1]=y;to[2]=z;to[3]=w;};
        const auto seen=[&](viewmodel::V p){return viewmodel::V{p.x*g.lens[0],p.y*g.lens[4]+p.z*g.lens[7],p.z*g.lens[8]};};    // the space of the pixels (trails)
        const auto iso=[&](viewmodel::V p){return p*kViewScale;};                                                                // isotropic eye space (shading, capsules, shadows)
        const float size=kViewScale,far_=1.f/(kViewUnit*kViewScale);
        static constexpr float dye[]={1,0,2,3};
        // ---- torches, fires, spells. Ray-traced frames light the hands with everything else.
        unsigned lamps=0;
        if(!rt_frame){
            gdl::rt::Params p;
            p.level=2;
            gather_dynamic_lights(ram,f,f.view,p);
            for(unsigned k=0;k<p.light_count&&lamps<kViewLamps;++k){
                const auto& l=p.lights[k];
                const float* at=l.position_range;
                if(l.direction_kind[3]>.5f||at[0]*at[0]+at[1]*at[1]+at[2]*at[2]<1.7f)continue;      // his own: below
                put(row[9+2*lamps],at[0],at[1],at[2],at[3]);
                std::copy_n(l.color_intensity,4,row[10+2*lamps]);
                ++lamps;
            }
        }
        put(row[0],dye[h.colour&3],float(lamps),quiet?0.f:f.state.game_time,far_);
        // ---- the light in the hand
        const bool bomber=m.cls%8==7;
        const float beat=quiet?1.f:.93f+.07f*std::sin(f.state.game_time*4.1f+float(slot)*2.1f);
        if(h.spell_node){
            const auto p=iso(g.out.palm);const auto c=hero_magic_colour(m.cls,h.colour);
            put(row[1],p.x,p.y,p.z,.28f*size);put(row[2],c.x,c.y,c.z,(m.cls==10?1.10f:1.42f)*beat);
        }else if(bomber&&g.out.show[viewmodel::kGroupOff]&&g.out.lit>.01f){
            const auto p=iso(g.out.fuse);
            const float flicker=quiet?1.f:.86f+.14f*std::sin(f.state.game_time*19.f)*std::cos(f.state.game_time*11.3f);
            put(row[1],p.x,p.y,p.z,.20f*size);put(row[2],1.f,.49f,.095f,1.5f*flicker*g.out.lit);
        }else if(!bomber&&m.glow[3]>0&&g.out.show[viewmodel::kGroupMain]){       // a bomber's cap would dye the stick whenever the bomb is gone
            const auto p=iso(g.out.tip);const auto c=m.cls==2?hero_magic_colour(2,h.colour):hero::Vec{m.glow[0],m.glow[1],m.glow[2]};
            put(row[1],p.x,p.y,p.z,.34f*size);put(row[2],c.x,c.y,c.z,1.3f*m.glow[3]*beat);
        }
        // ---- the blade
        const float dt=g.clock<0?0.f:f.state.game_time-g.clock;
        const auto guard=g.out.main.at(m.edge[0]),point=g.out.main.at(m.edge[1]);
        if(dt>1e-4f){
            const float speed=dt<.1f&&g.out.show[viewmodel::kGroupMain]?viewmodel::length(point-g.point)/dt:0.f;       // metres a second
            const float now=viewmodel::smooth((speed-2.5f)/6.f);
            g.glint=now>.05f?std::min(g.glint+dt*6.f,1.3f):-.15f;
            g.swing=std::max(now,g.swing-dt*7.f);
        }
        // The head goes a little way with a swing or a throw and comes back, so that a blow in the air has weight too. What a track says of the
        // eye, and a blow that met something, come on top.
        if(dt>1e-4f&&dt<.1f){
            viewmodel::V go=g.out.show[viewmodel::kGroupMain]?point-g.point:viewmodel::V{};
            for(int k=0;k<2;++k)if(const auto by=(g.out.hand[k].o-g.reach[k])*1.5f;viewmodel::length(by)>viewmodel::length(go))go=by;
            const float speed=viewmodel::length(go)/dt;
            go=go*(viewmodel::smooth((speed-2.2f)/5.f)*std::min(1.f,9.f/std::max(speed,1e-3f))/dt);
            const viewmodel::V push{go.y*.85f,go.x*.85f,-go.x*.40f};
            for(int n=std::max(1,int(std::ceil(dt*120))),k=0;k<n;++k){
                g.nod_speed=g.nod_speed+(push-g.nod*150.f-g.nod_speed*17.f)*(dt/float(n));
                g.nod=g.nod+g.nod_speed*(dt/float(n));
            }
            const float far_=viewmodel::length(g.nod);
            if(far_>.03f)g.nod=g.nod*(.03f/far_);
        }else if(!(dt>=0&&dt<=1e-4f))g.nod=g.nod_speed={};
        auto& head=FirstPersonCamera::nods[slot&3u];
        const float share=spfx.reduced_motion?.25f:1.f;
        head.kick[0]+=g.nod.x*share;head.kick[1]+=g.nod.y*share;head.kick[2]+=g.nod.z*share;
        for(int k=0;k<2;++k)g.reach[k]=g.out.hand[k].o;
        g.point=point;g.clock=f.state.game_time;
        const auto a=seen(guard),b=seen(point),ai=iso(guard),bi=iso(point);
        if(dt<0||dt>.1f||quiet||!g.out.show[viewmodel::kGroupMain]||m.arrow>0)g.wakes=0;
        else if(dt>1e-4f){
            g.wakes=std::min(g.wakes+1,unsigned(g.wake.size()));
            for(unsigned k=g.wakes;--k;)g.wake[k]=g.wake[k-1];
            g.wake[0]={{a.x,a.y,a.z},{b.x,b.y,b.z},f.state.game_time,g.swing};
        }
        put(row[3],ai.x,ai.y,ai.z,quiet?0.f:g.swing);put(row[4],bi.x,bi.y,bi.z,g.glint);
        put(row[5],.55f,1.f,.9f,bomber?std::max(g.out.lit,0.f):beat);
        // ---- bones
        unsigned n=0;
        const auto capsule=[&](viewmodel::V p,viewmodel::V q,float r){
            if(n>=kViewCapsules)return;
            const auto u=iso(p),v=iso(q);
            put(row[21+2*n],u.x,u.y,u.z,r*size);put(row[22+2*n],v.x,v.y,v.z,r*size);++n;
        };
        if(g.out.show[viewmodel::kGroupMain])capsule(g.out.main.at({0,-.11f,0}),g.out.main.at({0,.11f,0}),m.radius);
        row[6][0]=float(n);
        for(int side=0;side<2;++side){
            const unsigned first=n;
            hero::Vec low{1e9f,1e9f,1e9f},high{-1e9f,-1e9f,-1e9f};
            for(const auto& bone:s.bones[size_t(side)]){
                const auto& to=g.out.node[size_t(bone.node)];
                capsule(to.at(bone.a),to.at(bone.b),bone.radius);
            }
            for(unsigned k=21+2*first;k<21+2*n;++k){
                const float* p=row[k];
                low={std::min(low.x,p[0]-p[3]),std::min(low.y,p[1]-p[3]),std::min(low.z,p[2]-p[3])};
                high={std::max(high.x,p[0]+p[3]),std::max(high.y,p[1]+p[3]),std::max(high.z,p[2]+p[3])};
            }
            row[6][1+side]=float(n-first);
            if(n>first)put(row[7+side],.5f*(low.x+high.x),.5f*(low.y+high.y),.5f*(low.z+high.z),.5f*hero::length(high-low)+.05f*size);
        }
        const uint64_t cell=(uint64_t(ctx_index)*4+slot)*(kDrawStride+kViewLook*16)+kDrawStride;
        std::memcpy(view_looks_p+cell,row,sizeof row);
        cmd->CopyBufferRegion(g.look.get(),0,view_looks.get(),cell,sizeof row);
        const auto ready=transition(g.look.get(),D3D12_RESOURCE_STATE_COPY_DEST,D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
        cmd->ResourceBarrier(1,&ready);
    }
    // The hands and what they hold shade each other: a map of their own, fine enough for a finger on a grip. The key light keeps its
    // place beside the camera, as for every hero (hero_dress_shadows).
    void hero_view_shade(unsigned slot,const ViewStage& s,ViewGpu& g,const SceneFrame& f){
        const float size=1.6f*kViewScale,step=size/kViewShadowSize;
        const hero::Vec centre{0,-.12f*kViewScale,.42f*kViewScale};
        const float* l=f.state.light_vec;
        const hero::Vec z=hero::unit({-.66f-.42f*l[0],.72f-.42f*l[1],-.54f-.42f*l[2]})*-1.f,x=hero::unit(hero::cross({0,1,0},z)),y=hero::cross(z,x);
        const auto row=[&](float* to,hero::Vec axis){to[0]=axis.x/size;to[1]=axis.y/size;to[2]=axis.z/size;to[3]=.5f-hero::dot(axis,centre)/size;};
        row(g.shadow[0],x);row(g.shadow[1],y);row(g.shadow[2],z);
        g.shadow[3][0]=float(kViewShadowSize);g.shadow[3][1]=1.4f*step;g.shadow[3][2]=1.5f*1.85f;g.shadow[3][3]=1.3f/kViewShadowSize;
        const auto turn=[&](D3D12_RESOURCE_STATES to){
            if(view_shadow_state==to)return;
            const auto b=transition(view_shadow.get(),view_shadow_state,to);
            cmd->ResourceBarrier(1,&b);
            view_shadow_state=to;
        };
        turn(D3D12_RESOURCE_STATE_DEPTH_WRITE);
        ID3D12DescriptorHeap* const heaps[]={srv_heap.get()};
        cmd->SetDescriptorHeaps(1,heaps);
        set_graphics_root_signature(root.get());
        cmd->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        const D3D12_VIEWPORT vp{0,0,float(kViewShadowSize),float(kViewShadowSize),0,1};
        const D3D12_RECT all{0,0,LONG(kViewShadowSize),LONG(kViewShadowSize)};
        cmd->RSSetViewports(1,&vp);cmd->RSSetScissorRects(1,&all);
        const auto target=view_shadow_heap->GetCPUDescriptorHandleForHeapStart();
        cmd->OMSetRenderTargets(0,nullptr,FALSE,&target);
        cmd->ClearDepthStencilView(target,D3D12_CLEAR_FLAG_DEPTH,1.f,0,0,nullptr);
        DrawCB cb{};
        const Mat34 iso{{kViewScale,0,0, 0,kViewScale,0, 0,0,kViewScale, 0,0,0}};
        rows_from(iso,cb.mv);
        std::memcpy(cb.stain_sphere,g.shadow,sizeof g.shadow);
        const uint64_t at=(uint64_t(ctx_index)*4+slot)*(kDrawStride+kViewLook*16);
        std::memcpy(view_looks_p+at,&cb,sizeof cb);
        cmd->SetGraphicsRootConstantBufferView(0,view_looks->GetGPUVirtualAddress()+at);
        hero_view_bind(s,g);
        set_pipeline_state(dress_pipes.shadow[0].get());
        hero_view_parts(s,g,[&](const hero::DressPart& p){cmd->DrawIndexedInstanced(p.count,1,p.first,0,0);});
        turn(D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
        if(scissor_cur.right>scissor_cur.left)cmd->RSSetScissorRects(1,&scissor_cur);
        else{const D3D12_RECT whole{0,0,LONG(opt.width),LONG(opt.height)};cmd->RSSetScissorRects(1,&whole);}
        reset_graphics_bindings();
        bound_vb=-1;
    }
    // His own body is behind the lens: the light of the place is read in the picture ahead of him, past his hands.
    static void hero_view_meter(const ViewState& v,float* chest,float& height){
        chest[0]=chest[1]=0;chest[2]=std::max(1.2f,1.5f*v.near_z);
        height=230.f*chest[2]/v.yscale;
    }
    static void hero_view_place(float* p){p[0]=0;p[1]=-.45f;p[2]=.15f;p[3]=.6f;}        // where he stands and how tall he is, for lights that run over him
    void hero_view_build(unsigned slot,ViewStage& s,ViewGpu& g){
        const auto& m=s.model;
        if(!s.copied){
            cmd->CopyBufferRegion(s.buffer.get(),0,s.upload.get(),0,s.bytes);
            const auto ready=transition(s.buffer.get(),D3D12_RESOURCE_STATE_COPY_DEST,
                D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE|D3D12_RESOURCE_STATE_VERTEX_AND_CONSTANT_BUFFER|D3D12_RESOURCE_STATE_INDEX_BUFFER);
            cmd->ResourceBarrier(1,&ready);
            fx->pending_uploads.push_back(std::move(s.upload));
            s.copied=true;
        }
        if(g.capacity<m.points){
            for(auto& r:g.vertices)hero_replace(r,size_t(m.points)*sizeof(Vertex),D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS,"viewmodel vertices");
            g.capacity=m.points;g.placed=false;
        }
        if(g.picture!=hero_picture){
            g.moved=g.placed&&g.picture+1==hero_picture;
            g.now^=1;
            g.picture=hero_picture;
        }
        hero::DressConstants cb{};
        cb.count=m.points;cb.unit=1;
        const uint64_t cell=uint64_t(ctx_index)*4+slot;
        std::memcpy(view_constants_p+cell*hero::HeroDressGpu::kCbStride,&cb,sizeof cb);
        auto* to=reinterpret_cast<hero::Mover*>(view_movers_p+cell*viewmodel::kNodes*sizeof(hero::Mover));
        for(int k=0;k<viewmodel::kNodes;++k){
            const auto& n=g.out.node[size_t(k)];
            const viewmodel::V column[]={n.x,n.y,n.z,n.o};
            hero::Mover v{};
            for(int c=0;c<4;++c){v.row[0][c]=column[c].x;v.row[1][c]=column[c].y;v.row[2][c]=column[c].z;}
            const auto q=viewmodel::rotation(n);
            v.turn[0]=q.x;v.turn[1]=q.y;v.turn[2]=q.z;v.turn[3]=q.w;
            to[k]=v;
        }
        auto* out=g.vertices[g.now].get();
        const auto open=transition(out,D3D12_RESOURCE_STATE_COMMON,D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
        cmd->ResourceBarrier(1,&open);
        const auto geometry=s.buffer->GetGPUVirtualAddress();
        dress_compute->run(cmd.get(),view_constants->GetGPUVirtualAddress()+cell*hero::HeroDressGpu::kCbStride,geometry,
                           view_movers->GetGPUVirtualAddress()+cell*viewmodel::kNodes*sizeof(hero::Mover),geometry,out->GetGPUVirtualAddress(),m.points,true);
        bound_pso=nullptr;
        const auto close=transition(out,D3D12_RESOURCE_STATE_UNORDERED_ACCESS,D3D12_RESOURCE_STATE_VERTEX_AND_CONSTANT_BUFFER);
        cmd->ResourceBarrier(1,&close);
        g.placed=true;
    }
    void hero_view_bind(const ViewStage& s,const ViewGpu& g){
        const UINT n=UINT(s.model.points);
        const auto geometry=s.buffer->GetGPUVirtualAddress();
        const D3D12_VERTEX_BUFFER_VIEW streams[]={
            {g.vertices[g.now]->GetGPUVirtualAddress(),UINT(n*sizeof(Vertex)),sizeof(Vertex)},
            {g.vertices[hero_history&&g.moved?g.now^1:g.now]->GetGPUVirtualAddress(),UINT(n*sizeof(Vertex)),sizeof(Vertex)},
            {geometry+s.look,UINT(n*sizeof(hero::DressLook)),sizeof(hero::DressLook)}};
        cmd->IASetVertexBuffers(0,3,streams);
        const D3D12_INDEX_BUFFER_VIEW ib{geometry+s.index,UINT(s.model.indices*sizeof(uint32_t)),DXGI_FORMAT_R32_UINT};
        cmd->IASetIndexBuffer(&ib);
        bound_vb=-1;
    }
    template<class Each> void hero_view_parts(const ViewStage& s,const ViewGpu& g,const Each& each){
        for(const auto& p:s.parts)if(p.count&&g.out.show[p.reserved[0]&3u])each(p);
    }
    bool hero_view_draw(const HeroInstance& h,const DrawCB& src,const DrawState& state,bool fog_on){
        auto& g=*hero_view(h);
        const auto& s=*h.asset->view;
        if(!g.table[0]||draw_count+s.parts.size()+4>kMaxDraws)return false;
        if(pass_on)gpu_mark("objects");
        DrawCB base=src;
        rows_from(g.lens,base.mv);rows_from(hero_history?g.last_lens:g.lens,base.pmv);
        base.shademode=8;base.rtpad[2]&=~1u;
        const auto put=[](float* to,float x,float y,float z,float w){to[0]=x;to[1]=y;to[2]=z;to[3]=w;};
        put(base.matmap,-1.f,1.f,dress_gamma,1.f);
        put(base.mattint,1.f,1.f,1.f,1.f);
        std::memcpy(base.stain_sphere,g.shadow,sizeof g.shadow);
        for(unsigned k=0;k<4;++k)put(base.stain_pigment[k],1.f,1.f,1.f,0.f);
        set_graphics_root_descriptor_table(6,view_shadow_srv);
        auto* const was=override_pso;
        bool all=true;
        hero_view_bind(s,g);
        hero_view_parts(s,g,[&](const hero::DressPart& p){
            if(!all)return;
            DrawCB cb=base;
            put(cb.relief,float(p.flags|8u),0.f,float(p.texture),0);
            const uint32_t set=p.reserved[1];
            const bool painted=p.texture==hero::DressPart::kFile;
            Tex picture=s.own[set][0];
            if(!painted)picture.srv=kSrvWhite;
            picture.mat_srv=g.table[set];
            override_pso=hero_dress_pipe(8u|(rt_frame?1u:0u)|(no_motion?2u:0u));
            all=submit(state,cb,&picture,painted?&s.own[set][2]:nullptr,false,fog_on);
            if(!all)return;
            cmd->DrawIndexedInstanced(p.count,1,p.first,0,0);
            stats.triangles+=p.count/3;
        });
        override_pso=was;
        set_graphics_root_descriptor_table(6,ripple_srv_active);
        if(pass_on)gpu_mark("viewmodel");
        return true;
    }
    // The sheet of light a fast blade leaves behind, for some hundredths of a second: a thin line where the point went and a faint veil
    // under it. It stays in the space of the eye, where the swing is, and does not smear when he turns.
    void hero_view_trails(const ViewState& v,float wide_dx){
        static constexpr float kLast=.075f;
        static constexpr unsigned kSteps=5;                 // between two pictures: a swing is a curve
        for(const auto& h:heroes){
            const auto* g=h.ready&&h.drawn&&h.arm_mask?hero_view(h):nullptr;
            if(!g||g->wakes<3||draw_count>=kMaxDraws)continue;
            const auto& m=h.asset->view->model;
            const auto tint=m.glow[3]>0?hero::mix({1,1,1},m.cls==2?hero_magic_colour(2,h.colour):hero::Vec{m.glow[0],m.glow[1],m.glow[2]},.75f):hero::Vec{.80f,.90f,1};
            struct Rung{float at[4][3],gain;};              // veil: from, to; line: from, to
            std::array<Rung,(std::tuple_size_v<decltype(g->wake)>-1)*kSteps+1> rungs;
            unsigned n=0;
            const auto put=[&](hero::Vec guard,hero::Vec point,float age,float power){
                const float left=std::clamp(1.f-age/kLast,0.f,1.f);
                const auto along=[&](float t){return guard+(point-guard)*t;};
                const hero::Vec ends[]={along(1.f-.70f*left),point,along(1.f-.085f*(.3f+.7f*left)),along(1.f+.02f*left)};
                Rung r;
                for(int e=0;e<4;++e){
                    if(!(ends[e].z>std::max(.001f,v.near_z)))return false;
                    const float inv=1.f/ends[e].z;
                    r.at[e][0]=ends[e].x*inv*v.xscale+v.xcenter+wide_dx;r.at[e][1]=ends[e].y*inv*v.yscale+v.ycenter;r.at[e][2]=inv;
                }
                r.gain=power*left*left;
                rungs[n++]=r;
                return true;
            };
            const auto curve=[](hero::Vec a,hero::Vec b,hero::Vec c,hero::Vec d,float t){       // Catmull-Rom from b to c
                return (b*2.f+(c-a)*t+(a*2.f-b*5.f+c*4.f-d)*(t*t)+(b*3.f-a-c*3.f+d)*(t*t*t))*.5f;
            };
            const auto& w=g->wake;
            const float now=w[0].clock;
            bool all=put(w[0].guard,w[0].point,0,w[0].power);
            for(unsigned k=0;all&&k+1<g->wakes&&now-w[k].clock<kLast;++k){
                const auto &a=w[k?k-1:0],&b=w[k],&c=w[k+1],&d=w[std::min(k+2,g->wakes-1)];
                for(unsigned j=1;all&&j<=kSteps;++j){
                    const float t=float(j)/kSteps;
                    all=put(curve(a.guard,b.guard,c.guard,d.guard,t),curve(a.point,b.point,c.point,d.point,t),now-(b.clock+(c.clock-b.clock)*t),b.power+(c.power-b.power)*t);
                }
            }
            float most=0;
            for(unsigned k=0;k<n;++k)most=std::max(most,rungs[k].gain);
            if(n<2||most<.004f)continue;
            uint32_t first=0;
            auto* vv=dyn(12*(n-1),first);
            if(!vv)return;
            const float rgb[]={tint.x,tint.y,tint.z};
            for(unsigned k=0;k+1<n;++k)for(int line=0;line<2;++line){
                const auto corner=[&](unsigned i,int e){    // across it the round profile of Mist: the veil is brightest at the point, the line in its middle
                    const auto& r=rungs[i];
                    const float* p=r.at[2*line+e];
                    screen_vertex(*vv++,p[0],p[1],p[2],line?(e?.98f:-.98f):(e?0.f:-.98f),0,p[0],p[1],rgb,r.gain*(line?.62f:.24f));
                };
                corner(k,0);corner(k,1);corner(k+1,1);corner(k,0);corner(k+1,1);corner(k+1,0);
            }
            DrawState ds=particle_state(0,0x800000u);
            ds.depth_test=true;ds.zwrite=false;ds.blend_src=1;ds.blend_dst=4;
            DrawCB cb{};cb.flags=F_SCREEN|F_HOST_GLOW;cb.spfx[3]=-1;
            const bool was=no_motion;
            no_motion=true;
            bind_vb(1);
            if(submit(ds,cb,nullptr,nullptr,false,false)){cmd->DrawInstanced(12*(n-1),1,first,0);stats.triangles+=4*(n-1);}
            no_motion=was;
        }
    }
    // Rays must not find the arcade's arms: they stand before the lens, squeezed by it, where the new hands are, and would shade and
    // mirror them a second time. The hands have their own shadow map.
    bool hero_view_hides(const SceneObject& o)const{
        if(o.first_person_arm)for(const auto& h:heroes)if(h.ready&&h.arm_mask&&hero_view(h))return true;
        return false;
    }
    // An object of the arcade that hangs in the hand, seen where the new hand has it.
    const Mat34* hero_view_object(const SceneObject& o,Mat34& out,Mat34* prev_out=nullptr)const{
        if(!o.first_person_arm)return nullptr;
        for(const auto& h:heroes)if(const auto* g=h.ready?hero_view(h):nullptr;g&&(g->has_extra||g->bow_node)){
            if(g->bow_node&&o.node==g->bow_node){
                out=g->bow;
                if(prev_out)*prev_out=hero_history&&g->has_last_bow?g->last_bow:out;
            }else if(g->has_extra){
                out=hero::compose(g->extra,o.world);
                if(prev_out)*prev_out=hero_history&&g->has_last_extra?hero::compose(g->last_extra,o.world):out;
            }else continue;
            return &out;
        }
        return nullptr;
    }
