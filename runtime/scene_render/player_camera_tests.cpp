// Deterministic tests of the player camera (player_camera.h): the zoom stays, the pan returns, nothing overshoots, the
// smoothed camera converges and snaps at cuts, the lag stays within its limit, and the cull need covers the pose.
// Build: the gdl_player_camera_tests target of runtime/scene_render/CMakeLists.txt. Exit code 0 = pass.
// --trace: prints the response curves (time, value) used to tune the feel.
#include "player_camera.h"
#include "first_person_camera.h"
#include "scene_draw_distance.h"
#include "scene_interp.h"
#include "foot_trail.h"

#include <cmath>
#include <cstdio>
#include <cstring>

using namespace gdl::scene;
using namespace gdl::scene_render;

namespace {
int failures = 0;
#define CHECK(c, ...) do { if (!(c)) { ++failures; std::printf("FAIL %s:%d: ", __FILE__, __LINE__); std::printf(__VA_ARGS__); std::printf("\n"); } } while (0)

Mat34 cam_at(float x, float y, float z) { return Mat34{{1, 0, 0, 0, 1, 0, 0, 0, 1, x, y, z}}; }
constexpr float kDepth = 300.0f, kHalf = 0.6f, kDt = 1.0f / 120.0f;
Mat34 orbit(float yaw) {
    const float c = std::cos(yaw), s = std::sin(yaw);
    return Mat34{{c,0,-s, 0,1,0, s,0,c, -s*kDepth,0,-c*kDepth}};
}

struct Sim {
    PlayerCameraRig rig;
    double now = 0;
    float sx[4] = {}, sy[4] = {};
    RigPose step(const Mat34& cam, bool gameplay = true, bool cut = false, float dt = kDt) {
        now += dt;
        rig.begin_frame(now, sx, sy, cut);
        return rig.pose(0, cam, kDepth, kHalf, gameplay);
    }
};
}

