#ifndef GDL_PC_MENU_H
#define GDL_PC_MENU_H

#include "settings.h"
#include <array>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

union SDL_Event;
namespace gdl {
struct MenuGamepad {
    std::string id,name;
    uint32_t instance_id=0;
    int assigned_player=-1;
};
struct MenuInputSnapshot {
    uint32_t buttons=0;
    int16_t x=0,y=0;
    bool connected=false;
};
// What the display can do, when the platform layer can tell. Optional: without
// it the menu offers its fixed lists.
struct MenuDisplayMode { int width=0,height=0;float refresh_hz=0; };
struct MenuDisplayCapabilities {
    bool hdr=false,vrr=false;
    bool hdr_known=false; // only hide HDR on a confirmed SDR display
    std::vector<MenuDisplayMode> modes; // exclusive-fullscreen modes of the window's display
};
// Facts about this session for the About and Saves pages. The host sets them
// once before it creates the window; plain text, no renderer or platform access.
struct PcMenuHostInfo {
    std::string build,executable,settings_file,save_folder;
    std::string disk_image,disk_status,rom_archive,rom_status,licences_file,renderer;
    bool game_session=false; // false in the settings-only window
    // File names in runtime_dlls/ beside the executable (vendor upscaler DLLs).
    std::vector<std::string> runtime_dlls;
    // The scene source can be started from the settings (runtime/gpu provides
    // start_scene_source), or GDL_SCENE_SOURCE was already set at the start.
    bool scene_source_switchable=false,scene_source_from_environment=false;
    // Whether this build has the Direct3D 12 pipeline (GPU arcade renderer, scene renderer, presenter stages). The Linux
    // and macOS players do not: they draw with the arcade's software renderer through SDL, so everything that needs the
    // pipeline (the 3D enhancements, upscalers, HDR, widescreen, CRT filter, split-screen views) is hidden.
    // Tests set it either way.
#ifdef _WIN32
    bool gpu_pipeline=true;
#else
    bool gpu_pipeline=false;
#endif
};
// The reason an option cannot work in this build ("" when it can): see PcMenuHostInfo::gpu_pipeline.
std::string pc_menu_platform_block(const char *key);
// The Frame rate row's choices (settings render_cap, gdl::kRenderCaps), in menu order.
std::vector<std::string> pc_menu_frame_rate_names();
// Whether a technique can run: an aa_mode or frame_generation value, "reflex" or
// "ray_tracing". Reason in plain words when not.
struct MenuTechniqueStatus { bool available=true;std::string reason; };
// Whether this graphics card can trace rays (DXR 1.1, shader model 6.6, resource binding tier 3). The
// scene renderer knows once it has a device (gdl::rt::device_supported); the host reports it here and the
// menu reports the reason without locking out a manual choice. Thread-safe.
void set_pc_menu_ray_tracing(bool supported,const std::string &reason);
// Whether this graphics card can trace rays: available is false only after the host reported it can not.
MenuTechniqueStatus pc_menu_ray_tracing_status();
// Whether an online or LAN session is running (the Cheats tab then says its cheats are paused). Thread-safe.
void set_pc_menu_multiplayer(bool active);
bool pc_menu_multiplayer();
// The controller shortcut for the menu: true for the button-down event that
// makes both stick clicks (L3 and R3) held on one controller, in either order.
// F1 (and Guide where Windows leaves it to the game) do the same.
bool is_menu_chord(const SDL_Event &event);
void set_pc_menu_host_info(PcMenuHostInfo info);
// Button prompt style forced by the settings (glyph_style): xbox, playstation, nintendo; anything
// else follows the controller used last. prompt_style_override: -1 automatic, 0 Xbox, 1 PlayStation, 2 Nintendo.
void set_prompt_style(const std::string &style);
int prompt_style_override();
const PcMenuHostInfo &pc_menu_host_info();
// The menu's own judgement when no technique_status callback is given.
MenuTechniqueStatus pc_menu_technique_status(const std::string &technique,const PcMenuHostInfo &info);
// True when runtime_dlls holds NVIDIA files (the About page then shows the NVIDIA marks).
bool pc_menu_ships_nvidia(const PcMenuHostInfo &info);
// Diagnostic (tools/boot/check_ui_layout.py): screens outside this library (first-start setup,
// players screen) register here to be drawn by the offscreen settings window when GDL_UI_GALLERY
// names them. The hook returns true when it drew the named screen.
void set_ui_gallery_hook(std::function<bool(const std::string&,float)> hook);
int pc_menu_enhancement_level(const PcSettings &settings);
void pc_menu_set_enhancement_level(PcSettings &settings,int level);
// Cabinet switches held right now (bit n = gdl::OperatorSwitch n), for the
// live input test. Any thread.
void publish_operator_inputs(unsigned held);
// Measured frame timing for the Enhancements tab's readout (PcMenuCallbacks::performance). Zero = not measured.
struct MenuPerformance {
    double play_fps=0;          // frames presented per second in the last second of play before the menu paused the game
    double play_scene_gpu_ms=0; // 3D scene GPU time per frame at that moment (the saved settings)
    double scene_gpu_ms=0;      // 3D scene GPU time per frame now (the paused scene, with what the menu previews)
    double refresh_hz=0;        // refresh rate of the window's display
    uint32_t output_width=0,output_height=0; // window client size in pixels
    uint64_t vram_used=0,vram_budget=0;      // bytes of local video memory this process uses / may use
    bool rebuilding=false;      // changed graphics options are being built in the background; the old picture still shows
    std::string gpu_name;
};
// When a change made in the menu takes effect (pc_menu_apply_timing), from the audited code paths:
//   preview  - shown at once on the paused game while the menu is open (the scene renderer re-reads it), kept by Apply
//   play     - applied with Apply as live, but only visible in motion or at game events (not on a paused picture)
//   apply    - takes effect on Apply & save
//   confirm  - takes effect on Apply, then asks to keep or revert (display mode)
//   instant  - the menu itself changes at once (text size)
//   restart  - stored by Apply, used at the next start of the program
const char *pc_menu_apply_timing(const std::string &key);
// The settings the menu previews: `saved` with every option of the preview class taken from `draft`.
PcSettings pc_menu_preview_settings(const PcSettings &saved,const PcSettings &draft);
// ---- Options extras (agent options_extras, 2026-11-26).
// The Enhancements preset levels 0 Off .. 3 High (High: every enhancement at its maximum), and the level `s` matches (-1 Custom).
void pc_menu_apply_enhancement_level(PcSettings &s,int level); // pc_menu_enhancement_level is declared above
// What choosing a value in row `key` also sets (for tests).
void pc_menu_sync_companions(PcSettings &s,const std::string &key);
// Revert tab / Restore defaults for this tab: copies the options shown on tab `tab` (0 General, 1 Enhancements, 2 Audio,
// 3 Controls, including their companion keys) from `from` into `to` and nothing else. False for a tab without options.
bool pc_menu_copy_tab(PcSettings &to,const PcSettings &from,int tab);
// Binds player `player`'s action to a keyboard key (SDL name) or controller token, empty to clear it, and returns what the
// menu says about it. The same input on another action of that player is swapped; on a cabinet switch (operator test F2,
// service credit 9, which every press would also pull) the switch gives it up; on another player it stays and is reported.
std::string pc_menu_bind(PcSettings &s,unsigned player,unsigned action,bool gamepad,const std::string &value);
// Keys the program itself uses in the game: F1 and Escape (menu), F8 (diagnostics), F10 (stock arcade view).
bool pc_menu_reserved_key(const std::string &scancode_name);
// True when the options of tab `tab` differ between `a` and `b`.
bool pc_menu_tab_differs(const PcSettings &a,const PcSettings &b,int tab);
struct PcMenuCallbacks {
    // UI-thread callbacks. apply may preview; save must persist atomically and
    // leave the existing file intact on failure. Both report failure by throwing.
    std::function<void(const PcSettings&)> apply,save;
    std::function<std::vector<MenuGamepad>()> devices;
    std::function<std::array<MenuInputSnapshot,4>()> live_inputs;
    // Optional; the platform layer does not provide it yet (docs/pc_settings_menu.md).
    std::function<MenuDisplayCapabilities()> display_capabilities;
    // Optional; meant for the upscaler module's enumerate() (docs/upscalers.md 12.1).
    // Without it the menu judges from the files in runtime_dlls/ and from what
    // is connected in this build (pc_menu_technique_status).
    std::function<MenuTechniqueStatus(const std::string&)> technique_status;
    std::string close_label="Resume game";
    // Optional host actions from the pages: "players" (players screen), "reimport" (import screen),
    // "operator_menu" (close the menus, press the test switch), "rumble_test:N". Throws on failure.
    std::function<void(const std::string&)> host_action;
    // Optional: names of the playback devices (Audio page).
    std::function<std::vector<std::string>()> audio_devices;
    // Optional, game sessions only: show `settings` on the paused scene now without saving or changing what Apply
    // compares against (the scene renderer re-reads its options; nothing else of the session changes). The menu
    // sends only pc_menu_preview_settings() results and ends every preview with the saved settings (Back, Revert,
    // closing) unless Apply took over. A throw turns previewing off for the rest of the session.
    std::function<void(const PcSettings&)> preview;
    // Optional: measured frame timing (MenuPerformance). Called at most twice a second while the menu is open.
    std::function<MenuPerformance()> performance;
    // Human seats this PC must keep free on every companion editing page.
    // Local player indices offline, local controller indices in a party.
    std::function<unsigned()> companion_humans;
    std::function<void(unsigned,int,std::function<void(int)>)> companion_bestiary;
};

class PcMenu {
public:
    PcMenu(const PcSettings &initial,PcMenuCallbacks callbacks);
    ~PcMenu();
    PcMenu(const PcMenu&)=delete;
    PcMenu& operator=(const PcMenu&)=delete;
    void open();
    // Split-screen local co-op (pause menu): the same screen with only the Local Co-op page.
    void open_coop();
    void open_companions(unsigned human_slots,std::array<uint8_t,4> controls={{0,1,2,3}});
    bool squad_saved() const;
    bool close(); // Discards unsaved changes. False if a preview cannot revert.
    bool is_open()const;
    bool capturing()const;
    bool confirmation_pending()const;
    const PcSettings &saved_settings()const;
    void adopt_settings(const PcSettings &settings);
    // Call before host menu hotkeys and the ImGui event backend. True consumes
    // the event; releases are deliberately left for ImGui to clear held keys.
    bool process_event(const SDL_Event &event);
    void tick(); // Enforces the confirmation deadline even between render frames.
    // Called inside an ImGui frame; the host renders resulting draw data.
    void draw();
    // Select a page by the legacy page IDs (kept for existing integrations), mapped onto the 5 tabs
    // General, Enhancements, Audio, Controls, Cheats:
    // 1 Controls, 2 Audio, 4-7 and 11-14 Enhancements; 0, 3, 8-10 and 15 General; 16 Cheats.
    void select_page(unsigned page);
    // The players screen's result: per-player controller identities, applied and saved like Apply & save.
    void set_player_devices(const std::array<std::string,4> &ids);
    // The footer's leave button ("Resume game", "Back" when opened from the front end).
    void set_close_label(const std::string &label);
    // Diagnostic: performs exactly what the "Apply & save" button does with
    // `draft` as the edited settings, and "Keep and save" if a display change
    // asks for confirmation. Returns false and sets `error` on failure.
    bool apply_and_save_for_test(const PcSettings &draft,std::string &error);
    // Apply & save `next` through the menu's transaction (what the first-start quality detection uses), with the same
    // display keep-or-revert confirmation as the Apply button. False and `error` on failure.
    bool apply_and_save(const PcSettings &next,std::string &error);
private:
    struct Impl;
    std::unique_ptr<Impl> impl;
};
}

#endif
