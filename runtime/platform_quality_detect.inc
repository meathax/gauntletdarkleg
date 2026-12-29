    // ======== First-start quality detection (agent options_extras, 2026-11-26; runtime/quality_detect.h) ========
    // Included inside Platform::Impl (runtime/platform.cpp). main.cpp asks for it on a player's first game start (no saved
    // enhancement choice: settings quality_source=default; never in headless, scripted or diagnostic runs) or with
    // --autodetect-quality. Once the scene renderer draws the attract sequence, each candidate is shown through the menu's
    // preview path (preview_settings: renderer options only; the game, its inputs and its state are not touched), its GPU
    // time per frame measured at the window's resolution, and the result applied and saved through the menu (quality_source
    // = detected) with a plaque saying what was chosen. Opening the options or a host screen stops it (nothing saved; it
    // runs again at the next start).
    std::unique_ptr<QualityRun> autodetect;
    bool autodetect_requested=false;size_t autodetect_logged=0;
    std::chrono::steady_clock::time_point autodetect_since{};
    quality_toast::Content quality_plaque;
    uint64_t quality_plaque_until=0,quality_plaque_from=0;
    bool quality_plaque_active()const{return quality_plaque_until&&SDL_GetTicks()<quality_plaque_until+400;}
    void start_quality_autodetect(){
#ifndef _WIN32
        // Nothing to measure or choose without the Direct3D 12 scene renderer: before, this waited 90 s for a 3D frame
        // time at every start and saved nothing.
        std::cout<<"Quality detection: not run (this build has no Direct3D 12 scene renderer)"<<std::endl;
        return;
#endif
        autodetect_requested=true;autodetect_since=std::chrono::steady_clock::now();
        std::cout<<"Quality detection: waiting for the 3D scene of the attract sequence"<<std::endl;
    }
    QualityEnvironment autodetect_environment(){
        QualityEnvironment env;
#ifdef _WIN32
        if(presenter){const auto d=presenter->display();env.refresh_hz=d.refresh_hz;env.gpu_name=d.adapter;}
#endif
        if(env.refresh_hz<=0)if(const SDL_DisplayMode *mode=SDL_GetCurrentDisplayMode(SDL_GetDisplayForWindow(window)))env.refresh_hz=mode->refresh_rate;
        {uint32_t ow=0,oh=0;window_pixels(ow,oh,settings.window_mode=="borderless");env.output_width=int(ow);env.output_height=int(oh);}
        env.ray_tracing=pc_menu_ray_tracing_status().available;
        // Cap the probe ceiling by classified GPU tier so Low/Mid GPUs never stall compiling/running High/RT shaders.
#ifdef _WIN32
        {
            std::string hw_name;uint32_t vendor_id=0,device_id=0;uint64_t vram_mb=0,shared_mb=0;
            bool is_uma=false,is_sw=false,dxr=false;
#ifndef _MSC_VER
            const bool have_hw=gdl::gpu::query_hardware_info_raw&&
                gdl::gpu::query_hardware_info_raw(hw_name,vendor_id,device_id,vram_mb,shared_mb,is_uma,is_sw,dxr);
#else
            const bool have_hw=gdl::gpu::query_hardware_info_raw(hw_name,vendor_id,device_id,vram_mb,shared_mb,is_uma,is_sw,dxr);
#endif
            if(have_hw){
                if(env.gpu_name.empty())env.gpu_name=hw_name;
                const GpuTier tier=classify_gpu_tier(vendor_id,device_id,hw_name,vram_mb,is_uma,is_sw,dxr);
                if(tier==GpuTier::Low){env.max_level=1;env.allow_rt_probe=false;}
                else if(tier==GpuTier::Mid){env.max_level=2;env.allow_rt_probe=false;}
                else{env.max_level=3;env.allow_rt_probe=true;}
            }
        }
#endif
        // what this graphics card can run, not only which vendor files are installed
        for(const char *mode:{"dlaa","fsr_native","xess_native"})if(hardware_technique_status(mode).available){env.native_aa=mode;break;}
        for(const char *mode:{"dlss_quality","fsr_quality","xess_quality"})if(hardware_technique_status(mode).available){env.upscaler=mode;break;}
        quality_test_environment(env);
        return env;
    }
    void stop_autodetect(const char *why){
        if(autodetect){
#ifdef _WIN32
            preview_settings(settings);
#endif
            autodetect.reset();
        }
        autodetect_requested=false;quality_plaque_until=0;
        std::cout<<"Quality detection: stopped ("<<why<<"); nothing saved, it runs again at the next start"<<std::endl;
    }
    void autodetect_tick(){
        if(!autodetect_requested)return;
        if((menu&&menu->is_open())||screen){stop_autodetect("the options or a host screen were opened");return;}
        // Belt and braces (toggle_stock_view already stops a run): the result is built on `settings`, which is the
        // stock picture while the stock arcade view is on, and would be saved as the player's settings.
        if(stock_view){stop_autodetect("the stock arcade view is on");return;}
        const bool test=quality_test_measurement(0)>=0;
        // GPU times of an unfocused or minimised window are skewed: measure again from the start of the step once it is back
        if(!test&&(!focused||(SDL_GetWindowFlags(window)&SDL_WINDOW_MINIMIZED))){
            if(autodetect)autodetect->restart_phase(std::chrono::duration<double>(std::chrono::steady_clock::now()-autodetect_since).count());
            else autodetect_since=std::chrono::steady_clock::now();
            return;
        }
        const double t=std::chrono::duration<double>(std::chrono::steady_clock::now()-autodetect_since).count();
        double ms=0;
#ifdef _WIN32
        if(gpu::scene_source_frame_stats)gpu::scene_source_frame_stats(&ms,nullptr,nullptr);
#endif
        if(!autodetect){
            // a few seconds of the attract sequence first (the scene renderer warms up); give up after 90 s without a 3D scene
            if(test?t<0.3:(t<4.0||ms<=0)){if(t>90)stop_autodetect("no 3D scene was drawn");return;}
            const auto env=autodetect_environment();
            autodetect=std::make_unique<QualityRun>(settings,env,test?0.05:2.5,test?0.05:2.0);
            autodetect_since=std::chrono::steady_clock::now();
            quality_plaque={"Finding the best settings","Measuring this PC for a few seconds","The picture may change while it measures",0.0f};
            quality_plaque_from=SDL_GetTicks();quality_plaque_until=~0ull>>1;
            std::cout<<"Quality detection: "<<autodetect->steps()<<" candidates, display "<<env.refresh_hz<<" Hz, ray tracing "<<(env.ray_tracing?"yes":"no")
                     <<", native AA "<<(env.native_aa.empty()?"none":env.native_aa)<<", upscaler "<<(env.upscaler.empty()?"none":env.upscaler)<<std::endl;
            return;
        }
        if(const double forced=quality_test_measurement(size_t(std::max(0,autodetect->shown_index())));forced>=0)ms=forced;
        const double now=std::chrono::duration<double>(std::chrono::steady_clock::now()-autodetect_since).count();
        PcSettings show;
        if(!autodetect->tick(now,ms,show))return;
        const auto &tried=autodetect->probe().candidates();
        for(;autodetect_logged<tried.size()&&tried[autodetect_logged].measured_ms>=0;++autodetect_logged){
            const auto &c=tried[autodetect_logged];
            std::cout<<"Quality detection: "<<quality_level_name(c.level)<<" with aa_mode="<<c.aa_mode<<": "
                     <<(c.measured_ms>0?std::to_string(c.measured_ms)+" ms per frame":std::string("skipped"))<<std::endl;
        }
        if(!autodetect->done()){
            quality_plaque.progress=float(autodetect->step()-1)/float(std::max(1,autodetect->steps()));
#ifdef _WIN32
            preview_settings(show);
#endif
            return;
        }
        const QualityResult r=autodetect->result();
        autodetect.reset();autodetect_requested=false;
        PcSettings next=settings;
        if(r.settings.scene_source)leave_arcade_original(next,settings);
        next=pc_menu_preview_settings(next,r.settings);
        next.aa_mode=r.aa_mode;next.scene_source=r.settings.scene_source;
        next.interpolation=r.settings.interpolation;next.internal_scale=r.settings.internal_scale;
        next.quality_source="detected";
        std::string failure;
        const bool saved=menu&&menu->apply_and_save(next,failure);
        if(!saved){
            // no saving in this session (headless without --settings): show it for this run only
            try{apply(next);}catch(const std::exception &e){failure+=std::string(failure.empty()?"":"; ")+e.what();}
        }
        std::cout<<"Quality detection: "<<r.title<<" "<<r.detail<<" ("<<(r.measured_ms>0?std::to_string(r.measured_ms)+" ms":std::string("nothing fitted"))
                 <<" per frame, budget "<<r.budget_ms<<" ms at "<<r.target_fps<<" FPS); "<<(saved?"saved":"not saved: "+failure)<<std::endl;
        quality_plaque={r.title,r.detail,"Change it any time in Options",-1.0f};
        quality_plaque_from=SDL_GetTicks();quality_plaque_until=quality_plaque_from+7000;
    }
    void draw_quality_plaque(){
        if(!quality_plaque_active())return;
        const uint64_t now=SDL_GetTicks();
        float alpha=std::min(1.0f,float(now-quality_plaque_from)/250.0f);
        if(now>quality_plaque_until)alpha=std::max(0.0f,1.0f-float(now-quality_plaque_until)/400.0f);
        quality_toast::draw(ImGui::GetForegroundDrawList(),ImGui::GetIO().DisplaySize,settings.ui_scale,quality_plaque,alpha);
    }