int main(int argc, char** argv) {
    const bool trace = argc > 1 && !std::strcmp(argv[1], "--trace");
    const Mat34 still = cam_at(0, 0, 0);
    {
        using namespace gdl::fp;
        CHECK(!reticle_mask(1,0,1,true),"reticle appeared before the camera");
        CHECK(reticle_mask(1,1,1,true)==1,"missing first-person reticle");
        CHECK(!reticle_mask(0,1,1,true),"reticle lingered on exit");
        CHECK(!reticle_mask(1,1,1,false),"reticle leaked into an interruption");
        CHECK(reticle_mask(10,10,8,true)==8 && reticle_mask(10,2,10,true)==2,"reticle crossed panes");
        CHECK(eligible(1,1,false)==1 && eligible(4,4,true)==4,"single human can change view");
        CHECK(!eligible(1,3,false) && !eligible(1,1,true,0),"shared join or unseated guest must cancel");
        CHECK(eligible(10,15,true)==10 && eligible(15,15,true,6)==6,"local human panes only");
        CHECK(!eligible(3,3,false) && eligible(4,4,false)==4,"shared camera ownership");
        for(unsigned mask=0;mask<16;++mask)for(int k=0;k<4;++k){
            const unsigned rec=0x8021E3F0u+0x964u*k;
            CHECK(steering_player(rec,mask)==((mask>>k&1)?k:-1),"steering crossed seats");
            CHECK(steering_player(rec+4,mask)==-1,"steered a non-player record");
        }
        Look rest;
        rest.update(.08f,-.08f,.12f,1.f,.05f);
        CHECK(rest.heading==0 && rest.pitch==.09f,"radial drift");
        float angle=0;
        for(int hz : {30,60,120,144}) {
            Look a;
            for(int i=0;i<hz;++i)a.update(.55f,0,.12f,1,1.f/hz);
            if(hz==30)angle=a.heading;
            CHECK(angle>0 && std::fabs(a.heading-angle)<1e-4f,"turn depends on presentation rate");
            for(int i=0;i<hz;++i)a.update(0,1,.12f,1,1.f/hz);
            CHECK(a.heading-angle<.025f && a.pitch<=1.36f,"release or pitch stop");
        }
        float direction=3.14159265f,face=0.f;
        steer(0,1.f,direction,face);
        CHECK(std::fabs(direction-face)<.0001f,"forward should follow look");
        constexpr float pi=3.14159265f;
        for(float stick : {pi,-pi,pi*.8f,-pi*.8f,pi*.5f,-pi*.5f,0.f}) {
            for(float overhead : {-2.7f,0.f,1.6f}) {
                direction=std::remainder(stick+overhead,2*pi);
                steer(overhead,-1.2f,direction,face);
                CHECK(std::fabs(std::remainder(direction-face-turbo_angle(stick),2*pi))<1e-5f,
                      "turbo disagrees with movement at stick %f camera %f",stick,overhead);
            }
        }
        direction=-1.57079633f;
        steer(0,1.f,direction,face);
        CHECK(std::fabs(std::cos(direction-face))<1e-4f,"strafe must not turn the weapon");
        steer(-.9f,.5f,direction,face,false);
        CHECK(direction==face,"stationary attacks step in the wrong direction");
        auto camera=FirstPersonCamera::camera(1,.3f,3,4,5);
        auto identity=mat_concat(mat_rigid_inverse(camera),camera);
        for(int i=0;i<12;++i) CHECK(std::fabs(identity[i]-still[i])<1e-5f,"eye transform not rigid");
        std::vector<uint8_t> bytes(kGuestRamSize);
        const GuestRam ram(bytes.data());
        SceneFrame source;
        source.view.xscale=source.view.yscale=400;
        source.view.cam_matrix=source.view.view_matrix=still;
        source.heroes_valid=true;
        auto& hero=source.heroes[0];
        hero.present=hero.state=1;
        hero.health=100;
        hero.node=0x80280000;
        hero.character=hero.kind=0;
        hero.feet[1]=17;
        {
            Look a,b;
            a.update(.5f,.5f,.12f,1,.15f);
            b.update(.5f,.5f,.12f,2,.15f,.5f);
            CHECK(std::abs(b.heading-2*a.heading)<1e-5f &&
                  std::abs((b.pitch-.09f)*2-(a.pitch-.09f))<1e-5f,"independent sensitivity");
            FirstPersonCamera slow,fast;
            for(int i=0;i<=10;++i)slow.update(source,0,i/10.,.5f,.1f,still);
            for(int i=0;i<=120;++i)fast.update(source,0,i/120.,.5f,.1f,still);
            CHECK(std::abs(slow.yaw()-fast.yaw())<1e-4f,"turn slowed at 10 fps");
            const float yaw=slow.yaw(),pitch=slow.pitch();
            slow.suspend();
            CHECK(slow.owner()==-1,"suspended eye still displayed");
            slow.update(source,0,10,1,1,orbit(1.2f));
            CHECK(slow.yaw()==yaw&&slow.pitch()==pitch,"lost orientation on resume");
            FirstPersonCamera carried=slow;
            carried.suspend();
            carried.update(source,0,10,1,1,orbit(1.2f));
            CHECK(carried.yaw()==yaw&&carried.pitch()==pitch,"a replacement renderer turned the view");
            carried.reset();
            carried.update(source,0,10,1,1,orbit(1.2f));
            CHECK(std::fabs(std::remainder(carried.yaw()-1.2f-pi,2*pi))<1e-5f,"a new level kept the old heading %f",carried.yaw());
            CHECK(carried.pitch()==.09f,"a new level kept the old pitch");
            auto away=source;
            auto teleported=carried;
            away.heroes[0].feet[2]+=19;
            teleported.update(away,0,10.02,0,0,still);
            CHECK(!teleported.jumped(carried,20),"a run counted as a teleport");
            away.heroes[0].feet[2]+=2;
            teleported=carried;
            teleported.update(away,0,10.02,0,0,still);
            CHECK(teleported.jumped(carried,20),"missed a teleport");
            CHECK(!teleported.jumped(FirstPersonCamera{},20),"entering counted as a teleport");
            CHECK(views[0].cx.load()==.5f && views[0].cy.load()==.5f,"pitch shifted reticle");
            auto moving=source;
            moving.heroes[0].action=9;
            moving.heroes[0].feet[0]=1;
            auto f=moving;
            slow.apply(ram,f,0,10.1,0,0,683);
            const float base=17+4.95f;
            CHECK(std::abs(f.view.cam_matrix[10]-base)>.001f,"missing footfall");
            for(int i=2;i<=15;++i){
                f=moving;
                slow.apply(ram,f,0,10+i*.1,0,0,683);
            }
            CHECK(std::abs(f.view.cam_matrix[10]-base)<.001f,"bob continues against wall");
        }
        // A held object on the actual hand and elbow, plus a torso that
        // should remain available to skinning but outside the draw order.
        auto word=[&](uint32_t addr,uint32_t value){
            std::memcpy(bytes.data()+(addr&0x7fffff),&value,4);
        };
        const uint32_t elbow=hero.node+0x100,wrist=elbow+0x100,weapon=wrist+0x100,tip=weapon+0x100;
        const uint32_t shoulder=tip+0x100,left=shoulder+0x100,forearm=left+0x100,upper=forearm+0x100;
        word(0x8021e3f0+0x638,weapon);
        word(shoulder+0x18,hero.node);
        word(elbow+0x18,shoulder);
        word(wrist+0x18,elbow);
        word(tip+0x18,wrist);
        word(left+0x18,forearm);
        word(forearm+0x18,upper);
        word(upper+0x18,hero.node);
        for(uint32_t node:{hero.node,elbow,wrist,weapon,shoulder,left,forearm,upper}){
            auto& obj=source.objects.emplace_back();
            obj.node=node;
            obj.world=obj.mv_raw=obj.model_view=cam_at(node>=left?-.6f:.6f,20.0f,node>=left?.4f:.1f);
            auto& part=source.hero_rig.emplace_back();
            part.node=node;part.world=obj.world;
        }
        for(int i=0;i<16;++i){
            hero.character=i;hero.kind=i&7;
            constexpr unsigned left_wrist[]={9,17,19,10,8,8,15,13,8,16,17,17,8,12,13,13};
            source.hero_rig[5].obj_id=left_wrist[i];
            word(weapon+0x18,hero.kind==7?tip:wrist);
            FirstPersonCamera rig;
            auto f=source;
            CHECK(rig.apply(ram,f,0,0,0,0,683),"missing eye for character %d",i);
            CHECK(f.first_person_slot==0 && f.view.cam_matrix[10]>20 && f.view.cam_matrix[10]<23,"eye height %d",i);
            CHECK(std::fabs(f.view.xscale-312.77f)<.1f && std::fabs(f.view.yscale-312.77f)<.1f,"95 degree first-person lens");
            const bool near_bomb=hero.kind==7;
            CHECK(f.draw_order.size()==(near_bomb?6u:7u) && !f.objects[0].first_person_arm,"original arm chain %d",i);
            if(near_bomb)CHECK(std::find(f.draw_order.begin(),f.draw_order.end(),3)==f.draw_order.end(),
                               "close arcade bomb covers the lens");
            for(unsigned k=1;k<f.objects.size();++k){
                CHECK(f.objects[k].first_person_arm,"missing limb or weapon %d",i);
                CHECK(f.objects[k].world==source.objects[k].world,"first person moved a joint");
                CHECK(f.objects[k].model_view==mat_concat(f.first_person_view,source.objects[k].world),
                      "arm and equipment must use the same lens");
            }
            for(float angle:{75.f,120.f}){
                fov.store(angle);
                auto other=source;
                FirstPersonCamera test;
                CHECK(test.apply(ram,other,0,0,0,0,683),"FOV pose");
                for(int j=0;j<12;++j){
                    const float a=j%3==2?1.f:f.view.xscale,b=j%3==2?1.f:other.view.xscale;
                    CHECK(std::abs(a*f.first_person_view[j]-b*other.first_person_view[j])<.001f,"fitted arm FOV drift");
                    for(unsigned k=1;k<f.objects.size();++k)
                        CHECK(std::abs(a*f.objects[k].model_view[j]-b*other.objects[k].model_view[j])<.001f,"arcade arm FOV drift");
                }
            }
            fov.store(120);
            f=source;
            CHECK(rig.apply(ram,f,0,.016,0,0,683)&&std::fabs(f.view.xscale-197.07f)<.1f,"first-person FOV setting");
            fov.store(95);
        }
        // Exercise non-contiguous seats, full-width lower panes and all
        // quadrants. Each player sees their own arms and everyone else's body.
        hero.kind=hero.character=0;
        source.hero_rig[5].obj_id=9;
        word(weapon+0x18,wrist);
        for(int k=0;k<4;++k){
            source.split_cam[k]=orbit(.4f*k);
            if(!k)continue;
            const unsigned offset=0x1000*k;
            auto& h=source.heroes[k];
            h=hero;h.node+=offset;h.feet[0]=k*10.f;
            word(0x8021e3f0+0x964*k+0x638,weapon+offset);
            for(unsigned i=0;i<8;++i){
                auto obj=source.objects[i];
                const auto parent=ram.u32(obj.node+0x18);
                obj.node+=offset;
                if(parent)word(obj.node+0x18,parent+offset);
                source.objects.push_back(obj);
                auto part=source.hero_rig[i];
                part.node+=offset;part.slot=k;
                source.hero_rig.push_back(part);
            }
        }
        for(unsigned mask:{10u,7u,15u})for(int mode:{split::kLayoutSide,split::kLayoutStacked}){
            split::g_layout_mode.store(mode);
            source.split_mask=mask;
            source.split_owner=__builtin_ctz(mask);
            split::Pane panes[4];
            const int n=split::layout(source,1920,1080,683,panes);
            CHECK(n==__builtin_popcount(mask),"missing split pane");
            FirstPersonCamera cameras[4];
            for(int i=0;i<n;++i){
                const auto& pane=panes[i];
                const int k=pane.player;
                auto& eye=cameras[k];
                CHECK(eye.update(source,k,0,0,0,source.split_cam[k]),"missing split eye");
                const auto before=eye;
                eye.update(source,k,.05,i%2?1:-1,0,source.split_cam[k]);
                auto f=source;
                eye.project_pane(ram,f,pane,1920,1080,683,false);
                const float pane_h_ratio=float(pane.h)/1080.f,pane_w=683.f*float(pane.w)/1920.f;
                const float want_focal=std::max(312.77436f*pane_h_ratio,.5f*pane_w/1.73205081f);
                CHECK(f.first_person_slot==k && std::fabs(f.view.cam_matrix[9]-10*k)<.001f,"wrong hero position");
                CHECK(std::fabs(f.view.xscale-want_focal)<.05f && std::fabs(f.view.yscale-want_focal)<.05f,"wrong split lens");
                CHECK(std::fabs((f.view.xcenter-256.f)/683+.5f-(pane.x+.5f*pane.w)/1920)<1e-5f &&
                      std::fabs(1-f.view.ycenter/384-(pane.y+.5f*pane.h)/1080)<1e-5f,"off-centre projection");
                CHECK(views[k].cx.load()==(pane.x+.5f*pane.w)/1920 && views[k].cy.load()==(pane.y+.5f*pane.h)/1080,
                      "reticle in wrong pane");
                for(int j=0;j<4;++j){
                    CHECK(f.objects[8*j+1].first_person_arm==(j==k),"arm mask leaked between players");
                    CHECK((std::find(f.draw_order.begin(),f.draw_order.end(),8*j)!=f.draw_order.end())==(j!=k),
                          "local torso or missing teammate");
                }
                auto prev=source;
                before.project_pane(ram,prev,pane,1920,1080,683,true);
                CHECK(std::fabs(prev.view.cam_matrix[6]-source.split_cam[k][6]*std::cos(.09f))<1e-5f &&
                      mat_rotation_angle_deg(prev.view.cam_matrix,f.view.cam_matrix)>1,"wrong pane history");
                views[k].yaw.store(eye.yaw());views[k].pitch.store(eye.pitch());
                active.store(mask);
                const auto capture=mat_rigid_inverse(FirstPersonCamera::capture_view(source,k,source.split_cam[k]));
                CHECK(mat_rotation_angle_deg(capture,f.view.cam_matrix)<.1f,"cull heading disagrees with eye");
                CHECK(source.first_person_slot==-1 && !source.objects[8*k+1].first_person_arm,"mutated shared frame");
            }
        }
        // A teammate's camera can cut while the drawn one stays.
        {
            auto next=source;
            CHECK(!split::pane_jumped(source,next,2,20,25),"still pane reset its history");
            next.split_cam[2][9]+=19;
            CHECK(!split::pane_jumped(source,next,2,20,25),"moving pane reset its history");
            next.split_cam[2][9]+=2;
            CHECK(split::pane_jumped(source,next,2,20,25) && !split::pane_jumped(source,next,1,20,25),"missed a pane's respawn");
            next.split_cam[1]=orbit(1.2f);
            CHECK(split::pane_jumped(source,next,1,20,25),"missed a pane's turn");
            next.split_mask&=~4u;
            CHECK(!split::pane_jumped(source,next,2,20,25),"a pane that left still counts");
        }
        // The reticle sits on the pane's projection centre in the window,
        // including the bars around a picture of another shape.
        for(auto [w,h]:{std::pair{1920.f,1080.f},{1280.f,1024.f},{1000.f,1000.f},{2560.f,1080.f}}){
            const float aspect=16/9.f,pw=std::min(w,h*aspect),ph=std::min(h,w/aspect);
            views[1].cx.store(.25f);views[1].cy.store(.75f);views[1].width.store(.5f);views[1].height.store(.5f);
            const auto at=spot(views[1],w,h,aspect);
            CHECK(std::fabs(at.x-((w-pw)/2+.25f*pw))<.01f && std::fabs(at.y-((h-ph)/2+.75f*ph))<.01f,"reticle off the pane at %gx%g",w,h);
            CHECK(std::fabs(at.width-pw/2)<.01f && std::fabs(at.height-ph/2)<.01f,"reticle size at %gx%g",w,h);
            const auto whole=spot(views[1],w,h,0);
            CHECK(whole.x==.25f*w && whole.y==.75f*h,"no picture yet: the window");
        }
        // An online guest gets a full-screen pane even when someone else
        // owns the drawn camera. A second local seat splits this PC only.
        split::Pane online[4];
        split::g_view_mask.store(8);
        CHECK(split::layout(source,1920,1080,683,online)==1 && online[0].player==3 &&
              online[0].zoom==1 && online[0].w==1920,"online guest full view");
        split::g_view_mask.store(10);
        CHECK(split::layout(source,1920,1080,683,online)==2 && online[0].player==1 &&
              online[1].player==3,"remote seats leaked into local panes");
        split::g_view_mask.store(1);
        CHECK(!split::active(source),"online owner should use the shared render path");
        split::g_view_mask.store(0);
        active.store(0);
        split::g_layout_mode.store(split::kLayoutAuto);
        // Single-screen Hor+ HFOV/VFOV across 16:9, 4:3 and 21:9, plus splitscreen
        // pane HFOV cap, natural VFOV and non-double-shrunk viewmodel framing.
        {
            constexpr float rad2deg=180.f/pi;
            auto fov_deg=[&](float span,float scale){return 2.f*std::atan(.5f*span/scale)*rad2deg;};
            fov.store(95.f);
            struct AspectCase { const char* name; float game_w, want_hfov, want_vfov; };
            for(const auto& c:std::array<AspectCase,3>{{
                {"16:9", 384.f*16.f/9.f, 95.0f, 63.09f},
                {"4:3",  512.f,          78.62f, 63.09f},
                {"21:9", 384.f*2560.f/1080.f, 111.01f, 63.09f},
            }}){
                auto f=source;
                f.view.xscale=420.f; f.view.yscale=360.f; // non-square arcade input must still yield square FP focal length
                FirstPersonCamera eye;
                CHECK(eye.apply(ram,f,0,0,0,0,c.game_w),"single-screen %s eye",c.name);
                CHECK(std::fabs(f.view.xscale-f.view.yscale)<1e-4f,"FP xscale/yscale diverged on %s",c.name);
                const float hfov=fov_deg(c.game_w,f.view.xscale),vfov=fov_deg(384.f,f.view.yscale);
                CHECK(std::fabs(hfov-c.want_hfov)<.15f,"single-screen %s HFOV %.2f != %.2f",c.name,hfov,c.want_hfov);
                CHECK(std::fabs(vfov-c.want_vfov)<.15f,"single-screen %s VFOV %.2f != %.2f",c.name,vfov,c.want_vfov);
            }
            // Minimal HUD (band=false) avoids the 0.88x shrink and +0.12 lift reserved for arcade bottom plates.
            {
                auto with_band=source,no_band=source;
                FirstPersonCamera eye;
                CHECK(eye.update(source,0,0,0,0,still),"hud band eye");
                eye.project(ram,with_band,384.f*16.f/9.f,1.f,256.f,192.f,384.f,true);
                eye.project(ram,no_band,384.f*16.f/9.f,1.f,256.f,192.f,384.f,false);
                CHECK(with_band.first_person_lift>.1f && with_band.first_person_zoom<.9f,"arcade HUD viewmodel band");
                CHECK(no_band.first_person_lift==0.f && std::fabs(no_band.first_person_zoom-1.f)<1e-4f,"minimal HUD viewmodel unshrunk");
            }
            // Splitscreen 2P side-by-side (16:9), 2P stacked (16:9 & 21:9), and 4P quadrants (16:9).
            struct SplitCase { const char* name; unsigned mask; int mode; unsigned w, h; float fov_set, min_vfov, max_vfov, min_vm_zoom; };
            for(const auto& c:std::array<SplitCase,6>{{
                {"2P side 16:9 @95",     3u,  split::kLayoutSide,    1920, 1080,  95.f, 62.5f, 63.6f, .68f},
                {"2P stacked 16:9 @95",  3u,  split::kLayoutStacked, 1920, 1080,  95.f, 50.0f, 64.0f, .48f},
                {"2P stacked 21:9 @95",  3u,  split::kLayoutStacked, 2560, 1080,  95.f, 38.0f, 64.0f, .48f},
                {"4P quad 16:9 @95",    15u,  split::kLayoutAuto,    1920, 1080,  95.f, 62.5f, 63.6f, .48f},
                {"2P stacked 16:9 @120", 3u,  split::kLayoutStacked, 1920, 1080, 120.f, 50.0f, 90.0f, .48f},
                {"2P stacked 21:9 @120", 3u,  split::kLayoutStacked, 2560, 1080, 120.f, 38.0f, 90.0f, .48f},
            }}){
                fov.store(c.fov_set);
                split::g_layout_mode.store(c.mode);
                auto split_src=source;
                split_src.split_mask=c.mask;
                split_src.split_owner=__builtin_ctz(c.mask);
                const float game_w=384.f*float(c.w)/float(c.h);
                split::Pane panes[4];
                const int n=split::layout(split_src,c.w,c.h,game_w,panes);
                CHECK(n==__builtin_popcount(c.mask),"layout count for %s",c.name);
                for(int i=0;i<n;++i){
                    FirstPersonCamera eye;
                    CHECK(eye.update(split_src,panes[i].player,0,0,0,split_src.split_cam[panes[i].player]),"eye for %s pane %d",c.name,i);
                    auto f=split_src;
                    eye.project_pane(ram,f,panes[i],c.w,c.h,game_w,false);
                    const float pw=game_w*float(panes[i].w)/float(c.w),ph=384.f*float(panes[i].h)/float(c.h);
                    const float hfov=fov_deg(pw,f.view.xscale),vfov=fov_deg(ph,f.view.yscale);
                    CHECK(hfov<=120.5f,"%s pane %d HFOV %.2f exceeded 120 deg cap",c.name,i,hfov);
                    CHECK(vfov>=c.min_vfov && vfov<=c.max_vfov,"%s pane %d VFOV %.2f outside [%.1f, %.1f]",c.name,i,vfov,c.min_vfov,c.max_vfov);
                    CHECK(f.first_person_zoom>=c.min_vm_zoom,"%s pane %d viewmodel zoom %.3f shrunk below %.3f",c.name,i,f.first_person_zoom,c.min_vm_zoom);
                }
            }
            fov.store(95.f);
            split::g_layout_mode.store(split::kLayoutAuto);
        }
        // First-person frustum culling (select_draw_distance with eye_fov_deg): uses FP FOV and 0.035 near plane
        // directly instead of overhead v.xscale, keeping off-axis turn targets while culling objects far behind.
        {
            const uint32_t objdef=0x80290000u;
            auto put_f32=[&](uint32_t addr,float val){std::memcpy(bytes.data()+(addr&0x7fffff),&val,4);};
            put_f32(objdef+0x00,0.f);     // no draw-distance limit
            put_f32(objdef+0x04,1.f);     // bounding radius 1
            word(objdef+0x08,1u);         // 1 LOD
            put_f32(objdef+0x0C,0.f);
            word(objdef+0x10,0u);
            SceneFrame cull_frame;
            cull_frame.view.xscale=cull_frame.view.yscale=900.f; // narrow overhead camera must not narrow FP frustum
            cull_frame.view.xcenter=256.f; cull_frame.view.ycenter=192.f;
            cull_frame.view.clip_xmin=0; cull_frame.view.clip_xmax=512; cull_frame.view.clip_ymin=0; cull_frame.view.clip_ymax=384;
            cull_frame.view.near_z=4.0f;  // large overhead near plane must not cull close FP geometry
            cull_frame.view.tan_h=256.f/900.f; cull_frame.view.tan_v=192.f/900.f;
            auto add_obj=[&](uint32_t node,float x,float y,float z){
                auto& o=cull_frame.objects.emplace_back();
                o.node=node; o.objdef=objdef; o.vis=0; // culled by arcade overhead camera
                o.world=o.model_view=o.mv_raw=cam_at(x,y,z);
            };
            add_obj(1u,  0.f,  0.f,  0.2f);  // very close in front of FP near plane (inside 32u sphere & past 0.035 near_z)
            add_obj(2u, 60.f,  0.f, 40.f);   // ~56 deg off-axis at 72u: inside 95 deg + turn margin, outside narrow overhead
            add_obj(3u,  0.f,  0.f, -60.f);  // far behind the eye: must be culled
            const Mat34 eye_id=still;
            const uint32_t kept=select_draw_distance(ram,cull_frame,16.f/9.f,1.15f,true,kDrawExtended,&eye_id,95.f);
            auto has_node=[&](uint32_t id){
                return std::any_of(cull_frame.objects.begin(),cull_frame.objects.end(),[&](const SceneObject& o){return o.node==id;});
            };
            CHECK(kept==2u && has_node(1u) && has_node(2u) && !has_node(3u),"FP frustum cull kept=%u",kept);
            // Wide FOV on 21:9 where half_h + turn_margin >= 90 deg must not wrap tangent negative.
            cull_frame.objects.clear();
            add_obj(10u, 80.f, 0.f, 10.f);   // 83 deg off-axis in front hemisphere
            add_obj(11u,  0.f, 0.f, 80.f);   // straight ahead
            add_obj(12u,  0.f, 0.f, -80.f);  // far behind
            const uint32_t kept_wide=select_draw_distance(ram,cull_frame,2560.f/1080.f,1.15f,true,kDrawMax,&eye_id,120.f);
            CHECK(kept_wide==2u && has_node(10u) && has_node(11u) && !has_node(12u),"21:9 120 deg FP frustum cull kept=%u",kept_wide);
        }
    }
    {
        Sim s;
        s.rig.set_zoom(0, .4f);
        s.rig.set_fov_scale(1.3f);
        CHECK(s.step(still,false,true).identity, "saved view displaced an opening scripted camera");
    }
    {
        SceneFrame f;
        f.state.game_state = 0x400B;
        f.camera.index = 2;
        f.camera.mode = 2;
        CHECK(camera_flying_in(f), "first frame missed the approach");
        f.state.game_state = 0x400F;
        CHECK(camera_flying_in(f), "level title lost the approach");
        f.camera.index = 0;
        CHECK(!camera_flying_in(f), "follow camera still flying in");
        Sim s;
        s.rig.set_zoom(0, .5f);
        s.rig.set_zoom(1, 1.5f);
        for (int i=0;i<2;++i) {
            s.rig.begin_frame(1+i*kDt, s.sx, s.sy, true);
            for (int k=0;k<2;++k) {
                const float depth = k ? 30.f : 24.f;
                const auto r = s.rig.pose(k, still, depth, kHalf, i==1, true, i ? 0.f : depth);
                CHECK(std::fabs(depth-r.cn[11]-(k ? 20.f : 48.f))<1e-4f, "split handoff changed pane %d", k);
            }
        }
    }
    // Camera 2 crosses the courtyard to camera 0. The last frame of the
    // descent, the first follow frame and the resting view should agree.
    for (int hz : {30, 60, 144}) for (float zoom : {0.4f, 0.75f, 1.f, 1.6f}) {
        Sim s;
        s.rig.set_zoom(0, zoom);
        s.rig.set_zoom(2, 0.6f);
        s.rig.set_fov_scale(1.3f);
        s.rig.begin_frame(0, s.sx, s.sy, true, false);
        CHECK(s.rig.pose(0, still, 24, kHalf, false).identity, "zoom leaked into map");
        float last = 1e5f;
        s.sy[0] = -1; // held over the load, ignored throughout the title shot
        for (int i = 0; i <= hz; ++i) {
            const float depth = 24.f + 97.f * (1.f - float(i)/hz);
            s.rig.begin_frame(1 + double(i)/hz, s.sx, s.sy, i==0);
            const auto r = s.rig.pose_shared(0, cam_at(0,0,-depth), depth, kHalf, false, true, 24);
            const float distance = depth - r.cn[11];
            CHECK(distance <= last + 1e-4f && distance >= 24.f/zoom - 1e-4f, "fly-in reversed at %d Hz, %.2fx",hz,zoom);
            CHECK(std::fabs(r.zoom - 1.f/1.3f) < 1e-5f, "fly-in FOV changed");
            if (!i) CHECK(r.cn[11]==0, "wide establishing shot displaced");
            last = distance;
        }
        s.rig.begin_frame(2.0 + .5/hz, s.sx, s.sy, false);
        const auto dip = s.rig.pose_shared(0, cam_at(0,0,-23.5f), 23.5f, kHalf, false, true, 24);
        CHECK(std::fabs(23.5f-dip.cn[11]-last)<1e-4f, "title overshoot displaced the landing");
        s.sy[0] = 0;
        for (int i=0; i<hz; ++i) {
            s.rig.begin_frame(2 + double(i+1)/hz, s.sx, s.sy, !i);
            const auto r = s.rig.pose_shared(0, cam_at(0,0,-24), 24, kHalf, true, true);
            CHECK(std::fabs(24-r.cn[11]-last)<1e-4f && std::fabs(r.zoom-1.f/1.3f)<1e-5f, "second camera move after landing");
        }
        s.rig.force(0, zoom, .6f);
        s.rig.begin_frame(3, s.sx, s.sy, true, false);
        CHECK(s.rig.pose(0, still, 24, kHalf, false).identity, "old pan or zoom leaked into next menu");
        s.rig.begin_frame(3.01, s.sx, s.sy, true);
        auto a = s.rig.pose(0, still, 24, kHalf, true);
        auto b = s.rig.pose(2, still, 24, kHalf, true);
        CHECK(a.shift==0 && a.dolly_zoom==1.f && b.dolly_zoom==1.f &&
              s.rig.target_zoom(0)==1.f && s.rig.target_zoom(2)==1.f,
              "direct split spawn inherited the previous round's zoom");
        for(int i=1;i<=hz;++i) {
            s.rig.begin_frame(3.01+double(i)/hz,s.sx,s.sy,false);
            CHECK(s.rig.pose(0,still,24,kHalf,true).dolly_zoom==1.f,"zoom drift after round reset");
        }
    }
    // The title and follow eyes can differ even at identical focus depth.
    // Include a second correction just after the camera-index cut.
    for (int hz : {30, 60, 144}) for (float zoom : {.4f, 1.f, 1.6f}) {
        Sim s;
        s.rig.set_zoom(0, zoom);
        s.rig.set_smoothing(0);
        s.rig.begin_frame(0, s.sx, s.sy, true);
        auto eye = mat_concat(orbit(0), s.rig.pose_shared(0, orbit(0), kDepth, kHalf, false, true, kDepth).cn);
        for (int i = 1; i <= hz; ++i) {
            s.rig.begin_frame(double(i)/hz, s.sx, s.sy, i==1);
            auto target = orbit(i <= hz/10 ? .09f : .08f);
            target[10] = 8;
            auto r = s.rig.pose_shared(0, target, kDepth, kHalf, true, true);
            auto next = mat_concat(target, r.cn);
            CHECK(std::fabs(next[10]-eye[10]) < 24.f/hz, "landing height jump at %d Hz", hz);
            CHECK(std::fabs(next[6]-eye[6]) < .30f/hz, "landing turn jump at %d Hz", hz);
            CHECK(std::fabs(next[9]-eye[9]) < 90.f/(hz*zoom), "landing eye jump at %d Hz", hz);
            if (i >= .56f*hz) CHECK(next[10]==8 && std::fabs(next[6]-target[6])<1e-6f, "landing failed to settle");
            eye = next;
        }
    }
    for (bool gap : {false,true}) {
        Sim s;
        s.rig.begin_frame(0, s.sx, s.sy, true);
        s.rig.pose(0, still, kDepth, kHalf, false, true, kDepth);
        s.rig.begin_frame(gap ? 1 : kDt, s.sx, s.sy, true);
        CHECK(s.rig.pose(0, cam_at(gap ? 3 : 500,0,0), kDepth, kHalf, true).identity,
              "landing blended across a gap or teleport");
    }
    {   // Shared P4 is moving with a chosen zoom when a human takes over P1.
        Sim s;
        s.rig.force(3, 1.45f, 0);
        auto shared = [&](int owner, int frame, bool cut = false) {
            s.rig.begin_frame(frame / 60., s.sx, s.sy, cut);
            return s.rig.pose_shared(owner, cam_at(.1f*frame,0,0), 24, kHalf, true, true);
        };
        RigPose before;
        for (int i=0; i<90; ++i) before=shared(3,i);
        auto after=shared(0,90);
        CHECK(std::fabs(after.dolly_zoom-before.dolly_zoom)<.001f, "shared handoff changed zoom immediately");
        CHECK(after.zoom==1.f && before.zoom==1.f, "right-stick zoom altered FOV");
        CHECK(std::fabs(after.cn[9]-before.cn[9])<.001f && before.cn[9]<-.1f, "shared handoff dropped follow lag");
        for (int i=91; i<=210; ++i) {
            const auto r=shared(0,i);
            CHECK(r.dolly_zoom<=after.dolly_zoom && r.dolly_zoom>=1.f, "shared handoff overshoot");
            CHECK(r.zoom==1.f, "handoff altered FOV");
            after=r;
        }
        CHECK(after.dolly_zoom==1.f && std::fabs(s.rig.zoom(3)-1.45f)<1e-5f, "handoff lost a player's zoom");
        CHECK(shared(3,211,true).cn[9]==0.f,"carried lag across a camera cut");
    }
    {   // A shared stretch after split play starts with that player's own view.
        Sim s;
        s.rig.force(1,1.25f,0); s.rig.force(3,.85f,0);
        s.rig.begin_frame(0,s.sx,s.sy,false);
        s.rig.pose_shared(1,still,24,kHalf,true,true);
        s.rig.begin_frame(kDt,s.sx,s.sy,false);
        for(int k : {1,3}) s.rig.pose(k,still,24,kHalf,true);
        s.rig.begin_frame(2*kDt,s.sx,s.sy,false);
        CHECK(std::fabs(s.rig.pose_shared(3,still,24,kHalf,true,true).dolly_zoom-.85f)<1e-5f,"borrowed another pane's zoom");
    }
    // A turn about a stationary hero should keep the hero centred, including
    // a direction reversal and a stop. Measure in fractions of the full width.
    for (int level : {1,2}) for (int hz : {30,60,144}) {
        Sim s; s.rig.set_smoothing(level);
        float drift = 0, bob = 0, eased = 0;
        for (int i = -hz; i < 3*hz; ++i) {
            const float t = std::clamp(float(i)/hz, 0.f, 2.f);
            const auto cam = orbit(1.f - std::fabs(1.f - t));
            const auto r = s.step(cam, true, false, 1.f/hz);
            const auto view = mat_rigid_inverse(mat_concat(cam, r.cn));
            drift = std::max(drift, std::fabs(view[9]) / (2*kHalf*view[11]));
            bob = std::max(bob, std::fabs(view[11]/kDepth - 1));
            eased = std::max(eased, std::fabs(r.cn[6]));
        }
        if (trace) std::printf("orbit %d at %d Hz: peak drift %.5f%%, depth change %.5f%%\n",level,hz,100*drift,100*bob);
        CHECK(drift < 0.001f && bob < 0.001f && eased > .005f, "orbit %d at %d Hz: drift %.5f bob %.5f turn %.5f",level,hz,drift,bob,eased);
    }
    {
        // Two published views, with different ranges and viewing directions.
        std::vector<uint8_t> ram(kGuestRamSize);
        auto write = [&](size_t address, auto value) {
            static_assert(sizeof(value)==4);
            std::memcpy(ram.data()+address, &value, 4);
        };
        write(0xE000,0x314C5053u); write(0xE004,1u); write(0xE008,10u); write(0xE010,1u);
        for (int k : {1,3}) {
            const auto cam = k==1 ? still : orbit(.8f);
            const size_t rec = 0xE040 + 0x140*k;
            for (int i=0; i<12; ++i) write(rec+4+4*i,cam[i]);
            for (int i=0; i<3; ++i) write(rec+0xF8+4*i,cam[9+i]+cam[6+i]*(k==1 ? 24.f : 56.f));
        }
        auto capture = std::make_unique<SceneCapture>();
        SceneFrame f;
        capture->capture(ram.data(),f);
        CHECK(f.split_depth[1]==24 && std::fabs(f.split_depth[3]-56.f)<1e-4f,"wrong per-player camera depth");
        {   // effects in player 4's pane centre on player 4, not on the drawn camera's player
            float at[3]={};
            const auto far_cam=orbit(.8f);
            CHECK(split::follow_target(f,3,at) && std::hypot(at[0]-far_cam[9]-56.f*far_cam[6],at[1]-far_cam[10]-56.f*far_cam[7],at[2]-far_cam[11]-56.f*far_cam[8])<1e-3f,"wrong follow target");
            CHECK(!split::follow_target(f,0,at) && !split::follow_target(f,-1,at),"follow target of a player without a camera");
        }
        for (unsigned flag : {0x21CC4Cu,0x157168u}) {
            write(flag,1u);
            capture->capture(ram.data(),f);
            CHECK(f.split_mode && !f.split_mask && !f.split_depth[3],"scripted camera kept split panes");
            write(flag,0u);
            capture->capture(ram.data(),f);
            CHECK(f.split_mask==10 && f.split_depth[1]==24,"split did not resume after scripted camera");
        }
        write(0x21CC18,4u);
        capture->capture(ram.data(),f);
        CHECK(!f.split_mask && !f.split_depth[3],"stale depth survived a camera change");
    }
    {
        SceneFrame a,b,out;
        a.serial=1; b.serial=2; a.view.active=b.view.active=true;
        a.view.cam_matrix=b.view.cam_matrix=still;
        a.split_mask=10; b.split_mask=14; a.split_owner=b.split_owner=1;
        a.split_cam[1]=b.split_cam[1]=still;
        a.split_cam[3]=still; b.split_cam[3]=orbit(.3f);
        b.split_cam[3][9]=4; b.split_cam[3][11]=0;
        a.split_depth[3]=30; b.split_depth[3]=50;
        SceneInterpolator interp;
        interp.interpolate(a,b,.25f,out);
        CHECK(out.split_mask==10 && out.split_depth[3]==35 && out.split_cam[3][9]==1,"existing pane stalled on join");
        CHECK(std::fabs(out.split_cam[3][6]-std::sin(.075f))<1e-5f,"pane turn lost rigid rotation");
        b.split_cam[3][9]=500;
        interp.interpolate(a,b,.25f,out);
        CHECK(out.split_cam[3][9]==0 && out.split_depth[3]==30,"pane glided across a respawn");
        interp.interpolate(a,b,.75f,out);
        CHECK(out.split_cam[3][9]==500 && out.split_depth[3]==50,"pane missed respawn");
    }
    {
        float lag=0;
        for(int hz:{30,60,144}){
            Sim s;FootTrail trail;int steps=0;
            auto stamp=[&](float,float z,float,float wave,float,float){
                if(wave){CHECK((z>0)==(steps%2==0),"alternating boots");++steps;}
            };
            for(int i=0;i<hz;++i)s.step(still,true,false,1.f/hz);
            RigPose r;
            for(int i=0;i<=hz;++i){
                const float x=10.f*i/hz;
                trail.advance(x,0,false,stamp);
                r=s.step(cam_at(x,0,0),true,false,1.f/hz);
            }
            trail.advance(10,0,false,stamp);trail.advance(100,0,false,stamp);
            CHECK(steps==10,"steps at %d Hz: %d",hz,steps);
            if(hz==30)lag=r.cn[9];
            CHECK(std::fabs(lag-r.cn[9])<.03f,"camera lag at %d Hz: %.4f vs %.4f",hz,r.cn[9],lag);
        }
    }
    {   // ---- surface simulation: the same number of wave steps per second of game time at every display rate
        for(int hz:{20,30,59,60,75,144,240,480}){
            RippleSteps steps;unsigned total=0,most=0;
            for(int i=0;i<4*hz;++i){const unsigned n=steps.advance(1.f/hz,false);total+=n;most=std::max(most,n);}
            CHECK(total>=239 && total<=241,"ripple steps at %d Hz: %u in 4 s",hz,total);
            CHECK(most<=RippleSteps::kMax,"ripple steps at %d Hz: %u in one frame",hz,most);
        }
        RippleSteps steps;
        CHECK(steps.advance(0,false)==0 && steps.advance(.004f,true)==1 && steps.advance(.004f,false)==0,"a paused frame steps nothing, a reset steps once");
        CHECK(steps.advance(5.f,false)==RippleSteps::kMax && steps.advance(.001f,false)==0,"a hitch is not caught up");
    }
    {   // ---- rest: nothing held, camera still: identity and no extra cull beyond the smoothing margin
        Sim s; s.rig.set_smoothing(0);
        RigPose r; for (int i = 0; i < 240; ++i) r = s.step(still);
        CHECK(r.identity, "rest is not identity");
        CHECK(s.rig.cull_need() == 1.0f, "rest needs cull %.3f", s.rig.cull_need());
        CHECK(!s.rig.moving(), "rest is moving");
    }
    {   // ---- zoom: forward dollies in monotonically while preserving default FOV, stays when released, limits hold, no overshoot
        Sim s; s.rig.set_smoothing(0);
        for (int i = 0; i < 120; ++i) s.step(still);              // ease in
        s.sy[0] = -1.0f;
        float last = 1.0f, t_full = 0, zv = 0, zjerk = 0;
        for (int i = 0; i < 480; ++i) {
            const RigPose r = s.step(still);
            { const float v = (std::log2(r.dolly_zoom) - std::log2(last)) / kDt; if (i > 0) zjerk = std::max(zjerk, std::fabs(v - zv) / kDt); zv = v; }
            CHECK(r.zoom == 1.0f, "right-stick zoom-in altered FOV: %.4f", r.zoom);
            CHECK(r.dolly_zoom >= last - 1e-5f, "zoom in not monotonic at %d", i);
            CHECK(r.dolly_zoom <= s.rig.tuning.zoom_in + 1e-4f, "zoom beyond limit %.4f", r.dolly_zoom);
            if (!t_full && r.dolly_zoom > 0.99f * s.rig.tuning.zoom_in) t_full = (i + 1) * kDt;
            if (trace && i % 12 == 0) std::printf("zoom-in %.3f %.4f\n", (i + 1) * kDt, r.dolly_zoom);
            last = r.dolly_zoom;
        }
        if (trace) std::printf("zoom 1x -> max in %.2f s\n", t_full);
        if (trace) std::printf("zoom peak acceleration %.1f octaves/s^2 (an uneased stick: %.0f)\n", zjerk, s.rig.tuning.zoom_rate / kDt);
        CHECK(zjerk < 12.0f, "zoom start is not eased: %.1f", zjerk);
        CHECK(t_full > 0.7f && t_full < 1.8f, "zoom travel time %.2f", t_full);
        s.sy[0] = 0.0f;
        RigPose r; for (int i = 0; i < 600; ++i) r = s.step(still);
        CHECK(std::fabs(r.dolly_zoom - s.rig.tuning.zoom_in) < 1e-3f, "zoom did not stay: %.4f", r.dolly_zoom);
        CHECK(r.zoom == 1.0f && r.cn[11] > 0.35f * kDepth, "zoom-in did not dolly physically with constant FOV: z=%.3f cn11=%.2f", r.zoom, r.cn[11]);
        CHECK(!s.rig.moving(), "held zoom still moving");
        s.sy[0] = 1.0f;
        for (int i = 0; i < 900; ++i) {
            r = s.step(still);
            CHECK(r.zoom == 1.0f, "right-stick zoom-out altered FOV: %.4f", r.zoom);
            CHECK(r.dolly_zoom >= s.rig.tuning.zoom_out - 1e-4f, "zoom below limit %.4f", r.dolly_zoom);
        }
        CHECK(std::fabs(r.dolly_zoom - s.rig.tuning.zoom_out) < 1e-3f, "zoom out limit not reached: %.4f", r.dolly_zoom);
        CHECK(r.cn[11] < -1.4f * kDepth, "zoom-out did not dolly back physically: cn11=%.2f", r.cn[11]);
        CHECK(s.rig.cull_need() >= 1.0f / s.rig.tuning.zoom_out - 1e-3f, "cull need %.3f too small for zoom out", s.rig.cull_need());
        // a short tap near 1x settles on exactly 1x
        Sim d; d.rig.set_smoothing(0);
        for (int i = 0; i < 120; ++i) d.step(still);
        d.sy[0] = -0.5f; for (int i = 0; i < 8; ++i) d.step(still);
        d.sy[0] = 0.0f; for (int i = 0; i < 600; ++i) r = d.step(still);
        CHECK(r.identity, "detent did not settle on 1x: %.5f", r.dolly_zoom);
    }
    {   // ---- pan: follows the stick, returns to the centre without overshoot, stays within its share of the picture
        Sim s; s.rig.set_smoothing(0);
        for (int i = 0; i < 120; ++i) s.step(still);
        s.sx[0] = 1.0f;
        const float full = s.rig.tuning.pan_max;
        float last = 0, t90 = 0, pv = 0, pacc = 0;
        for (int i = 0; i < 240; ++i) {
            const RigPose r = s.step(still);
            { const float v = (r.shift - last) / kDt; if (i > 0) pacc = std::max(pacc, std::fabs(v - pv) / kDt); pv = v; }
            CHECK(r.shift >= last - 1e-5f && r.shift <= full + 1e-4f, "pan out overshoot %.4f of %.4f", r.shift, full);
            if (!t90 && r.shift > 0.9f * full) t90 = (i + 1) * kDt;
            if (trace && i % 6 == 0) std::printf("pan-out %.3f %.4f\n", (i + 1) * kDt, r.shift / full);
            last = r.shift;
        }
        CHECK(t90 > 0.25f && t90 < 0.7f, "pan out time %.2f", t90);
        CHECK(s.rig.cull_need() >= 1.0f + s.rig.tuning.pan_max - 1e-3f, "cull need %.3f too small for the pan", s.rig.cull_need());
        s.sx[0] = 0.0f;
        float t10 = 0, racc = 0; RigPose r;
        for (int i = 0; i < 480; ++i) {
            r = s.step(still);
            { const float v = (r.shift - last) / kDt; racc = std::max(racc, std::fabs(v - pv) / kDt); pv = v; }
            CHECK(r.shift <= last + 1e-5f && r.shift >= -1e-5f, "pan return overshoot %.5f", r.shift);
            if (!t10 && r.shift < 0.1f * full) t10 = (i + 1) * kDt;
            if (trace && i % 6 == 0 && i < 180) std::printf("pan-back %.3f %.4f\n", (i + 1) * kDt, r.shift / full);
            last = r.shift;
        }
        if (trace) std::printf("pan out 90%% in %.2f s, back to 10%% in %.2f s\n", t90, t10);
        if (trace) std::printf("pan peak acceleration: out %.1f, back %.1f (share of the travel per s^2)\n", pacc / full, racc / full);
        CHECK(racc / full < 12.0f, "pan return is not gentle: %.1f", racc / full);
        CHECK(t10 > 0.4f && t10 < 1.2f, "pan return time %.2f", t10);
        CHECK(r.identity && !s.rig.moving(), "pan did not come to rest");
        // a push that is mostly sideways does not zoom; the camera itself never moves (a lens shift)
        s.sx[0] = 0.9f; s.sy[0] = 0.3f;
        for (int i = 0; i < 120; ++i) r = s.step(still);
        CHECK(r.zoom == 1.0f, "sideways push zoomed: %.4f", r.zoom);
        CHECK(r.shift > 0.2f && r.cn[9] == 0.0f && r.cn[10] == 0.0f && r.cn[11] == 0.0f, "pan moved the camera");
    }
    for (int level = 1; level <= 2; ++level) {   // ---- smoothing: a camera that starts, runs and stops
        Sim s; s.rig.set_smoothing(level);
        for (int i = 0; i < 120; ++i) s.step(still);
        const float speed = 120.0f;                                // world units per second, sideways
        const float limit = s.rig.tuning.lag_limit[level] * kDepth * kHalf;
        float x = 0, worst = 0, prev_shown = 0, max_accel = 0, prev_v = 0;
        for (int i = 0; i < 360; ++i) {
            // the arcade camera: steps at 30 Hz, linear between (as the interpolator shows it)
            const float tt = (i + 1) * kDt;
            x = tt < 1.5f ? speed * tt : speed * 1.5f;
            const RigPose r = s.step(cam_at(x, 0, 0));
            const float shown = x + r.cn[9], v = (shown - prev_shown) / kDt;
            worst = std::max(worst, std::fabs(r.cn[9]));
            if (i > 0) max_accel = std::max(max_accel, std::fabs(v - prev_v) / kDt);
            CHECK(shown <= x + 1e-2f, "level %d: smoothed camera ahead of the game's", level);
            CHECK(v > -1e-2f * speed, "level %d: smoothed camera went backwards", level);
            if (trace && i % 12 == 0) std::printf("smooth%d %.3f game %.2f shown %.2f lag %.2f\n", level, tt, x, shown, -r.cn[9]);
            prev_shown = shown; prev_v = v;
        }
        CHECK(worst <= 1.25f * limit, "level %d: lag %.3f beyond limit %.3f", level, worst, limit);
        if (trace) std::printf("smooth%d: worst lag %.2f of limit %.2f (%.1f%% of half width), peak accel %.0f (game: %.0f)\n", level, worst, limit,
                               100.0f * worst / (kDepth * kHalf), max_accel, speed / kDt);
        CHECK(max_accel < 0.25f * speed / kDt, "level %d: start is not eased", level);
        RigPose r; for (int i = 0; i < 480; ++i) r = s.step(cam_at(x, 0, 0));
        CHECK(r.identity && !s.rig.moving(), "level %d: did not converge (%.5f)", level, r.cn[9]);
        r = s.step(cam_at(x + 5000.0f, 0, 0));                     // a cut: no glide across the level
        CHECK(r.identity, "level %d: cut did not snap", level);
        for (int i = 0; i < 60; ++i) s.step(cam_at(x + 5000.0f, 0, 0));
        r = s.step(cam_at(x + 5020.0f, 0, 0), true, true);         // the driver's history reset
        CHECK(r.identity, "level %d: driver cut did not snap", level);
    }
    {   // ---- outside gameplay the rig fades out and the stick does nothing; the zoom is there again afterwards
        Sim s; s.rig.set_smoothing(1);
        for (int i = 0; i < 120; ++i) s.step(still);
        s.sy[0] = -1.0f; for (int i = 0; i < 360; ++i) s.step(still);
        s.sy[0] = 0.0f;
        RigPose r; for (int i = 0; i < 120; ++i) r = s.step(still, false);
        CHECK(r.identity, "rig not off outside gameplay: zoom %.3f", r.zoom);
        s.sy[0] = 1.0f; for (int i = 0; i < 240; ++i) s.step(still, false);
        s.sy[0] = 0.0f; for (int i = 0; i < 240; ++i) r = s.step(still);
        CHECK(std::fabs(r.dolly_zoom - s.rig.tuning.zoom_in) < 1e-3f, "zoom not kept across a movie: %.3f", r.dolly_zoom);
    }
    {   // ---- players are independent
        Sim s; s.rig.set_smoothing(0);
        for (int i = 0; i < 60; ++i) { s.step(still); s.rig.pose(2, still, kDepth, kHalf, true); }
        s.sy[2] = -1.0f;
        for (int i = 0; i < 240; ++i) { s.step(still); s.rig.pose(2, still, kDepth, kHalf, true); }
        CHECK(s.rig.zoom(0) == 1.0f && s.rig.zoom(2) > 1.3f, "players not independent: %.3f %.3f", s.rig.zoom(0), s.rig.zoom(2));
    }
    {   // ---- wider zoom-out limit (0.4x) and seeded zoom within the round
        Sim s; s.rig.set_smoothing(0);
        CHECK(s.rig.tuning.zoom_out <= 0.40f + 1e-4f, "zoom_out limit not extended: %.3f", s.rig.tuning.zoom_out);
        s.rig.set_zoom(0, 0.45f);
        CHECK(std::fabs(s.rig.target_zoom(0) - 0.45f) < 1e-4f, "seeded target_zoom wrong: %.4f", s.rig.target_zoom(0));
        RigPose r; for (int i = 0; i < 120; ++i) r = s.step(still);
        CHECK(std::fabs(r.dolly_zoom - 0.45f) < 1e-3f && r.zoom == 1.0f, "seeded zoom not applied as constant-FOV dolly: dolly=%.4f fov=%.4f", r.dolly_zoom, r.zoom);
        s.rig.set_zoom(1, 0.05f);   // clamped to zoom_out
        CHECK(std::fabs(s.rig.target_zoom(1) - s.rig.tuning.zoom_out) < 1e-4f, "low seed not clamped: %.4f", s.rig.target_zoom(1));
        s.rig.set_zoom(2, std::nanf(""));   // invalid -> 1.0
        CHECK(std::fabs(s.rig.target_zoom(2) - 1.0f) < 1e-4f, "nan seed not reset: %.4f", s.rig.target_zoom(2));
    }
    {   // ---- in-game FOV slider: 1.0 = game default, 1.3 = wider FOV, 0.7 = narrower FOV, independent of right-stick zoom
        Sim s; s.rig.set_smoothing(0);
        s.rig.set_fov_scale(1.30f);
        RigPose r; for (int i = 0; i < 120; ++i) r = s.step(still);
        CHECK(std::fabs(r.zoom - (1.0f / 1.30f)) < 1e-4f, "wide FOV zoom wrong: %.4f", r.zoom);
        CHECK(s.rig.cull_need() >= 1.30f - 1e-3f, "cull need did not widen for FOV slider: %.3f", s.rig.cull_need());
        s.sy[0] = -1.0f; for (int i = 0; i < 120; ++i) r = s.step(still);
        CHECK(std::fabs(r.zoom - (1.0f / 1.30f)) < 1e-4f && r.cn[11] > 1.0f, "right-stick zoom disturbed FOV slider: z=%.4f cn11=%.2f", r.zoom, r.cn[11]);
        s.sy[0] = 0.0f; s.rig.set_fov_scale(0.70f);
        r = s.step(still);
        CHECK(std::fabs(r.zoom - (1.0f / 0.70f)) < 1e-4f, "narrow FOV zoom wrong: %.4f", r.zoom);
        s.rig.set_fov_scale(1.0f);
        r = s.step(still);
        CHECK(std::fabs(r.zoom - 1.0f) < 1e-4f, "default FOV not restored to 1.0: %.4f", r.zoom);
    }
    std::printf(failures ? "%d FAILED\n" : "player camera tests passed\n", failures);
    return failures ? 1 : 0;
}
