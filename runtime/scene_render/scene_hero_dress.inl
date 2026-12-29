// The dress of a fitted hero (hero_dress.h, docs/hero_detail.md): real materials in linear light, hair and fur of strands and a
// shadow the hero casts on himself. Part of scene_hero.inl. A hero without a dress file keeps the look of his pack, and so does
// everybody when a pipeline or the material library is missing. GDL_HERO_DRESS=0 switches it off.
    struct HeroAsset;
    struct HeroInstance;
    struct HeroGpu;
    static constexpr unsigned kDressShadowSize=1024;
    static bool hero_dress_wanted(){static const bool on=[]{const char* v=std::getenv("GDL_HERO_DRESS");return !v||*v!='0';}();return on;}

    // One dress file, made ready by a loading thread. The geometry stays on the graphics card with its asset.
    struct DressStage {
        hero::Dress data;                   // parts and index lists; the rest is let go once it is in the buffer
        hero::Clearance clearance;          // hand and weapon landmarks from the fitted figure
        std::vector<uint32_t> rider;        // the pack's vertex a new vertex hangs on; of a figure of its own: the joint
        Com<ID3D12Resource> upload,buffer;  // DressBind, DressLook, DressLook of the pack's vertices, both index lists
        uint64_t look=0,cage_look=0,index=0,bytes=0;
        unsigned count=0;                   // new vertices
        float low=0,high=0;                 // of the body in its bind pose
        unsigned palm_joint=~0u;            // of the hand that holds a spell, on a figure of its own
        hero::Vec palm{};                   // middle of that hand, in the figure's own pose
        std::array<std::shared_ptr<PreparedTexture>,3> maps;
        bool copied=false;
        uint32_t table=0;                   // t3..t6, 0: not installed in this level
        std::array<Tex,2> own;              // albedo, surface
    };
    struct DressLibrary {
        std::array<std::shared_ptr<PreparedTexture>,4> maps;     // normal, look, air, strands
        bool ok=false;
        uint32_t table=0;
        Tex strands;
    } dress_library;
    std::once_flag dress_library_once;
    struct DressGpu {                       // of a player, in step with HeroGpu
        Com<ID3D12Resource> vertices[2];
        size_t capacity=0;
        Com<ID3D12Resource> arm_indices;
        uint64_t arm_mask=0;
        const DressStage* arm_owner=nullptr;
        std::vector<std::pair<unsigned,unsigned>> arm_parts;
        hero::Vec root{},flow{};            // where the hips were, how the air goes past them
        hero::Drape drape;                  // cloth and hair of a figure of its own
        const DressStage* drape_owner=nullptr;
        float clock=-1;
        float shadow[4][4]{};
        bool shaded=false;
        uint64_t pose_gen=0;
        bool for_hands=false;               // last built for the first-person view: no clearance, no ground
        struct ShadowKey {
            const DressStage* owner=nullptr;
            uint64_t pose_gen=0;
            bool item=false;
            float mv[12]{};
            float shadow[4][4]{};
            bool operator==(const ShadowKey&) const = default;
        } shadow_key;
        bool shadow_valid=false;
    } dress_gpu[4];
    struct DressPipes {
        Com<ID3DBlob> vs,ps,ps_rt,vs_shadow,ps_shadow,view,view_rt;
        std::array<Com<ID3D12PipelineState>,16> draw;            // 1 ray-traced frame, 2 no motion, 4 alpha to coverage, 8 first person's hands
        std::array<Com<ID3D12PipelineState>,2> shadow;           // 1 cut out
        bool ok=false;
    } dress_pipes;
    std::unique_ptr<hero::HeroDressGpu> dress_compute;
    Com<ID3D12Resource> dress_constants,dress_shadow_constants,dress_shadow,dress_movers;
    uint8_t *dress_constants_p=nullptr,*dress_shadow_constants_p=nullptr,*dress_movers_p=nullptr;
    static constexpr size_t kDressMovers=1024;               // joints and particles of one hero
    Com<ID3D12DescriptorHeap> dress_shadow_heap;
    D3D12_RESOURCE_STATES dress_shadow_state=D3D12_RESOURCE_STATE_DEPTH_WRITE;
    uint32_t dress_shadow_srv=0;
    float dress_gamma=1.f;

    // ---- files (any thread)
    std::shared_ptr<PreparedTexture> hero_dress_texture(const hero::HeroTexture& t){
        auto out=std::make_shared<PreparedTexture>();
        auto d=tex_desc(t.width,t.height,DXGI_FORMAT(t.format),1,t.mips,D3D12_RESOURCE_FLAG_NONE);
        d.DepthOrArraySize=UINT16(t.layers);
        const UINT n=t.mips*t.layers;
        std::vector<UINT> rows(n);
        std::vector<UINT64> line(n);
        UINT64 total=0;
        out->fp.resize(n);
        device->GetCopyableFootprints(&d,0,n,0,out->fp.data(),rows.data(),line.data(),&total);
        uint8_t* to=map_buffer(out->up,total,"hero texture upload");
        const uint8_t* from=t.texels.data();
        for(UINT k=0;k<n;++k)for(UINT y=0;y<rows[k];++y,from+=line[k])
            std::memcpy(to+out->fp[k].Offset+size_t(y)*out->fp[k].Footprint.RowPitch,from,size_t(line[k]));
        out->tex=committed(d,D3D12_HEAP_TYPE_DEFAULT,D3D12_RESOURCE_STATE_COPY_DEST,nullptr,"hero texture");
        out->w=t.width;out->h=t.height;
        return out;
    }
    // What the heroes share: assets/fx/heroes, shipped as <exe>/fx/heroes.
    bool hero_dress_library(){
        std::call_once(dress_library_once,[this]{
            static constexpr const char* names[]={"surface_normal","surface_look","air","strands"};
            static constexpr uint32_t layers[]={16,16,3,1};
            std::vector<std::filesystem::path> folders;
            if(auto own=gdl::env_path("GDL_HERO_LIBRARY");!own.empty())folders.push_back(own);
            folders.push_back(executable_folder()+"/fx/heroes");
            folders.push_back("assets/fx/heroes");
            for(size_t k=0;k<4;++k){
                std::vector<uint8_t> file;
                hero::HeroTexture t;
                bool found=false;
                for(const auto& f:folders)if((found=hero::read_bytes(f/(std::string(names[k])+".gtex"),file)))break;
                if(!found||!t.parse(file.data(),file.size())||t.layers<layers[k]){
                    if(found||hero_trace())std::fprintf(stderr,"scene renderer: hero material %s is %s\n",names[k],found?"damaged":"missing");
                    return;
                }
                dress_library.maps[k]=hero_dress_texture(t);
            }
            dress_library.ok=true;
        });
        return dress_library.ok;
    }
    std::shared_ptr<DressStage> hero_dress_stage(std::filesystem::path path,const hero::Pack& pack,unsigned cls){
        path.replace_extension(".gdd");
        std::error_code ec;
        if(!hero_dress_wanted()||!std::filesystem::is_regular_file(path,ec)||!hero_dress_library())return {};
        auto out=std::make_shared<DressStage>();
        auto& d=out->data;
        if(!d.read(path,pack.size(),pack.indices().size()))return {};
        if(d.own)out->clearance.prepare(cls,pack.held,d.figure);
        for(const auto& p:d.parts)if(p.texture<3&&p.texture>=(pack.warrior?3u:1u)){
            std::fprintf(stderr,"scene renderer: %s names a picture the pack does not have\n",path.string().c_str());
            return {};
        }
        out->low=1.e9f;out->high=-1.e9f;
        for(uint32_t i:d.kept)if(!pack.held_vertex(i)){
            const float y=d.cage_look[i].rest[1]*(8.f/32767.f);
            out->low=std::min(out->low,y);out->high=std::max(out->high,y);
        }
        if(d.own&&hero::ensemble::joints+d.drape.particles.size()>kDressMovers)return {};
        for(size_t i=0;i<d.figure.size();++i){
            const auto& f=d.figure[i];
            const unsigned node=f.node[std::max_element(f.weight,f.weight+4)-f.weight];
            out->rider.push_back(node<hero::ensemble::joints?node:d.drape.particles[node-hero::ensemble::joints].bones[0]);
            if(node==pack.held)continue;
            const float y=d.look[i].rest[1]*(8.f/32767.f);
            out->low=std::min(out->low,y);out->high=std::max(out->high,y);
        }
        if(d.own&&pack.outfit&&!pack.outfit->spell.empty()){
            // The spell hangs in the arcade's hand. The hand of a new figure may be a good way off.
            const unsigned joint=pack.outfit->vertices[pack.outfit->spell.front()].bone;
            std::array<std::vector<float>,3> at;
            for(const auto& f:d.figure)for(int k=0;k<4;++k)
                if(f.node[k]==joint&&f.weight[k]>200)for(int c=0;c<3;++c)at[c].push_back(f.place[c]);
            if(at[0].size()>100){
                float mid[3];
                for(int c=0;c<3;++c){
                    const auto [a,b]=std::minmax_element(at[c].begin(),at[c].end());
                    mid[c]=.5f*(*a+*b);
                }
                out->palm={mid[0],mid[1],mid[2]};out->palm_joint=joint;
            }
        }
        for(const auto& b:d.bind){
            const unsigned best=unsigned(std::max_element(b.weight,b.weight+4)-b.weight);
            out->rider.push_back(b.cage[best]);
            const float y=pack.held_vertex(b.cage[best])?out->low:d.look[size_t(&b-d.bind.data())].rest[1]*(8.f/32767.f);
            out->low=std::min(out->low,y);out->high=std::max(out->high,y);
        }
        if(!(out->high>out->low+.1f))return {};
        out->count=unsigned(d.look.size());
        out->look=d.bind.size()*sizeof(hero::DressBind)+d.figure.size()*sizeof(hero::DressFigure);
        out->cage_look=out->look+d.look.size()*sizeof(hero::DressLook);
        out->index=out->cage_look+d.cage_look.size()*sizeof(hero::DressLook);
        out->bytes=out->index+(d.kept.size()+d.index.size())*sizeof(uint32_t);
        uint8_t* to=map_buffer(out->upload,out->bytes,"hero dress upload");
        const auto put=[&](uint64_t at,const auto& v){if(!v.empty())std::memcpy(to+at,v.data(),v.size()*sizeof(v[0]));};
        put(0,d.bind);put(0,d.figure);put(out->look,d.look);put(out->cage_look,d.cage_look);
        put(out->index,d.kept);put(out->index+d.kept.size()*sizeof(uint32_t),d.index);
        out->buffer=committed(buffer_desc(out->bytes),D3D12_HEAP_TYPE_DEFAULT,D3D12_RESOURCE_STATE_COMMON,nullptr,"hero dress");
        for(size_t k=0;k<d.maps.size();++k)out->maps[k]=hero_dress_texture(d.maps[k]);
        d.bind={};d.figure={};d.look={};d.cage_look={};d.maps={};
        return out;
    }

    // ---- pipelines
    std::string hero_dress_text(){
        std::string s=scene_text_.empty()?scene_shader_text():scene_text_;
        // The material maps and the ripple map of the scenery make room for the heroes' own pictures. The code that reads
        // them is never reached from the heroes' entry points, so it only has to compile.
        for(const char* name:{"mat_n","mat_rm","mat_he","mat_al","ripple_map"}){
            const std::string head=std::string("Texture2D ")+name+" : register(";
            const size_t at=s.find(head);
            if(at==std::string::npos)return {};
            const size_t end=s.find(')',at);
            const size_t colon=at+head.size()-12;       // " : register("
            s.erase(colon,end+1-colon);
        }
        static constexpr const char* built_in=
#include "scene_shaders_dress.inl"
        ;
        std::vector<uint8_t> file;
        if(const auto own=gdl::env_path("GDL_HERO_SHADER");own.empty()||!hero::read_bytes(own,file))return s+built_in;
        // For work on the shader: scene_shaders_dress.inl from the disk, without its quotes.
        std::string text(file.begin(),file.end());
        for(const char* quote:{"R\"HLSL(",")HLSL\""})
            for(size_t q;(q=text.find(quote))!=std::string::npos;)text.erase(q,std::strlen(quote));
        return s+text;
    }
    Com<ID3DBlob> hero_dress_compile(const std::string& text,const char* entry,const char* target){
        std::vector<D3D_SHADER_MACRO> macros;
        uint64_t h=1469598103934665603ull;
        const auto add=[&](bool on,const char* name){
            if(!on)return;
            macros.push_back({name,"1"});
            for(const char* c=name;*c;++c){h^=uint8_t(*c);h*=1099511628211ull;}
        };
        add(maps_on,"GDL_MATERIAL_MAPS");add(relief_level>0,"GDL_PARALLAX");add(relief_level>1,"GDL_DISPLACE");
        add(character_level!=0,"GDL_CHARACTER_SHADING");add(slime_level!=0,"GDL_SLIME_GLOW");add(water_level!=0,"GDL_FLUIDS");
        macros.push_back({nullptr,nullptr});
        std::string cache;
        if(!opt.shader_cache_dir.empty()){
            for(const char c:text){h^=uint8_t(c);h*=1099511628211ull;}
            char name[96];
            std::snprintf(name,sizeof name,"/hero_%s_%016llx.cso",entry,(unsigned long long)h);
            cache=opt.shader_cache_dir+name;
            std::string bytes;
            Com<ID3DBlob> blob;
            if(gdl::shader_cache_read(cache,bytes)&&gdl::shader_cache_valid_dxbc(bytes)&&SUCCEEDED(D3DCreateBlob(bytes.size(),blob.put()))){
                std::memcpy(blob->GetBufferPointer(),bytes.data(),bytes.size());
                return blob;
            }
        }
        Com<ID3DBlob> code,error;
        if(FAILED(D3DCompile(text.data(),text.size(),"hero_shader",macros.data(),nullptr,entry,target,D3DCOMPILE_OPTIMIZATION_LEVEL3,0,code.put(),error.put()))){
            std::fprintf(stderr,"scene renderer: hero shader %s: %.*s\n",entry,error?int(error->GetBufferSize()):0,
                         error?static_cast<const char*>(error->GetBufferPointer()):"compile failed");
            return {};
        }
        if(!cache.empty())gdl::shader_cache_store(cache,code->GetBufferPointer(),code->GetBufferSize());
        return code;
    }
    static const std::array<D3D12_INPUT_ELEMENT_DESC,9>& hero_dress_layout(){
        constexpr auto each=D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA;
        static const std::array<D3D12_INPUT_ELEMENT_DESC,9> layout{{
            {"POSITION",0,DXGI_FORMAT_R32G32B32_FLOAT,0,0,each,0},{"TEXCOORD",0,DXGI_FORMAT_R32G32_FLOAT,0,12,each,0},
            {"TEXCOORD",1,DXGI_FORMAT_R32G32_FLOAT,0,20,each,0},{"NORMAL",0,DXGI_FORMAT_R32G32B32_FLOAT,0,28,each,0},
            {"TEXCOORD",2,DXGI_FORMAT_R32_FLOAT,0,40,each,0},{"POSITION",1,DXGI_FORMAT_R32G32B32_FLOAT,1,0,each,0},
            {"REST",0,DXGI_FORMAT_R16G16B16A16_SINT,2,0,each,0},{"LOOK",0,DXGI_FORMAT_R8G8B8A8_UINT,2,8,each,0},
            {"LOOK",1,DXGI_FORMAT_R8G8B8A8_UNORM,2,12,each,0}}};
        return layout;
    }
    ID3D12PipelineState* hero_dress_pipe(unsigned kind){
        auto& p=dress_pipes.draw[kind];
        if(p)return p.get();
        const bool traced=kind&1,still=kind&2;
        D3D12_GRAPHICS_PIPELINE_STATE_DESC d{};
        d.pRootSignature=root.get();
        const auto& ps=kind&8?(traced?dress_pipes.view_rt:dress_pipes.view):traced?dress_pipes.ps_rt:dress_pipes.ps;
        d.VS={dress_pipes.vs->GetBufferPointer(),dress_pipes.vs->GetBufferSize()};
        d.PS={ps->GetBufferPointer(),ps->GetBufferSize()};
        d.BlendState.IndependentBlendEnable=TRUE;
        d.BlendState.AlphaToCoverageEnable=(kind&4)!=0;
        d.BlendState.RenderTarget[0].RenderTargetWriteMask=D3D12_COLOR_WRITE_ENABLE_ALL;
        for(unsigned k=1;k<5;++k)d.BlendState.RenderTarget[k].RenderTargetWriteMask=still?0:D3D12_COLOR_WRITE_ENABLE_ALL;
        d.SampleMask=~0u;
        d.RasterizerState.FillMode=D3D12_FILL_MODE_SOLID;d.RasterizerState.CullMode=D3D12_CULL_MODE_NONE;
        d.RasterizerState.DepthClipEnable=TRUE;d.RasterizerState.FrontCounterClockwise=TRUE;
        d.RasterizerState.MultisampleEnable=opt.msaa>1;
        d.DepthStencilState.DepthEnable=TRUE;d.DepthStencilState.DepthWriteMask=D3D12_DEPTH_WRITE_MASK_ALL;
        d.DepthStencilState.DepthFunc=D3D12_COMPARISON_FUNC_GREATER_EQUAL;   // reverse-Z
        d.InputLayout={hero_dress_layout().data(),UINT(hero_dress_layout().size())};
        d.PrimitiveTopologyType=D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
        d.NumRenderTargets=traced?5:2;
        d.RTVFormats[0]=kColour;d.RTVFormats[1]=kMotion;d.DSVFormat=kDepth;
        if(traced){d.RTVFormats[2]=DXGI_FORMAT_R16G16B16A16_FLOAT;d.RTVFormats[3]=kColour;d.RTVFormats[4]=kColour;}
        d.SampleDesc.Count=opt.msaa;
        check(gdl::pso::create_graphics(device.get(),&d,GDL_PSO_SITE,reinterpret_cast<void**>(p.put())),"hero pipeline");
        return p.get();
    }
    void hero_dress_init(){                 // with the renderer's other pipelines (hero_carry_init)
        if(!hero_dress_wanted()||!hero_dress_library())return;
        try{
            const std::string text=hero_dress_text();
            if(text.empty()){std::fprintf(stderr,"scene renderer: the hero shader does not fit the scene shader\n");return;}
            auto& p=dress_pipes;
            const std::string hands=hero_view_shader(text);
            struct Job {Com<ID3DBlob>* out;const char *entry,*target;const std::string* text=nullptr;};
            const Job jobs[]={{&p.ps,"PSHero","ps_5_0"},{&p.ps_rt,"PSHeroRT","ps_5_0"},{&p.vs,"VSHero","vs_5_0"},
                              {&p.vs_shadow,"VSHeroShadow","vs_5_0"},{&p.ps_shadow,"PSHeroShadow","ps_5_0"},
                              {&p.view,"PSHero","ps_5_0",&hands},{&p.view_rt,"PSHeroRT","ps_5_0",&hands}};
            gdl::pso::parallel_for(std::size(jobs),[&](size_t k){*jobs[k].out=hero_dress_compile(jobs[k].text?*jobs[k].text:text,jobs[k].entry,jobs[k].target);});
            for(const auto& j:jobs)if(!*j.out&&!j.text)return;      // without the hands' own shader the old arms are drawn
            dress_compute=std::make_unique<hero::HeroDressGpu>(device.get(),opt.shader_cache_dir);
            if(!dress_compute->ok())return;
            for(unsigned k=0;k<2;++k){
                D3D12_GRAPHICS_PIPELINE_STATE_DESC d{};
                d.pRootSignature=root.get();
                d.VS={p.vs_shadow->GetBufferPointer(),p.vs_shadow->GetBufferSize()};
                if(k)d.PS={p.ps_shadow->GetBufferPointer(),p.ps_shadow->GetBufferSize()};
                d.SampleMask=~0u;
                d.RasterizerState.FillMode=D3D12_FILL_MODE_SOLID;d.RasterizerState.CullMode=D3D12_CULL_MODE_NONE;
                d.RasterizerState.SlopeScaledDepthBias=1.6f;d.RasterizerState.DepthClipEnable=FALSE;
                d.DepthStencilState.DepthEnable=TRUE;d.DepthStencilState.DepthWriteMask=D3D12_DEPTH_WRITE_MASK_ALL;
                d.DepthStencilState.DepthFunc=D3D12_COMPARISON_FUNC_LESS_EQUAL;
                d.InputLayout={hero_dress_layout().data(),UINT(hero_dress_layout().size())};
                d.PrimitiveTopologyType=D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
                d.DSVFormat=kDepth;d.SampleDesc.Count=1;
                check(gdl::pso::create_graphics(device.get(),&d,GDL_PSO_SITE,reinterpret_cast<void**>(p.shadow[k].put())),"hero shadow pipeline");
            }
            auto d=tex_desc(kDressShadowSize,kDressShadowSize,DXGI_FORMAT_R32_TYPELESS,1,1,D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL);
            d.DepthOrArraySize=4;
            D3D12_CLEAR_VALUE far_{};
            far_.Format=kDepth;far_.DepthStencil.Depth=1.f;
            dress_shadow=committed(d,D3D12_HEAP_TYPE_DEFAULT,dress_shadow_state,&far_,"hero shadows");
            D3D12_DESCRIPTOR_HEAP_DESC hd{D3D12_DESCRIPTOR_HEAP_TYPE_DSV,4,D3D12_DESCRIPTOR_HEAP_FLAG_NONE,0};
            check(device->CreateDescriptorHeap(&hd,__uuidof(ID3D12DescriptorHeap),reinterpret_cast<void**>(dress_shadow_heap.put())),"hero shadow views");
            for(UINT k=0;k<4;++k){
                D3D12_DEPTH_STENCIL_VIEW_DESC v{};
                v.Format=kDepth;v.ViewDimension=D3D12_DSV_DIMENSION_TEXTURE2DARRAY;
                v.Texture2DArray={0,k,1};
                device->CreateDepthStencilView(dress_shadow.get(),&v,hero_dress_shadow_target(k));
            }
            dress_constants_p=map_buffer(dress_constants,uint64_t(kFrameContexts)*4*hero::HeroDressGpu::kCbStride,"hero dress constants");
            dress_movers_p=map_buffer(dress_movers,uint64_t(kFrameContexts)*4*kDressMovers*sizeof(hero::Mover),"hero movers");
            dress_shadow_constants_p=map_buffer(dress_shadow_constants,uint64_t(kFrameContexts)*4*kDrawStride,"hero shadow constants");
            hero_dress_pipe(0);hero_dress_pipe(1);
            if(opt.msaa>1){hero_dress_pipe(4);hero_dress_pipe(5);}
            p.ok=true;
            hero_view_init();
        }catch(const std::exception& e){std::fprintf(stderr,"scene renderer: detailed heroes not available: %s\n",e.what());}
    }
    D3D12_CPU_DESCRIPTOR_HANDLE hero_dress_shadow_target(unsigned layer)const{
        auto h=dress_shadow_heap->GetCPUDescriptorHandleForHeapStart();
        h.ptr+=SIZE_T(layer)*device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_DSV);
        return h;
    }

    // ---- a level (render thread, command list open)
    void hero_dress_forget(){               // the descriptors of the last level are gone
        dress_library.table=0;dress_library.strands=Tex{};
        dress_shadow_srv=0;
        for(auto& g:dress_gpu)g=DressGpu{};
    }
    bool hero_dress_install(DressStage& d){
        if(d.table)return true;
        auto& lib=dress_library;
        if(!dress_pipes.ok||!lib.ok)return false;
        const bool own=d.maps[0]&&d.maps[1]&&d.maps[2];
        if(next_srv+(lib.table?0u:5u)+(own?6u:0u)>kSrvHeroEnd)return false;
        if(!lib.table){
            Tex t[4];
            for(unsigned k=0;k<4;++k)t[k]=install(*lib.maps[k],0,kSrvHeroEnd);
            for(const auto& x:t)if(!x.valid)return false;
            lib.strands=t[3];
            dress_shadow_srv=next_srv++;
            D3D12_SHADER_RESOURCE_VIEW_DESC v{};
            v.Format=DXGI_FORMAT_R32_FLOAT;v.ViewDimension=D3D12_SRV_DIMENSION_TEXTURE2DARRAY;
            v.Shader4ComponentMapping=D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
            v.Texture2DArray.MipLevels=1;v.Texture2DArray.ArraySize=4;
            device->CreateShaderResourceView(dress_shadow.get(),&v,srv_cpu(dress_shadow_srv));
            lib.table=t[0].srv;
        }
        if(!d.copied){
            cmd->CopyBufferRegion(d.buffer.get(),0,d.upload.get(),0,d.bytes);
            const auto ready=transition(d.buffer.get(),D3D12_RESOURCE_STATE_COPY_DEST,
                D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE|D3D12_RESOURCE_STATE_VERTEX_AND_CONSTANT_BUFFER|D3D12_RESOURCE_STATE_INDEX_BUFFER);
            cmd->ResourceBarrier(1,&ready);
            fx->pending_uploads.push_back(std::move(d.upload));
            d.copied=true;
        }
        if(own){
            Tex t[4];
            for(unsigned k=0;k<4;++k)t[k]=install(k<3?*lib.maps[k]:*d.maps[1],0,kSrvHeroEnd);
            d.own[0]=install(*d.maps[0],0,kSrvHeroEnd);d.own[1]=install(*d.maps[2],0,kSrvHeroEnd);
            if(!t[3].valid||!d.own[0].valid||!d.own[1].valid)return false;
            d.table=t[0].srv;
        }else d.table=lib.table;
        return true;
    }
    const DressStage* hero_dressed(const HeroInstance& h)const{
        const auto* d=h.asset?h.asset->dress.get():nullptr;
        return d&&d->table&&dress_pipes.ok?d:nullptr;
    }

    // ---- a picture
    // Prepare dress buffers, constants, and movers ahead of batched UAV barriers (hero_advance).
    // Returns the output vertex buffer when dress compute needs to run, or nullptr otherwise.
    ID3D12Resource* hero_dress_prepare(const HeroInstance& h,HeroGpu& g){
        const auto* d=hero_dressed(h);
        if(!d||!d->count)return nullptr;
        const size_t slot=&h-heroes.data();
        auto& s=dress_gpu[slot];
        if(s.capacity<d->count){
            for(auto& r:s.vertices)hero_replace(r,size_t(d->count)*sizeof(Vertex),D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS,"hero dress vertices");
            s.capacity=d->count;
        }
        const auto& a=*h.asset;
        const auto& pose=h.carry.shown;
        const auto& hips=pose[a.warrior?16:a.outfit->anchors[0].bone];
        const float scale=std::max(h.shown().scale,1.e-6f);
        const hero::Vec root{hips[9],hips[10],hips[11]};
        // Air past a running hero, eased so that a step does not whip the hair.
        const float dt=s.clock<0?-1.f:h.clock-s.clock;
        hero::Vec want=hero_gust(a,pose,h.clock);
        const hero::Vec outside=want;
        if(dt>0&&dt<.25f){
            const hero::Vec way=(root-s.root)*(1.f/dt);
            if(hero::dot(way,way)<60.f*60.f)want=want-way;
            s.flow=s.flow+(want-s.flow)*(1.f-std::exp(-dt*7.f));
        }else if(dt>=.25f||dt<0)s.flow=want;
        s.root=root;s.clock=h.clock;
        const float speed=hero::length(s.flow);
        hero::DressConstants cb{};
        for(size_t j=0;j<hero::ensemble::joints;++j)for(int r=0;r<3;++r)for(int k=0;k<4;++k)cb.bone[3*j+r][k]=pose[j][3*k+r];
        cb.count=d->count;cb.clock=h.clock;cb.unit=scale;
        const float tall=d->high-d->low;
        cb.wind=tall*(.0035f+.016f*std::min(speed/12.f,1.25f));
        const hero::Vec dir=speed>.01f?s.flow*(1.f/speed):hero::Vec{0,0,1};
        cb.gust[0]=dir.x;cb.gust[1]=dir.y;cb.gust[2]=dir.z;
        const uint64_t at=(uint64_t(ctx_index)*4+slot)*hero::HeroDressGpu::kCbStride;
        s.for_hands=d->data.own&&h.arm_mask;
        if(d->data.own){
            if(s.drape_owner!=d){s.drape.forget();s.drape_owner=d;}
            const bool have_clear=!h.arm_mask&&h.carry.has_cleared&&h.carry.clear_owner==d;
            hero::ensemble::Rig adjusted;
            const hero::ensemble::Rig* use_pose=&pose;
            if(have_clear){
                use_pose=&h.carry.cleared;
                cb.lift=h.carry.clear_lift;
            }else if(!h.arm_mask){
                adjusted=pose;
                cb.lift=d->clearance.apply(adjusted,d->data.drape,scale,h.baseY);
                use_pose=&adjusted;
            }
            s.drape.move(d->data.drape,*use_pose,scale,dt,outside*(1.f/scale),h.baseY-cb.lift,herophys::g_on.load(std::memory_order_relaxed));
            const uint64_t to=(uint64_t(ctx_index)*4+slot)*kDressMovers*sizeof(hero::Mover);
            auto* movers=reinterpret_cast<hero::Mover*>(dress_movers_p+to);
            s.drape.write(d->data.drape,scale,movers);
            if(!h.arm_mask&&std::isfinite(h.baseY)){
                cb.ground=h.baseY;cb.contactDepth=.004f*scale;
                cb.held=d->clearance.support.item;
            }
        }
        std::memcpy(dress_constants_p+at,&cb,sizeof cb);
        return s.vertices[g.now].get();
    }
    void hero_dress_dispatch(const HeroInstance& h,HeroGpu& g){
        const auto* d=hero_dressed(h);
        if(!d||!d->count)return;
        const size_t slot=&h-heroes.data();
        auto& s=dress_gpu[slot];
        const uint64_t at=(uint64_t(ctx_index)*4+slot)*hero::HeroDressGpu::kCbStride;
        const auto fixed=d->data.own
            ?dress_movers->GetGPUVirtualAddress()+(uint64_t(ctx_index)*4+slot)*kDressMovers*sizeof(hero::Mover)
            :g.fixed->GetGPUVirtualAddress();
        dress_compute->run(cmd.get(),dress_constants->GetGPUVirtualAddress()+at,d->buffer->GetGPUVirtualAddress(),fixed,
                           g.vertices[g.now]->GetGPUVirtualAddress(),s.vertices[g.now]->GetGPUVirtualAddress(),d->count,d->data.own);
        bound_pso=nullptr;
    }
    // Binds the vertices of a part: 0 the pack's own, 1 the new ones.
    void hero_dress_bind(const HeroInstance& h,const DressStage& d,unsigned stream,bool moved,bool arms){
        const size_t slot=&h-heroes.data();
        const auto& g=hero_gpu[slot];
        const auto& s=dress_gpu[slot];
        const auto& v=stream?s.vertices:g.vertices;
        const UINT count=stream?d.count:UINT(h.asset->pack->size());
        const D3D12_VERTEX_BUFFER_VIEW streams[]={
            {v[g.now]->GetGPUVirtualAddress(),UINT(count*sizeof(Vertex)),sizeof(Vertex)},
            {v[moved?g.now^1:g.now]->GetGPUVirtualAddress(),UINT(count*sizeof(Vertex)),sizeof(Vertex)},
            {d.buffer->GetGPUVirtualAddress()+(stream?d.look:d.cage_look),UINT(count*sizeof(hero::DressLook)),sizeof(hero::DressLook)}};
        cmd->IASetVertexBuffers(0,3,streams);
        D3D12_INDEX_BUFFER_VIEW ib{};
        ib.Format=DXGI_FORMAT_R32_UINT;
        if(arms){
            ib.BufferLocation=s.arm_indices->GetGPUVirtualAddress();ib.SizeInBytes=UINT(s.arm_indices->GetDesc().Width);
        }else{
            const size_t kept=d.data.kept.size()*sizeof(uint32_t),fresh=d.data.index.size()*sizeof(uint32_t);
            ib.BufferLocation=d.buffer->GetGPUVirtualAddress()+d.index+(stream?kept:0);ib.SizeInBytes=UINT(stream?fresh:kept);
        }
        cmd->IASetIndexBuffer(&ib);
        bound_vb=-1;
    }
    // The picture a part takes its colour from; its other three descriptors come with it.
    Tex hero_dress_picture(const HeroAsset& a,const DressStage& d,const hero::DressPart& p)const{
        Tex t;
        if(p.texture<3)t=a.maps[p.texture];
        else if(p.texture==hero::DressPart::kFile)t=d.own[0];
        else if(p.texture==hero::DressPart::kStrands)t=dress_library.strands;
        else{t.srv=kSrvWhite;t.valid=true;}
        t.mat_srv=d.table;
        return t;
    }
    // Every hero's shadow on himself, for the camera of this view (the key light keeps its place beside the camera).
    void hero_dress_shadows(const SceneFrame& f){
        dress_gamma=opt.gamma&&f.state.gamma[0]>0?f.state.gamma[0]:1.f;
        bool render_slice[4]{};
        DressGpu::ShadowKey keys[4]{};
        bool any_render=false;
        for(size_t i=0;i<4;++i){
            auto& s=dress_gpu[i];
            s.shaded=false;
            const auto& h=heroes[i];
            const auto* d=h.ready&&h.solved()&&!h.arm_mask?hero_dressed(h):nullptr;     // the hands of the first person have a map of their own
            if(!d){s.shadow_valid=false;continue;}
            const auto& a=*h.asset;
            const auto& hips=h.carry.shown[a.warrior?16:a.outfit->anchors[0].bone];
            const float scale=std::max(h.shown().scale,1.e-6f),tall=(d->high-d->low)*scale;
            hero::Vec middle{0,.5f*(d->low+d->high),0};
            if(d->data.own)middle=hero::transform(d->data.drape.back[a.warrior?16:a.outfit->anchors[0].bone],middle);
            middle=hero::transform(hips,middle);
            const float at[]={middle.x,middle.y,middle.z};
            float c[3];
            mat_xform(f.view.view_matrix,at,c);
            const float* l=f.state.light_vec;
            const hero::Vec L=hero::unit({-.66f-.42f*l[0],.72f-.42f*l[1],-.54f-.42f*l[2]});
            const hero::Vec z=L*-1.f,x=hero::unit(hero::cross({0,1,0},z)),y=hero::cross(z,x);
            const float size=1.5f*tall;
            const float step=size/kDressShadowSize;
            if(!(size>1.e-4f)||!std::isfinite(size)||!std::isfinite(c[0]+c[1]+c[2])){s.shadow_valid=false;continue;}
            const hero::Vec centre{c[0],c[1],c[2]};
            const auto row=[&](float* to,hero::Vec axis,bool snap){
                float o=hero::dot(axis,centre);
                if(snap)o=std::floor(o/step+.5f)*step;      // still edges while the hero moves
                to[0]=axis.x/size;to[1]=axis.y/size;to[2]=axis.z/size;to[3]=.5f-o/size;
            };
            row(s.shadow[0],x,true);row(s.shadow[1],y,true);row(s.shadow[2],z,false);
            s.shadow[3][0]=float(kDressShadowSize);s.shadow[3][1]=1.4f*step;s.shadow[3][2]=1.5f*1.85f;s.shadow[3][3]=1.3f/kDressShadowSize;
            s.shaded=true;
            DressGpu::ShadowKey& key=keys[i];
            key.owner=d;
            key.pose_gen=s.pose_gen;
            key.item=(h.present&(1ull<<a.held))!=0;
            std::memcpy(key.mv,f.view.view_matrix.data(),sizeof key.mv);
            std::memcpy(key.shadow,s.shadow,sizeof key.shadow);
            if(!s.shadow_valid||!(s.shadow_key==key)){render_slice[i]=true;any_render=true;}
        }
        if(!any_render)return;
        const auto turn=[&](D3D12_RESOURCE_STATES to){
            if(dress_shadow_state==to)return;
            const auto b=transition(dress_shadow.get(),dress_shadow_state,to);
            cmd->ResourceBarrier(1,&b);
            dress_shadow_state=to;
        };
        turn(D3D12_RESOURCE_STATE_DEPTH_WRITE);
        ID3D12DescriptorHeap* const heaps[]={srv_heap.get()};
        cmd->SetDescriptorHeaps(1,heaps);
        set_graphics_root_signature(root.get());
        cmd->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        const D3D12_VIEWPORT vp{0,0,float(kDressShadowSize),float(kDressShadowSize),0,1};
        const D3D12_RECT all{0,0,LONG(kDressShadowSize),LONG(kDressShadowSize)};
        cmd->RSSetViewports(1,&vp);cmd->RSSetScissorRects(1,&all);
        for(unsigned i=0;i<4;++i){
            auto& s=dress_gpu[i];
            if(!s.shaded||!render_slice[i])continue;
            const auto& h=heroes[i];
            const auto& d=*hero_dressed(h);
            const auto target=hero_dress_shadow_target(i);
            cmd->OMSetRenderTargets(0,nullptr,FALSE,&target);
            cmd->ClearDepthStencilView(target,D3D12_CLEAR_FLAG_DEPTH,1.f,0,0,nullptr);
            DrawCB cb{};
            rows_from(f.view.view_matrix,cb.mv);
            std::memcpy(cb.stain_sphere,s.shadow,sizeof s.shadow);
            const uint64_t at=(uint64_t(ctx_index)*4+i)*kDrawStride;
            std::memcpy(dress_shadow_constants_p+at,&cb,sizeof cb);
            cmd->SetGraphicsRootConstantBufferView(0,dress_shadow_constants->GetGPUVirtualAddress()+at);
            const bool item=keys[i].item;
            int stream=-1;
            for(const auto& p:d.data.parts){
                if(!p.count||p.shade||((p.flags&hero::DressPart::kHeld)&&!item))continue;
                if(stream!=p.stream)hero_dress_bind(h,d,stream=p.stream,false,false);
                const bool cut=(p.flags&(hero::DressPart::kCutout|hero::DressPart::kCards))!=0;
                auto* state=dress_pipes.shadow[cut].get();
                if(bound_pso!=state)set_pipeline_state(state);
                if(cut)set_graphics_root_descriptor_table(2,hero_dress_picture(*h.asset,d,p).srv);
                cmd->DrawIndexedInstanced(p.count,1,p.first,0,0);
            }
            s.shadow_key=keys[i];
            s.shadow_valid=true;
        }
        turn(D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
        if(scissor_cur.right>scissor_cur.left)cmd->RSSetScissorRects(1,&scissor_cur);
        else{const D3D12_RECT whole{0,0,LONG(opt.width),LONG(opt.height)};cmd->RSSetScissorRects(1,&whole);}
        reset_graphics_bindings();
        bound_vb=-1;
    }
    // First person: only the triangles of the visible arms.
    bool hero_dress_arms(const HeroInstance& h,const DressStage& d){
        auto& s=dress_gpu[&h-heroes.data()];
        if(s.arm_mask==h.arm_mask&&s.arm_owner==&d)return s.arm_indices.get()!=nullptr;
        const auto& a=*h.asset;
        const auto seen=[&](uint32_t cage,bool joint){
            const unsigned bone=joint?cage:a.warrior?a.warrior->points[cage].bone[0]:a.outfit->vertices[cage].bone;
            return (h.arm_mask>>bone&1)!=0;
        };
        std::vector<uint32_t> list;
        s.arm_parts.clear();
        for(const auto& p:d.data.parts){
            const size_t begin=list.size();
            const auto& from=p.stream?d.data.index:d.data.kept;
            for(size_t k=p.first;k<size_t(p.first)+p.count;k+=3){
                bool all=true;
                for(size_t c=0;c<3;++c)all&=seen(p.stream?d.rider[from[k+c]]:from[k+c],p.stream&&d.data.own);
                if(all)list.insert(list.end(),from.data()+k,from.data()+k+3);
            }
            s.arm_parts.emplace_back(unsigned(begin),unsigned(list.size()-begin));
        }
        if(s.arm_indices)fx->pending_uploads.push_back(std::move(s.arm_indices));
        if(!list.empty())std::memcpy(map_buffer(s.arm_indices,list.size()*sizeof(uint32_t),"hero arm dress"),list.data(),list.size()*sizeof(uint32_t));
        s.arm_mask=h.arm_mask;s.arm_owner=&d;
        return s.arm_indices.get()!=nullptr;
    }
    // Strengths of a hero's lights: key; sky, ground, back, the team's rim. The select stage has no surroundings that could
    // light him (its meter sees a black picture), so its own lamps are stronger.
    struct HeroLamps{float key;float other[4];};
    const HeroLamps& hero_lamps()const{
        static constexpr HeroLamps place{1.f,{1.f,1.f,1.f,1.f}},stage{2.1f,{5.f,4.5f,1.5f,1.7f}};
        return hero_stage_wish.keep?stage:place;
    }
    // Draws the hero in his dress. `src`: the constants of hero_draw. False: draw the pack as it is.
    bool hero_dress_draw(const HeroInstance& h,const DrawCB& src,const DrawState& state,bool fog_on,bool show_item){
        const auto* d=hero_dressed(h);
        if(!d||draw_count+d->data.parts.size()+4>kMaxDraws)return false;
        const size_t slot=&h-heroes.data();
        auto& s=dress_gpu[slot];
        const auto& g=hero_gpu[slot];
        const bool arms=h.arm_mask!=0;
        if(d->count&&!s.vertices[g.now])return false;
        if(arms&&!hero_dress_arms(h,*d))return false;
        DrawCB base=src;
        if(arms){rows_from(h.arm_view,base.mv);rows_from(h.last_arm_view,base.pmv);}
        base.shademode=8;base.rtpad[2]&=~1u;
        const auto put=[](float* to,float x,float y,float z,float w){to[0]=x;to[1]=y;to[2]=z;to[3]=w;};
        // Strengths of the light; its colours are in the shader (kKey and the others).
        put(base.matmap,-1.f,1.f,dress_gamma,s.shaded&&!arms?float(slot+1):0.f);
        const auto& lamp=hero_lamps();
        put(base.mattint,lamp.key,lamp.key,lamp.key,1.f);
        std::memcpy(base.stain_sphere,s.shadow,sizeof s.shadow);
        for(unsigned k=0;k<4;++k)put(base.stain_pigment[k],lamp.other[k],lamp.other[k],lamp.other[k],0.f);
        base.stain_pigment[3][3]=hero_stage_wish.keep?1.f:0.f; // preserve the select stage's studio lighting
        const bool moved=hero_history&&g.moved;
        const bool smooth=opt.msaa>1;
        set_graphics_root_descriptor_table(6,dress_shadow_srv);
        auto* const was=override_pso;
        int stream=-1;
        bool all=true;
        for(size_t k=0;k<d->data.parts.size()&&all;++k){
            const auto& p=d->data.parts[k];
            const unsigned first=arms?s.arm_parts[k].first:p.first,count=arms?s.arm_parts[k].second:p.count;
            if(!count||(!arms&&(p.flags&hero::DressPart::kHeld)&&!show_item))continue;
            if(stream!=p.stream)hero_dress_bind(h,*d,stream=p.stream,moved,arms);
            DrawCB cb=base;
            const bool cards=(p.flags&hero::DressPart::kCards)!=0;
            put(cb.relief,float(p.flags),cards&&smooth?1.f:0.f,float(p.texture),0);
            const Tex picture=hero_dress_picture(*h.asset,*d,p);
            override_pso=hero_dress_pipe((rt_frame?1u:0u)|(no_motion?2u:0u)|(cards&&smooth?4u:0u));
            all=submit(state,cb,&picture,p.texture==hero::DressPart::kFile?&d->own[1]:nullptr,false,fog_on);
            if(!all)break;
            cmd->DrawIndexedInstanced(count,1,first,0,0);
            stats.triangles+=count/3;
        }
        override_pso=was;
        set_graphics_root_descriptor_table(6,ripple_srv_active);
        return true;
    }
