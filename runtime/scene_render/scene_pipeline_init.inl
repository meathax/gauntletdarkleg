    // Everything a scene pipeline is built from. pso() fills it from the draw in flight; pso_enumerate() fills it for every
    // variant a frame can ask for: both go through pso_key() and pso_build(), so the pre-created set cannot drift from the lazy one.
    struct PsoVariant {
        uint8_t blend_src = 0, blend_dst = 0;
        bool depth_test = false, zwrite = false, a2c = false, cull = false, particle = false;
        bool no_motion = false, rt_frame = false, glow_overlay = false, cutout_overlay = false, slime_draw = false;
        uint8_t tess_mode = 0, solid_variant = 0;
        uint32_t fluid_draw = 0;
    };
    Com<ID3DBlob> compile(const char* entry, const char* target, const char* extra_macro = nullptr) {
        // bytecode cache: <dir>/scene_<entry>_<fnv1a of the source>.cso
        std::string built;
        const std::string& shader_src = scene_text_.empty() ? (built = scene_shader_text()) : scene_text_;
        std::string cache;
        if (!opt.shader_cache_dir.empty()) {
            uint64_t h = 1469598103934665603ull;
            if (maps_on) h ^= 0x6D61706D6174ull;       // the variant with the material-map code
            if (relief_level) h ^= 0x7061726C6C78ull;  // the variant with the parallax relief code
            if (relief_level > 1) h ^= 0x646973706C63ull;  // ... plus displacement (GDL_DISPLACE): its own bytecode
            if (character_level) h ^= 0x636861726163ull;  // GDL_CHARACTER_SHADING macro
            if (water_level) h ^= 0x666C756964737Full;    // GDL_FLUIDS macro: water off and on are different bytecode with the same text (GDL_SLIME_GLOW comes with slime text)
            if (extra_macro) for (const char* m = extra_macro; *m; ++m) { h ^= static_cast<uint8_t>(*m); h *= 1099511628211ull; }       // GDL_FLUID_*: the pixel shaders of fluid surfaces
            for (const char* p = shader_src.c_str(); *p; ++p) { h ^= static_cast<uint8_t>(*p); h *= 1099511628211ull; }
            char name[96];
            std::snprintf(name, sizeof name, "/scene_%s_%016llx.cso", entry, static_cast<unsigned long long>(h));
            cache = opt.shader_cache_dir + name;
            if (FILE* f = gdl::shader_cache_fopen(cache, "rb")) {
                std::fseek(f, 0, SEEK_END);
                const long n = std::ftell(f);
                std::fseek(f, 0, SEEK_SET);
                Com<ID3DBlob> blob;
                if (n > 0 && SUCCEEDED(D3DCreateBlob(static_cast<SIZE_T>(n), blob.put())) && std::fread(blob->GetBufferPointer(), 1, static_cast<size_t>(n), f) == static_cast<size_t>(n)) {
                    // A DXBC container starts "DXBC" and carries its own length at byte 24. A truncated or foreign file
                    // would fail pipeline creation on every start: compile again instead (the store below replaces it).
                    if (gdl::shader_cache_valid_dxbc(blob->GetBufferPointer(), static_cast<size_t>(n))) {
                        std::fclose(f);
                        return blob;
                    }
                }
                std::fclose(f);
            }
        }
        Com<ID3DBlob> code, error;
        std::vector<D3D_SHADER_MACRO> macros;
        if (maps_on) macros.push_back({"GDL_MATERIAL_MAPS", "1"});
        if (relief_level) macros.push_back({"GDL_PARALLAX", "1"});
        if (relief_level > 1) macros.push_back({"GDL_DISPLACE", "1"});
        if (character_level) macros.push_back({"GDL_CHARACTER_SHADING", "1"});
        if (slime_level) macros.push_back({"GDL_SLIME_GLOW", "1"});     // living slimes light their surroundings (scene_slime.inl)
        if (water_level) macros.push_back({"GDL_FLUIDS", "1"});
        if (extra_macro) macros.push_back({extra_macro, "1"});
        macros.push_back({nullptr, nullptr});
        const HRESULT hr = D3DCompile(shader_src.data(), shader_src.size(), "scene_shader", macros.size() > 1 ? macros.data() : nullptr, nullptr, entry, target,
                                      D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, code.put(), error.put());
        if (FAILED(hr)) throw std::runtime_error(std::string("shader ") + entry + ": " + (error ? static_cast<const char*>(error->GetBufferPointer()) : "compile failed"));
        if (!cache.empty()) {
            gdl::shader_cache_store(cache, code->GetBufferPointer(), code->GetBufferSize());
        }
        return code;
    }
    // The scene shader variants on parallel threads (FXC compiles one shader on one thread). Serially a cold start compiled
    // them for 3 to 4 minutes at the menu's Medium level and longer at High, which held up the first start and the READY
    // prepare step (150 s limit). The text is built once on this thread (its builders set flags); the jobs only read it.
    struct CompileJob { Com<ID3DBlob>* out; const char* entry; const char* target; const char* macro; };
    void compile_parallel(std::vector<CompileJob>& jobs) {
        const bool own_text = scene_text_.empty();
        if (own_text) scene_text_ = scene_shader_text();
        const unsigned hw = std::max(2u, std::thread::hardware_concurrency());
        const size_t threads = std::min<size_t>(jobs.size(), std::clamp(hw / 2u, 1u, 12u));   // FXC takes a few hundred MB per shader
        std::atomic<size_t> next{0};
        std::vector<std::exception_ptr> errors(jobs.size());
        if (opt.shaders_remaining) opt.shaders_remaining->store(static_cast<unsigned>(jobs.size()));
        const auto work = [&] {
            for (size_t i; (i = next.fetch_add(1)) < jobs.size();) {
                try { *jobs[i].out = compile(jobs[i].entry, jobs[i].target, jobs[i].macro); } catch (...) { errors[i] = std::current_exception(); }
                if (opt.shaders_remaining) opt.shaders_remaining->fetch_sub(1);
            }
        };
        const int prio = gdl::pso::caller_thread_priority();         // workers at the builder's priority (scene_pso.h)
        std::vector<std::thread> pool;
        for (size_t t = 1; t < threads; ++t) pool.emplace_back([&work, prio] { gdl::pso::inherit_thread_priority(prio); work(); });
        work();
        for (std::thread& t : pool) t.join();
        if (own_text) scene_text_.clear();
        for (const auto& e : errors) if (e) std::rethrow_exception(e);
    }

    void init() {
        gdl::pso::StageTimer stage;
        if (binding.device && binding.queue) {
            binding.device->AddRef(); *device.put() = binding.device;
            binding.queue->AddRef(); *queue.put() = binding.queue;
        } else {
            Com<IDXGIFactory6> factory;
            check(CreateDXGIFactory2(0, __uuidof(IDXGIFactory6), reinterpret_cast<void**>(factory.put())), "CreateDXGIFactory2");
            Com<IDXGIAdapter1> adapter;
            if (binding.warp) check(factory->EnumWarpAdapter(__uuidof(IDXGIAdapter1), reinterpret_cast<void**>(adapter.put())), "EnumWarpAdapter");
            else check(factory->EnumAdapterByGpuPreference(0, DXGI_GPU_PREFERENCE_HIGH_PERFORMANCE, __uuidof(IDXGIAdapter1), reinterpret_cast<void**>(adapter.put())), "EnumAdapterByGpuPreference");
            check(D3D12CreateDevice(adapter.get(), D3D_FEATURE_LEVEL_11_0, __uuidof(ID3D12Device), reinterpret_cast<void**>(device.put())), "D3D12CreateDevice");
            D3D12_COMMAND_QUEUE_DESC qd{};
            check(device->CreateCommandQueue(&qd, __uuidof(ID3D12CommandQueue), reinterpret_cast<void**>(queue.put())), "CreateCommandQueue");
        }
        if (rt_requested > 0 || rt_gi_requested > 0 || rt_pt_requested > 0) {
            // the lighting needs single-sample targets: anti-aliasing comes from DLAA / DLSS / FSR / XeSS with it on
            if (gdl::rt::device_supported(device.get(), &rt_why)) opt.msaa = 1;
            else {
                std::fprintf(stderr, "scene renderer: ray-traced lighting not available: %s\n", rt_why.c_str());
                rt_requested = rt_gi_requested = rt_pt_requested = 0;
            }
        }
        const unsigned requested_samples = opt.msaa;
        // All scene targets and their PSOs must agree on the sample count.
        opt.msaa = requested_samples >= 8 ? 8 : requested_samples >= 4 ? 4 : requested_samples >= 2 ? 2 : 1;
        while (opt.msaa > 1) {
            bool supported = true;
            for (const DXGI_FORMAT format : {kColour, kMotion, kDepth, kAccum}) {
                D3D12_FEATURE_DATA_MULTISAMPLE_QUALITY_LEVELS levels{format, opt.msaa};
                if (FAILED(device->CheckFeatureSupport(D3D12_FEATURE_MULTISAMPLE_QUALITY_LEVELS, &levels, sizeof(levels))) ||
                    levels.NumQualityLevels == 0) {
                    supported = false;
                    break;
                }
            }
            if (supported) break;
            opt.msaa /= 2;
        }
        if (opt.msaa != requested_samples)
            std::fprintf(stderr, "scene renderer: MSAA %ux requested, using %ux on this GPU\n", requested_samples, opt.msaa);
        for (FrameCtx& c : ctx)
            check(device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, __uuidof(ID3D12CommandAllocator), reinterpret_cast<void**>(c.alloc.put())), "CreateCommandAllocator");
        check(device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, ctx[0].alloc.get(), nullptr, __uuidof(ID3D12GraphicsCommandList), reinterpret_cast<void**>(cmd.put())), "CreateCommandList");
        check(cmd->Close(), "Close");
        check(device->CreateFence(0, D3D12_FENCE_FLAG_NONE, __uuidof(ID3D12Fence), reinterpret_cast<void**>(fence.put())), "CreateFence");
        fence_event.reset(CreateEventW(nullptr, FALSE, FALSE, nullptr));
        if (!fence_event) throw std::runtime_error("D3D12: failed to create scene fence event");
        // driver pipelines kept on disk between runs (scene_pso.h); the stamp makes every new build start its own file
        gdl::pso::library().open(device.get(), opt.shader_cache_dir, __DATE__ " " __TIME__);
        stage.stage("device");

        // descriptor heaps
        D3D12_DESCRIPTOR_HEAP_DESC hd{};
        hd.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV; hd.NumDescriptors = kRtvWaterMirror + 1;
        check(device->CreateDescriptorHeap(&hd, __uuidof(ID3D12DescriptorHeap), reinterpret_cast<void**>(rtv_heap.put())), "rtv heap");
        hd.Type = D3D12_DESCRIPTOR_HEAP_TYPE_DSV; hd.NumDescriptors = 5;   // scene, arcade-grid smoke, 2D layer, read-only scene, water mirror
        check(device->CreateDescriptorHeap(&hd, __uuidof(ID3D12DescriptorHeap), reinterpret_cast<void**>(dsv_heap.put())), "dsv heap");
        hd.Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV; hd.NumDescriptors = kSrvCount; hd.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
        check(device->CreateDescriptorHeap(&hd, __uuidof(ID3D12DescriptorHeap), reinterpret_cast<void**>(srv_heap.put())), "srv heap");
        rtv_inc = device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
        srv_inc = device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);

        // internal targets (colour, motion, depth, smoke accumulation); the results are delivered
        // into the single-sample targets of the caller at the end of each frame
        const uint32_t w = opt.width, h = opt.height, n = opt.msaa;
        D3D12_CLEAR_VALUE cv{};
        cv.Format = kColour;
        colour = committed(tex_desc(w, h, kColour, n, 1, D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET), D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_STATE_RENDER_TARGET, &cv, "colour target");
        cv.Format = kMotion;
        motion = committed(tex_desc(w, h, kMotion, n, 1, D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET), D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_STATE_RENDER_TARGET, &cv, "motion target");
        cv.Format = kAccum;
        accum = committed(tex_desc(w, h, kAccum, n, 1, D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET), D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_STATE_RENDER_TARGET, &cv, "accumulation target");
        D3D12_CLEAR_VALUE dv{};
        dv.Format = kDepth; dv.DepthStencil.Depth = 0.0f;
        depth = committed(tex_desc(w, h, DXGI_FORMAT_R32_TYPELESS, n, 1, D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL), D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_STATE_DEPTH_WRITE, &dv, "depth target");
        if (n > 1) {
            colour_res = committed(tex_desc(w, h, kColour, 1, 1, D3D12_RESOURCE_FLAG_NONE), D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, nullptr, "colour resolve");
            motion_res = committed(tex_desc(w, h, kMotion, 1, 1, D3D12_RESOURCE_FLAG_NONE), D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, nullptr, "motion resolve");
            accum_res = committed(tex_desc(w, h, kAccum, 1, 1, D3D12_RESOURCE_FLAG_NONE), D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, nullptr, "accumulation resolve");
        }
        dst_copy = committed(tex_desc(w, h, kColour, 1, 1, D3D12_RESOURCE_FLAG_NONE), D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, nullptr, "destination copy");
        device->CreateRenderTargetView(colour.get(), nullptr, rtv(0));
        device->CreateRenderTargetView(motion.get(), nullptr, rtv(1));
        device->CreateRenderTargetView(accum.get(), nullptr, rtv(2));
        D3D12_DEPTH_STENCIL_VIEW_DESC dsd{};
        dsd.Format = kDepth; dsd.ViewDimension = n > 1 ? D3D12_DSV_DIMENSION_TEXTURE2DMS : D3D12_DSV_DIMENSION_TEXTURE2D;
        device->CreateDepthStencilView(depth.get(), &dsd, dsv_heap->GetCPUDescriptorHandleForHeapStart());
        dsd.Flags = D3D12_DSV_FLAG_READ_ONLY_DEPTH;
        device->CreateDepthStencilView(depth.get(), &dsd, dsv_at(3));
        D3D12_SHADER_RESOURCE_VIEW_DESC sd{};
        sd.Format = DXGI_FORMAT_R32_FLOAT; sd.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
        sd.ViewDimension = n > 1 ? D3D12_SRV_DIMENSION_TEXTURE2DMS : D3D12_SRV_DIMENSION_TEXTURE2D;
        if (n == 1) sd.Texture2D.MipLevels = 1;
        device->CreateShaderResourceView(depth.get(), &sd, srv_cpu(kSrvDepth));
        device->CreateShaderResourceView(dst_copy.get(), nullptr, srv_cpu(kSrvDst));
        device->CreateShaderResourceView(n > 1 ? colour_res.get() : colour.get(), nullptr, srv_cpu(kSrvPostCol));
        device->CreateShaderResourceView(n > 1 ? motion_res.get() : motion.get(), nullptr, srv_cpu(kSrvPostMv));
        device->CreateShaderResourceView(n > 1 ? accum_res.get() : accum.get(), nullptr, srv_cpu(kSrvAccum));
        soft_on = opt.transparent_surfaces && opt.three_d && !opt.exact565 && !(std::getenv("GDL_SCENE_SOFT_SHAFTS") && std::atoi(std::getenv("GDL_SCENE_SOFT_SHAFTS")) == 0);
        spfx_resolve_options();                       // special_fx: level and switches (spfx_core.inl); its L1 soft fade uses the depth copy
        spfx.soft = spfx.level > 0;
        spfx_palettes = spfx.level > 0;
        if ((soft_on || spfx.soft) && n > 1) {
            // MSAA: the soft draws read a single-sample copy of the depth (resolve_soft_depth)
            soft_depth = committed(tex_desc(w, h, DXGI_FORMAT_R32_FLOAT, 1, 1, D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET), D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, nullptr, "soft shaft depth copy");
            device->CreateRenderTargetView(soft_depth.get(), nullptr, rtv(14));
            device->CreateShaderResourceView(soft_depth.get(), nullptr, srv_cpu(kSrvSoftBlock));
        } else if (soft_on || spfx.soft) {
            // 1x: they sample the depth itself in t3 while it is bound read-only (dsv_at(3), resolve_soft_depth), so no copy target,
            // copy shader or copy PSO is made; the SRV is written next to the depth it views
            device->CreateShaderResourceView(depth.get(), &sd, srv_cpu(kSrvSoftBlock));
        }
        water_on = water_level > 0 && n == 1 && opt.three_d && !opt.exact565;
        if (water_on) {
            // surface targets of the water pass: colour + alpha (the draw as the game would blend it), wave normal + view depth
            // + coverage, geometric normal; the depth of the opaque scene is copied here for the resolve
            D3D12_CLEAR_VALUE wc{};
            wc.Format = DXGI_FORMAT_R16G16B16A16_FLOAT;
            water_base = committed(tex_desc(w, h, DXGI_FORMAT_R16G16B16A16_FLOAT, 1, 1, D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET), D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_STATE_RENDER_TARGET, &wc, "water colour");
            water_surf = committed(tex_desc(w, h, DXGI_FORMAT_R16G16B16A16_FLOAT, 1, 1, D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET), D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_STATE_RENDER_TARGET, &wc, "water surface");
            wc.Format = DXGI_FORMAT_R16G16_FLOAT;
            water_geo = committed(tex_desc(w, h, DXGI_FORMAT_R16G16_FLOAT, 1, 1, D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET), D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_STATE_RENDER_TARGET, &wc, "water geometry");
            water_depth = committed(tex_desc(w, h, DXGI_FORMAT_R32_TYPELESS, 1, 1, D3D12_RESOURCE_FLAG_NONE), D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, nullptr, "water depth copy");
            device->CreateRenderTargetView(water_base.get(), nullptr, rtv(11));
            device->CreateRenderTargetView(water_surf.get(), nullptr, rtv(12));
            device->CreateRenderTargetView(water_geo.get(), nullptr, rtv(13));
            device->CreateShaderResourceView(water_base.get(), nullptr, srv_cpu(kSrvWaterBase));
            device->CreateShaderResourceView(water_surf.get(), nullptr, srv_cpu(kSrvWaterSurf));
            device->CreateShaderResourceView(water_depth.get(), &sd, srv_cpu(kSrvWaterBlock));
            device->CreateShaderResourceView(water_base.get(), nullptr, srv_cpu(kSrvWaterBlock + 1));      // replaced by the ray-traced reflection when enabled
            // CSWater always returned zero for refraction. Keep that exact
            // resolve input without allocating or writing a full-size image.
            auto no_hit = sd;
            no_hit.Format = DXGI_FORMAT_R16G16B16A16_FLOAT;
            device->CreateShaderResourceView(nullptr, &no_hit, srv_cpu(kSrvWaterBlock + 2));
            device->CreateShaderResourceView(water_geo.get(), nullptr, srv_cpu(kSrvWaterBlock + 3));
            // Preserve fine model silhouettes at Ultra. Standard and Enhanced
            // rasterize the mirror at half and three-quarter resolution.
            mirror_width = (w * (water_level + 1) + 3) / 4;
            mirror_height = (h * (water_level + 1) + 3) / 4;
            wc.Format = kColour;
            mirror_colour = committed(tex_desc(mirror_width, mirror_height, kColour, 1, 1, D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET),
                                      D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, &wc, "water mirror");
            mirror_depth = committed(tex_desc(mirror_width, mirror_height, kDepth, 1, 1, D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL),
                                     D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_STATE_DEPTH_WRITE, &dv, "water mirror depth");
            device->CreateRenderTargetView(mirror_colour.get(), nullptr, rtv(kRtvWaterMirror));
            device->CreateDepthStencilView(mirror_depth.get(), nullptr, dsv_at(4));
            device->CreateShaderResourceView(mirror_colour.get(), nullptr, srv_cpu(kSrvWaterMirror));
        }

        // arcade-grid smoke targets: the game width in arcade pixels (512 at 4:3, 683 at 16:9) x 384
        lo_w = static_cast<uint32_t>(std::ceil(game_w - 0.01f)); lo_h = 384;
        cv.Format = kColour;
        lo_colour = committed(tex_desc(lo_w, lo_h, kColour, 1, 1, D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET), D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_STATE_RENDER_TARGET, &cv, "arcade colour");
        lo_copy = committed(tex_desc(lo_w, lo_h, kColour, 1, 1, D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET), D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, nullptr, "arcade destination copy");
        lo_base = committed(tex_desc(lo_w, lo_h, kColour, 1, 1, D3D12_RESOURCE_FLAG_NONE), D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, nullptr, "arcade base");
        cv.Format = kAccum;
        lo_ratio = committed(tex_desc(lo_w, lo_h, kAccum, 1, 1, D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET), D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, &cv, "arcade ratio");
        lo_smooth = committed(tex_desc(lo_w, lo_h, kAccum, 1, 1, D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET), D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, &cv, "arcade smooth ratio");
        lo_depth = committed(tex_desc(lo_w, lo_h, DXGI_FORMAT_R32_TYPELESS, 1, 1, D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL), D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_STATE_DEPTH_WRITE, &dv, "arcade depth");
        device->CreateRenderTargetView(lo_colour.get(), nullptr, rtv(3));
        device->CreateRenderTargetView(lo_ratio.get(), nullptr, rtv(4));
        device->CreateRenderTargetView(lo_smooth.get(), nullptr, rtv(5));
        device->CreateRenderTargetView(lo_copy.get(), nullptr, rtv(kRtvLoCopy));    // refreshed by a draw (smoke_lo_copy)
        D3D12_DEPTH_STENCIL_VIEW_DESC ldsd{};
        ldsd.Format = kDepth; ldsd.ViewDimension = D3D12_DSV_DIMENSION_TEXTURE2D;
        device->CreateDepthStencilView(lo_depth.get(), &ldsd, dsv_at(1));
        device->CreateShaderResourceView(lo_colour.get(), nullptr, srv_cpu(kSrvLoColour));
        device->CreateShaderResourceView(lo_copy.get(), nullptr, srv_cpu(kSrvLoCopy));
        device->CreateShaderResourceView(lo_base.get(), nullptr, srv_cpu(kSrvLoBase));
        device->CreateShaderResourceView(lo_ratio.get(), nullptr, srv_cpu(kSrvLoRatio));
        device->CreateShaderResourceView(lo_smooth.get(), nullptr, srv_cpu(kSrvLoSmooth));
        bloom_on = opt.material_model != 0 && !opt.exact565;
        load_material_pack();
        load_props();
        if (bloom_on) {
            bloom_w = std::max(1u, (w + 3) / 4); bloom_h = std::max(1u, (h + 3) / 4);
            D3D12_CLEAR_VALUE bc{}; bc.Format = DXGI_FORMAT_R11G11B10_FLOAT;
            bloom_a = committed(tex_desc(bloom_w, bloom_h, bc.Format, 1, 1, D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET), D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, &bc, "bloom a");
            bloom_b = committed(tex_desc(bloom_w, bloom_h, bc.Format, 1, 1, D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET), D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, &bc, "bloom b");
            device->CreateRenderTargetView(bloom_a.get(), nullptr, rtv(9));
            device->CreateRenderTargetView(bloom_b.get(), nullptr, rtv(10));
            device->CreateShaderResourceView(bloom_a.get(), nullptr, srv_cpu(kSrvBloomA));
            device->CreateShaderResourceView(bloom_b.get(), nullptr, srv_cpu(kSrvBloomB));
        }

        stage.stage("targets");
        // buffers, RT targets, query heap and root signature (fast CPU/D3D12 setup before overlapping shader compiles with GPU subsystems)
        vb_static_p = map_buffer(vb_static, kStaticVb, "static vertices");
        ib_static_p = map_buffer(ib_static, kStaticIb, "static indices");
        const bool want_rt = rt_requested > 0 || rt_gi_requested > 0 || rt_pt_requested > 0;
        if (want_rt) {
            // G-buffer (view normal, shade terms, class) and albedo of the opaque surfaces, read by the lighting
            cv.Format = DXGI_FORMAT_R16G16B16A16_FLOAT; cv.Color[0] = cv.Color[1] = cv.Color[2] = cv.Color[3] = 0.0f;
            gbuf = committed(tex_desc(w, h, DXGI_FORMAT_R16G16B16A16_FLOAT, 1, 1, D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET), D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_STATE_RENDER_TARGET, &cv, "rt gbuffer");
            cv.Format = kColour;
            albedo = committed(tex_desc(w, h, kColour, 1, 1, D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET), D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_STATE_RENDER_TARGET, &cv, "rt albedo");
            material = committed(tex_desc(w, h, kColour, 1, 1, D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET), D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_STATE_RENDER_TARGET, &cv, "rt material");
            device->CreateRenderTargetView(gbuf.get(), nullptr, rtv(6));
            device->CreateRenderTargetView(albedo.get(), nullptr, rtv(7));
            device->CreateRenderTargetView(material.get(), nullptr, rtv(8));
            device->CreateShaderResourceView(gbuf.get(), nullptr, srv_cpu(kSrvGbuf));
            device->CreateShaderResourceView(albedo.get(), nullptr, srv_cpu(kSrvAlbedo));
            device->CreateShaderResourceView(material.get(), nullptr, srv_cpu(kSrvMaterial));
        }
        for (FrameCtx& c : ctx) {
            c.vb_dyn_p = map_buffer(c.vb_dyn, kDynVb, "dynamic vertices");
            c.cb_draw_p = map_buffer(c.cb_draw, static_cast<uint64_t>(kDrawStride) * kMaxDraws, "draw constants");
            c.cb_frame_p = map_buffer(c.cb_frame, 65536, "frame constants");
            c.query_buf = committed(buffer_desc(8 * (kPassPre + 1)), D3D12_HEAP_TYPE_READBACK, D3D12_RESOURCE_STATE_COPY_DEST, nullptr, "query buffer");
        }
        D3D12_QUERY_HEAP_DESC qh{};
        qh.Type = D3D12_QUERY_HEAP_TYPE_TIMESTAMP; qh.Count = kPassPre + 1;
        check(device->CreateQueryHeap(&qh, __uuidof(ID3D12QueryHeap), reinterpret_cast<void**>(query_heap.put())), "query heap");
        color_grading_level = opt.exact565 ? 0 : choice_level(opt.color_grading, std::getenv("GDL_SCENE_COLOR_GRADING"),
                                                              {"off", "subtle", "gothic"});
        // root signature: b0 per draw, b1 per frame, t0 / t1 / t2 / t3..t6 / t7 tables, four static samplers
        D3D12_DESCRIPTOR_RANGE ranges[5]{};
        for (int k = 0; k < 4; ++k) { ranges[k].RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV; ranges[k].NumDescriptors = 1; ranges[k].BaseShaderRegister = k; }
        ranges[3].NumDescriptors = kMapCount; ranges[3].BaseShaderRegister = 3;        // authored material maps: t3..t6
        ranges[4].RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV; ranges[4].NumDescriptors = 1; ranges[4].BaseShaderRegister = 7; // interactive ripple/footprint map: t7
        D3D12_ROOT_PARAMETER params[8]{};
        params[7].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
        params[7].Constants = {2, 0, 1};   // b2: world height of the water mirror
        params[7].ShaderVisibility = D3D12_SHADER_VISIBILITY_VERTEX;
        params[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_CBV; params[0].Descriptor.ShaderRegister = 0;
        params[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_CBV; params[1].Descriptor.ShaderRegister = 1;
        for (int k = 0; k < 5; ++k) {
            params[2 + k].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
            params[2 + k].DescriptorTable.NumDescriptorRanges = 1; params[2 + k].DescriptorTable.pDescriptorRanges = &ranges[k];
            params[2 + k].ShaderVisibility = k == 3 ? D3D12_SHADER_VISIBILITY_ALL : D3D12_SHADER_VISIBILITY_PIXEL;   // the height map is read by the domain shader too
        }
        D3D12_STATIC_SAMPLER_DESC samplers[4]{};
        for (int k = 0; k < 4; ++k) {
            D3D12_STATIC_SAMPLER_DESC& s = samplers[k];
            s.Filter = opt.aniso > 1 ? D3D12_FILTER_ANISOTROPIC : (opt.mips ? D3D12_FILTER_MIN_MAG_MIP_LINEAR : D3D12_FILTER_MIN_MAG_LINEAR_MIP_POINT);
            s.MaxAnisotropy = opt.aniso > 1 ? std::min(opt.aniso, 16u) : 1;
            s.AddressU = (k & 1) ? D3D12_TEXTURE_ADDRESS_MODE_CLAMP : D3D12_TEXTURE_ADDRESS_MODE_WRAP;
            s.AddressV = (k & 2) ? D3D12_TEXTURE_ADDRESS_MODE_CLAMP : D3D12_TEXTURE_ADDRESS_MODE_WRAP;
            s.AddressW = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
            s.MaxLOD = D3D12_FLOAT32_MAX; s.ShaderRegister = k; s.ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
            s.ComparisonFunc = D3D12_COMPARISON_FUNC_NEVER;
        }
        D3D12_ROOT_SIGNATURE_DESC rd{};
        rd.NumParameters = 8; rd.pParameters = params; rd.NumStaticSamplers = 4; rd.pStaticSamplers = samplers;
        rd.Flags = D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT;
        Com<ID3DBlob> blob, error;
        if (FAILED(D3D12SerializeRootSignature(&rd, D3D_ROOT_SIGNATURE_VERSION_1, blob.put(), error.put())))
            throw std::runtime_error(std::string("root signature: ") + (error ? static_cast<const char*>(error->GetBufferPointer()) : "?"));
        check(device->CreateRootSignature(0, blob->GetBufferPointer(), blob->GetBufferSize(), __uuidof(ID3D12RootSignature), reinterpret_cast<void**>(root.put())), "CreateRootSignature");
        stage.stage("bufs,rootsig");

        // Build scene shader text once on this thread, then overlap FXC compilation with all independent GPU subsystem inits
        // (rt, volume, rt_water, ripples, grade_pass, fx_init, spfx_init, pfx_init, hero_light_init, sky_init, exposure_init)
        // so only precreate_pipelines() waits on compile_parallel().
        std::vector<CompileJob> jobs;
        {
            static const char* const fk[4] = {nullptr, "GDL_FLUID_LAVA", "GDL_FLUID_ICE", "GDL_FLUID_MISC"};
            if (want_rt) jobs.push_back({&ps_rt, "PSRT", "ps_5_0", nullptr});
            if (const char* e = std::getenv("GDL_SCENE_EARLY_Z")) solid_on = std::atoi(e) != 0;
            if (const char* e = std::getenv("GDL_SCENE_LIGHTING_MOOD_DEBUG")) if (std::atoi(e) != 0) solid_on = false;    // its measurement view discards pixels
            if (water_on && want_rt) for (int k = 1; k < 4; ++k) jobs.push_back({&ps_rt_fluid[k], "PSRT", "ps_5_0", fk[k]});
            if (slime_level && want_rt) jobs.push_back({&ps_rt_slime, "PSRT", "ps_5_0", "GDL_SLIME"});   // living slime cards (scene_slime.inl)
            jobs.push_back({&ps, "PS", "ps_5_0", nullptr});
            // solid_ok rules out the screen, cutout and effect paths. Keep all surface shading.
            if (solid_on && !opt.exact565) jobs.push_back({&ps_solid, "PS", "ps_5_0", "GDL_SOLID_OPAQUE"});
            if (water_on) for (int k = 1; k < 4; ++k) jobs.push_back({&ps_fluid[k], "PS", "ps_5_0", fk[k]});
            if (slime_level) jobs.push_back({&ps_slime, "PS", "ps_5_0", "GDL_SLIME"});
            if (want_rt && solid_on) {
                if (relief_level > 0 || weathering_level > 0) jobs.push_back({&ps_rt_solid_pom, "PSRT", "ps_5_0", "GDL_RT_SOLID_POM"});
                jobs.push_back({&ps_rt_solid_world, "PSRT", "ps_5_0", "GDL_RT_SOLID_WORLD"});
            }
            if (water_on) {
                jobs.push_back({&ps_water, "PSWater", "ps_5_0", "GDL_WATER_PASS"});
                jobs.push_back({&ps_water_resolve, "PSWaterResolve", "ps_5_0", nullptr});
                jobs.push_back({&vs_mirror, "VSWaterMirror", "vs_5_0", "GDL_WATER_PASS"});
                jobs.push_back({&ps_mirror, "PSWaterMirror", "ps_5_0", "GDL_WATER_PASS"});
            }
            if (relief_level > 1) { jobs.push_back({&hs_disp, "HS", "hs_5_0", nullptr}); jobs.push_back({&ds_disp, "DS", "ds_5_0", nullptr}); }
            if (opt.geometry_detail >= 3 && !opt.exact565) { jobs.push_back({&hs_pn, "HSPN", "hs_5_0", "GDL_PN_TESS"}); jobs.push_back({&ds_pn, "DSPN", "ds_5_0", "GDL_PN_TESS"}); }
            if (opt.particle_quality) jobs.push_back({&gs_particle, opt.particle_quality > 1 ? "GSParticleUltra" : "GSParticle", "gs_5_0", nullptr});
            jobs.push_back({&ps_mask, "PSMask", "ps_5_0", nullptr});
            jobs.push_back({&vs, "VS", "vs_5_0", nullptr});
            // the small shaders: compiled with the rest (each compile() on its own rebuilt and hashed the whole shader text)
            if ((soft_on || spfx.soft) && opt.msaa > 1) jobs.push_back({&ps_soft_depth, "PSSoftDepthMS", "ps_5_0", nullptr});   // 1x reads the depth itself
            jobs.push_back({&vs_post, "VSPost", "vs_5_0", nullptr}); jobs.push_back({&ps_accum, "PSAccum", "ps_5_0", nullptr});
            jobs.push_back({&ps_smoke, "PSSmoke", "ps_5_0", nullptr});
            jobs.push_back({&ps_deliver, opt.msaa > 1 ? "PSDeliverMS" : "PSDeliver", "ps_5_0", nullptr});
            jobs.push_back({&ps_down, "PSDown", "ps_5_0", nullptr});
            jobs.push_back({&ps_down_depth, opt.msaa > 1 ? "PSDownDepthMS" : "PSDownDepth", "ps_5_0", nullptr});
            jobs.push_back({&ps_ratio, "PSRatio", "ps_5_0", nullptr}); jobs.push_back({&ps_smooth, "PSSmooth", "ps_5_0", nullptr});
            jobs.push_back({&ps_apply, "PSApply", "ps_5_0", nullptr}); jobs.push_back({&ps_lo_refresh, "PSLoRefresh", "ps_5_0", nullptr});
            if (bloom_on) {
                jobs.push_back({&ps_bloom_down, "PSBloomDown", "ps_5_0", nullptr}); jobs.push_back({&ps_bloom_h, "PSBloomBlurH", "ps_5_0", nullptr});
                jobs.push_back({&ps_bloom_v, "PSBloomBlurV", "ps_5_0", nullptr}); jobs.push_back({&ps_bloom_add, "PSBloomAdd", "ps_5_0", nullptr});
            }
        }
        scene_text_ = scene_shader_text();
        std::exception_ptr compile_err;
        const int build_prio = gdl::pso::caller_thread_priority();
        std::thread compile_thread([&] {
            gdl::pso::inherit_thread_priority(build_prio);
            try { compile_parallel(jobs); } catch (...) { compile_err = std::current_exception(); }
        });
        struct JoinGuard {
            std::thread& t;
            std::string& text;
            ~JoinGuard() { if (t.joinable()) t.join(); text.clear(); }
        } compile_guard{compile_thread, scene_text_};

        gdl::pso::parallel_for(6, [&](size_t task) {
            switch (task) {
                case 0: {
                    if (want_rt) {
                        try {
                            rt = std::make_unique<gdl::rt::RtLighting>(device.get(), srv_heap.get(), kSrvRt, w, h, vb_static.get(), ib_static.get(),
                                                                       rt_pt_requested > 0);
                            rt->warm(true, opt.rt_reflections > 0);
                            rt_level = rt_requested;
                            rt_gi_level = rt_gi_requested;
                            rt_pt_level = rt_pt_requested;
                        } catch (const std::exception& e) {
                            rt_why = e.what();
                            std::fprintf(stderr, "scene renderer: ray-traced lighting not available: %s\n", e.what());
                        }
                    }
                    if (rt) delit_configure();
                    gdl::pso::parallel_for(3, [&](size_t sub) {
                        if (sub == 0) {
                            // The volume pass and the living fog made on their first frame (the title's, a level intro's) stalled it: made here.
                            if ((volume_tier() > 0 || contact_tier() > 0 || living_fog_level() > 0) && ensure_volume() && living_fog_level() > 0) {
                                try { rtvol->warm_fog(living_fog_level(), rt != nullptr, opt.msaa); } catch (const std::exception&) {}   // the first fog frame reports it
                            }
                        } else if (sub == 1) {
                            if (water_on && water_level >= 3 && rt) {
                                try {
                                    rt_water = std::make_unique<gdl::rt::RtWater>(device.get(), srv_heap.get(), kSrvWaterUav, w, h);
                                    device->CreateShaderResourceView(rt_water->reflection(), nullptr, srv_cpu(kSrvWaterBlock + 1));
                                } catch (const std::exception& e) {
                                    std::fprintf(stderr, "scene renderer: ray-traced water not available: %s\n", e.what());
                                }
                            }
                        } else {
                            if (opt.three_d && !opt.exact565 && (color_grading_level > 0 || (character_level >= 2 && rt))) {
                                if (!grade_pass.init(device.get(), kColour, opt.msaa, opt.shader_cache_dir))
                                    std::fprintf(stderr, "scene renderer: grade/SSSSS pass not available\n");
                            }
                        }
                    });
                    break;
                }
                case 1:
                    if (interactive_level > 0 && opt.three_d && !opt.exact565) {
                        try {
                            ripples = std::make_unique<RippleSim>(device.get(), srv_heap.get(), kSrvRipples, kSrvRipples + 1, kSrvRipples + 2, kSrvRipples + 3, opt.shader_cache_dir);
                        } catch (const std::exception& e) {
                            std::fprintf(stderr, "scene renderer: interactive surfaces not available: %s\n", e.what());
                        }
                    }
                    break;
                case 2: fx_init(); break;
                case 3: pfx_init(); hero_light_init(); hero_carry_init(); break;
                case 4: sky_init(); break;
                default: exposure_init(); break;
            }
        });
        // spfx_init depends on both fx_init() and rt; run it now while compile_thread finishes any remaining shaders.
        spfx_init();
        stage.stage("subsystems");
        compile_thread.join();
        scene_text_.clear();
        if (compile_err) std::rethrow_exception(compile_err);
        if (solid_on) {
            ps_solid = early_z_blob(ps_solid ? ps_solid.get() : ps.get()); ps_rt_solid = early_z_blob(ps_rt.get());
            if (!ps_solid) std::fprintf(stderr, "scene: early depth test not available (pixel shader container not recognised)%s", "\n");
            for (int k = 1; k < 4; ++k) { ps_fluid_solid[k] = early_z_blob(ps_fluid[k].get()); ps_rt_fluid_solid[k] = early_z_blob(ps_rt_fluid[k].get()); }
        }
        stage.stage("compile");
        precreate_pipelines();
        stage.stage("pipelines");   // [exposure] auto exposure, tone curve and its bloom (scene_exposure.inl); nothing exists when off
        // [exposure] the lighting mood decides how far the eye may open in an unlit room (NEXTGEN_OPTIONS_exposure.md section 4)
        relight_.exposure(exposure_mood, rt_level > 0 || rt_pt_level > 0);   // [lightfix] per-mood limits live in scene_relight.h (also per frame)
    }

    // Every special pipeline and every scene pipeline variant a frame can ask for, created here on a pool of threads so that no
    // frame waits for a driver compile (pso_enumerate() lists the variants; pso() stays the lazy fallback).
    void precreate_pipelines() {
        struct SpecialJob { Com<ID3D12PipelineState>* out; int kind; };
        std::vector<SpecialJob> sj = {{&pso_deliver, kSpDeliver}, {&pso_smoke, kSpSmoke}, {&pso_accum, kSpAccum}, {&pso_mask, kSpMask}};
        if (spfx.level) sj.push_back({&pso_node_mask, kSpNodeMask});
        if (water_on) {
            sj.push_back({&pso_water_surface, kSpWaterSurface}); sj.push_back({&pso_water_surface_nocull, kSpWaterSurfaceNoCull});
            sj.push_back({&pso_water_surface_z, kSpWaterSurfaceZ}); sj.push_back({&pso_water_surface_z_nocull, kSpWaterSurfaceZNoCull});
            sj.push_back({&pso_water_resolve, kSpWaterResolve});
            sj.push_back({&pso_mirror, kSpMirror}); sj.push_back({&pso_mirror_nocull, kSpMirrorNoCull});
        }
        if ((soft_on || spfx.soft) && opt.msaa > 1) sj.push_back({&pso_soft_depth, kSpSoftDepth});
        sj.push_back({&pso_layer, kSpLayer}); sj.push_back({&pso_layer_add, kSpLayerAdd}); sj.push_back({&pso_down, kSpDown});
        sj.push_back({&pso_down_depth, kSpDownDepth}); sj.push_back({&pso_lo_exact, kSpLoExact}); sj.push_back({&pso_lo_exact_noz, kSpLoExactNoZ});
        sj.push_back({&pso_lo_refresh, kSpLoRefresh}); sj.push_back({&pso_ratio, kSpRatio}); sj.push_back({&pso_smooth, kSpSmooth});
        sj.push_back({&pso_apply, kSpApply});
        if (bloom_on) {
            sj.push_back({&pso_bloom_down, kSpBloomDown}); sj.push_back({&pso_bloom_h, kSpBloomH});
            sj.push_back({&pso_bloom_v, kSpBloomV}); sj.push_back({&pso_bloom_add, kSpBloomAdd});
        }
        std::vector<PsoVariant> pv;
        if (opt.precreate_states) { pso_enumerate(pv); late_pso_add(pv); }
        std::vector<Com<ID3D12PipelineState>> built(pv.size());
        gdl::pso::parallel_for(sj.size() + pv.size(), [&](size_t i) {
            if (i < sj.size()) *sj[i].out = make_special(sj[i].kind);
            else built[i - sj.size()] = pso_build(pv[i - sj.size()]);
        });
        for (size_t i = 0; i < pv.size(); ++i) psos.emplace(pso_key(pv[i]), std::move(built[i]));
        if (gdl::pso::log_on()) { const auto& c = gdl::pso::counters();
            std::fprintf(stderr, "SCENE PSO precreated: %zu special + %zu scene pipelines (thread-ms: create %.0f, hash %.0f, library lock wait %.0f; library hits %u misses %u)\n", sj.size(), pv.size(),
                         c.create_us.load() * 1e-3, c.hash_us.load() * 1e-3, c.lock_wait_us.load() * 1e-3, c.lib_hits.load(), c.lib_misses.load()); }
    }
    // The scene pipeline variants a frame can ask for with the options in effect (submit() and the draw rules pick them): the
    // blend / depth / cull / alpha-to-coverage grid as plain and ray-traced G-buffer draws with and without the particle geometry
    // shader, the early-depth shaders (solid_variant), cut-out and slime cards, fluids, the tessellated draws and glow cards.
    void pso_enumerate(std::vector<PsoVariant>& out) const {
        static const uint8_t blends[5][2] = {{1, 5}, {4, 1}, {1, 4}, {2, 0}, {4, 0}};
        std::unordered_set<uint32_t> seen;
        const auto add = [&](const PsoVariant& v) { if (seen.insert(pso_key(v)).second) out.push_back(v); };
        const auto make = [&](int b, bool dt, bool zw, bool cull, bool rtf) {
            PsoVariant v;
            v.blend_src = blends[b][0]; v.blend_dst = blends[b][1]; v.depth_test = dt; v.zwrite = zw; v.cull = cull; v.rt_frame = rtf;
            return v;
        };
        const int rt_modes = rt ? 2 : 1;
        // GDL_SCENE_PSO_LEGACY=1: only the grid the renderer pre-created before 2026-12-09 (for before / after comparison runs)
        static const bool legacy = [] { const char* e = std::getenv("GDL_SCENE_PSO_LEGACY"); return e && std::atoi(e) != 0; }();
        for (int b = 0; b < 5; ++b)
            for (int dt = 0; dt < 2; ++dt)
                for (int zw = 0; zw < 2; ++zw)
                    for (int cull = 0; cull < 2; ++cull)
                        for (int a2c = 0; a2c < ((opt.msaa > 1 && blends[b][0] == 4 && blends[b][1] == 0) ? 2 : 1); ++a2c)
                            for (int rtf = 0; rtf < rt_modes; ++rtf)
                                for (int part = 0; part < (gs_particle ? 2 : 1); ++part) {
                                    PsoVariant v = make(b, dt != 0, zw != 0, cull != 0, rtf != 0);
                                    v.a2c = a2c != 0; v.particle = part != 0;
                                    add(v);
                                    if (zw && !legacy) { v.no_motion = true; add(v); }       // particles (with or without GS) and summoned objects own no motion vector
                                }
        if (opt.exact565 || legacy) return;            // the arcade-exact path: one blend-less grid, no variants
        // early depth test (solid_ok): depth-tested draws, shaded after the test. Ray-traced frames pick the world / pom shaders too.
        if (solid_on)
            for (int b = 0; b < 5; ++b)
                for (int zw = 0; zw < 2; ++zw)
                    for (int cull = 0; cull < 2; ++cull)
                        for (int rtf = 0; rtf < rt_modes; ++rtf)
                            for (int sv = 1; sv <= (rtf ? 3 : 1); ++sv) {
                                if ((sv == 2 && !ps_rt_solid_world) || (sv == 3 && !ps_rt_solid_pom)) continue;
                                PsoVariant v = make(b, true, zw != 0, cull != 0, rtf != 0);
                                v.solid_variant = static_cast<uint8_t>(sv);
                                add(v);
                                if (zw) { v.no_motion = true; add(v); }
                            }
        // alpha-blended cut-out cards (cutout_overlay) and living slime cards: blend 1/5 with z write, ray-traced frames
        for (int dt = 0; dt < 2; ++dt)
            for (int cull = 0; cull < 2; ++cull) {
                if (rt) {
                    PsoVariant v = make(0, dt != 0, true, cull != 0, true); v.cutout_overlay = true; add(v);
                    v.no_motion = true; add(v);
                }
                if (slime_level && ps_slime)
                    for (int rtf = 0; rtf < rt_modes; ++rtf)
                        for (int cut = 0; cut <= rtf; ++cut) {
                            PsoVariant v = make(0, dt != 0, true, cull != 0, rtf != 0);
                            v.slime_draw = true; v.cutout_overlay = cut != 0; add(v);
                            v.no_motion = true; add(v);
                        }
            }
        // luminous glow cards (F_GLOW_CARD): pso_key() normalizes blend & no_motion for glow_overlay
        for (int dt = 0; dt < 2; ++dt)
            for (int zw = 0; zw < 2; ++zw)
                for (int cull = 0; cull < 2; ++cull)
                    for (int a2c = 0; a2c < (opt.msaa > 1 ? 2 : 1); ++a2c)
                        for (int rtf = 0; rtf < rt_modes; ++rtf) {
                            PsoVariant v = make(0, dt != 0, zw != 0, cull != 0, rtf != 0);
                            v.a2c = a2c != 0; v.glow_overlay = true; add(v);
                        }
        // fluids (lava, ice, water and goo): own pixel shaders across all 5 blends, with early depth test / a2c / no_motion
        if (water_on)
            for (uint32_t k = 1; k < 4; ++k)
                for (int rtf = 0; rtf < rt_modes; ++rtf)
                    for (int b = 0; b < 5; ++b)
                        for (int dt = 0; dt < 2; ++dt)
                            for (int zw = 0; zw < 2; ++zw)
                                for (int cull = 0; cull < 2; ++cull)
                                    for (int sv = 0; sv <= (dt && solid_on ? 1 : 0); ++sv)
                                        for (int a2c = 0; a2c < ((opt.msaa > 1 && b == 4 && sv == 0) ? 2 : 1); ++a2c) {
                                            PsoVariant v = make(b, dt != 0, zw != 0, cull != 0, rtf != 0);
                                            v.a2c = a2c != 0; v.fluid_draw = k; v.solid_variant = static_cast<uint8_t>(sv); add(v);
                                            if (zw) { v.no_motion = true; add(v); }
                                        }
        // tessellated world draws (displacement patches / PN triangles): all 5 blends, early-depth shaders, a2c, no_motion
        for (uint8_t tm = 1; tm <= 2; ++tm) {
            if ((tm == 1 && !(hs_disp && ds_disp)) || (tm == 2 && !(hs_pn && ds_pn))) continue;
            for (int b = 0; b < 5; ++b)
                for (int dt = 0; dt < 2; ++dt)
                    for (int cull = 0; cull < 2; ++cull)
                        for (int rtf = 0; rtf < rt_modes; ++rtf)
                            for (int sv = 0; sv <= (dt && solid_on ? (rtf ? 3 : 1) : 0); ++sv) {
                                if ((sv == 2 && !ps_rt_solid_world) || (sv == 3 && !ps_rt_solid_pom)) continue;
                                for (int a2c = 0; a2c < ((opt.msaa > 1 && b == 4 && sv == 0) ? 2 : 1); ++a2c) {
                                    PsoVariant v = make(b, dt != 0, true, cull != 0, rtf != 0);
                                    v.a2c = a2c != 0; v.tess_mode = tm; v.solid_variant = static_cast<uint8_t>(sv); add(v);
                                    v.no_motion = true; add(v);
                                }
                            }
        }
    }

    // Variants that missed the pre-created set once (pso() records them in the shader cache folder) are pre-created by every later
    // renderer: a draw state the enumeration does not foresee then costs one in-frame pipeline creation per installation, not one
    // per renderer build (option apply, level renderer), each a render-thread wait of milliseconds (library hit) to over 100 ms
    // (driver compile). Lines of PsoVariant fields; a line this build cannot use (shader missing with these options) is skipped.
    static constexpr size_t kLatePsoMax = 256;
    std::unordered_set<uint32_t> late_pso_known;      // keys of the file's lines (render thread after construction)
    std::string late_pso_file() const { return opt.shader_cache_dir.empty() ? std::string() : opt.shader_cache_dir + "/scene_pso_late_v1.txt"; }
    bool late_pso_usable(const PsoVariant& v) const {
        if (opt.exact565 || v.blend_src > 7 || v.blend_dst > 7 || v.fluid_draw > 3 || v.solid_variant > 3 || v.tess_mode > 2) return false;
        if (v.rt_frame && !(rt && ps_rt)) return false;
        if (v.particle && !gs_particle) return false;
        if (v.tess_mode == 1 && !(hs_disp && ds_disp)) return false;
        if (v.tess_mode == 2 && !(hs_pn && ds_pn)) return false;
        if (v.fluid_draw && !(v.rt_frame ? ps_rt_fluid[v.fluid_draw] : ps_fluid[v.fluid_draw])) return false;
        if (v.slime_draw && !(v.rt_frame ? ps_rt_slime : ps_slime)) return false;
        if (v.solid_variant && !solid_on) return false;
        if (v.solid_variant == 2 && !ps_rt_solid_world) return false;
        if (v.solid_variant == 3 && !ps_rt_solid_pom) return false;
        return true;
    }
    void late_pso_add(std::vector<PsoVariant>& out) {
        const std::string file = late_pso_file();
        if (file.empty()) return;
        FILE* f = gdl::shader_cache_fopen(file, "rb");
        if (!f) return;
        std::unordered_set<uint32_t> have;
        for (const PsoVariant& v : out) have.insert(pso_key(v));
        // up to kLatePsoMax distinct variants: two renderers alive together (scene and select screen) can each append the same
        // line, so duplicates and unreadable lines do not count; the line budget only bounds a damaged file
        char line[160];
        size_t lines = 0;
        while (late_pso_known.size() < kLatePsoMax && lines < 4 * kLatePsoMax && std::fgets(line, sizeof line, f)) {
            ++lines;
            unsigned bs, bd, dt, zw, a2c, cull, part, nomo, rtf, tess, glow, cut, slime, fluid, solid;
            if (std::sscanf(line, "v1 %u %u %u %u %u %u %u %u %u %u %u %u %u %u %u", &bs, &bd, &dt, &zw, &a2c, &cull, &part, &nomo, &rtf, &tess, &glow, &cut, &slime, &fluid, &solid) != 15) continue;
            PsoVariant v;
            v.blend_src = static_cast<uint8_t>(std::min(bs, 255u)); v.blend_dst = static_cast<uint8_t>(std::min(bd, 255u));
            v.depth_test = dt != 0; v.zwrite = zw != 0; v.a2c = a2c != 0; v.cull = cull != 0; v.particle = part != 0; v.no_motion = nomo != 0;
            v.rt_frame = rtf != 0; v.tess_mode = static_cast<uint8_t>(std::min(tess, 255u)); v.glow_overlay = glow != 0; v.cutout_overlay = cut != 0;
            v.slime_draw = slime != 0; v.fluid_draw = fluid; v.solid_variant = static_cast<uint8_t>(std::min(solid, 255u));
            const uint32_t key = pso_key(v);
            late_pso_known.insert(key);
            if (late_pso_usable(v) && have.insert(key).second) out.push_back(v);
        }
        std::fclose(f);
    }
    void late_pso_note(const PsoVariant& v, uint32_t key) {     // render thread: a variant pso() had to create in a frame
        if (!opt.precreate_states || !late_pso_usable(v) || !late_pso_known.insert(key).second || late_pso_known.size() > kLatePsoMax) return;
        const std::string file = late_pso_file();
        if (file.empty()) return;
        if (FILE* f = gdl::shader_cache_fopen(file, "ab")) {
            std::fprintf(f, "v1 %u %u %u %u %u %u %u %u %u %u %u %u %u %u %u\n", v.blend_src, v.blend_dst, v.depth_test, v.zwrite, v.a2c, v.cull, v.particle,
                         v.no_motion, v.rt_frame, v.tess_mode, v.glow_overlay, v.cutout_overlay, v.slime_draw, v.fluid_draw, v.solid_variant);
            std::fclose(f);
        }
    }

    // kSpDeliver: colour + motion + depth of the caller; kSpSmoke: smoke replay into the colour target;
    // kSpAccum: smoke accumulation; kSpLayer: 2D layer; kSpDown .. kSpApply: arcade-grid smoke (see the shader)
    Com<ID3D12PipelineState> make_special(int kind) {
        static const D3D12_INPUT_ELEMENT_DESC layout[] = {
            {"POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0},
            {"TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT, 0, 12, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0},
            {"TEXCOORD", 1, DXGI_FORMAT_R32G32_FLOAT, 0, 20, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0},
            {"NORMAL", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 28, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0},
            {"TEXCOORD", 2, DXGI_FORMAT_R32_FLOAT, 0, 40, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0},
            {"POSITION", 1, DXGI_FORMAT_R32G32B32_FLOAT, 1, 0, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0},   // VsIn::was
        };
        D3D12_GRAPHICS_PIPELINE_STATE_DESC d{};
        d.pRootSignature = root.get();
        const bool water_surface = kind == kSpWaterSurface || kind == kSpWaterSurfaceNoCull || kind == kSpWaterSurfaceZ || kind == kSpWaterSurfaceZNoCull;
        const bool mirror = kind == kSpMirror || kind == kSpMirrorNoCull;
        const bool fullscreen = kind != kSpAccum && kind != kSpLayer && kind != kSpLayerAdd && kind != kSpLoExact && kind != kSpLoExactNoZ && kind != kSpMask && kind != kSpNodeMask && !water_surface && !mirror;
        ID3DBlob* v = fullscreen ? vs_post.get() : vs.get();
        ID3DBlob* p = (kind == kSpMask || kind == kSpNodeMask) ? ps_mask.get() : kind == kSpDeliver ? ps_deliver.get() : kind == kSpSmoke ? ps_smoke.get() : kind == kSpAccum ? ps_accum.get() :
                      kind == kSpDown ? ps_down.get() : kind == kSpDownDepth ? ps_down_depth.get() : kind == kSpRatio ? ps_ratio.get() :
                      kind == kSpSmooth ? ps_smooth.get() : kind == kSpApply ? ps_apply.get() : ps.get();
        if (water_surface) p = ps_water.get(); else if (kind == kSpWaterResolve) p = ps_water_resolve.get();
        if (mirror) { v = vs_mirror.get(); p = ps_mirror.get(); }
        if (kind == kSpSoftDepth) p = ps_soft_depth.get();
        if (kind == kSpLoRefresh) p = ps_lo_refresh.get();
        if (kind == kSpBloomDown) p = ps_bloom_down.get(); else if (kind == kSpBloomH) p = ps_bloom_h.get();
        else if (kind == kSpBloomV) p = ps_bloom_v.get(); else if (kind == kSpBloomAdd) p = ps_bloom_add.get();
        d.VS = {v->GetBufferPointer(), v->GetBufferSize()};
        d.PS = {p->GetBufferPointer(), p->GetBufferSize()};
        // Not on the arcade-grid smoke path (kSpLoExact*): each particle there reads a destination copy of its own
        // bounding box only, so decorative copies outside it multiplied against nothing and cut black bands into
        // the picture. Smoke stays the exact authored effect; the copies decorate the other particle kinds.
        if (gs_particle && (kind == kSpMask || kind == kSpAccum))
            d.GS = {gs_particle->GetBufferPointer(), gs_particle->GetBufferSize()};
        d.BlendState.IndependentBlendEnable = TRUE;
        for (int k = 0; k < 3; ++k) d.BlendState.RenderTarget[k].RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
        D3D12_RENDER_TARGET_BLEND_DESC& b = d.BlendState.RenderTarget[0];
        b.BlendOp = b.BlendOpAlpha = D3D12_BLEND_OP_ADD;
        b.SrcBlend = b.SrcBlendAlpha = D3D12_BLEND_ONE; b.DestBlend = b.DestBlendAlpha = D3D12_BLEND_ZERO;
        d.SampleMask = ~0u;
        d.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID; d.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
        d.RasterizerState.DepthClipEnable = TRUE;
        d.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
        d.SampleDesc.Count = 1;
        if (!fullscreen) d.InputLayout = {layout, static_cast<UINT>(std::size(layout))};
        if (mirror) {
            d.NumRenderTargets = 1; d.RTVFormats[0] = kColour; d.DSVFormat = kDepth;
            // Mirroring reverses the normal scene's counter-clockwise winding.
            d.RasterizerState.CullMode = kind == kSpMirror ? D3D12_CULL_MODE_BACK : D3D12_CULL_MODE_NONE;
            d.DepthStencilState.DepthEnable = TRUE;
            d.DepthStencilState.DepthWriteMask = D3D12_DEPTH_WRITE_MASK_ALL;
            d.DepthStencilState.DepthFunc = D3D12_COMPARISON_FUNC_GREATER_EQUAL;
        } else if (water_surface) {
            // water surfaces into their own targets: no blending (the resolve does it), tested against the opaque depth, no depth write
            d.NumRenderTargets = 3;
            d.RTVFormats[0] = DXGI_FORMAT_R16G16B16A16_FLOAT; d.RTVFormats[1] = DXGI_FORMAT_R16G16B16A16_FLOAT; d.RTVFormats[2] = DXGI_FORMAT_R16G16_FLOAT;
            d.DSVFormat = kDepth;
            d.RasterizerState.FrontCounterClockwise = TRUE;
            d.RasterizerState.CullMode = (kind == kSpWaterSurface || kind == kSpWaterSurfaceZ) ? D3D12_CULL_MODE_BACK : D3D12_CULL_MODE_NONE;
            d.DepthStencilState.DepthEnable = TRUE;
            d.DepthStencilState.DepthWriteMask = (kind == kSpWaterSurfaceZ || kind == kSpWaterSurfaceZNoCull) ? D3D12_DEPTH_WRITE_MASK_ALL : D3D12_DEPTH_WRITE_MASK_ZERO;
            d.DepthStencilState.DepthFunc = D3D12_COMPARISON_FUNC_GREATER_EQUAL;
        } else if (kind == kSpSoftDepth) {
            d.NumRenderTargets = 1; d.RTVFormats[0] = DXGI_FORMAT_R32_FLOAT;
        } else if (kind == kSpWaterResolve) {
            d.NumRenderTargets = 1; d.RTVFormats[0] = kColour;
        } else if (kind == kSpMask) {
            // particle coverage into the single-sample mask of the caller, tested against the delivered depth
            d.NumRenderTargets = 1; d.RTVFormats[0] = DXGI_FORMAT_R8_UNORM; d.DSVFormat = kDepth;
            b.BlendEnable = TRUE; b.BlendOp = b.BlendOpAlpha = D3D12_BLEND_OP_MAX;
            b.SrcBlend = b.SrcBlendAlpha = D3D12_BLEND_ONE; b.DestBlend = b.DestBlendAlpha = D3D12_BLEND_ONE;
            d.DepthStencilState.DepthEnable = TRUE; d.DepthStencilState.DepthWriteMask = D3D12_DEPTH_WRITE_MASK_ZERO;
            d.DepthStencilState.DepthFunc = D3D12_COMPARISON_FUNC_GREATER_EQUAL;
        } else if (kind == kSpNodeMask) {
            // special_fx node mask: coverage of whole objects into an R8 target of a layer, no depth (the silhouette in full)
            d.NumRenderTargets = 1; d.RTVFormats[0] = DXGI_FORMAT_R8_UNORM;
            b.BlendEnable = TRUE; b.BlendOp = b.BlendOpAlpha = D3D12_BLEND_OP_MAX;
            b.SrcBlend = b.SrcBlendAlpha = D3D12_BLEND_ONE; b.DestBlend = b.DestBlendAlpha = D3D12_BLEND_ONE;
        } else if (kind == kSpDeliver) {
            d.NumRenderTargets = 2; d.RTVFormats[0] = kColour; d.RTVFormats[1] = kMotion; d.DSVFormat = kDepth;
            d.DepthStencilState.DepthEnable = TRUE; d.DepthStencilState.DepthWriteMask = D3D12_DEPTH_WRITE_MASK_ALL;
            d.DepthStencilState.DepthFunc = D3D12_COMPARISON_FUNC_ALWAYS;
        } else if (kind == kSpSmoke) {
            d.NumRenderTargets = 1; d.RTVFormats[0] = kColour; d.SampleDesc.Count = opt.msaa;
        } else if (kind == kSpDown || kind == kSpLoRefresh) {
            d.NumRenderTargets = 1; d.RTVFormats[0] = kColour;
        } else if (kind == kSpDownDepth) {
            d.NumRenderTargets = 0; d.DSVFormat = kDepth;
            d.DepthStencilState.DepthEnable = TRUE; d.DepthStencilState.DepthWriteMask = D3D12_DEPTH_WRITE_MASK_ALL;
            d.DepthStencilState.DepthFunc = D3D12_COMPARISON_FUNC_ALWAYS;
        } else if (kind == kSpLoExact || kind == kSpLoExactNoZ) {
            // one particle through the exact path of PS on the arcade grid: no blending (the shader blends
            // against the destination copy), depth-tested against the downsampled scene depth
            d.NumRenderTargets = 1; d.RTVFormats[0] = kColour; d.DSVFormat = kDepth;
            d.DepthStencilState.DepthEnable = kind == kSpLoExact; d.DepthStencilState.DepthWriteMask = D3D12_DEPTH_WRITE_MASK_ZERO;
            d.DepthStencilState.DepthFunc = D3D12_COMPARISON_FUNC_GREATER_EQUAL;
        } else if (kind == kSpRatio || kind == kSpSmooth) {
            d.NumRenderTargets = 1; d.RTVFormats[0] = kAccum;
        } else if (kind == kSpApply) {
            // destination * ratio, per sample when the target is multisampled
            d.NumRenderTargets = 1; d.RTVFormats[0] = kColour; d.SampleDesc.Count = opt.msaa;
            b.BlendEnable = TRUE; b.SrcBlend = D3D12_BLEND_ZERO; b.DestBlend = D3D12_BLEND_SRC_COLOR;
            b.SrcBlendAlpha = D3D12_BLEND_ZERO; b.DestBlendAlpha = D3D12_BLEND_ONE;
        } else if (kind == kSpBloomDown || kind == kSpBloomH || kind == kSpBloomV) {
            d.NumRenderTargets = 1; d.RTVFormats[0] = DXGI_FORMAT_R11G11B10_FLOAT;
        } else if (kind == kSpBloomAdd) {
            // glow into the scene colour as a screen blend (src * (1 - dst) + dst), per sample when multisampled:
            // plain addition clipped large emitters (lava fields) to flat yellow; screen lights the dark surroundings
            // and leaves already-bright texture detail intact
            d.NumRenderTargets = 1; d.RTVFormats[0] = kColour; d.SampleDesc.Count = opt.msaa;
            b.BlendEnable = TRUE; b.SrcBlend = D3D12_BLEND_INV_DEST_COLOR; b.DestBlend = D3D12_BLEND_ONE;
            b.SrcBlendAlpha = D3D12_BLEND_ZERO; b.DestBlendAlpha = D3D12_BLEND_ONE;
        } else if (kind == kSpAccum) {
            // additive: sum of -log2(factor) and layer count; depth-tested against the scene, no depth write
            d.NumRenderTargets = 1; d.RTVFormats[0] = kAccum; d.DSVFormat = kDepth; d.SampleDesc.Count = opt.msaa;
            d.RasterizerState.MultisampleEnable = opt.msaa > 1;
            b.BlendEnable = TRUE; b.DestBlend = b.DestBlendAlpha = D3D12_BLEND_ONE;
            d.DepthStencilState.DepthEnable = TRUE; d.DepthStencilState.DepthWriteMask = D3D12_DEPTH_WRITE_MASK_ZERO;
            d.DepthStencilState.DepthFunc = D3D12_COMPARISON_FUNC_GREATER_EQUAL;
        } else {
            // 2D layer: "over" into a transparent target; the result is premultiplied colour with coverage in alpha.
            // Depth-tested and written like the blits in the frame buffer (reverse-Z, round 8): the game relies on
            // it, e.g. the map screen draws its HUD panels before a farther full-screen picture.
            d.NumRenderTargets = 1; d.RTVFormats[0] = kColour; d.DSVFormat = kDepth;
            d.DepthStencilState.DepthEnable = TRUE; d.DepthStencilState.DepthWriteMask = D3D12_DEPTH_WRITE_MASK_ALL;
            d.DepthStencilState.DepthFunc = D3D12_COMPARISON_FUNC_GREATER_EQUAL;
            b.BlendEnable = TRUE; b.SrcBlend = D3D12_BLEND_SRC_ALPHA; b.DestBlend = D3D12_BLEND_INV_SRC_ALPHA;
            b.SrcBlendAlpha = D3D12_BLEND_ONE; b.DestBlendAlpha = D3D12_BLEND_INV_SRC_ALPHA;
            if (kind == kSpLayerAdd) {
                // turbo cues: light added over the HUD in the layer (premultiplied: colour x alpha added, coverage kept, so the
                // composite adds it over the picture as well); no depth test (drawn last, over its own gauge and portrait)
                b.DestBlend = D3D12_BLEND_ONE; b.SrcBlendAlpha = D3D12_BLEND_ZERO; b.DestBlendAlpha = D3D12_BLEND_ONE;
                d.DepthStencilState.DepthEnable = FALSE; d.DepthStencilState.DepthWriteMask = D3D12_DEPTH_WRITE_MASK_ZERO;
            }
        }
        Com<ID3D12PipelineState> out;
        check(gdl::pso::create_graphics(device.get(), &d, GDL_PSO_SITE, reinterpret_cast<void**>(out.put())), "special pipeline");
        return out;
    }

    uint32_t pso_key(const PsoVariant& v) const {
        const bool exact = opt.exact565;
        const bool glow_override = v.glow_overlay && !exact;
        return ((exact || glow_override) ? 0u : (v.blend_src | v.blend_dst << 4)) | (v.depth_test ? 0x100u : 0) | (v.zwrite ? 0x200u : 0) |
               (v.a2c ? 0x400u : 0) | (v.cull ? 0x800u : 0) | ((v.no_motion && v.zwrite && !glow_override) ? 0x1000u : 0) |
               (v.rt_frame ? 0x2000u : 0) | (v.particle ? 0x4000u : 0) | (v.tess_mode == 1u ? 0x20000u : 0u) | (v.tess_mode == 2u ? 0x8000000u : 0u) |
               ((v.glow_overlay && v.rt_frame && v.zwrite) ? 0x40000u : 0u) |
               ((v.cutout_overlay && !v.glow_overlay && v.rt_frame && v.zwrite) ? 0x80000u : 0u) |
               (glow_override ? 0x100000u : 0u) | (v.fluid_draw << 21) | (v.slime_draw ? 0x800000u : 0u) | (static_cast<uint32_t>(v.solid_variant) << 25);
    }
    PsoVariant pso_current(const DrawState& st, bool a2c, bool cull, bool particle) const {
        PsoVariant v;
        v.blend_src = st.blend_src; v.blend_dst = st.blend_dst; v.depth_test = st.depth_test; v.zwrite = st.zwrite;
        v.a2c = a2c; v.cull = cull; v.particle = particle; v.no_motion = no_motion; v.rt_frame = rt_frame;
        v.glow_overlay = glow_overlay; v.cutout_overlay = cutout_overlay; v.slime_draw = slime_draw;
        v.tess_mode = tess_mode; v.solid_variant = solid_variant; v.fluid_draw = fluid_draw;
        return v;
    }
    ID3D12PipelineState* pso(const DrawState& st, bool a2c, bool cull, bool particle) {
        const PsoVariant v = pso_current(st, a2c, cull, particle);
        const uint32_t key = pso_key(v);
        if (key == last_pso_key && last_pso) return last_pso;     // runs of draws with one state: no map lookup
        auto it = psos.find(key);
        if (it != psos.end()) { last_pso_key = key; last_pso = it->second.get(); return last_pso; }
        if (gdl::pso::log_on() && gdl::pso::building().load() == 0)
            std::fprintf(stderr, "SCENE PSO late variant: blend %u/%u dt%d zw%d a2c%d cull%d part%d nomo%d rt%d tess%u glow%d cut%d slime%d fluid%u solid%u (key %08x)\n",
                         v.blend_src, v.blend_dst, v.depth_test, v.zwrite, v.a2c, v.cull, v.particle, v.no_motion, v.rt_frame, v.tess_mode, v.glow_overlay, v.cutout_overlay, v.slime_draw, v.fluid_draw, v.solid_variant, key);
        Com<ID3D12PipelineState> p = pso_build(v);
        ID3D12PipelineState* raw = p.get();
        psos.emplace(key, std::move(p));
        late_pso_note(v, key);
        last_pso_key = key; last_pso = raw;
        return raw;
    }
    uint32_t last_pso_key = 0;
    ID3D12PipelineState* last_pso = nullptr;        // render thread only; psos never erases, so the pointer stays valid
    // Builds the pipeline of one variant. Reads only members that are final once init() has compiled the shaders, so several
    // threads may call it at once (the driver's CreateGraphicsPipelineState is free-threaded on one device).
    Com<ID3D12PipelineState> pso_build(const PsoVariant& v) const {
        const bool exact = opt.exact565;
        const bool rt_frame = v.rt_frame, glow_overlay = v.glow_overlay, cutout_overlay = v.cutout_overlay;
        const uint8_t tess_mode = v.tess_mode, solid_variant = v.solid_variant;
        const uint32_t fluid_draw = v.fluid_draw;
        const bool no_motion = v.no_motion, slime_draw = v.slime_draw, particle = v.particle;
        DrawState st; st.blend_src = v.blend_src; st.blend_dst = v.blend_dst; st.depth_test = v.depth_test; st.zwrite = v.zwrite;
        const bool a2c = v.a2c, cull = v.cull;
        static const D3D12_INPUT_ELEMENT_DESC layout[] = {
            {"POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0},
            {"TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT, 0, 12, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0},
            {"TEXCOORD", 1, DXGI_FORMAT_R32G32_FLOAT, 0, 20, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0},
            {"NORMAL", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 28, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0},
            {"TEXCOORD", 2, DXGI_FORMAT_R32_FLOAT, 0, 40, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0},
            {"POSITION", 1, DXGI_FORMAT_R32G32B32_FLOAT, 1, 0, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0},   // VsIn::was
        };
        static const D3D12_BLEND src_map[8] = {D3D12_BLEND_ZERO, D3D12_BLEND_SRC_ALPHA, D3D12_BLEND_DEST_COLOR, D3D12_BLEND_ONE,
                                               D3D12_BLEND_ONE, D3D12_BLEND_INV_SRC_ALPHA, D3D12_BLEND_INV_DEST_COLOR, D3D12_BLEND_ONE};
        static const D3D12_BLEND dst_map[8] = {D3D12_BLEND_ZERO, D3D12_BLEND_SRC_ALPHA, D3D12_BLEND_SRC_COLOR, D3D12_BLEND_ZERO,
                                               D3D12_BLEND_ONE, D3D12_BLEND_INV_SRC_ALPHA, D3D12_BLEND_INV_SRC_COLOR, D3D12_BLEND_ZERO};
        D3D12_GRAPHICS_PIPELINE_STATE_DESC d{};
        d.pRootSignature = root.get();
        d.VS = {vs->GetBufferPointer(), vs->GetBufferSize()};
        if (particle && gs_particle) d.GS = {gs_particle->GetBufferPointer(), gs_particle->GetBufferSize()};
        ID3DBlob* pblob = rt_frame ? ps_rt.get() : ps.get();
        if (fluid_draw) { ID3DBlob* f = rt_frame ? ps_rt_fluid[fluid_draw].get() : ps_fluid[fluid_draw].get(); if (f) pblob = f; }
        if (slime_draw) { ID3DBlob* f = rt_frame ? ps_rt_slime.get() : ps_slime.get(); if (f) pblob = f; }   // scene_slime.inl
        if (solid_variant) {
            ID3DBlob* f = nullptr;
            if (fluid_draw) f = rt_frame ? ps_rt_fluid_solid[fluid_draw].get() : ps_fluid_solid[fluid_draw].get();
            else if (rt_frame) {
                if (solid_variant == 2) f = ps_rt_solid_world.get();
                else if (solid_variant == 3) f = ps_rt_solid_pom.get();
                else f = ps_rt_solid.get();
            } else f = ps_solid.get();
            if (f) pblob = f;
        }
        d.PS = {pblob->GetBufferPointer(), pblob->GetBufferSize()};
        if (tess_mode == 1u && hs_disp && ds_disp) {
            d.HS = {hs_disp->GetBufferPointer(), hs_disp->GetBufferSize()};
            d.DS = {ds_disp->GetBufferPointer(), ds_disp->GetBufferSize()};
        } else if (tess_mode == 2u && hs_pn && ds_pn) {
            d.HS = {hs_pn->GetBufferPointer(), hs_pn->GetBufferSize()};
            d.DS = {ds_pn->GetBufferPointer(), ds_pn->GetBufferSize()};
        }
        d.BlendState.IndependentBlendEnable = TRUE;
        d.BlendState.AlphaToCoverageEnable = a2c;
        D3D12_RENDER_TARGET_BLEND_DESC& b = d.BlendState.RenderTarget[0];
        b.BlendEnable = !exact && !(st.blend_src == 4 && st.blend_dst == 0);
        b.SrcBlend = src_map[st.blend_src & 7]; b.DestBlend = dst_map[st.blend_dst & 7]; b.BlendOp = D3D12_BLEND_OP_ADD;
        if (!exact && opt.blend_bias && st.blend_src == 1) b.SrcBlend = D3D12_BLEND_ONE;     // the shader premultiplies (blend bias, PS)
        b.SrcBlendAlpha = D3D12_BLEND_ONE; b.DestBlendAlpha = D3D12_BLEND_ZERO; b.BlendOpAlpha = D3D12_BLEND_OP_ADD;
        b.RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
        // motion vectors are written by depth-writing draws only (opaque surfaces own the vector), and never by particles
        d.BlendState.RenderTarget[1].RenderTargetWriteMask = (st.zwrite && !no_motion) ? D3D12_COLOR_WRITE_ENABLE_ALL : 0;
        // the G-buffer of the ray-traced lighting belongs to the same draws as the motion vector (opaque surfaces)
        d.BlendState.RenderTarget[2].RenderTargetWriteMask = d.BlendState.RenderTarget[1].RenderTargetWriteMask;
        d.BlendState.RenderTarget[3].RenderTargetWriteMask = d.BlendState.RenderTarget[1].RenderTargetWriteMask;
        d.BlendState.RenderTarget[4].RenderTargetWriteMask = d.BlendState.RenderTarget[1].RenderTargetWriteMask;
        if (glow_overlay && !exact) {
            // luminous glow card (F_GLOW_CARD, PS glow_card_light): premultiplied (ONE / INV_SRC_ALPHA, colour only). Alpha is
            // the card's solid art only (pole, sticks, logs); its light is added on top, never the arcade SRC_ALPHA /
            // INV_SRC_ALPHA that darkened the water behind the card as its beacon pulsed down. The surface behind keeps
            // its motion vector
            b.BlendEnable = TRUE; b.SrcBlend = D3D12_BLEND_ONE; b.DestBlend = D3D12_BLEND_INV_SRC_ALPHA; b.BlendOp = D3D12_BLEND_OP_ADD;
            b.SrcBlendAlpha = D3D12_BLEND_ZERO; b.DestBlendAlpha = D3D12_BLEND_ONE; b.BlendOpAlpha = D3D12_BLEND_OP_ADD;
            b.RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_RED | D3D12_COLOR_WRITE_ENABLE_GREEN | D3D12_COLOR_WRITE_ENABLE_BLUE;
            d.BlendState.RenderTarget[1].RenderTargetWriteMask = 0;
        }
        if (cutout_overlay && !glow_overlay && rt_frame && st.zwrite) {
            // alpha-blended cut-out card (forest trees of the realm-select hub: blend 1/5, z write, no alpha test). Without this
            // the depth-writing card claimed the ray-tracing G-buffer over its whole quad and the composite relit the
            // transparent texels as a dark green panel behind every tree. Opaque texels own the G-buffer as the card's own
            // lit surface; the holes keep the surface behind. The card keeps its motion vector (it writes depth there too).
            for (int k = 2; k <= 4; ++k) {
                D3D12_RENDER_TARGET_BLEND_DESC& g = d.BlendState.RenderTarget[k];
                g.BlendEnable = TRUE; g.SrcBlend = D3D12_BLEND_SRC_ALPHA; g.DestBlend = D3D12_BLEND_INV_SRC_ALPHA; g.BlendOp = D3D12_BLEND_OP_ADD;
                g.SrcBlendAlpha = D3D12_BLEND_ZERO; g.DestBlendAlpha = D3D12_BLEND_ONE; g.BlendOpAlpha = D3D12_BLEND_OP_ADD;
                g.RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_RED | D3D12_COLOR_WRITE_ENABLE_GREEN | D3D12_COLOR_WRITE_ENABLE_BLUE;
            }
        }
        if (glow_overlay && rt_frame && st.zwrite) {
            // luminous glow card (F_GLOW_CARD): an alpha-tested G-buffer. Where the texel is at least half opaque (the lamp
            // head, its glow core) the card owns the G-buffer as self-lit art; elsewhere the surface seen through it keeps
            // everything. PSRT puts 0 / 1 in the alpha of the three targets (a blend factor only, never written); the
            // surface behind keeps its motion vector.
            d.BlendState.RenderTarget[1].RenderTargetWriteMask = 0;
            for (int k = 2; k <= 4; ++k) {
                D3D12_RENDER_TARGET_BLEND_DESC& g = d.BlendState.RenderTarget[k];
                g.BlendEnable = TRUE; g.SrcBlend = D3D12_BLEND_SRC_ALPHA; g.DestBlend = D3D12_BLEND_INV_SRC_ALPHA; g.BlendOp = D3D12_BLEND_OP_ADD;
                g.SrcBlendAlpha = D3D12_BLEND_ZERO; g.DestBlendAlpha = D3D12_BLEND_ONE; g.BlendOpAlpha = D3D12_BLEND_OP_ADD;
                g.RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_RED | D3D12_COLOR_WRITE_ENABLE_GREEN | D3D12_COLOR_WRITE_ENABLE_BLUE;
            }
        }
        d.SampleMask = ~0u;
        d.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
        d.RasterizerState.CullMode = cull ? D3D12_CULL_MODE_BACK : D3D12_CULL_MODE_NONE;
        d.RasterizerState.DepthClipEnable = TRUE;
        d.RasterizerState.FrontCounterClockwise = TRUE;   // front = counter-clockwise as seen on screen (Voodoo sign rule folded into the index order)
        d.RasterizerState.MultisampleEnable = opt.msaa > 1;
        d.DepthStencilState.DepthEnable = st.depth_test || st.zwrite;
        // a glow card never writes depth: its quad would z-fail the alpha-sorted water drawn behind it (water holes around lanterns)
        d.DepthStencilState.DepthWriteMask = (st.zwrite && !(glow_overlay && !exact)) ? D3D12_DEPTH_WRITE_MASK_ALL : D3D12_DEPTH_WRITE_MASK_ZERO;
        d.DepthStencilState.DepthFunc = st.depth_test ? D3D12_COMPARISON_FUNC_GREATER_EQUAL : D3D12_COMPARISON_FUNC_ALWAYS;   // reverse-Z
        d.InputLayout = {layout, static_cast<UINT>(std::size(layout))};
        d.PrimitiveTopologyType = ((tess_mode == 1u && hs_disp) || (tess_mode == 2u && hs_pn)) ? D3D12_PRIMITIVE_TOPOLOGY_TYPE_PATCH : D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
        d.NumRenderTargets = 2; d.RTVFormats[0] = kColour; d.RTVFormats[1] = kMotion; d.DSVFormat = kDepth;
        if (rt_frame) {
            d.NumRenderTargets = 5;
            d.RTVFormats[2] = DXGI_FORMAT_R16G16B16A16_FLOAT;
            d.RTVFormats[3] = kColour;
            d.RTVFormats[4] = kColour;
        }
        d.SampleDesc.Count = opt.msaa;
        Com<ID3D12PipelineState> p;
        check(gdl::pso::create_graphics(device.get(), &d, GDL_PSO_SITE, reinterpret_cast<void**>(p.put())), "scene pipeline");
        return p;
    }
