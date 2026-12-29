// SPDX-License-Identifier: BSD-3-Clause
#pragma once
#include "../first_person.h"
#include "title_camera.h"
#include "player_camera.h"
#include "split_view.h"
#include "scene_interp.h"

namespace gdl::scene_render {
struct EyeNod { float kick[3]={},lean[3]={},stride=0; unsigned serial=0; float applied[2]={}; };     // radians: up, right, roll; world units: right, up, ahead; 0..1
class FirstPersonCamera {
    using Matrix=gdl::scene::Mat34;
    using Frame=gdl::scene::SceneFrame;
    struct Profile {
        float eye, forward, pitch, lens, rise; // world units, radians and focal length on the 384-line viewport
        int left; // left hand joint
        float view_lens_deg; // viewmodel vertical FOV in degrees (assets/fx/viewmodels/*.txt "set lens")
    };
    // Frame the whole upper-limb pose with a single lens, aligned to the
    // player's body. Never reorient individual joints or the held item.
    static constexpr Profile poses[]={
        {4.95f,0.26f,0.71f,193.f,1.10f,  9, 58.f}, // Warrior
        {4.70f,0.29f,0.55f,219.f,1.03f, 17, 56.f}, // Valkyrie
        {4.68f,0.26f,0.59f,204.f,1.07f, 19, 60.f}, // Wizard
        {4.45f,0.20f,0.68f,201.f,1.07f, 10, 58.f}, // Archer
        {3.39f,0.30f,0.66f,195.f,1.16f,  8, 62.f}, // Dwarf
        {5.21f,0.05f,0.56f,195.f,1.48f,  8, 58.f}, // Knight
        {5.02f,0.28f,0.61f,203.f,1.07f, 15, 57.f}, // Sorceress
        {4.78f,0.02f,0.56f,199.f,1.44f, 13, 58.f}, // Jester
        {5.10f,0.35f,0.70f,201.f,1.14f,  8, 64.f}, // Minotaur
        {4.76f,0.31f,0.57f,217.f,1.14f, 16, 60.f}, // Falconess
        {4.72f,0.30f,0.56f,200.f,1.10f, 17, 60.f}, // Jackal
        {4.56f,0.23f,0.67f,198.f,1.18f, 17, 60.f}, // Tigress
        {4.06f,0.23f,0.58f,193.f,1.57f,  8, 64.f}, // Ogre
        {5.32f,0.21f,0.55f,206.f,1.52f, 12, 60.f}, // Unicorn
        {5.03f,0.27f,0.59f,209.f,1.20f, 13, 59.f}, // Medusa
        {4.85f,0.13f,0.59f,195.f,1.22f, 13, 57.f}, // Hyena
    };
    int owner_=-1;
    double last_=0;
    float height_=0, stride_=0, run_=0, last_x_=0, last_z_=0;
    int suspended_=-1;
    fp::Look look_;
    Matrix eye_{};
    float focal_=0;
    unsigned nod_serial_=0;
    double nod_time_=-1;
    float nod_stride_=0;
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
    // What this player throws, shoots or casts starts at the arcade's body, which the eye does not see. Near the lens it is moved
    // aside to where the visible hand or the tip of the staff is (docs/viewmodels.md), and within some steps it is on its own way
    // again. Only the distance decides, so the picture before gets the same and the motion vectors stay true. Hits are not touched.
    static void shots(const gdl::scene::GuestRam& ram,Frame& f,int slot,int cls){
        using namespace gdl::scene;
        uint32_t mine[48];
        bool flask[48];
        int n=0;
        const uint32_t count=std::min(48u,ram.u32(0x8021CF88u));
        for(uint32_t i=0;i<count;++i){
            const uint32_t e=0x8022D610u+i*0xD8u,node=ram.u32(e);
            if(!node||!ram.ok(node,0x6Cu)||ram.s16(e+0xA8u)!=slot+1)continue;
            float v[3];
            ram.floats(e+0x6Cu,v,3);
            if(!std::isfinite(v[0]+v[1]+v[2])||!(std::hypot(v[0],v[2])>1.e-3f))continue;
            const int type=ram.i32(e+0x4Cu);
            flask[n]=type>=0x19&&type<=0x1C;
            mine[n++]=node;
        }
        if(!n)return;
        // Metres from the eye: a hand that throws, the open palm of a spell, the tip of a staff, an arrow on the bow.
        const bool palm=cls==2||cls==10,staff=cls==6||cls==14,bow=cls==3||cls==11;
        const float hand[2][3]={{palm?-.17f:staff?.16f:bow?.05f:.17f,staff?.02f:bow?-.03f:-.10f,palm?.55f:.65f},
                                {cls%8==7?.17f:-.08f,-.02f,.57f}};                      // a potion flies from the free hand
        const float half=std::tan(poses[cls>=0&&cls<16?cls:(cls&7)].view_lens_deg*.00872664626f);
        const float lens=192.f/half*(f.first_person_zoom>0?f.first_person_zoom:1.f);
        const auto& cam=f.view.cam_matrix;
        const auto aside=[&](const float* p,float* by,int from){
            const float* const h=hand[flask[from]];
            const float ax=h[0]/h[2]*lens/f.view.xscale,ay=(h[1]/h[2]*lens+192.f*f.first_person_lift)/f.view.yscale;
            float q[3];
            mat_xform(f.view.view_matrix,p,q);
            const float t=std::clamp((q[2]-2.5f)/11.5f,0.f,1.f),left=1-t*t*(3-2*t);
            if(!(q[2]>.2f)||left<=0||std::fabs(q[0])>1.2f*q[2])return false;
            const float x=(ax*q[2]-q[0])*left,y=(ay*q[2]-q[1])*left;
            for(int k=0;k<3;++k)by[k]=cam[k]*x+cam[3+k]*y;
            return true;
        };
        const auto flies=[&](uint32_t node){
            for(int j=0;j<24&&node;++j){
                for(int k=0;k<n;++k)if(mine[k]==node)return k;
                node=ram.ok(node,0x1cu)?ram.u32(node+0x18u):0u;
            }
            return -1;
        };
        for(auto& o:f.objects){
            float by[3];
            const int from=o.first_person_arm?-1:flies(o.node);
            if(from<0||!aside(&o.world[9],by,from))continue;
            Mat34 move{1,0,0,0,1,0,0,0,1,0,0,0};
            const auto& m=f.view.view_matrix;
            for(int k=0;k<3;++k){o.world[9+k]+=by[k];move[9+k]=m[k]*by[0]+m[3+k]*by[1]+m[6+k]*by[2];}
            o.model_view=mat_concat(move,o.model_view);o.mv_raw=mat_concat(move,o.mv_raw);
            if(o.alpha_list>=0&&size_t(o.alpha_list)<f.alpha_entries.size())f.alpha_entries[o.alpha_list].matrix=o.model_view;
        }
        for(const auto& ps:f.psys){                     // its fire and smoke bend from the hand to the path
            if(!ps.particle_count||size_t(ps.first_particle)+ps.particle_count>f.particles.size())continue;
            const int from=flies(ps.node);
            if(from<0)continue;
            for(uint32_t i=0;i<ps.particle_count;++i){
                auto& p=f.particles[ps.first_particle+i];
                float by[3];
                if(aside(p.pos,by,from))for(int k=0;k<3;++k){p.pos[k]+=by[k];p.org[k]+=by[k];}
            }
        }
    }
public:
    // What the visible hands ask of the eye (viewmodel::Output), one picture later: written by the renderer, taken in update(). Same thread.
    // `applied`: pitch and yaw in eye_ now; the hands take them off again, or they would trail behind their own blow.
    static inline EyeNod nods[4];
    int owner() const { return owner_; }
    float yaw() const { return look_.heading; }
    float pitch() const { return look_.pitch; }
    void reset(){*this=FirstPersonCamera{};}
    void suspend(){
        if(owner_<0)return;
        suspended_=owner_;
        owner_=-1;
        look_.vx=look_.vy=run_=0;
    }
    // The same player's eye is suddenly elsewhere (a transporter, a respawn).
    bool jumped(const FirstPersonCamera& before,float distance) const {
        return owner_>=0&&owner_==before.owner_&&
            std::hypot(eye_[9]-before.eye_[9],eye_[10]-before.eye_[10],eye_[11]-before.eye_[11])>distance;
    }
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
            if(suspended_!=slot){
                reset();
                look_.heading=std::atan2(-initial[6],-initial[8]);
            }
            suspended_=-1;
            owner_=slot;
        }
        // Look integrates the full elapsed interval analytically. A long
        // discontinuity (sleep / debugger) has no usable input history.
        const bool cut=enter||fp::paused.load()||now-last_>1.0||now<last_;
        const float dt=cut?0.f:float(now-last_);
        last_=now;
        if(cut)look_.vx=look_.vy=0;
        look_.update(x,y,fp::deadzone.load(),fp::sensitivity.load(),dt,fp::vertical_sensitivity.load());
        // Drive footfalls by ground travel. A blocked run settles to rest,
        // and teleporting or resuming cannot inject a burst of steps.
        const float travel=std::hypot(h.feet[0]-last_x_,h.feet[2]-last_z_);
        last_x_=h.feet[0];last_z_=h.feet[2];
        const bool moving=dt>0 && h.action>=9 && h.action<=14 && travel<60.f*dt+1.f;
        const float amount=moving?std::min(1.f,travel/(dt*13.f)):0.f;
        if(cut)run_=0;
        run_+=(amount-run_)*-std::expm1(-dt*(amount>run_?9.f:14.f));
        // With the new hands the head keeps step with them: lowest when a foot lands, over the foot that carries. A picture that was
        // not drawn again leaves the serial as it was, so they count as gone only after a quarter of a second.
        auto& nod=nods[slot];
        const auto recent=[&]{return nod_time_>=0&&now>=nod_time_&&now-nod_time_<.25;};
        const bool fresh=nod.serial!=nod_serial_,had=recent()&&!cut;
        if(cut&&!fresh)nod_time_=-1;
        if(fresh){nod_serial_=nod.serial;nod_time_=now;}
        const bool hands=recent();
        if(hands){
            constexpr float turn=6.2831853f;
            const auto short_way=[](float a){return a-turn*std::round(a/turn);};
            const float want=turn*nod.stride;
            if(had)stride_+=short_way(want-nod_stride_);
            stride_+=short_way(want-stride_)*(had?-std::expm1(-dt*10):1.f);
            stride_=std::fmod(stride_+turn,turn);
            nod_stride_=want;
        }else if(moving)stride_=std::fmod(stride_+travel*3.14159265f/prof.eye,6.2831853f);
        const float sway=.035f*run_*std::sin(stride_);
        const float lift=.055f*run_*(hands?-std::cos(2*stride_):std::sin(2*stride_));
        const float target=h.feet[1]+prof.eye;
        if(cut||std::fabs(target-height_)>1.5f)height_=target;
        else height_+=(target-height_)*-std::expm1(-dt*22);
        eye_=camera(look_.heading,look_.pitch,h.feet[0]-sway*std::cos(look_.heading),
                    height_+lift,h.feet[2]+sway*std::sin(look_.heading));
        nod.applied[0]=nod.applied[1]=0;
        if(hands){                                          // only the picture: heading and aim stay where the stick put them
            const auto keep=[](float a,float most){return std::isfinite(a)?std::clamp(a,-most,most):0.f;};
            const float p=-keep(nod.kick[0],.06f),y=keep(nod.kick[1],.06f),r=keep(nod.kick[2],.06f);
            const float cp=std::cos(p),sp=std::sin(p),cy=std::cos(y),sy=std::sin(y),cr=std::cos(r),sr=std::sin(r);
            eye_=gdl::scene::mat_concat(eye_,Matrix{{cy*cr+sy*sp*sr,cp*sr,-sy*cr+cy*sp*sr, -cy*sr+sy*sp*cr,cp*cr,sy*sr+cy*sp*cr, sy*cp,-sp,cy*cp,
                                        keep(nod.lean[0],.15f),keep(nod.lean[1],.15f),keep(nod.lean[2],.15f)}});
            nod.applied[0]=-p;nod.applied[1]=y;
        }
        focal_=(384.f*8.f/9.f)/std::tan(fp::fov.load()*.00872664626f);
        profile_=cls;
        return true;
    }
    // Project a snapshot without advancing the stick or bob a second time
    // when the renderer reconstructs the previous pane for motion vectors.
    void project(const gdl::scene::GuestRam& ram, Frame& f, float width, float zoom=1.f,
                 float cx=256.f, float cy=192.f, float height=384.f, bool band=true, bool cap_hfov=false) const {
        using namespace gdl::scene;
        const int slot=owner_;
        const float pane_h_ratio=height>0.f?height/384.f:zoom;
        float focal_pane=focal_*pane_h_ratio;
        if(cap_hfov){
            constexpr float kMaxTanHalfHfov=1.73205081f; // tan(60 deg): cap split-pane HFOV at 120 deg
            focal_pane=std::max(focal_pane,.5f*width/kMaxTanHalfHfov);
        }
        TitleCamera::transform(f,mat_concat(f.view.view_matrix,eye_),focal_pane/f.view.xscale);
        f.view.xscale=f.view.yscale=focal_pane;
        f.view.near_z=.035f;
        f.view.xcenter=cx;
        f.view.ycenter=cy;
        f.view.clip_ymin=0;
        f.first_person_slot=slot;
        // A narrow pane keeps both hands: its lens takes in as much to the sides as a picture of 5:4.
        // In a whole picture the cabinet's panels cover the lowest 18 percent, just where hands are: there the hands are fitted into the rest.
        f.first_person_zoom=pane_h_ratio*std::clamp(width/(std::max(height,1.f)*1.25f),.62f,1.f)*(band?.88f:1.f);
        f.first_person_lift=band?.12f:0.f;
        shots(ram,f,slot,profile_);
        for(auto& o:f.objects) {
            if(o.billboard_applied){o.model_view=o.mv_raw;apply_billboard(o.model_view,o.billboard_applied,o.has_scale!=0,f.state.billboard_rot);}
            o.sort_key=alpha_sort_key(o.model_view,o.flags);
        }
        rebuild_draw_order(f);
        arms(ram,f,slot,poses[profile_],std::min(width,682.6667f*pane_h_ratio));
    }
    void project_pane(const gdl::scene::GuestRam& ram, Frame& f,const split::Pane& pane,
                      unsigned w,unsigned h,float game_width,bool previous) const {
        const float cx=(pane.x+.5f*pane.w)/w, cy=(pane.y+.5f*pane.h)/h;
        const float pane_h_ratio=float(pane.h)/float(h);
        if(!previous){
            auto& v=fp::views[pane.player];
            v.cx.store(cx);v.cy.store(cy);v.height.store(pane_h_ratio);v.width.store(float(pane.w)/float(w));
        }
        f.view.clip_xmin=0;f.view.clip_xmax=512;f.view.clip_ymax=384;
        const bool split_pane=pane.w<w||pane.h<h;
        project(ram,f,game_width*pane.w/w,pane_h_ratio,256.f+(cx-.5f)*game_width,384.f*(1.f-cy),384.f*pane_h_ratio,false,split_pane);
    }
    bool apply(const gdl::scene::GuestRam& ram, Frame& f,int slot,double now,float x,float y,float width) {
        if(!update(f,slot,now,x,y,f.view.cam_matrix))return false;
        project(ram,f,width);
        return true;
    }
};
} // namespace gdl::scene_render
