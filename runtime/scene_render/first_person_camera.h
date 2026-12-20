// SPDX-License-Identifier: BSD-3-Clause
#pragma once
#include "../first_person.h"
#include "title_camera.h"
#include "player_camera.h"
#include "split_view.h"
#include "scene_interp.h"

namespace gdl::scene_render {
class FirstPersonCamera {
    using Matrix=gdl::scene::Mat34;
    using Frame=gdl::scene::SceneFrame;
    struct Profile {
        float eye, forward, pitch, lens, rise; // world units, radians and focal length on the 384-line viewport
        int left; // left hand joint
    };
    // Frame the whole upper-limb pose with a single lens, aligned to the
    // player's body. Never reorient individual joints or the held item.
    static constexpr Profile poses[]={
        {4.95f,0.26f,0.71f,193.f,1.10f,  9}, // Warrior
        {4.70f,0.29f,0.55f,219.f,1.03f, 17}, // Valkyrie
        {4.68f,0.26f,0.59f,204.f,1.07f, 19}, // Wizard
        {4.45f,0.20f,0.68f,201.f,1.07f, 10}, // Archer
        {3.39f,0.30f,0.66f,195.f,1.16f,  8}, // Dwarf
        {5.21f,0.05f,0.56f,195.f,1.48f,  8}, // Knight
        {5.02f,0.28f,0.61f,203.f,1.07f, 15}, // Sorceress
        {4.78f,0.02f,0.56f,199.f,1.44f, 13}, // Jester
        {5.10f,0.35f,0.70f,201.f,1.14f,  8}, // Minotaur
        {4.76f,0.31f,0.57f,217.f,1.14f, 16}, // Falconess
        {4.72f,0.30f,0.56f,200.f,1.10f, 17}, // Jackal
        {4.56f,0.23f,0.67f,198.f,1.18f, 17}, // Tigress
        {4.06f,0.23f,0.58f,193.f,1.57f,  8}, // Ogre
        {5.32f,0.21f,0.55f,206.f,1.52f, 12}, // Unicorn
        {5.03f,0.27f,0.59f,209.f,1.20f, 13}, // Medusa
        {4.85f,0.13f,0.59f,195.f,1.22f, 13}, // Hyena
    };
    int owner_=-1;
    double last_=0;
    float height_=0, stride_=0, run_=0;
    fp::Look look_;
    Matrix eye_{};
    float focal_=0;
    int profile_=0;
    static void arms(const gdl::scene::GuestRam& ram,Frame& f,int slot,const Profile& profile,float width) {
        using namespace gdl::scene;
        const auto& h=f.heroes[slot];
        const uint32_t rec=0x8021E3F0u+slot*0x964u;
        auto parent=[&](uint32_t n){return n&&ram.ok(n,0x1c)?ram.u32(n+0x18):0u;};
        const uint32_t weapon=ram.u32(rec+0x638), extra=ram.u32(rec+0x688), orb=ram.u32(rec+0x630);
        uint32_t right=parent(weapon),left=0;
        if((h.kind&7)==7)right=parent(right); // Jester and Hyena use RHEND
        int palm=profile.left;
        if(h.character==3)for(const auto& part:f.hero_rig)
            if(part.slot==slot&&part.node==right&&(part.obj_id&65535)==24)palm=16;
        for(const auto& part:f.hero_rig)if(part.slot==slot&&int(part.obj_id&65535)==palm)left=part.node;

        const auto rElbow=parent(right),lElbow=parent(left);
        const auto rUpper=parent(rElbow),lUpper=parent(lElbow);
        const float heading=h.heading,s=std::sin(heading),c=std::cos(heading);
        // The body can lean far ahead of the feet, or leave the ground on a
        // throw. Follow the shoulder line with the lens, never the weapon.
        float leading=0,top=0,front=0;
        unsigned shoulders=0;
        for(const auto& part:f.hero_rig)if(part.slot==slot&&(part.node==rUpper||part.node==lUpper)){
            const auto& m=part.world;
            const float depth=(m[9]-h.feet[0])*s+(m[11]-h.feet[2])*c;
            leading+=depth;
            if(!shoulders||depth>front)front=depth;
            top+=m[10];
            ++shoulders;
        }
        // Follow the leading shoulder when reaching out, keeping the
        // inside of the sleeve out of sight. Preserve the wider windup
        // for two-handed swings and throws by tracking the midpoint.
        const int kind=h.kind&7;
        const bool wide=kind==0||kind==4||kind==5||kind==7;
        const float ahead=shoulders?(wide?leading/shoulders:front)+profile.forward:0.f;
        const float above=shoulders?top/shoulders+profile.rise:h.feet[1]+profile.eye;
        const auto eye=camera(heading-3.14159265f,profile.pitch,
            h.feet[0]+ahead*s,above,h.feet[2]+ahead*c);
        auto& view=f.first_person_view;
        view=mat_rigid_inverse(eye);
        // Changing world FOV keeps the same framing for both hands. Adapt
        // the focal length on narrow displays so the sides aren't cropped.
        const float lens=profile.lens*std::min(1.f,width/682.6667f);
        for(int j=0;j<4;++j){
            view[j*3]*=lens/f.view.xscale;
            view[j*3+1]*=lens/f.view.yscale;
        }
        auto& order=f.draw_order;
        order.erase(std::remove_if(order.begin(),order.end(),[&](uint16_t i){
            auto& o=f.objects[i];
            uint32_t n=o.node;
            bool show=false;
            for(int j=0;j<24 && n && n!=h.node;++j,n=parent(n)){
                if(n==weapon||n==extra||n==orb||n==right||n==left||n==rElbow||n==lElbow||n==rUpper||n==lUpper)show=true;
            }
            if(n!=h.node)return false;
            if(!show)return true;
            o.first_person_arm=true;
            o.mv_raw=o.model_view=mat_concat(view,o.world);
            if(o.billboard_applied)apply_billboard(o.model_view,o.billboard_applied,o.has_scale!=0,f.state.billboard_rot);
            if(o.alpha_list>=0&&size_t(o.alpha_list)<f.alpha_entries.size())f.alpha_entries[o.alpha_list].matrix=o.model_view;
            // The arcade Jester and Hyena hold a flat bomb sprite 1.27
            // units wide. Cull it at the lens before it fills the picture.
            // Keep the node in the rig for the fitted hero's actual bomb.
            return kind==7 && o.node==weapon && o.model_view[11]<1.27f;
        }),order.end());
    }
public:
    int owner() const { return owner_; }
    float yaw() const { return look_.heading; }
    float pitch() const { return look_.pitch; }
    void reset(){*this=FirstPersonCamera{};}
    static Matrix camera(float yaw,float pitch,float x,float y,float z){
        const float c=std::cos(yaw),s=std::sin(yaw),a=std::cos(pitch),b=std::sin(pitch);
        return {{-c,0,s, -s*b,a,-c*b, -s*a,-b,-c*a, x,y,z}};
    }
    // Capture happens before the display camera is stepped. Use its latest
    // heading, or the player's own overhead heading on the first frame.
    static Matrix capture_view(const Frame& f,int k,const Matrix& initial){
        const auto& h=f.heroes[k];
        const bool active=(fp::active.load()&(1u<<k))!=0;
        const float yaw=active ? fp::views[k].yaw.load() : std::atan2(-initial[6],-initial[8]);
        const float pitch=active ? fp::views[k].pitch.load() : .09f;
        return gdl::scene::mat_rigid_inverse(camera(yaw,pitch,h.centre[0],h.centre[1],h.centre[2]));
    }
    bool update(const Frame& f,int slot,double now,float x,float y,const Matrix& initial) {
        using namespace gdl::scene;
        if(slot<0||slot>=4||!f.heroes_valid)return false;
        const auto& h=f.heroes[slot];
        if(!h.present||h.state!=1||!h.node||!std::isfinite(h.heading)||h.health<=0||!(f.view.xscale>0&&f.view.yscale>0))return false;
        for(float v:h.feet)if(!std::isfinite(v))return false;
        const int cls=h.character>=0&&h.character<16?h.character:(h.kind&7);
        const Profile& prof=poses[cls];
        const bool enter=owner_!=slot;
        if(enter){
            reset();owner_=slot;
            look_.heading=std::atan2(-initial[6],-initial[8]);
        }
        const float dt=enter||fp::paused.load()?0.f:float(std::clamp(now-last_,0.,.05));
        last_=now;
        look_.update(x,y,fp::deadzone.load(),fp::sensitivity.load(),dt);
        const bool running=h.action>=9&&h.action<=14;
        run_+=(float(running)-run_)*-std::expm1(-dt*12);
        stride_+=dt*10.8f*run_;
        const float target=h.feet[1]+prof.eye;
        if(enter||std::fabs(target-height_)>1.5f)height_=target;
        else height_+=(target-height_)*-std::expm1(-dt*22);
        eye_=camera(look_.heading,look_.pitch,h.feet[0],height_+run_*.027f*std::sin(2*stride_),h.feet[2]);
        focal_=(384.f*8.f/9.f)/std::tan(fp::fov.load()*.00872664626f);
        profile_=cls;
        return true;
    }
    // Project a snapshot without advancing the stick or bob a second time
    // when the renderer reconstructs the previous pane for motion vectors.
    void project(const gdl::scene::GuestRam& ram, Frame& f, float width, float zoom=1.f,
                 float cx=256.f, float cy=192.f) const {
        using namespace gdl::scene;
        const int slot=owner_;
        TitleCamera::transform(f,mat_concat(f.view.view_matrix,eye_),focal_*zoom/f.view.xscale);
        f.view.near_z=.035f;
        f.view.xcenter=cx;
        f.view.ycenter=cy;
        f.view.clip_ymin=0;
        f.first_person_slot=slot;
        for(auto& o:f.objects) {
            if(o.billboard_applied){o.model_view=o.mv_raw;apply_billboard(o.model_view,o.billboard_applied,o.has_scale!=0,f.state.billboard_rot);}
            o.sort_key=alpha_sort_key(o.model_view,o.flags);
        }
        rebuild_draw_order(f);
        arms(ram,f,slot,poses[profile_],std::min(width,682.6667f*zoom));
    }
    void project_pane(const gdl::scene::GuestRam& ram, Frame& f,const split::Pane& pane,
                      unsigned w,unsigned h,float game_width,bool previous) const {
        const float cx=(pane.x+.5f*pane.w)/w, cy=(pane.y+.5f*pane.h)/h;
        if(!previous){
            auto& v=fp::views[pane.player];
            v.cx.store(cx);v.cy.store(cy);v.height.store(float(pane.h)/h);
        }
        f.view.clip_xmin=0;f.view.clip_xmax=512;f.view.clip_ymax=384;
        project(ram,f,game_width*pane.w/w,pane.zoom,256.f+(cx-.5f)*game_width,384.f*(1.f-cy));
    }
    bool apply(const gdl::scene::GuestRam& ram, Frame& f,int slot,double now,float x,float y,float width) {
        if(!update(f,slot,now,x,y,f.view.cam_matrix))return false;
        project(ram,f,width);
        return true;
    }
};
} // namespace gdl::scene_render
