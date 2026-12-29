    // ======== Options extras (agent options_extras, 2026-11-26): undo, profiles, accessibility, quality detection ========
    // Included inside PcMenu::Impl (runtime/pc_menu.cpp). Everything here is called from a few marked lines of pc_menu.cpp:
    // general_page (profile and accessibility sections), enhancements_page (Detect best settings), draw (tab tools rows,
    // high-contrast palette, dialogs, detection tick), footer (Revert tab / Revert all prompts).

    // ---- Undo: Revert tab and Reset entire tab (pc_menu_copy_tab decides which options belong to a tab).
    bool tab_changed(int tab)const{return pc_menu_tab_differs(transaction.draft(),transaction.saved(),tab);}
    // Changes outside the current tab (other tabs, or options of no tab such as a profile switch's renderer keys).
    bool changes_elsewhere()const{
        PcSettings rest=transaction.draft();pc_menu_copy_tab(rest,transaction.saved(),page);
        return rest!=transaction.saved();
    }
    void revert_tab(){
        if(!pc_menu_copy_tab(transaction.draft(),transaction.saved(),page))return;
        transaction.clear_message();error.clear();
        if(page==1)rt_for_fog=false;
        set_feedback(std::string(tab_names[page])+" changes reverted");
    }
    // Ctrl+Z / View: the current tab when it has changes, otherwise everything.
    void revert_smart(){if(tab_changed(page))revert_tab();else revert_all();}
    void restore_tab_defaults(){
        PcSettings defaults;defaults.unknown_keys=transaction.draft().unknown_keys;
        if(!pc_menu_copy_tab(transaction.draft(),defaults,page))return;
        transaction.clear_message();error.clear();
        if(page==1)rt_for_fog=false;
        set_feedback(std::string(tab_names[page])+" options set to their defaults; Apply to save, Revert tab to undo");
    }
    // The last rows of every tab that has options.
    void tab_tools_rows(){
        PcSettings probe;
        if(!pc_menu_copy_tab(probe,probe,page))return;
        const bool at_defaults=!pc_menu_tab_differs(transaction.draft(),PcSettings{},page);
        if(at_defaults)return;
        section("This Tab");
        row("Restore defaults","Reset all sections in this tab. Revert tab undoes this before saving.",[&](float width){
            if(ui::button("Reset entire tab",ui::Kind::Secondary,width)){
                restore_tab_defaults();
                focus_content=true;
            }
        });
    }

    // ---- High-contrast menu text (settings menu_high_contrast): brighter text, labels and gold, a darker backdrop.
    static const ui::Palette &contrast_palette(){
        static const ui::Palette p=[]{
            ui::Palette c=theme::palette();
            c.text=IM_COL32(255,252,244,255);c.secondary=IM_COL32(236,226,206,255);c.tertiary=IM_COL32(214,204,186,255);
            c.accent=IM_COL32(255,212,104,255);c.primary_text=IM_COL32(255,255,255,255);
            c.separator=IM_COL32(200,170,110,200);
            return c;
        }();
        return p;
    }
    bool high_contrast()const{return transaction.draft().menu_high_contrast;}

    // ---- Accessibility section (General tab, under Interface).
    void accessibility_rows(){
        auto &s=transaction.draft();
        section("Accessibility");
        setting_row("colour_assist","Colour-blind assist","Adjust colours to help tell players apart.",[&](float width){
            static const std::vector<const char*> values={"off","protanopia","deuteranopia","tritanopia"};
            static const std::vector<std::string> names={"Off","Protanopia (red-weak)","Deuteranopia (green-weak)","Tritanopia (blue-weak)"};
            choice("##colour_assist",values,names,s.colour_assist,width);
            note_highlight("##colour_assist","colour_assist",[&](PcSettings &c,int i){c.colour_assist=values[size_t(i)];});
        });
        setting_row("hud_opacity","HUD opacity","Fade the in-game HUD while keeping menus fully visible.",[&](float width){
            int percent=int(s.hud_opacity);
            field(width,[&]{if(ImGui::SliderInt("##hud_opacity",&percent,40,100,"%d%%",ImGuiSliderFlags_AlwaysClamp))s.hud_opacity=unsigned(percent);});
        });
        setting_row("menu_high_contrast","High-contrast menu text","Brighter text and labels and a darker backdrop in these menus.",[&](float){
            if(ui::toggle("##menu_high_contrast",s.menu_high_contrast))s.menu_high_contrast=!s.menu_high_contrast;
        });
    }

    // ---- Profiles (General tab, System section): named settings files beside the settings file (runtime/settings_profiles.h).
    enum class ProfileDialog { None,Save,Rename };
    ProfileDialog profile_dialog=ProfileDialog::None;bool open_profile_popup=false;
    std::vector<SettingsProfile> profiles;bool profiles_listed=false;
    std::string profile_target;              // the profile Rename / Delete act on
    std::array<char,40> profile_name{};      // the dialog's text field
    std::string profile_dialog_error;bool profile_replace_armed=false;
    double profile_delete_armed=-10;std::string profile_delete_name;
    // Built once per settings file (the constructor resolves the absolute folder): the Profiles rows ask every drawn frame.
    mutable std::string profile_store_for;mutable ProfileStore profile_store_cache{std::string()};
    ProfileStore profile_store()const{
        const std::string &file=host_info().settings_file;
        if(file!=profile_store_for){profile_store_cache=ProfileStore(file);profile_store_for=file;}
        return profile_store_cache;
    }
    std::vector<std::pair<std::string,PcSettings>> profile_cache;
    void refresh_profiles(){
        profiles=profile_store().list();profiles_listed=true;
        profile_cache.clear();
        const auto store=profile_store();
        for(const auto &p:profiles){
            if(!p.error.empty())continue;
            try{profile_cache.emplace_back(p.name,store.load(p.name));}catch(const std::exception&){}
        }
        if(!profile_target.empty()&&std::none_of(profiles.begin(),profiles.end(),[&](const SettingsProfile &p){return p.name==profile_target;}))profile_target.clear();
    }
    // The profile whose options the draft holds now (empty: none).
    std::string matching_profile(){
        for(const auto &[name,saved]:profile_cache)
            if(ProfileStore::same(transaction.draft(),saved))return name;
        return {};
    }
    std::string matched_profile;double matched_at=-10;
    void switch_profile(const std::string &name){
        try{
            PcSettings next=profile_store().load(name);
            next.unknown_keys=transaction.draft().unknown_keys;
            transaction.draft()=next;profile_target=name;rt_for_fog=false;
            feedback.clear();error.clear();
            const auto result=apply_and_save();
            if(result!=SettingsTransaction::Result::Failed)set_feedback(result==SettingsTransaction::Result::Confirm?"Profile "+name+": keep the display settings?":"Switched to profile "+name);
            matched_at=-10;
        }catch(const std::exception &e){error="Profile "+name+" could not be loaded: "+e.what();}
    }
    void open_profile_dialog(ProfileDialog kind){
        profile_dialog=kind;open_profile_popup=true;profile_dialog_error.clear();profile_replace_armed=false;
        std::string initial;
        if(kind==ProfileDialog::Rename)initial=profile_target;
        else for(int n=1;n<100&&initial.empty();++n){
            const std::string candidate=n==1?std::string("Couch TV"):n==2?std::string("Desk"):"Profile "+std::to_string(n-2);
            if(std::none_of(profiles.begin(),profiles.end(),[&](const SettingsProfile &p){return ProfileStore::slug(p.name)==ProfileStore::slug(candidate);}))initial=candidate;
        }
        profile_name.fill(0);std::snprintf(profile_name.data(),33,"%s",initial.c_str());   // 33 = the field's limit below
    }
    void profile_rows(){
        const auto store=profile_store();
        if(!store.available())return;   // no settings file in this session: no section at all
        section("Profiles");
        if(!profiles_listed)refresh_profiles();
        if(ImGui::GetTime()-matched_at>1.0){matched_profile=matching_profile();matched_at=ImGui::GetTime();}
        if(profile_target.empty()&&!matched_profile.empty())profile_target=matched_profile;
        row("Profile","Load and save all settings immediately, including bindings. Confirm display changes.",[&](float width){
            std::vector<std::string> names;std::vector<int> map;
            int index=-1;
            for(size_t i=0;i<profiles.size();++i){
                names.push_back(profiles[i].name+(profiles[i].error.empty()?std::string():std::string("  (unreadable)")));map.push_back(int(i));
                if(profiles[i].name==matched_profile)index=int(names.size()-1);
            }
            if(names.empty()){ui::button("No profiles yet",ui::Kind::Ghost,width,false);return;}
            const int before=index;
            if(ui::dropdown("##profile",names,index,width,"Current settings (no profile)")&&index!=before&&index>=0){
                const auto &p=profiles[size_t(map[size_t(index)])];
                if(!p.error.empty())error="Profile "+p.name+" cannot be used: "+p.error;
                else switch_profile(p.name);
            }
        });
        row("Save as profile","Save your current settings and bindings under a new name.",[&](float width){
            if(ui::button("Save current as profile...",ui::Kind::Secondary,width))open_profile_dialog(ProfileDialog::Save);
        });
        if(!profile_target.empty()){
            const std::string help="Renames or deletes the profile "+profile_target+". Deleting removes its file; your current settings stay.";
            row("Manage profile",help.c_str(),[&](float width){
                const float half=std::max(40.0f,(width-8.0f)*0.5f);
                if(ui::button(("Rename "+profile_target).c_str(),ui::Kind::Secondary,half))open_profile_dialog(ProfileDialog::Rename);
                ImGui::SameLine(0,ui::px(8));
                // Armed for this profile only: switching the target within 5 s must not carry the second press over.
                const bool armed=ImGui::GetTime()-profile_delete_armed<5.0&&profile_delete_name==profile_target;
                if(ui::button(armed?"Press again to delete":"Delete",armed?ui::Kind::Primary:ui::Kind::Ghost,width-half-8.0f)){
                    if(!armed){profile_delete_armed=ImGui::GetTime();profile_delete_name=profile_target;}
                    else{
                        profile_delete_armed=-10;
                        try{profile_store().remove(profile_target);set_feedback("Profile "+profile_target+" deleted");profile_target.clear();}
                        catch(const std::exception &e){error=e.what();}
                        refresh_profiles();matched_at=-10;
                    }
                }
            });
        }
    }
    void profile_popup(){
        if(open_profile_popup){ImGui::OpenPopup("Profile##gdl");open_profile_popup=false;}
        const auto screen=ImGui::GetIO().DisplaySize;
        ImGui::SetNextWindowPos(ImVec2(screen.x*0.5f,screen.y*0.5f),ImGuiCond_Always,ImVec2(0.5f,0.5f));
        ImGui::SetNextWindowSize(ImVec2(std::min(ui::px(460),screen.x-ui::px(24)),0));
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding,ImVec2(ui::px(22),ui::px(20)));
        if(ImGui::BeginPopupModal("Profile##gdl",nullptr,ImGuiWindowFlags_NoTitleBar|ImGuiWindowFlags_NoSavedSettings|ImGuiWindowFlags_NoMove)){
            ImGuiWindow *w=ImGui::GetCurrentWindow();
            gdl::ui_layout::region("modal",ImRect(w->Pos,w->Pos+w->Size));
            if(profile_dialog==ProfileDialog::None)ImGui::CloseCurrentPopup();
            const bool rename=profile_dialog==ProfileDialog::Rename;
            ui::text(rename?"Rename profile":"Save as profile",ui::Font::Semibold,ui::size::kLead,ui::palette().text);ui::gap(10);
            words(rename?"New name for "+profile_target+".":std::string("A name for these settings, for example the room or screen they are for."),ui::palette().secondary,ui::size::kDetail);
            ui::gap(10);
            const float bw=available_width();
            field(bw,[&]{
                if(ImGui::IsWindowAppearing())ImGui::SetKeyboardFocusHere();
                if(ImGui::InputText("##profile_name",profile_name.data(),33)){profile_replace_armed=false;profile_dialog_error.clear();}
            });
            ui::gap(8);
            // Names to pick with a controller (no typing needed).
            const char *suggestions[]={"Couch TV","Desk","Handheld","Streaming"};
            const float chip=std::max(40.0f,(bw-24.0f)/4.0f);
            for(int i=0;i<4;++i){
                if(i)ImGui::SameLine(0,ui::px(8));
                if(ui::button(suggestions[i],ui::Kind::Ghost,chip,true,30.0f)){profile_name.fill(0);std::snprintf(profile_name.data(),profile_name.size(),"%s",suggestions[i]);profile_replace_armed=false;profile_dialog_error.clear();}
            }
            if(!profile_dialog_error.empty()){ui::gap(8);words(profile_dialog_error,ui::palette().danger,ui::size::kDetail);}
            ui::gap(14);
            const std::string name=profile_name.data();
            if(ui::button(profile_replace_armed?"Replace":rename?"Rename":"Save",ui::Kind::Primary,bw)){
                try{
                    const auto store=profile_store();
                    const std::string clean=ProfileStore::clean_name(name);
                    const bool clash=store.exists(clean)&&!(rename&&ProfileStore::slug(clean)==ProfileStore::slug(profile_target));
                    if(clash&&rename)throw std::runtime_error("a profile named "+clean+" exists already");
                    if(clash&&!profile_replace_armed){profile_replace_armed=true;profile_dialog_error="A profile named "+clean+" exists already. Press Replace to overwrite it.";}
                    else{
                        if(rename){store.rename(profile_target,clean);set_feedback("Profile renamed to "+clean);}
                        else{store.save(clean,transaction.draft(),clash);set_feedback("Saved as profile "+clean);}
                        profile_target=clean;profile_dialog=ProfileDialog::None;refresh_profiles();matched_at=-10;
                        ImGui::CloseCurrentPopup();
                    }
                }catch(const std::exception &e){profile_dialog_error=e.what();profile_replace_armed=false;}
            }
            ui::gap(8);
            if(ui::button("Cancel",ui::Kind::Ghost,bw)||ImGui::IsKeyPressed(ImGuiKey_GamepadFaceRight,false)){profile_dialog=ProfileDialog::None;ImGui::CloseCurrentPopup();}
            ImGui::EndPopup();
        }
        ImGui::PopStyleVar();
    }

    // ---- Detect best settings (Enhancements tab): the first-start detection (runtime/quality_detect.h) on the paused game.
    std::unique_ptr<QualityRun> quality_run;
    std::string quality_note;
    QualityEnvironment quality_environment(){
        QualityEnvironment env;
        env.refresh_hz=perf_valid?perf.refresh_hz:0;env.gpu_name=perf_valid?perf.gpu_name:std::string();
        env.output_width=perf_valid?perf.output_width:0;env.output_height=perf_valid?perf.output_height:0;
        env.ray_tracing=pc_menu_ray_tracing_status().available;
        env.native_aa=best_native_aa();
        for(const char *mode:{"dlss_quality","fsr_quality","xess_quality"})if(technique(mode).available){env.upscaler=mode;break;}
        quality_test_environment(env);
        return env;
    }
    void start_quality_run(){
        if(!can_preview()||quality_run)return;
        perf_at=-10;read_performance();
        const bool test=quality_test_measurement(0)>=0;
        quality_run=std::make_unique<QualityRun>(transaction.saved(),quality_environment(),test?0.05:2.5,test?0.05:2.0);
        quality_note.clear();
    }
    // Diagnostics for headless pictures (gdl_options_extras_capture): GDL_MENU_TEST_DRAFT=FILE edits the draft to that
    // file's settings once the menu is open (unsaved changes), GDL_MENU_TEST_DIALOG=save|rename opens the profile dialog,
    // GDL_MENU_TEST_DETECT=1 presses Detect best settings (with GDL_QUALITY_TEST_MS for the measurements).
    bool test_hooks_done=false;
    void test_hooks(){
        if(test_hooks_done||open_frames<2)return;
        test_hooks_done=true;
        if(const char *file=test_env("GDL_MENU_TEST_DRAFT")){
            try{PcSettings d=PcSettings::load(file);d.unknown_keys=transaction.draft().unknown_keys;transaction.draft()=d;}
            catch(const std::exception &e){std::cout<<"GDL_MENU_TEST_DRAFT: "<<e.what()<<std::endl;}
        }
        if(const char *dialog=test_env("GDL_MENU_TEST_DIALOG")){
            if(!profiles_listed)refresh_profiles();
            if(std::string(dialog)=="rename"&&!profiles.empty()){profile_target=profiles.front().name;open_profile_dialog(ProfileDialog::Rename);}
            else if(std::string(dialog)=="save")open_profile_dialog(ProfileDialog::Save);
        }
        if(test_env("GDL_MENU_TEST_DETECT"))start_quality_run();
    }
    void quality_tick(){
        test_hooks();
        if(!quality_run)return;
        if(!can_preview()){quality_run.reset();end_preview();set_feedback("Detection stopped: the live preview is not available");return;}
        double ms=0;
        if(host.performance){try{const auto p=host.performance();ms=p.scene_gpu_ms;}catch(const std::exception&){}}
        if(const char *spec=test_env("GDL_MENU_TEST_PERF")){(void)spec;ms=perf.scene_gpu_ms;}
        const double forced=quality_test_measurement(size_t(std::max(0,quality_run->shown_index())));
        if(forced>=0)ms=forced;
        PcSettings show;
        if(quality_run->tick(ImGui::GetTime(),ms,show)){
            if(!quality_run->done()){
                // the whole candidate (with its upscaler) on the paused game; the readout's "measured now" follows it
                try{if(host.preview)host.preview(show);previewed=show;preview_sent_at=ImGui::GetTime();}
                catch(const std::exception &e){preview_failed=true;error=std::string("Live preview stopped: ")+e.what();quality_run.reset();return;}
            }else{
                const QualityResult r=quality_run->result();
                quality_run.reset();
                auto &d=transaction.draft();
                if(r.settings.scene_source)leave_arcade_original(d,transaction.saved());
                rt_for_fog=false;
                copy_preview_fields(d,r.settings);d.aa_mode=r.aa_mode;d.scene_source=r.settings.scene_source;
                d.interpolation=r.settings.interpolation;
                quality_note=r.title+" "+r.detail+". Apply to keep it; Revert tab undoes it.";
                set_feedback(r.title);
                previewed=show;   // update_preview sends the draft's preview next
            }
        }
    }
    void quality_rows(){
        const bool can=can_preview();
        if(!can&&!quality_run&&quality_note.empty())return;
        const std::string label=quality_run?"Measuring "+std::to_string(quality_run->step())+" of "+std::to_string(quality_run->steps())+"...":std::string("Detect best settings");
        row("Detect best settings",can?"Test the paused scene and suggest a preset for your display. Apply to keep it.":
            "Open the options from the game (with the native 3D renderer) to measure this PC.",[&](float width){
            if(ui::button(label.c_str(),quality_run?ui::Kind::Primary:ui::Kind::Secondary,width,can&&!quality_run))start_quality_run();
        });
        if(!quality_note.empty()&&!quality_run)note(quality_note,ui::palette().secondary);
    }
