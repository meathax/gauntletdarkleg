#pragma once
// Display corrections for fitted third-person heroes. The underlying arcade
// pose, attack timing and hit tests remain unchanged. All profile coordinates
// are in the bind frame. Work in joint space so the same swing works at any
// level position, facing or renderer scale.
#include "hero_support.h"

namespace gdl::hero {
class Clearance {
    struct Fit {
        unsigned item, wrist, forearm, head, chest;
        Vec grip, crown, sternum;
        float skull, trunk, sleeve;
    };
    Fit fit_{};
    unsigned cls_ = ~0u;
    Vec arm_{};
    struct Bead { Vec p; float r; };
    std::array<Bead, 36> shaft_{}; // 32 axial bins and four guard tips
    unsigned count_ = 0;
    std::vector<Vec> hammerPoints_;

    static float ease(float a, float b, float x) {
        const float t = std::clamp((x - a)/(b - a), 0.f, 1.f);
        return t*t*(3.f - 2.f*t);
    }
    static Vec column(const Matrix& m, int k) {
        return {m[3*k], m[3*k+1], m[3*k+2]};
    }
    // Apply a world-space turn to the original bone, keeping the authored
    // grip in place. The same correction works before or after inverse bind.
    static void swivel(Matrix& m, Vec pivot, Vec omega) {
        const float angle = length(omega);
        if (!(angle > 1.e-6f) || !finite(pivot) || !finite(omega)) return;
        const Vec axis = omega*(1.f/angle);
        const float s = std::sin(angle), c = 1.f - std::cos(angle);
        for (int i = 0; i < 4; ++i) {
            const Vec v = column(m,i), tangent = cross(axis, i == 3 ? v - pivot : v);
            const Vec q = v + tangent*s + cross(axis,tangent)*c;
            m[3*i] = q.x; m[3*i+1] = q.y; m[3*i+2] = q.z;
        }
    }
    static Fit profile(unsigned cls, unsigned held) {
        // New third-person bind coordinates, measured from assembled mesh
        // and joint transforms. The green Archer has six fewer accessory bones.
        switch (cls) {
        case 0: return {17,15,11,3,1,{1.08f,2.57f,.35f},{0,4.96f,0},{0,3.94f,-.1f},.43f,.65f,.18f};
        case 1: return {25,24,20,11,1,{1.205f,2.522f,.17f},{0,4.56f,-.05f},{0,3.81f,.12f},.43f,.43f,.20f};
        case 2: return {1,26,22,13,3,{1.065f,3.033f,.62f},{0,4.41f,-.05f},{0,3.6f,-.14f},.44f,.51f,.16f};
        case 3: {
            const unsigned n = held == 20 ? 6 : 0;
            return {26-n,24-n,20-n,10-n,0,{.987f,2.515f,-.054f},{0,4.61f,-.08f},{0,3.51f,-.14f},.45f,.41f,.13f};
        }
        case 4: return {33,27,25,7,31,{1.24f,1.332f,.22f},{0,3.68f,.14f},{0,2.35f,.42f},.65f,.75f,.19f};
        case 5: return {30,25,23,6,28,{1.405f,2.487f,.445f},{.05f,5.16f,.52f},{.08f,4.46f,.38f},.48f,.64f,.26f};
        case 6: return {30,26,24,13,29,{.672f,3.308f,.642f},{0,5.22f,-.02f},{0,4.2f,.13f},.48f,.45f,.135f};
        case 7: return {29,25,22,7,27,{1.08f,2.62f,.52f},{0,4.75f,.05f},{0,4.f,-.04f},.39f,.45f,.14f};
        case 8: return {17,14,10,2,0,{1.21f,2.44f,.44f},{0,4.78f,.32f},{0,4.04f,-.14f},.56f,.65f,.19f};
        case 9: return {25,23,19,10,0,{1.31f,2.544f,.15f},{0,4.67f,-.06f},{0,3.77f,.1f},.46f,.45f,.16f};
        case 10:return {26,24,20,11,1,{.985f,3.108f,.561f},{0,4.72f,.1f},{0,3.66f,.19f},.55f,.53f,.17f};
        case 11:return {26,25,21,11,1,{1.015f,2.35f,.04f},{0,4.48f,-.17f},{0,3.62f,-.11f},.47f,.42f,.14f};
        case 12:return {31,26,24,7,29,{1.286f,1.364f,.76f},{0,3.071f,.683f},{0,2.808f,.126f},.54f,.76f,.26f};
        case 13:return {30,26,24,10,29,{1.41f,2.56f,.38f},{0,5.15f,.41f},{0,4.f,.65f},.56f,.62f,.15f};
        case 14:return {29,24,22,11,27,{.701f,3.432f,.578f},{0,5.39f,-.14f},{0,4.09f,.14f},.55f,.48f,.15f};
        case 15:return {31,25,22,1,27,{1.002f,2.60f,.42f},{-.048f,4.700f,.652f},{0,3.94f,-.1f},.43f,.65f,.18f};
        default:return {};
        }
    }

    // The Jester's left-hand staff is part of his hand. Swing the bomb
    // away at the right elbow as one unit, leaving the staff untouched.
    template<class Skin> static void jester(ensemble::Rig& pose, Skin skin, float scale) {
        const Vec pivot = transform(skin(22),{.8423f,3.5227f,-.1495f});
        const auto local = [&](unsigned j, Vec p) { return (transform(skin(j),p)-pivot)*(1.f/scale); };
        const Vec palm = local(25,{1.08f,2.62f,.52f}), bomb = local(29,{.94f,2.67f,.608f});
        const Vec a = local(13,{-1.10f,2.41f,-.10f}), shaft = local(13,{-1.108f,2.48f,1.73f})-a;
        const auto gap = [&](Vec p, float r) {
            const float t = std::clamp(dot(p-a,shaft)/3.35f,0.f,1.f);
            return r + std::max({.05f-length(p-a-shaft*t),
                .18f-length(p-local(13,{-1.10f,2.42f,.25f})),
                .30f-length(p-local(13,{-1.10f,2.48f,1.73f})),
                .23f-length(p-local(13,{-1.10f,2.49f,2.05f}))});
        };
        const float overlap = std::max(gap(palm,.16f),gap(bomb,.224f));
        if (overlap <= -.175f) return;
        // Turn towards the front instead of into the chest when stunned.
        const float chest = 1.f - ease(.42f,.97f,length(bomb-local(27,{0,4.10f,0})));
        const Vec direction = rotate(skin(27),{1.f,-.67f,.33f+2.4f*chest})*(1.f/scale);
        const Vec axis = cross((palm+bomb)*.5f,direction);
        const Vec turn = axis*((.52f+.20f*chest)*ease(-.175f,.23f,overlap)/std::max(.33f,length(axis)));
        Matrix delta{1,0,0, 0,1,0, 0,0,1, 0,0,0};
        swivel(delta,{},turn);
        const float after = std::max(gap(rotate(delta,palm),.16f),gap(rotate(delta,bomb),.224f));
        const Vec applied = turn*ease(-.01f,.065f,overlap-after);
        for (unsigned joint : {22u,25u,29u}) swivel(pose[joint],pivot,applied);
    }

    // The bow, gripping hand and fitted cuff must rotate as one assembly.
    // Only intervene in the compressed arm and leg poses. Independent bow
    // rotations would slide the arrow rack through the hand in a normal draw.
    template<class Skin> void tigress(ensemble::Rig& output, Skin skin, float scale) const {
        const auto& f=fit_;
        const Matrix bow=skin(f.item);
        const Vec grip=transform(bow,f.grip);
        const Vec elbow=transform(skin(f.forearm),{.824f,3.308f,-.296f});
        const Vec side=unit(column(bow,0));
        const auto tigressContact=[&](unsigned j, Vec point, float a, float b) {
            const Vec delta=(transform(skin(j),point)-grip)*(1.f/scale);
            return 1.f-ease(a,b,length(delta));
        };
        const float tuck=tigressContact(13,{-.903f,2.99f,-.16f},.35f,.544f)
                        *tigressContact(14,{-.39f,1.814f,.165f},.59f,.97f);
        const float fold=tigressContact(24,{.66f,3.952f,-.167f},.31f,.58f);
        const float leg=tigressContact(22,{.425f,1.761f,.156f},.46f,.76f)
                        *(1.f-tigressContact(13,{-.903f,2.99f,-.16f},1.8f,1.954f));
        const float offset=std::max({.669f*tuck,.54f*fold,.33f*leg});
        if (offset>0.f) {
            const Vec lead=unit(column(bow,2));
            const Vec turn=cross(unit(grip-elbow),side*offset+lead*(.32f*tuck));
            for (unsigned j : {f.forearm,f.wrist,f.item}) swivel(output[j],elbow,turn);
        }
    }

    // Keep the wand in the closed hand. The elbow supplies reach above
    // the crown and around the collar. The wrist clears the butt and cuff.
    template<class Skin> static void sorceress(ensemble::Rig& pose, Skin skin, float scale) {
        const Vec elbow = transform(skin(24),{.67596f,3.8482f,-.36339f});
        const auto mark = [&](unsigned j,Vec p) { return (transform(skin(j),p)-elbow)*(1.f/scale); };
        const Vec wrist = mark(26,{.705f,3.43066f,.54883f});
        const Vec grip = mark(30,{.672f,3.308f,.642f});
        const Vec hilt = mark(30,{.927f,3.264f,.04f});
        const Vec gem = mark(30,{.728f,3.594f,1.815f});
        const Vec crown = mark(13,{0,5.52f,-.14f});
        const Vec up = unit(column(skin(29),1));
        const Vec forward = unit(column(skin(29),2));
        const Vec right = unit(column(skin(29),0));
        Vec arm{},hand{};
        const auto line = [](Vec a,Vec b,Vec p) {
            return a+(b-a)*std::clamp(dot(p-a,b-a)/std::max(.01f,dot(b-a,b-a)),0.f,1.f);
        };
        const float high = 1.f-ease(.13f,.78f,length(grip-crown));
        if (high>0.f) arm += cross(unit(grip),up+right*.14f)*(.53f*high);
        const Vec collar = mark(29,{.32f,4.71f,-.09f});
        const float neck = length(line(grip,gem,collar)-collar);
        const Vec upper = mark(22,{.485f,4.57f,-.095f});
        const float shoulder = length(line(grip,gem,upper)-upper);
        const float lead = 1.f-ease(.065f,.43f,std::min(neck,shoulder));
        if (lead>0.f) {
            const Vec swing = cross(unit(wrist),forward)*(.53f*lead);
            arm += swing;
            hand = (up*(-.615f)+right*.287f)*lead;
        }
        const Vec wing = mark(29,{.48f,5.14f,-.13f});
        const float ear = 1.f-ease(.085f,.30f,length(line(grip,gem,wing)-wing));
        if (ear>0.f) arm += cross(unit(wrist),right+forward*.20f)*(.264f*ear);
        // A wrist turn away from the cuff can steer the crystal into
        // the hair. Counter that turn at the elbow on overhead sweeps.
        const Vec cuff = mark(24,{.684f,3.53f,.245f});
        const Vec narrow = line(grip,hilt,cuff);
        const Vec delta = narrow-cuff;
        const float flex = 1.f-ease(.086f,.295f,length(delta));
        if (flex>0.f) {
            const Vec bend = cross(unit(narrow-wrist),unit(delta))*(.73f*flex);
            const float close = 1.f-ease(.53f,.96f,length(line(grip,gem,crown)-crown));
            hand += bend;
            arm += bend*(-.62f*close);
        }
        // When the legs fold up in front, guide the handle under the
        // lifted hip. When standing, keep it forward of the skirt.
        const Vec thigh = mark(23,{.327f,2.92f,.178f});
        const Vec hem = line(grip,hilt,thigh)-thigh;
        const float hip = 1.f-ease(.24f,.55f,length(hem));
        const Vec sash = mark(28,{.11f,3.13f,.185f});
        const float waist = 1.f-ease(.21f,.56f,length(line(grip,hilt,sash)-sash));
        const Vec belt = mark(28,{.318f,3.412f,.179f});
        const float buckle = 1.f-ease(.153f,.39f,length(line(grip,hilt,belt)-belt));
        const float flare = std::max({hip,waist,buckle});
        if (flare>0.f) {
            arm += cross(unit(wrist),forward+right*.32f)*(.484f*flare);
            hand += cross(unit(hilt-wrist),forward)*(.392f*flare);
        }
        const Vec back = mark(28,{.285f,3.201f,-.303f});
        const Vec seat = mark(23,{.437f,3.096f,-.185f});
        const float lap = 1.f-ease(.12f,.34f,std::min(length(line(grip,hilt,back)-back),length(line(grip,hilt,seat)-seat)));
        if (lap>0.f) {
            arm = mix(arm,cross(unit(wrist),right-up*.67f)*.53f,lap);
            hand += cross(unit(hilt-wrist),right-up*.67f)*(.25f*lap);
        }
        const float recoil = ease(.14f,.55f,-dot(unit(gem-grip),forward)) * hip;
        if (recoil>0.f) arm = mix(arm,cross(unit(wrist),right)*.46f,recoil);
        const Vec guard = mark(17,{-.612f,3.567f,.392f});
        const float block = 1.f-ease(.08f,.285f,length(line(grip,gem,guard)-guard));
        if (block>0.f) arm += cross(unit(wrist),forward*(-1.f)-up*.52f)*(.262f*block);
        const Vec temple = mark(13,{.163f,5.22f,.165f});
        const float arc = 1.f-ease(.27f,.55f,length(line(grip,hilt,temple)-temple));
        if (arc>0.f) arm += cross(unit(wrist),right+forward*.52f)*(.32f*arc);
        const Vec palm = elbow+wrist*scale;
        hand = limit(hand,.7f);
        arm = limit(arm,.48f);
        for (unsigned joint : {26u,30u}) swivel(pose[joint],palm,hand);
        for (unsigned joint : {24u,26u,30u}) swivel(pose[joint],elbow,arm);
    }

    template<class Skin> static void dwarfGaze(ensemble::Rig& pose, Skin skin) {
        // The fitted face's +Z points 18.5 to 22 degrees uphill in READY.
        // Pitch around the collar, before hammer clearance and beard physics.
        // A horizontal axis preserves the direction of a sideways glance.
        const Matrix head = skin(7);
        const Vec gaze = unit(column(head,2));
        const Vec axis{gaze.z,0.f,-gaze.x};
        const float span = length(axis);
        if (span < .01f) return;
        // Keep a little of the nod around neutral. Ease out for downward
        // strikes, rolls and falls, and leave pronounced recoil expressive.
        const float upright = ease(.15f,.74f,unit(column(head,1)).y);
        const float pitch = std::clamp(.82f*gaze.y + .072f,0.f,.43f);
        const float correction = pitch * upright * ease(.10f,.46f,span);
        swivel(pose[7],transform(head,{0.f,3.25f,.22f}),axis*(correction/span));
    }

    static void displace(Matrix& m, Vec delta) {
        m[9]+=delta.x; m[10]+=delta.y; m[11]+=delta.z;
    }

    // Rounded box for the metal faces, capsule for the leather haft.
    static Vec hammerSeparation(Vec p, float radius) {
        Vec box{std::clamp(p.x,-.26f,.31f),std::clamp(p.y,-.34f,.38f),
                std::clamp(p.z,1.00f,1.80f)};
        Vec rod{.023f,0.f,std::clamp(p.z,-.29f,.96f)};
        auto push=[&](Vec surface, float size) {
            Vec d=p-surface;
            float depth=radius+size-length(d);
            return unit(d)*(std::max(depth,0.f)*ease(0.f,.045f,depth));
        };
        Vec a=push(box,.119f), b=push(rod,.18f);
        return mix(b,a,ease(-.04f,.04f,length(a)-length(b)));
    }

    // Work in the forged hammer's axes. Move the hand with the grip and
    // distribute translation up the sleeve rather than pulling the wrist apart.
    template<class Skin> void dwarfHammer(ensemble::Rig& pose, Skin skin, float scale) const {
        const auto& f=fit_;
        const Matrix tool=skin(f.item);
        const Vec grip=transform(tool,f.grip);
        const Vec z=unit(rotate(tool,{-.128f,.017f,1.f}));
        const Vec x=unit(cross(column(tool,1),z)), y=cross(z,x);
        auto local=[&](unsigned joint, Vec point) {
            Vec d=(transform(skin(joint),point)-grip)*(1.f/scale);
            return Vec{dot(d,x),dot(d,y),dot(d,z)};
        };
        auto world=[&](Vec v){return x*v.x+y*v.y+z*v.z;};
        // The upper sleeve rolls under the haft in the return swing.
        // Move mostly at the hand for a shaft contact and turn around the
        // grip for contacts near the striking face.
        Vec shift{}, turn{};
        auto clear=[&](unsigned joint, Vec centre, float radius) {
            Vec p=local(joint,centre);
            Vec lever{0,0,std::clamp(p.z,-.29f,1.8f)};
            Vec offset=hammerSeparation(p-shift-cross(turn,lever),radius);
            Vec step=offset*(1.f/(1.f+dot(lever,lever)));
            shift=shift-step;
            turn=turn-cross(lever,step);
        };
        clear(28,{.65f,.16f,.01f},.37f);
        clear(28,{.52f,.19f,.29f},.45f);
        clear(9,{-.52f,.19f,.29f},.45f);
        clear(26,{.49f,.84f,.08f},.45f);
        clear(11,{-.49f,.84f,.08f},.45f);
        clear(26,{.63f,1.00f,.33f},.31f);
        clear(30,{.62f,1.10f,.43f},.43f);
        clear(30,{.74f,.85f,.42f},.28f);
        clear(30,{0,1.17f,.54f},.41f);
        clear(24,{.43f,1.26f,.06f},.37f);
        clear(13,{-.43f,1.26f,.06f},.37f);
        clear(13,{-.53f,1.16f,.32f},.38f);
        clear(30,{0,1.58f,.04f},.82f);
        clear(30,{.34f,1.65f,.42f},.53f);
        clear(31,{0,2.47f,.05f},.77f);
        clear(31,{.25f,2.69f,.65f},.33f);
        // Leave room for the loose beard in front of the chest.
        clear(31,{0,2.44f,1.00f},.49f);
        clear(7,{0,3.34f,.61f},.51f);
        clear(7,{.57f,3.69f,.23f},.29f);
        clear(12,{-.96f,2.89f,.06f},.51f);
        clear(23,{1.065f,2.50f,.09f},.39f);
        clear(23,{1.00f,2.93f,.06f},.60f);
        clear(7,{0,3.62f,.18f},.83f);
        const Vec delta=world(limit(shift,.52f))*scale;
        const Vec omega=world(limit(turn,.28f));
        for (unsigned j : {f.item,f.wrist}) {
            swivel(pose[j],grip,omega);
            displace(pose[j],delta);
        }
        displace(pose[f.forearm],delta*.46f);
    }

    template<class Skin> void dwarfBrace(ensemble::Rig& pose, Skin skin, float scale) const {
        const auto& f=fit_;
        // The supporting fist can meet either end of the head. In paired
        // attacks it reaches over the far face, so resolve on its own side.
        const Matrix moved=skin(f.item);
        const Vec axis=unit(rotate(moved,{-.128f,.017f,1.f}));
        const Vec right=unit(cross(column(moved,1),axis)), up=cross(axis,right);
        const Vec anchor=transform(moved,f.grip);
        auto relative=[&](unsigned joint,Vec p) {
            Vec d=(transform(skin(joint),p)-anchor)*(1.f/scale);
            return Vec{dot(d,right),dot(d,up),dot(d,axis)};
        };
        auto vector=[&](Vec d){return (right*d.x+up*d.y+axis*d.z)*scale;};
        const Vec hand=relative(8,{-1.22f,1.40f,.23f});
        const Vec arm=relative(10,{-1.22f,1.87f,.11f});
        Vec sleeve=hammerSeparation(arm,.42f);
        const Vec rim=relative(10,{-1.24f,1.69f,.16f});
        sleeve+=hammerSeparation(rim+sleeve,.35f);
        Vec palm=hand+sleeve*.50f;
        Vec centre{.023f,.02f,1.40f};
        Vec r=palm-centre;
        float extent=length({r.x/.89f,r.y/1.04f,r.z/1.07f});
        Vec slide=r*(std::max(0.f,1.f-extent)/std::max(.18f,extent));
        slide=limit(slide+sleeve*.50f,.70f);
        displace(pose[8],vector(slide));
        displace(pose[10],vector(limit(sleeve+slide*.37f,.37f)));
        // At high wrist flexion the rear ferrule sweeps into the bracer.
        // Open the wrist bend without disturbing the hammer or fingers.
        const Vec cuff=relative(25,{1.235f,1.75f,.155f});
        displace(pose[25],vector(limit(hammerSeparation(cuff,.42f),.37f)));
    }

    template<class Skin> static void knightGuard(ensemble::Rig& pose, Skin skin, float scale) {
        // The Knight plants his feet sideways and looks across the shield.
        // Share the twist with his upper torso while keeping the authored aim.
        const Matrix head = skin(6), torso = skin(28);
        const Vec aim = unit(column(head,2)), up = unit(column(torso,1));
        const float yaw = std::atan2(dot(aim,unit(column(torso,0))),
                                     dot(aim,unit(column(torso,2))));
        if (!(yaw < -.74f)) return;
        const Vec collar = transform(head,{.035f,4.835f,.361f});
        const float mace = dot(up,transform(skin(30),{1.405f,2.487f,.445f})-collar)/scale;
        const float guard = dot(up,transform(skin(8),{-1.315f,2.62f,.485f})-collar)/scale;
        const float weight = ease(.74f,1.32f,-yaw)*(1.f-ease(1.64f,2.18f,-yaw))*
            ease(.83f,.966f,dot(up,unit(column(head,1))))*
            ease(-.88f,-.42f,mace)*(1.f-ease(.03f,.51f,mace))*
            ease(-.99f,-.53f,guard)*(1.f-ease(-.16f,.29f,guard));
        if (!(weight > 0.f)) return;
        // The neck blends across head and chest weights. Keep their seam together.
        const Vec waist = transform(torso,{.04f,3.346f,.475f});
        const Vec twist = up*(-.30f*weight);
        const Vec neck = transform(torso,{.035f,4.835f,.361f});
        for (unsigned j : {28u,12u,10u,8u,21u,23u,25u,30u}) swivel(pose[j],waist,twist);
        const Vec travel = transform(skin(28),{.035f,4.835f,.361f})-neck;
        swivel(pose[6],collar,unit(column(head,0))*(-.035f*weight));
        pose[6][9]+=travel.x; pose[6][10]+=travel.y; pose[6][11]+=travel.z;
    }

    template<class Skin> void maceArm(ensemble::Rig& pose, Skin skin, float scale) const {
        // A pivot-only turn cannot separate the shaft when the palm itself
        // crosses an opposite guard, a raised knee or the shoulder cap.
        const bool k = cls_ == 5;
        const auto& f = fit_;
        const Matrix chest = skin(f.chest), item = skin(f.item);
        const Vec grip = transform(item,f.grip);
        const Vec elbow = transform(skin(f.forearm),{1.06706f,3.60662f,.212f});
        const Vec arm = (grip-elbow)*(1.f/scale);
        const Vec right=unit(column(chest,0)), up=unit(column(chest,1)), front=unit(column(chest,2));
        const auto proximity = [&](unsigned j, Vec p, float outer, float inner) {
            return 1.f-ease(inner,outer,length(grip-transform(skin(j),p))/scale);
        };
        const float cap = proximity(k?21:22,{1.02f,4.355f,.34f},.824f,.246f);
        const float chin = proximity(f.chest,{.15f,4.23f,.67f},.71f,.19f);
        const float shin = std::max(proximity(k?24:25,{.494f,1.28f,.41f},.633f,.143f),
                                   proximity(k?26:27,{.55f,.115f,.48f},.489f,.09f));
        const float thigh = proximity(k?22:23,{.466f,2.115f,.415f},.583f,.136f);
        const Matrix off = skin(k?10:14);
        const Vec mid = k ? Vec{-1.63f,3.31f,.46f} : Vec{-1.33f,3.41f,-.198f};
        const Vec b = (grip-transform(off,mid))*(1.f/scale);
        const Vec n = unit(rotate(off,k ? Vec{.98f,-.08f,-.18f} : Vec{.859f,-.098f,.502f}));
        const float guard = (1.f-ease(.12f,.51f,std::abs(dot(b,n))))*
                            (1.f-ease(.81f,1.20f,length(b)));
        Vec steer = (front+right*.72f)*(cap*.746f) + (right+front*.33f)*(chin*.37f);
        steer += (right+front*.25f)*(.52f*std::max(thigh,shin));
        steer += k ? (up+right*.53f+front*.14f)*(.53f*guard) : (up+right*.80f+front*.32f)*(.67f*guard);
        if (!k) {
            // The spiked end passes over the tall swept mane. Open the elbow
            // on the inward sweep, keeping the attacking hand on the handle.
            const Vec tip=transform(item,{1.927f,2.11f,1.067f});
            const Vec crest=transform(skin(f.head),{.06f,5.71f,.57f});
            const float crown=1.f-ease(.44f,1.13f,length(tip-crest)/scale);
            steer += right*(.562f*crown);
        }
        if (dot(steer,steer) <= 1.e-10f) return;
        const Vec turn = limit(cross(arm,steer)*(.96f/std::max(.76f,dot(arm,arm))),.633f);
        for (unsigned j : {f.forearm,f.wrist,f.item}) swivel(pose[j],elbow,turn);
    }

    template<class Skin> void mace(ensemble::Rig& pose, Skin skin, float scale) const {
        const bool knight = cls_ == 5;
        const auto& f = fit_;
        const Matrix item = skin(f.item);
        const Vec pivot = transform(item,f.grip);
        const float inv = 1.f/scale;
        std::array<Bead, 32> shape{};
        unsigned n = 0;
        const auto contact = [&](unsigned j, Vec p, float r) {
            shape[n++] = {(transform(skin(j),p)-pivot)*inv,r};
        };
        if (knight) {
            contact(8,{-1.315f,2.62f,.485f},.287f);
            contact(6,{.046f,5.24f,.44f},.50f);
            contact(28,{.07f,4.15f,.42f},.65f);
            contact(28,{.07f,3.84f,.48f},.56f);
            contact(21,{1.01f,4.395f,.28f},.50f);
            contact(21,{.97f,4.25f,.57f},.30f);
            contact(21,{1.08f,3.98f,.24f},.31f);
            contact(23,{1.24f,3.36f,.23f},.25f);
            contact(22,{.43f,2.21f,.42f},.38f);
            contact(24,{.48f,1.52f,.43f},.34f);
            contact(24,{.49f,1.09f,.36f},.31f);
            contact(11,{-.46f,1.26f,.355f},.305f);
            for (float h : {-.38f,0.f,.38f}) for (float q : {-.64f,0.f,.64f}) {
                contact(10,{-1.635f+.08f*h+.187f*q,3.315f+h-.17f*q,.45f+q+.167f*h},.265f);
            }
        } else {
            contact(10,{.063f,5.21f,.54f},.59f);
            contact(10,{.066f,4.69f,1.04f},.39f);
            contact(10,{.069f,5.93f,.53f},.52f);
            contact(10,{.055f,5.62f,-.121f},.55f);
            contact(10,{.06f,5.07f,-.31f},.416f);
            contact(10,{.082f,5.77f,1.55f},.174f);
            contact(10,{.085f,5.50f,1.236f},.212f);
            contact(10,{.09f,6.115f,1.86f},.127f);
            contact(12,{-1.13f,2.63f,.48f},.246f);
            contact(29,{.055f,4.17f,.40f},.67f);
            contact(22,{1.04f,4.29f,.24f},.557f);
            contact(22,{1.04f,4.12f,.56f},.31f);
            contact(22,{1.02f,3.91f,.14f},.326f);
            contact(24,{1.096f,3.094f,.125f},.285f);
            contact(24,{1.20f,3.27f,.14f},.255f);
            contact(23,{.41f,2.09f,.35f},.39f);
            contact(25,{.46f,1.29f,.34f},.325f);
            contact(15,{-.43f,1.28f,.34f},.325f);
            for (float h : {-.38f,0.f,.38f}) for (float q : {-.62f,0.f,.62f}) {
                contact(14,{-1.33f-.14f*h-.49f*q,3.41f+.89f*h-.42f*q,-.198f+.40f*h+.76f*q},.265f);
            }
        }
        const Vec forward = unit(rotate(item,knight ? Vec{.116f,-.022f,1.f} : Vec{.51f,-.445f,.694f}));
        const float reach = knight ? 1.112f : .981f;
        const std::array<Bead,5> club{{
            {forward*reach, knight ? .444f : .539f},
            {forward*(reach*.71f),.205f},
            {forward*.435f,.122f},
            {forward*-.382f,.109f},
            {forward*(knight ? -.811f : -.516f),.132f}
        }};
        Vec turn{};
        for (unsigned pass=0; pass<5; ++pass) {
            Matrix rot{1,0,0,0,1,0,0,0,1,0,0,0};
            swivel(rot,{},turn);
            Vec sum{};
            float weight=.00015f;
            for (const auto& sample:club) {
                const Vec ray = rotate(rot,sample.p);
                for (unsigned j=0; j<n; ++j) {
                    const Vec away = ray-shape[j].p;
                    const float dist=length(away);
                    const float depth = sample.r+shape[j].r-dist;
                    if (depth <= 0.f) continue;
                    const Vec axis = cross(ray,away);
                    const float w=depth*depth*ease(0.f,.09f,depth);
                    const float correction = depth*dist/(dot(axis,axis)+.008f);
                    sum+=limit(axis*correction,.39f)*w;
                    weight+=w;
                }
            }
            const Vec change=sum*(.895f/weight);
            if (dot(change,change)<1.e-9f)break;
            turn=limit(turn+change,knight ? .83f : .943f);
        }
        swivel(pose[f.item],pivot,turn);
    }

    // Prop/hand correction in elbow space. The fixed landmarks represent
    // joint-local volumes of the sculpt and move with the underlying rig.
    // A single arc turns the forearm, palm and held prop, preserving grip.
    template<class Skin> void guard(ensemble::Rig& output, Skin skin, float scale) const {
        const auto& f=fit_;
        const bool bull=cls_==8;
        const Vec pivot=transform(skin(f.forearm),bull ? Vec{.995994f,3.420872f,-.330239f} : Vec{.84232f,3.52267f,-.14948f});
        const auto local=[&](unsigned node,Vec p) {return (transform(skin(node),p)-pivot)*(1.f/scale);};
        std::array<Bead,36> body{};
        std::array<Bead,24> weapon{};
        unsigned n=0,m=0;
        const auto part=[&](unsigned j,Vec p,float r) {body[n++]={local(j,p),r};};
        const auto tool=[&](Vec p,float r) {weapon[m++]={local(f.item,p),r};};
        if (bull) {
            part(2,{0,4.79f,.20f},.47f);
            part(2,{0,4.64f,.54f},.34f);
            part(0,{0,4.43f,.00f},.53f);
            part(0,{0,3.86f,-.05f},.65f);
            part(15,{0,3.08f,.00f},.52f);
            part(15,{0,2.75f,.23f},.43f);
            part(4,{-1.20f,3.20f,.00f},.33f);
            part(8,{-1.20f,2.66f,.40f},.34f);
            for(int side : {-1,1}) {
                const float s=float(side);
                part(2,{s*.52f,4.97f,.06f},.24f);
                part(2,{s*.83f,5.10f,.08f},.23f);
                part(2,{s*1.01f,5.32f,.10f},.16f);
                part(0,{s*.61f,4.15f,-.05f},.46f);
                const unsigned thigh=side<0?5:11;
                part(thigh,{s*.43f,2.45f,.14f},.385f);
                part(thigh,{s*.46f,2.00f,.20f},.36f);
                part(thigh,{s*.48f,1.64f,.26f},.30f);
                part(thigh+1,{s*.48f,1.34f,.26f},.32f);
                part(thigh+1,{s*.57f,.94f,.00f},.36f);
                part(thigh+1,{s*.60f,.59f,-.19f},.33f);
            }
            for(int i=0;i<=8;++i) {
                const float z=-.40f+.27f*i;
                tool({1.146f-.03f*z,2.75f+.095f*z,z},.137f);
            }
            for(int i=0;i<6;++i) tool({1.23f,2.24f,.29f+.30f*i},.155f);
            for(int i=0;i<3;++i) {
                tool({1.12f,2.59f,1.18f+.28f*i},.20f);
                tool({1.09f,3.06f,1.18f+.28f*i},.18f);
            }
        } else {
            part(7,{0,4.76f,.015f},.38f);
            part(7,{0,4.57f,.31f},.19f);
            part(7,{0,5.16f,0},.30f);
            part(7,{0,5.40f,-.13f},.21f);
            part(7,{.55f,5.22f,-.04f},.19f);
            part(7,{-.36f,5.20f,.01f},.18f);
            part(27,{0,4.17f,0},.57f);
            part(27,{0,3.72f,0},.43f);
            part(26,{0,3.14f,.10f},.45f);
            part(26,{0,2.78f,.10f},.41f);
            part(13,{-1.1f,2.42f,.25f},.21f);
            part(13,{-1.10f,2.48f,1.73f},.36f);
            part(13,{-1.10f,2.49f,2.05f},.25f);
            for(int i=0;i<4;++i)part(13,{-1.1f,2.45f,.48f+.30f*i},.09f);
            part(14,{-1.07f,3.05f,.08f},.24f);
            for(int side : {-1,1}) {
                const float s=float(side);
                const unsigned thigh=side<0?17:21;
                part(thigh-1,{s*.72f,3.99f,-.10f},.30f);
                part(thigh,{s*.35f,2.53f,.10f},.30f);
                part(thigh,{s*.40f,2.15f,.14f},.27f);
                const unsigned shin=side<0?15:23;
                part(shin,{s*.44f,1.79f,.18f},.25f);
                part(shin,{s*.50f,1.34f,.09f},.35f);
                part(shin,{s*.53f,.99f,.09f},.39f);
                part(side<0?12:24,{s*.62f,.60f,.18f},.34f);
                part(side<0?12:24,{s*.79f,.63f,.51f},.23f);
            }
            tool({.94f,2.67f,.608f},.26f);
            tool({.80f,2.69f,.90f},.08f);
        }
        const Matrix chest=skin(f.chest);
        const Vec lateral=unit(column(chest,0)), up=unit(column(chest,1)), front=unit(column(chest,2));
        const Vec palm=local(f.item,f.grip);
        const Vec relative=(bull?palm:weapon[0].p)-local(f.chest,{0,4.60f,0});
        const float forward=dot(relative,front);
        const float side=dot(relative,lateral);
        const float reach=dot(relative,up);
        // Leave an extended throw and the braced, two-handed swing
        // alone when both arms already project ahead of the chest.
        float hold=bull ? std::max(ease(1.74f,1.84f,forward),
            std::max(ease(.82f,.96f,side)*ease(.02f,.37f,reach),
                     ease(1.36f,1.56f,forward)*(1.f-ease(-.15f,.15f,side)))) :
            std::max(ease(.70f,.89f,side)*ease(.80f,1.04f,forward),
                     ease(.59f,.72f,side)*(1.f-ease(.18f,.38f,forward)));
        if(hold>=1.f)return;
        Vec turn{};
        for (int step=0;step<8;++step) {
            Matrix r{1,0,0,0,1,0,0,0,1,0,0,0};
            swivel(r,{},turn);
            float sum=0.f, deepest=0.f;
            Vec change{};
            for (unsigned j=0;j<m;++j) {
                const Vec ray=rotate(r,weapon[j].p);
                for (unsigned k=0;k<n;++k) {
                    const Vec d=ray-body[k].p;
                    const float pad=body[k].r+weapon[j].r;
                    if(dot(d,d)>=pad*pad)continue;
                    const float depth=pad-length(d);
                    deepest=std::max(deepest,depth);
                    const float strength=depth*depth;
                    const Vec axis=cross(ray,d);
                    change+=axis*(strength*depth/(std::max(.7f,length(ray))*(length(axis)+.035f)));
                    sum+=strength;
                }
            }
            if(sum<.000001f)break;
            // A crowded wind-up has several local escape routes. Start
            // outward through the open side, away from the opposing arm.
            if (!step) {
                const float highBall=ease(.15f,.65f,dot(palm-local(f.chest,{0,4.74f,0}),up));
                const float blocked=ease(0.f,bull?.44f:.52f-.21f*highBall,deepest);
                if(bull) {

                    const float fold=std::min(length(palm-local(12,{.47f,1.31f,.30f})),
                        length(palm-local(11,{.69f,1.90f,.21f})));

                    const float high=ease(-.24f,.08f,reach);
                    const float back=ease(-.1f,.1f,side)*(1.f-ease(.55f,.856f,side));
                    const float roll=dot(unit(column(skin(f.item),0)),lateral);
                    const float low=(1.f-ease(.44f,.68f,fold))*(1.f-high)*ease(.12f,.70f,roll);
                    turn=up*(.71f*high*blocked*(1.f-ease(-.26f,.01f,side)))+unit(column(skin(f.item),2))*(.84f*low*blocked);
                    turn+=((lateral-front)*.68f)*(back*high*blocked);
                } else {
                    const float back=ease(.05f,.38f,dot(local(f.chest,{0,4.1f,0}),front));
                    const Vec aim=lateral*.95f+front*(1.f-.90f*back)+up*(back-.38f);
                    const Vec push=cross(palm,aim);
                    turn=push*(blocked*.78f/std::max(.4f,length(push)));
                }
                if (dot(turn,turn)>.0001f) continue;
            }
            turn=limit(turn+change*(1.12f/(sum+.002f)),.98f);
        }
        if (dot(turn,turn)<1.e-10f) return;
        // Keep a recovery or low throw from driving the wrist farther
        // through the floor. Compare the proposed arc to the lower body
        // envelope in elbow space, independent of actor placement.
        Matrix r{1,0,0,0,1,0,0,0,1,0,0,0};
        swivel(r,{},turn);
        float bottom=0.f, before=10.f, after=10.f;
        for (unsigned k=0;k<n;++k) bottom=std::min(bottom,body[k].p.y-body[k].r);
        for (unsigned k=0;k<m;++k) {
            before=std::min(before,weapon[k].p.y-weapon[k].r);
            after=std::min(after,rotate(r,weapon[k].p).y-weapon[k].r);
        }
        const float roll=bull?1.f:(1.f-ease(-.96f,-.84f,front.y));
        hold=std::max(hold,roll*ease(.015f,.13f,before-after)*ease(-.15f,.01f,bottom-after));
        for(unsigned joint : {f.forearm,f.wrist,f.item})swivel(output[joint],pivot,turn*(1.f-hold));
    }


    // The arcade arm is three rigid pieces, so its forearm could spin to any
    // angle between them. One skin wrings at the elbow, or at the wrist, near
    // half a turn. Hand part of the spin on to the other end of the forearm;
    // the elbow, the hand and the weapon stay where the animation has them.
    template<class Skin> void unwind(ensemble::Rig& pose, Skin skin) const {
        // Bind places of the joints; the sense in which this hero's elbow and
        // wrist mostly pass half a turn; the most to take off there, in degrees.
        struct Arm { unsigned upper; Vec elbow, wrist; float elbowSide, wristSide, elbowMost, wristMost; };
        static constexpr Arm arms[] = {
            {14,{1.006f,3.454f,-.149f},{1.127f,2.948f,.121f}, 1,-1,90,50},
            {23,{1.071f,3.424f,-.124f},{1.215f,2.800f,.117f}, 1,-1,90,50},
            {25,{ .829f,3.415f,-.166f},{1.042f,3.133f,.354f}, 1,-1,90,70},
            {23,{ .707f,3.324f,-.303f},{ .962f,2.683f,-.112f},-1,-1,90,50},
            {23,{1.112f,2.230f,.052f},{1.233f,1.569f,.218f},-1,-1,90,90},
            {21,{1.055f,3.695f,.221f},{1.348f,2.844f,.374f},-1,-1,90,70},
            {22,{ .637f,3.905f,-.181f},{ .699f,3.515f,.290f},-1, 1,90,90},
            {20,{ .819f,3.550f,-.044f},{1.121f,2.956f,.415f},-1,-1,70,90},
            {13,{1.017f,3.537f,-.130f},{1.153f,2.854f,.286f}, 1,-1,90,50},
            {22,{1.055f,3.544f,-.134f},{1.278f,2.765f,.057f}, 1,-1,90,50},
            {23,{ .806f,3.297f,-.111f},{ .946f,3.178f,.450f},-1,-1,90,70},
            {24,{ .776f,3.272f,-.171f},{ .996f,2.673f,-.058f},-1,-1,90,50},
            {22,{1.172f,2.206f,.211f},{1.267f,1.760f,.615f},-1,-1,90,90},
            {22,{1.080f,3.762f,.097f},{1.363f,2.864f,.284f},-1,-1,90,70},
            {20,{ .651f,3.763f,-.373f},{ .700f,3.433f,.509f},-1, 1,90,90},
            {20,{ .865f,3.630f,-.218f},{1.168f,2.931f,.103f},-1,-1,70,90}};
        if (cls_ >= std::size(arms)) return;
        const Arm& arm = arms[cls_];
        const unsigned upper = cls_ == 3 && fit_.item == 20 ? 17u : arm.upper; // green Archer
        const Vec along = unit(arm.wrist-arm.elbow);
        const Matrix fore = skin(fit_.forearm);
        constexpr float half = 3.14159265f, degree = half/180.f;
        // Turn of b against a about the length of the forearm, in (-half,half].
        const auto twist = [&](const Matrix& a, const Matrix& b) {
            Vec u[3], v[3];
            for (int k=0; k<3; ++k) { u[k] = unit(column(a,k)); v[k] = unit(column(b,k)); }
            const auto m = [&](int i, int k) { return dot(u[i],v[k]); };
            // Products of the turn's quaternion {x,y,z,w}. Its largest row
            // stays exact at half a turn, where the others vanish.
            const float x = m(0,0), y = m(1,1), z = m(2,2);
            const float q[4][4] = {
                {1.f+x-y-z,m(1,0)+m(0,1),m(0,2)+m(2,0),m(2,1)-m(1,2)},
                {m(1,0)+m(0,1),1.f-x+y-z,m(2,1)+m(1,2),m(0,2)-m(2,0)},
                {m(0,2)+m(2,0),m(2,1)+m(1,2),1.f-x-y+z,m(1,0)-m(0,1)},
                {m(2,1)-m(1,2),m(0,2)-m(2,0),m(1,0)-m(0,1),1.f+x+y+z}};
            int row = 0;
            for (int k=1; k<4; ++k) if (q[k][k] > q[row][row]) row = k;
            const float* turn = q[row];
            float angle = 2.f*std::atan2(dot(Vec{turn[0],turn[1],turn[2]},along),turn[3]);
            if (angle > half) angle -= 2.f*half;
            if (angle <= -half) angle += 2.f*half;
            return angle;
        };
        // Grows from 100 degrees to half a turn, then dies away within the
        // next 80 so that a full spin meets no jump.
        const auto excess = [&](float angle, float side) {
            float past = side*angle-half;
            if (past <= -half) past += 2.f*half;
            return ease(-80.f*degree,0.f,past)*(1.f-ease(0.f,80.f*degree,past));
        };
        const float turn = arm.wristSide*arm.wristMost*excess(twist(fore,skin(fit_.wrist)),arm.wristSide) -
                           arm.elbowSide*arm.elbowMost*excess(twist(skin(upper),fore),arm.elbowSide);
        if (turn != 0.f)
            swivel(pose[fit_.forearm],transform(fore,arm.elbow),unit(rotate(fore,along))*(turn*degree));
    }

    // The Minotaur's horns are wider than the arcade bull's. An arm raised
    // past the head swings about the shoulder until elbow, forearm and hand
    // pass outside them. The axe goes along with the right hand.
    template<class Skin> void horns(ensemble::Rig& output, Skin skin, float scale) const {
        constexpr Bead horn[] = {
            {{.53f,5.00f,.19f},.17f}, {{.68f,4.99f,.18f},.17f}, {{.835f,5.02f,.22f},.15f},
            {{.955f,5.11f,.26f},.13f}, {{1.03f,5.23f,.31f},.10f}, {{1.09f,5.37f,.36f},.07f}, {{1.11f,5.50f,.42f},.03f}};
        const Matrix head = skin(fit_.head);
        for (float side : {-1.f,1.f}) {
            // Always outwards, past the horn of the same side: the nearest way out would change from one frame to the next.
            const Vec out = unit(column(head,0))*side + unit(column(head,1))*.2f;
            const unsigned upper = side < 0 ? 7 : 13, fore = side < 0 ? 4 : fit_.forearm, hand = side < 0 ? 8 : fit_.wrist;
            const Vec shoulder = transform(skin(upper),{side*.5875f,4.3211f,-.0127f});
            const auto local = [&](const Matrix& m, Vec p) { return (transform(m,p)-shoulder)*(1.f/scale); };
            // Close to the shoulder a turn moves nothing: leave that part out.
            const Bead arm[] = {{local(skin(upper),{side*.99f,3.86f,-.12f}),.29f}, {local(skin(upper),{side*1.04f,3.60f,-.13f}),.27f},
                                {local(skin(fore),{side*1.13f,3.20f,-.02f}),.24f}, {local(skin(fore),{side*1.18f,3.02f,.15f}),.22f},
                                {local(skin(hand),{side*1.17f,2.82f,.30f}),.21f}, {local(skin(hand),{side*1.16f,2.62f,.46f}),.25f}};
            Vec turn{};
            for (int step = 0; step < 10; ++step) {
                Matrix r{1,0,0,0,1,0,0,0,1,0,0,0};
                swivel(r,{},turn);
                Vec push{};
                float sum = 0.f;
                for (const auto& a : arm) {
                    const Vec ray = rotate(r,a.p);
                    for (const auto& h : horn) {
                        const Vec d = ray-local(head,{side*h.p.x,h.p.y,h.p.z});
                        const float depth = a.r+h.r-length(d);
                        if (depth <= 0.f) continue;
                        push += cross(ray,unit(out+unit(d)*.3f))*(depth*depth/std::max(.12f,dot(ray,ray)));
                        sum += depth;
                    }
                }
                if (sum < .0001f) break;
                turn = limit(turn+push*(1.f/(sum+.02f)),.55f);
            }
            for (unsigned joint : {upper,fore,hand}) swivel(output[joint],shoulder,turn);
            if (side > 0) swivel(output[fit_.item],shoulder,turn);
        }
    }

    // The Gorgon's hooked wand has two sides at the same axial position.
    // Keep their curves separate. Each bead is in native bind coordinates.
    // Averages of the wrapped forearm's vertices include the rearing snake
    // heads and change from one outfit to the next. Use bone landmarks instead.
    template<class Skin> void medusa(ensemble::Rig& output, Skin skin, float scale) const {
        const auto& f = fit_;
        // A shaft turn cannot remove a grasp already inside the skull.
        // Move the whole right forearm about its fitted elbow in that case.
        const Vec elbow = transform(skin(f.forearm),{.676f,3.848f,-.363f});
        const Vec palm = transform(skin(f.item),f.grip);
        const Matrix head = skin(f.head);
        const Vec jaw = (palm-transform(head,{0,4.808f,.04f}))*(1.f/scale);
        const Vec hair = (palm-transform(head,{0,5.43f,-.13f}))*(1.f/scale);
        const float faceLift = 1.f-ease(.224f,.845f,length(jaw));
        const float crestLift = 1.f-ease(.265f,.906f,length(hair));
        if (faceLift+crestLift > 0.f) {
            const Vec reach = unit(palm-elbow);
            const Vec front = unit(column(head,2));
            const Vec up = unit(column(head,1));
            const Vec aim = front*(.57f*faceLift+.615f*crestLift)+up*(.217f*crestLift);
            const Vec turn = limit(cross(reach,aim),.69f);
            for (unsigned j : {f.forearm,f.wrist,f.item}) swivel(output[j],elbow,turn);
        }
        const Matrix chest = skin(f.chest);
        const Vec thigh = (palm-transform(skin(21),{.371f,2.473f,.159f}))*(1.f/scale);
        const Vec waist = (palm-transform(chest,{.27f,3.53f,.179f}))*(1.f/scale);
        const float upright = ease(.62f,.93f,dot(unit(column(chest,1)),unit(column(skin(f.item),2))));
        const float carry = (1.f-ease(.21f,.55f,length(waist)))*upright;
        const float tuck = std::max(.47f*carry,1.f-ease(.29f,.852f,length(thigh)));
        if (tuck>0.f) {
            // Make room for the lower hook on the running backswing and
            // when a knee is drawn right up against the chest.
            const Vec reach=unit(palm-elbow);
            const Vec lead=unit(column(chest,0)) + unit(column(chest,2))*.37f;
            const Vec turn=limit(cross(reach,lead)*(.695f*tuck),.62f);
            for (unsigned j : {f.forearm,f.wrist,f.item}) swivel(output[j],elbow,turn);
        }
        const Matrix wand = skin(f.item);
        const Vec anchor = transform(wand, f.grip);
        const float inv = 1.f/scale;
        constexpr Bead staff[] = {
            {{.568f,3.141f,.43f},.055f}, {{.511f,3.022f,.33f},.06f},
            {{.439f,2.977f,.223f},.069f}, {{.38f,3.03f,.116f},.059f},
            {{.365f,3.145f,.081f},.069f}, {{.422f,3.26f,.146f},.078f},
            {{.48f,3.324f,.25f},.077f}, {{.55f,3.35f,.355f},.075f},
            {{.716f,3.46f,.93f},.057f}, {{.746f,3.555f,1.127f},.063f},
            {{.762f,3.612f,1.302f},.067f}, {{.779f,3.659f,1.457f},.168f},
            {{.788f,3.678f,1.61f},.199f}, {{.804f,3.74f,1.784f},.164f},
            {{.823f,3.794f,1.951f},.10f}, {{.841f,3.816f,2.11f},.052f}
        };
        const auto ball = [&](unsigned j, Vec center, float radius) {
            return Bead{(transform(skin(j),center)-anchor)*inv,radius};
        };
        const Bead body[] = {
            ball(22,{.70f,3.47f,.32f},.152f),ball(22,{.71f,3.507f,.119f},.193f),
            ball(22,{.72f,3.56f,-.10f},.21f),ball(22,{.714f,3.64f,-.306f},.192f),
            ball(11,{0,4.836f,.013f},.39f),ball(11,{0,5.194f,-.145f},.463f),
            ball(11,{0,5.69f,-.115f},.628f),
            ball(11,{.421f,4.756f,.168f},.155f),ball(11,{-.421f,4.765f,.168f},.144f),
            ball(15,{-.532f,3.36f,.368f},.156f),ball(15,{-.615f,3.46f,.074f},.21f),
            ball(15,{-.669f,3.56f,-.226f},.22f),ball(13,{-.426f,3.24f,.619f},.176f),
            ball(20,{.623f,3.94f,-.303f},.171f),ball(20,{.589f,4.253f,-.252f},.202f),
            ball(17,{-.64f,3.92f,-.28f},.176f),ball(17,{-.601f,4.253f,-.246f},.199f),
            ball(27,{0,4.113f,.1f},.479f),ball(26,{0,3.187f,.092f},.372f),
            ball(23,{.394f,1.93f,.172f},.214f),ball(23,{.424f,1.614f,.041f},.196f),
            ball(16,{-.357f,1.93f,.172f},.216f),ball(16,{-.406f,1.614f,.041f},.198f),
            ball(21,{.36f,2.69f,.117f},.304f),ball(21,{.38f,2.238f,.181f},.264f),
            ball(18,{-.303f,2.667f,.101f},.297f),ball(18,{-.336f,2.213f,.165f},.25f)
        };
        Vec omega{};
        // Guard the visible hooked end where it curls back toward the sleeve.
        // Roll the wand round its grip axis rather than pointing the crystal
        // through the face to evade a contact much closer to the hand.
        const Vec shaft=unit(column(wand,2));
        const Vec hook=rotate(wand,{-.292f,-.337f,-.415f})*inv;
        const Vec fore=body[1].p;
        const Vec towards=fore-shaft*dot(fore,shaft);
        const Vec lateral=hook-shaft*dot(hook,shaft);
        const float q=dot(shaft,cross(towards,lateral));
        const float pressure=1.f-ease(.085f,.344f,length(hook-fore));
        omega=shaft*(.4f*pressure*q/std::sqrt(.00033f+q*q));
        for(int pass=0;pass<6;++pass){
            Matrix turn{1,0,0, 0,1,0, 0,0,1, 0,0,0};
            swivel(turn,{},omega);
            Vec torque{};
            float weight = 0.f;
            for(const auto& bead : staff){
                const Vec ray = rotate(turn,rotate(wand,bead.p-f.grip)*inv);
                for(const auto& part : body){
                    const Vec gap = ray-part.p;
                    const float radius = part.r+bead.r;
                    if(dot(gap,gap)>=radius*radius) continue;
                    const float depth = radius-length(gap);
                    const Vec axis = cross(ray,gap);
                    const float leverage = std::max(.357f,length(ray));
                    const float pressure = depth*ease(0,.07f,depth)*(part.r>.38f?2.f:1.f);
                    torque += axis*(1.41f*pressure*depth/(leverage*(length(axis)+.037f*leverage)));
                    weight += pressure;
                }
            }
            if(weight<=0.f) break;
            omega=limit(omega+torque*(1.f/(weight+.025f)),.73f);
        }
        swivel(output[f.item],anchor,omega);
    }

    template<class Skin> static void hyena(ensemble::Rig& pose, Skin skin, float scale) {
        // The ivory club is part of the other hand. Steer both about
        // the elbow only when the arc passes into the muzzle or cap.
        const Vec left = transform(skin(14),{-.93076f,3.45452f,-.13655f});
        const auto arm = [&](unsigned j,Vec p) {return (transform(skin(j),p)-left)*(1.f/scale);};
        const Vec stick = arm(13,{-1.15f,2.625f,1.393f});
        const Vec base = arm(13,{-1.14f,2.626f,.46f});
        const Vec eye = arm(1,{-.048f,4.740f,.628f});
        const Vec crown = arm(1,{-.048f,5.151f,.046f});
        const Vec edge = arm(1,{-.828f,5.126f,-.206f});
        const Vec right = arm(1,{.93f,5.107f,-.159f});
        const Vec brim = arm(1,{.501f,5.115f,-.089f});
        const Vec peak = arm(1,{.014f,5.876f,-.328f});
        const auto intrusion = [&](Vec a, Vec b){
            const Vec line=b-a;
            const auto proximity=[&](Vec center,float r){
                const float t=std::clamp(dot(center-a,line)/std::max(.1f,dot(line,line)),0.f,1.f);
                return r+.062f+.096f*ease(.77f,1.f,t)-length(center-(a+line*t));
            };
            return std::max({proximity(eye,.274f),proximity(crown,.345f),proximity(edge,.14f),proximity(right,.21f),proximity(brim,.184f),proximity(peak,.128f)});
        };
        const float hit=intrusion(base,stick);
        if(hit>-.255f) {
            const float shield=ease(-.23f,.43f,dot(stick-crown,unit(column(skin(1),0))));
            const Vec aim=unit(mix(unit(rotate(skin(27),{-.96f,-.12f,1.17f})),unit(column(skin(1),2)),shield));
            const Vec bend=cross(unit(stick+base),aim);
            const Vec swing=bend*((.42f+.18f*shield)*ease(-.255f,.217f,hit)/std::max(.38f,length(bend)));
            Matrix delta{1,0,0, 0,1,0, 0,0,1, 0,0,0};
            swivel(delta,{},swing);
            const float relief=hit-intrusion(rotate(delta,base),rotate(delta,stick));
            for(unsigned j:{13u,14u}) swivel(pose[j],left,swing*ease(-.08f,.08f,relief));
        }
        const Vec pivot = transform(skin(22),{.84232f,3.52267f,-.14948f});
        const auto local = [&](unsigned j, Vec p) { return (transform(skin(j),p)-pivot)*(1.f/scale); };
        const Vec palm = local(25,{1.09f,2.50f,.37f});
        // Let the throwing wrist unfold as the arm reaches out to its
        // resting side. Keep a small cup so the fingers support the bomb.
        const Matrix chest = skin(27);
        const Vec reach = palm-local(27,{0.f,4.1f,0.f});
        const float open = ease(1.31f,1.93f,dot(reach,unit(column(chest,0))))*
            ease(-1.f,-.34f,dot(reach,unit(column(chest,1))));
        if (open>0.f) {
            const Vec wrist = transform(skin(25),{1.17f,2.834f,.175f});
            const Vec fore = (wrist-pivot)*(1.f/scale);
            const Vec grip = unit(palm-fore);
            const Vec axis = cross(grip,unit(fore));
            const float arc = std::atan2(length(axis),dot(grip,unit(fore)));
            const float flex = std::clamp((arc-.33f)*.68f,0.f,.48f);
            const Vec relax = axis*(open*flex/std::max(.15f,length(axis)));
            for(unsigned j:{25u,31u}) swivel(pose[j],wrist,relax);
            const Vec lift = cross(unit(fore),unit(column(chest,1)))*(.132f*open);
            for(unsigned j:{22u,25u,31u}) swivel(pose[j],pivot,lift);
        }
        // Follow the whole shaft near the fingers and the brow. The hand
        // and bomb rotate together, so their original curl stays intact.
        const Vec hand = local(13,{-1.123f,2.604f,.29f});
        const Vec nose = local(1,{-.048f,4.700f,.652f});
        const Vec hood = local(1,{-.048f,5.015f,.215f});
        const Vec ear = local(1,{1.11f,5.087f,-.206f});
        const Vec hat = local(1,{-.04f,5.543f,-.142f});
        const Vec tip = local(13,{-1.15f,2.625f,1.393f});
        const Vec butt = local(13,{-1.143f,2.625f,-.128f});
        const Vec cuff = local(14,{-1.098f,2.918f,.124f});
        const Vec shaft = tip-hand;
        const float shaftLength = std::max(.05f,dot(shaft,shaft));
        const auto nearest = [&](Vec p) {
            return hand+shaft*std::clamp(dot(p-hand,shaft)/shaftLength,0.f,1.f);
        };
        const auto gap = [&](Vec p) {
            return std::max({.478f-length(p-nose),.478f-length(p-hood),.418f-length(p-hand),
                             .316f-length(p-ear),.318f-length(p-tip),.24f-length(p-nearest(p)),
                             .394f-length(p-hat)});
        };
        const Vec center = local(31,{1.002f,2.60f,.42f});
        const Vec grasp = local(25,{1.09f,2.50f,.37f});
        const float overlap = std::max(gap(center),gap(grasp)-.045f);
        if (overlap <= -.425f) return;
        const Vec direction = unit(rotate(chest,{.93f,-.05f,1.12f}));
        const Vec axis = cross((center+grasp)*.5f,direction);
        Vec turn = axis*(.66f*ease(-.425f,.290f,overlap)/std::max(.38f,length(axis)));
        Matrix delta{1,0,0, 0,1,0, 0,0,1, 0,0,0};
        swivel(delta,{},turn);
        const float after = std::max(gap(rotate(delta,center)),gap(rotate(delta,grasp))-.045f);
        turn=turn*ease(-.14f,.066f,overlap-after);
        for(int pass=0;pass<5;++pass){
            Matrix rot{1,0,0, 0,1,0, 0,0,1, 0,0,0};
            swivel(rot,{},turn);
            const Vec ray=rotate(rot,center);
            Vec total{};
            float sum=0.f;
            const auto repel=[&](Vec obstacle,float radius) {
                const Vec away=ray-obstacle;
                const float gap=radius-length(away);
                if(gap<=0.f)return;
                const Vec twist=cross(ray,away);
                const float w=gap*ease(0,.07f,gap);
                total+=twist*((1.44f*w*w)/std::max(.048f,length(twist)));
                sum+=w;
            };
            repel(hand,.49f);
            repel(butt,.403f);
            repel(cuff,.494f);
            repel(nearest(ray),.306f);
            repel(tip,.351f);
            repel(nose,.499f);
            repel(hood,.501f);
            repel(ear,.46f);
            repel(hat,.420f);
            if(sum<=0.f)break;
            turn=limit(turn+total*(1.f/(sum+.013f)),.817f);
        }
        for (unsigned joint : {22u,25u,31u}) swivel(pose[joint],pivot,turn);

    }


    bool blade() const { return cls_ == 1 || cls_ == 5 || cls_ == 9; }

    template<class Skin> void solve(ensemble::Rig& output, Skin skin, float scale, float ground) const {
        if (!count_ || !(scale > 0.f)) return;
        if (cls_ == 4) dwarfGaze(output,skin);
        if (cls_ == 5) knightGuard(output,skin,scale);
        if (cls_ == 5 || cls_ == 13) maceArm(output,skin,scale);
        if (cls_ == 15) return hyena(output,skin,scale);
        if (cls_ == 7) { jester(output,skin,scale); return guard(output,skin,scale); }
        if (cls_ == 14) return medusa(output,skin,scale);
        const auto& f = fit_;
        if (cls_ == 8) {
            // The Minotaur's returning overhead sweep crosses the horns at
            // the grip. Rotate the whole forearm around the fitted elbow,
            // then let the regular shaft solver handle any residual contact.
            const Matrix chest = skin(f.chest), axe = skin(f.item);
            const Vec sweep = transform(chest,{-.16f,4.87f,.65f});
            const Vec offset = (transform(axe,f.grip)-sweep)*(1.f/scale);
            const Vec axis = unit(column(axe,2));
            const float across = -dot(axis,unit(column(chest,0)));
            const float rise = dot(axis,unit(column(chest,1)));
            // Leave the upright guard and recoiling hand behind the horns free.
            const Vec reach = unit(column(chest,2))-unit(column(chest,0));
            const float weight = (1.f-ease(.51f,1.13f,length(offset)))*
                ease(-.70f,-.22f,dot(offset,reach))*
                ease(.08f,.41f,across)*(1.f-ease(.28f,.48f,rise));
            if (weight > 0.f) {
                const Vec elbow = transform(skin(f.forearm),{.995994f,3.420872f,-.330239f});
                const Vec turn = unit(column(chest,1))*(.75f*weight);
                for (unsigned joint : {f.forearm,f.wrist,f.item}) swivel(output[joint],elbow,turn);
            }

            // Keep the axe haft outside the folded right leg during
            // the plunging strike. Lift the hand with the entire haft.
            const Vec knee = transform(skin(12),{.47f,1.31f,.30f});
            const Vec thigh = transform(skin(11),{.69f,1.90f,.21f});
            const Vec grip = transform(axe,f.grip);
            const float fold = std::min(length(knee-grip),length(thigh-grip))/scale;
            const float outward = dot(offset,unit(column(chest,0)));
            const float lean = std::abs(dot(unit(column(axe,0)),unit(column(chest,1))));
            const float clear = (1.f-ease(.22f,.42f,fold))*ease(.94f,1.04f,outward)*
                (1.f-ease(.22f,.40f,lean));
            if (clear>0.f) {
                const Vec elbow = transform(skin(f.forearm),{.995994f,3.420872f,-.330239f});
                const Vec turn = axis*(.48f*clear);
                for (unsigned joint : {f.forearm,f.wrist,f.item}) swivel(output[joint],elbow,turn);
            }
        }
        const Matrix w = skin(f.item);
        const Vec anchor = transform(w, f.grip);
        Vec shift{};
        if (blade()) {
            // The arcade sword pivots at the wrist, not at the grasp.
            shift = transform(skin(f.wrist),f.grip)-anchor;
            if (cls_ == 1) shift = shift*.45f;
            if (cls_ == 5) shift = shift*(.6f*ease(.125f,.28f,length(shift)/scale));
            shift = limit(shift,.32f*scale);
        }
        const Vec grip = anchor + shift;
        const float inv = 1.f/scale;
        Vec head = (transform(skin(f.head), f.crown) - grip)*inv;
        if (cls_ == 8) head = mix((transform(skin(f.chest), f.crown)-grip)*inv,head,.33f);
        const Vec torso = (transform(skin(f.chest), f.sternum) - grip)*inv;
        const Vec arm = (transform(skin(f.forearm), arm_) - grip)*inv;
        Vec turn{};
        if (cls_ == 4) {
            // Keep the two-handed swings free. Raise the hammer away from
            // the helmet only as the held shaft approaches the idle arc.
            const Vec x = unit(rotate(w, {.9948807f,0,.1010563f}));
            const Vec y = unit(column(w,1));
            const Vec z = unit(cross(x,y));
            const Vec h{dot(head,x),dot(head,y),dot(head,z)};
            const Vec l = (transform(skin(8), {-1.2f,1.39f,.26f})-grip)*inv;
            const float idle = 1.f-ease(.14f,.60f,length(h-Vec{-.25f,-.485f,.70f}));
            const float free = ease(.38f,.85f,length(l-z*dot(l,z)));
            const float lift = idle*free;
            // The sleeve follows the fist partway so there is no wrist
            // gap. Preserve the support hand when the shaft is braced.
            const Vec rise = x*(.275f*scale*lift);
            const float support = (1.f-ease(.33f,.60f,length(h-Vec{-.78f,-.20f,1.20f})))*
                (1.f-ease(.30f,.50f,length(l)))*(1.f-lift);
            const auto raise = [&](unsigned j, float distance) {
                auto& m = output[j];
                m[9] += rise.x*distance;
                m[10] += rise.y*distance;
                m[11] += rise.z*distance;
            };
            swivel(output[f.item], grip, x*(-.08726646f*lift-.34906585f*support));
            swivel(output[f.item], grip, y*(.38397244f*lift+.45378561f*support));
            raise(f.item,1.f);
            raise(f.wrist,1.f);
            raise(f.forearm,.48f);
            // Dwarf hammer. Keep the head outside the brow, beard and
            // crossed arms during co-operative attacks and compressed guards.
            // Work around the grip in the corrected hammer's local axes.
            const Matrix club = skin(f.item);
            const Vec handle = transform(club, f.grip);
            const Vec along = unit(rotate(club,{-.128f,.017f,1.f}));
            const Vec out = unit(cross(column(club,1),along));
            const Vec up = unit(cross(along,out));
            const auto local = [&](unsigned joint, Vec point) {
                const Vec v = (transform(skin(joint),point)-handle)*inv;
                return Vec{dot(v,out),dot(v,up),dot(v,along)};
            };
            const auto pressure = [&](unsigned joint, Vec point, float radius) {
                const Vec q = local(joint,point);
                const float gap = std::clamp(q.z,1.09f,1.69f)-q.z;
                const float side = std::sqrt(q.x*q.x+q.y*q.y+gap*gap);
                return (radius+.505f-side)*ease(.20f,.68f,q.z)*
                       (1.f-ease(.09f,.46f,q.x));
            };
            const float overlap = std::max({0.f,
                pressure(7,{0,3.62f,.23f},.571f),
                pressure(7,{0,3.25f,.515f},.378f),
                pressure(31,{0,2.71f,.785f},.379f),
                pressure(31,{0,2.42f,.22f},.718f),
                pressure(23,{.95f,2.91f,.06f},.405f),
                pressure(12,{-.95f,2.91f,.06f},.405f),
                pressure(10,{-1.20f,1.88f,.10f},.313f),
                pressure(24,{.43f,1.16f,.1f},.38f),
                pressure(13,{-.43f,1.16f,.1f},.38f)});
            if (overlap > .0001f) {
                const Vec sweep = up*(.87f*std::min(.83f,overlap));
                swivel(output[f.item],handle,sweep);
                swivel(output[f.wrist],handle,sweep);
            }
            // When carried behind the head, the shaft itself can intersect
            // the layered mail. Raise hand and hammer together across it.
            const Vec shoulder = local(23,{.951f,2.928f,.056f});
            const float off = std::sqrt(shoulder.x*shoulder.x+shoulder.y*shoulder.y);
            const float relief = (1.f-ease(.11f,.618f,off))*
                ease(-.43f,.13f,shoulder.z)*(1.f-ease(.69f,1.29f,shoulder.z))*
                ease(.52f,1.08f,length(l));
            const Vec chest = local(31,{0,2.53f,.66f});
            const float brace = (1.f-ease(.15f,.63f,std::sqrt(chest.x*chest.x+chest.y*chest.y)))*
                ease(-.26f,.15f,chest.z)*(1.f-ease(.56f,1.14f,chest.z));
            const float outward = 1.f-2.f*ease(.05f,.29f,shoulder.x);
            Vec offset = out*(scale*(.34f*relief*outward+.29f*brace));
            // Check the helmet after the grip rotation and shoulder lift.
            // Use a rounded box for the hammer and a capsule for the shaft.
            const Matrix tool = skin(f.item);
            const Vec centre = transform(skin(7),{0.f,3.58f,.21f});
            const Vec delta = (centre-transform(tool,f.grip)-offset)*inv;
            const Vec u = unit(rotate(tool,{.99488f,0.f,.10106f}));
            const Vec v = unit(column(tool,1)), axis = unit(cross(u,v));
            const Vec p{dot(delta,u),dot(delta,v),dot(delta,axis)};
            const Vec block{std::clamp(p.x,-.31f,.29f),std::clamp(p.y,-.37f,.40f),
                             std::clamp(p.z,.91f,1.83f)};
            const Vec shaft{0.f,0.f,std::clamp(p.z,-.50f,.90f)};
            const auto avoid = [&](Vec nearPoint,float radius) {
                const Vec away = nearPoint-p;
                const float gap = radius-length(away);
                return unit(away)*(std::max(0.f,gap)*ease(0.f,.055f,gap));
            };
            const Vec blockPush = avoid(block,.785f), shaftPush = avoid(shaft,.835f);
            const float blend = ease(-.025f,.025f,length(shaftPush)-length(blockPush));
            const Vec push = limit(mix(blockPush,shaftPush,blend),.36f);
            offset += (u*push.x+v*push.y+axis*push.z)*scale;
            if (length(offset)>0.f) {
                for (unsigned joint : {f.item,f.wrist,f.forearm}) {
                    auto& m = output[joint];
                    const float t = joint == f.forearm ? .57f : 1.f;
                    m[9] += offset.x*t;
                    m[10] += offset.y*t;
                    m[11] += offset.z*t;
                }
            }
            dwarfHammer(output,skin,scale);
            return;
        } else {
            // The shaft follows the actual weapon curve. Combine soft
            // contact corrections rather than selecting a nearest vertex
            // whose identity switches as the animation plays.
            std::array<Bead,3> extra{};
            const auto add = [&](int slot,unsigned j,Vec p,float r) {
                extra[slot] = {(transform(skin(j),p)-grip)*inv,r};
            };
            switch (cls_) {
            case 1:
                add(0,23,{.73f,4.05f,-.065f},.186f);
                add(1,21,{.43f,2.09f,.25f},.28f);
                add(2,22,{.62f,1.38f,.23f},.25f);
                break;
            case 3:
                add(0,f.wrist-1,{.644f,3.694f,-.267f},.15f);
                add(1,f.wrist-3,{.37f,2.025f,.08f},.23f);
                add(2,f.wrist-2,{.452f,1.23f,-.05f},.19f);
                break;
            case 5:
                add(0,21,{.94f,4.40f,.21f},.28f);
                add(1,22,{.515f,2.17f,.35f},.355f);
                add(2,24,{.53f,1.44f,.21f},.31f);
                break;
            case 9:
                add(0,22,{.80f,4.14f,-.05f},.25f);
                add(1,20,{.52f,2.26f,.21f},.28f);
                add(2,21,{.62f,1.46f,.14f},.26f);
                break;
            }
            for (int pass=0; pass<(blade()?3:1); ++pass) {
              Matrix rotation{1,0,0, 0,1,0, 0,0,1, 0,0,0};
              swivel(rotation,{},turn);
              Vec torqueSum{};
              float strength = 0.f;
              for (unsigned i=0; i<count_; ++i) {
                const auto& bead = shaft_[i];
                const Vec ray = rotate(rotation,rotate(w,bead.p-f.grip)*inv);
                const float r = length(ray);
                if (r < (blade()?.235f:.23f)) continue;
                const auto avoid = [&](Vec center, float radius) {
                    const Vec away = ray-center;
                    const float gap = radius+bead.r-length(away);
                    if (gap <= 0.f) return;
                    const Vec torque = cross(ray,away);
                    const float q = gap*ease(0,blade()?.10f:.09f,gap);
                    const float leverage = std::max(blade()?.45f:.38f,r);
                    const float damp = blade()?.076f*leverage:.065f*r;
                    torqueSum += torque*((blade()?1.15f:1.24f)*q*q/(leverage*(length(torque)+damp)));
                    strength += q;
                };
                avoid(head,f.skull);
                avoid(torso,f.trunk);
                avoid(arm,f.sleeve);
                for (const auto& part : extra) if (part.r) avoid(part.p,part.r);
              }
              if (strength <= 0) break;
              turn = limit(turn + torqueSum*(1.f/(strength+(blade()?.035f:.015f))), blade()?.49f:.57f);
            }
        }
        if (cls_ == 12) {
            // The Ogre braces the club with both hands during the Dwarf
            // throw. A pivot-only correction cannot free an embedded grip.
            const Vec x = unit(column(w,0)), y = unit(column(w,1));
            const Vec z = unit(cross(x,y));
            const Vec left = (transform(skin(8),{-1.25f,1.48f,.78f})-grip)*inv;
            const Vec gaze = unit(column(skin(f.head),2));
            const float side = dot(head,x);
            const float upright = ease(.83f,.955f,dot(z,unit(column(skin(f.chest),1))));
            const float brace = (1.f-ease(.32f+.50f*upright,.45f+.53f*upright,length(left))) *
                ease(-.46f,-.18f,dot(head,z)) *
                (1.f-ease(.13f,.30f,std::abs(dot(head,y)))) *
                (1.f-ease(.88f,1.09f,std::abs(dot(head,z)))) *
                (1.f-ease(.77f,.82f,std::abs(side))) * ease(.50f,.615f,dot(x,gaze)) *
                ease(-.48f,-.14f,dot(y,gaze));
const auto local = [&](Vec p) { return Vec{dot(p,x),dot(p,y),dot(p,z)}; };
            const auto nearPose = [](Vec p, float a, float b) { return 1.f-ease(a,b,length(p)); };
            const Vec skull = local(head), palm = local(left);
            const Vec belt = local((transform(skin(28),{0,1.82f,.37f})-grip)*inv);
            const Vec foot = local((transform(skin(27),{.60f,.19f,.32f})-grip)*inv);
            // Stepping attack catches the club across the brow and waist.
            const float step = nearPose(skull-Vec{-.68f,-.08f,.47f},.38f,.67f) *
                nearPose(belt-Vec{-.29f,-.23f,-.65f},.22f,.52f) *
                nearPose(palm-Vec{.23f,-.32f,-.10f},.24f,.47f) * ease(.04f,.23f,palm.x);
            // Ease the grip forward on release and clear the support hand.
            const float release = nearPose(skull-Vec{-.85f,-.10f,.68f},.12f,.49f) *
                nearPose(palm-Vec{-.47f,-.46f,1.05f},.14f,.27f);
            const float curl = nearPose(foot-Vec{-.10f,-.16f,-.40f},.85f,.99f) *
                (1.f-ease(.31f,.48f,std::abs(foot.y))) *
                nearPose(belt-Vec{-.99f,-.05f,-.27f},.76f,1.03f);
            const float windup = nearPose(skull-Vec{-.89f,-.23f,1.085f},.56f,.73f) *
                nearPose(belt-Vec{-1.17f,-.10f,-.50f},.42f,.50f) *
                ease(.75f,.93f,skull.z)*(1.f-ease(-.03f,.10f,skull.y));
            const Vec sleeve = (transform(skin(10),{-1.23f,1.91f,.44f})-grip)*inv - head;
            const auto faceLocal = [&](Vec p) {
                const auto skullPose=skin(f.head);
                return Vec{dot(p,unit(column(skullPose,0))),dot(p,unit(column(skullPose,1))),dot(p,gaze)};
            };
            const float overhead = ease(.45f,.94f,nearPose(skull-Vec{-.87f,.03f,-1.18f},.50f,.74f) *
                nearPose(palm-Vec{-.17f,.22f,-.98f},.23f,.46f) *
                nearPose(faceLocal(sleeve)-Vec{.24f,-.17f,.03f},.20f,.48f) * ease(.45f,.60f,-dot(gaze,y)));
            const float entry = ease(.45f,.94f,nearPose(skull-Vec{-1.f,.46f,-.27f},.38f,.55f) *
                nearPose(belt-Vec{-.50f,-.22f,-1.25f},.32f,.52f) *
                nearPose(faceLocal(left-head)-Vec{-.19f,-.68f,.33f},.20f,.45f) *
                nearPose(palm-Vec{-.63f,-.27f,-.11f},.34f,.54f));
            // Clear the support hand from the cheek during follow through.
            const Vec cheek = faceLocal(left-head);
            const float follow = ease(.68f,.98f,
                nearPose(cheek-Vec{.30f,-.72f,.43f},.25f,.48f) *
                nearPose(belt-Vec{-1.43f,.43f,-1.13f},.26f,.48f) *
                nearPose(skull-Vec{-2.05f,.64f,-.03f},.68f,.95f) *
                nearPose(palm-Vec{-2.45f,.12f,-.44f},.60f,.88f));
            const float lift = ease(.68f,.98f,
                nearPose(faceLocal(sleeve)-Vec{.58f,-.43f,.01f},.26f,.47f) *
                nearPose(palm-Vec{-.23f,.03f,-.86f},.24f,.48f) *
                nearPose(skull-Vec{-1.17f,-.51f,-.65f},.61f,.82f) *
                ease(.73f,.82f,-dot(gaze,y)));
            const float snap = ease(.68f,.98f,
                nearPose(cheek-Vec{.45f,-.83f,.17f},.24f,.43f) *
                nearPose(skull-Vec{-.92f,.57f,-.97f},.25f,.58f) *
                nearPose(belt-Vec{-.15f,-.47f,-1.55f},.30f,.55f) *
                nearPose(palm-Vec{-.19f,.15f,-.50f},.24f,.57f));
            if (brace+step+release+curl+windup+overhead+entry+follow+snap+lift > 0.f) {
                // Set the hands ahead of the face, lower them towards the
                // chest, and roll the whole grip forward about its center.
                const float drop = .67f*(1.f-ease(.42f,.78f,dot(head,z)));
                const float lead = .92f+.025f*ease(.53f,.58f,dot(head,z));
                const Vec shared = (x*(lead+side) - z*drop)*brace +
                    x*(.65f*step + .34f*release + .59f*entry) + gaze*(.73f*overhead+.59f*lift+.54f*snap);
                // A high kick tucks the toes under the handle. Keep the shaft
                // on their outside, then ease back as the foot extends.
                const float across = ease(-.04f,.13f,foot.x);
                const float kick = .55f-.25f*ease(.78f,1.03f,-foot.z);
                const Vec outward = x*(kick-.13f*across)+y*(kick+.18f*across);
                const Vec move = (shared+outward*curl+x*(.40f*windup))*scale;
                const Vec support = (shared+(gaze*.34f-unit(column(skin(f.head),1))*.30f)*follow+(gaze*.54f-unit(column(skin(f.head),1))*.61f)*windup)*scale;
                const Vec sweep = y*(.25f*brace);
                Matrix rot{1,0,0,0,1,0,0,0,1,0,0,0};
                swivel(rot,{},sweep);
                const auto advance = [&](unsigned j, Vec d) {
                    auto& m=output[j];
                    m[9]+=d.x; m[10]+=d.y; m[11]+=d.z;
                };
                const auto braceArm = [&](unsigned hand,unsigned fore,unsigned upper,Vec wrist,Vec elbow,Vec shoulder) {
                    const Vec p=transform(skin(hand),wrist);
                    const Vec e=transform(skin(fore),elbow);
                    const Vec s=transform(skin(upper),shoulder);
                    const Vec offset = hand==26 ? move : support;
                    const Vec d=offset + (rotate(rot,p-grip)-(p-grip));
                    const auto aim = [&](unsigned j,Vec pivot,Vec a,Vec b) {
                        const Vec axis = cross(unit(a),unit(b));
                        const float angle = std::atan2(length(axis),dot(unit(a),unit(b)));
                        swivel(output[j],pivot,axis*(angle/std::max(.00001f,length(axis))));
                    };
                    // The right forearm passes the tusks as the grip drops.
                    const float tuck = hand==26 ? .45f*(1.f-ease(0.f,.34f,dot(head,z))) : 0.f;
                    const Vec bend = d*.53f - z*(tuck*scale*brace) + gaze*(hand==8 ? scale*(.37f*overhead+.23f*lift+.28f*snap) : 0.f);
                    aim(upper,s,e-s,e+bend-s);
                    aim(fore,p,e-p,e+bend-(p+d));
                    advance(upper,bend*.26f);
                    advance(fore,d*.82f+bend*.18f);
                    swivel(output[hand],grip,sweep);
                    advance(hand,offset);
                };
                braceArm(26,24,22,{1.298f,1.468f,.249f},{1.154f,2.137f,.093f},{.84f,2.78f,.17f});
                if (length(support)>1.e-7f) braceArm(8,10,12,{-1.195f,1.572f,.564f},{-1.104f,2.201f,.267f},{-.84f,2.78f,.17f});
                turn = turn*(1.f-brace) + sweep;
                shift = move;
            }
        }
        swivel(output[f.item], anchor, turn);
        if (cls_ == 2 || cls_ == 10) {
            // Staff and trident must turn around the authored grip. The thin
            // haft can slip between beads at the shoulder and folded shin.
            const Vec axis = unit(column(skin(f.item),2));
            const auto point = [&](unsigned bone, Vec bind) {
                return (transform(skin(bone),bind) - anchor)*inv;
            };
            const auto lateral = [&](Vec v) { return v - axis*dot(axis,v); };
            Vec correction{};
            if (cls_ == 2) {
                const Vec shoulder = point(25,{.74f,3.84f,-.07f});
                const Vec elbow = point(25,{.87f,3.40f,-.15f});
                const float across = 1.f-ease(.14f,.43f,length(lateral(shoulder)));
                const float bent = 1.f-ease(.08f,.31f,length(lateral(elbow)));
                const Vec escape = lateral(shoulder*.4f + elbow*.6f + head*.17f);
                const Vec bias = lateral(elbow + arm*.45f);
                correction += cross(axis,escape)*(.36f*across/std::max(.11f,length(escape)));
                correction += cross(axis,bias)*(.29f*bent*(1.f-across)/std::max(.12f,length(bias)));
                // The back end must be over the shoulder, or the caster
                // leaning back with the elbow trapped beside the haft.
                const float back = ease(.48f,.74f,-dot(axis,shoulder));
                const float lean = ease(.16f,.63f,unit(column(skin(f.chest),2)).y);
                const Vec pelvis = point(20,{0,2.72f,.05f});
                correction = correction*(back*std::max(across,lean)*std::max(across,ease(.16f,.42f,-pelvis.y)));
            } else {
                // Keep the upright guard clear of the legs.
                const Vec ear = point(11,{.46f,5.08f,.28f});
                const float close = 1.f-ease(.155f,.395f,length(lateral(ear)));
                const float above = ease(.45f,.9f,dot(axis,ear));
                correction += cross(lateral(ear+head*.36f),axis)*(.62f*close*above*(1.f-ease(.91f,.98f,axis.y)));
                const Vec muzzle = point(11,{.05f,4.28f,.77f});
                const float front = ease(.24f,.61f,dot(axis,muzzle))*
                    (1.f-ease(.11f,.32f,length(lateral(muzzle))));
                const Vec nose = lateral(muzzle+head*.21f);
                correction += cross(nose,axis)*(.173f*front*(1.f-ease(.90f,.975f,axis.y))/std::max(.18f,length(nose)));
                const Vec foot = point(19,{.76f,.15f,.13f});
                const Vec shin = point(22,{.69f,.73f,-.04f});
                const float low = ease(.52f,1.25f,dot(axis,foot))*
                    (1.f-ease(.24f,.67f,length(lateral(foot))));
                const Vec away = lateral(foot*.6f+shin*.4f);
                correction += cross(away,axis)*(.28f*low/std::max(.16f,length(away)));
            }
            swivel(output[f.item],anchor,limit(correction,.37f));
        }
        output[f.item][9] += shift.x;
        output[f.item][10] += shift.y;
        output[f.item][11] += shift.z;
        if (cls_ == 0) {
            // Carry the right hand and axe together around the bent elbow.
            // When the Warrior kicks high, the handle would intersect the shin.
            const Matrix chest = skin(f.chest);
            const Vec axis = unit(column(w,2));
            const Vec up = unit(column(chest,1)), side = unit(column(chest,0));
            const Vec front = unit(column(chest,2));
            const Vec knee = (transform(skin(13),{.585f,1.16f,-.02f}) - grip)*inv;
            const float kick = (1.f-ease(.41f,.91f,length(knee))) *
                ease(.30f,.60f,dot(axis,up)) * ease(.18f,.59f,dot(axis,front)) *
                ease(.07f,.245f,dot(axis,side));
            // Move the crossed axe in front of the brow during a forward fall.
            const float fold = ease(.41f,.74f,dot(head,axis)) *
                (1.f-ease(1.02f,1.33f,length(head))) *
                ease(.68f,.88f,-dot(axis,side)) *
                ease(.54f,.74f,-dot(head,side));
            // While stunned the shaft lies crosswise against the temple.
            const float guard = (1.f-ease(.67f,.80f,length(head))) *
                ease(.60f,.86f,-dot(axis,front)) * ease(.26f,.39f,-dot(head,side));
            // Ease the returning cut past the brow and side of the head.
            const float temple = (1.f-ease(1.f,1.22f,length(head))) *
                ease(.70f,.85f,-dot(axis,front)) * ease(.29f,.43f,dot(head,side));
            const float brow = ease(.77f,.915f,dot(head,axis)) *
                (1.f-ease(1.18f,1.36f,length(head))) *
                ease(.39f,.64f,-dot(axis,side)) * ease(.15f,.36f,-dot(axis,front)) *
                ease(.32f,.43f,dot(axis,up)) * (1.f-ease(-.76f,-.48f,dot(head,front)));
            if (kick + fold + guard + temple + brow > 0.f) {
                const Vec elbow = transform(skin(f.forearm),{.995994f,3.420872f,-.330239f});
                const Vec sweep = side*(.28f*temple - .30f*kick) +
                    up*(.24f*(temple + brow)) +
                    front*(-.29f*temple - .44f*kick - .395f*fold - .42f*guard);
                for (unsigned joint : {f.forearm,f.wrist,f.item}) swivel(output[joint],elbow,sweep);
            }
        }
        if (cls_ == 9) {
            // Feather tips extend well above the shoulder. Sweep the blade
            // outboard around the grasp as it approaches the raised wing.
            const Matrix sword = skin(f.item);
            const Vec root = (transform(skin(0),{.57f,4.51f,-1.04f})-grip)*inv;
            const Vec normal = unit(column(sword,1)), edge = unit(column(sword,2));
            const float along = dot(root,edge);
            const float wing = (1.f-ease(.58f,1.2f,length(root-edge*along)))*
                ease(.2f,.78f,along)*(1.f-ease(1.95f,2.65f,along))*
                (1.f-ease(-.02f,.12f,dot(root,unit(column(sword,0)))));
            swivel(output[f.item],grip,normal*(.47f*wing));
        }
        if (cls_ == 1 || cls_ == 9) {
            // A guard or pommel already embedded in a shield, breastplate
            // or lifted knee cannot be cleared by turning only the blade.
            // Carry hand and sword together around the fitted right elbow.
            const Matrix sword = skin(f.item);
            const Vec x = unit(column(sword,0)), y = unit(column(sword,1)), z = unit(column(sword,2));
            const Vec shield = (transform(skin(cls_ == 1 ? 13 : 12),{-1.49f,3.1f,-.08f})-grip)*inv;
            const float brace = (1.f-ease(.58f,1.22f,length(shield)))*
                ease(.35f,.83f,-dot(torso,x))*ease(-.79f,.12f,dot(shield,z))*
                ease(-.84f,-.64f,dot(shield,x));
            const Vec pivot = transform(skin(f.forearm),cls_ == 1 ?
                Vec{1.078f,3.433f,-.173f}:Vec{1.028f,3.495f,-.11f});
            const Vec plate = (transform(skin(f.chest),{0,3.94f,.15f})-grip)*inv;
            const float forward = dot(plate,z);
            const float across = (1.f-ease(.83f,1.23f,length(plate-z*forward)))*
                ease(.4f,.82f,forward)*(1.f-ease(1.3f,1.81f,forward))*ease(.18f,.47f,dot(plate,y));
            const float chest = 1.f-ease(.43f,.73f,length(plate));
            const float neck = cls_ == 1 ? 1.f-ease(.25f,.49f,length(plate-y*1.1f)) : 0.f;
            const Vec knee = (transform(skin(cls_ == 1 ? 22 : 21),{.53f,1.25f,.37f})-grip)*inv;
            const float fold = (1.f-ease(.4f,.69f,length(knee)))*ease(.04f,.22f,dot(knee,z));
            const Vec sweep = (z*.94f+y*.35f-x*.18f)*brace +
                (z*.6f+y*.13f+x*.19f)*across + z*(.36f*std::max(chest,neck)) +
                (x*.21f-y*.33f-z*.19f)*fold;
            // A plunging blade can already be touching the ground. Fade
            // this extra reach before the hand follows the sword into it.
            const float room = std::isfinite(ground) ?
                ease(0.f,.38f,(support.lowest(sword)-ground)*inv) : 1.f;
            for (unsigned j : {f.forearm,f.wrist,f.item})
                swivel(output[j],pivot,limit(sweep,1.03f)*room);
        }
        // Turn the folded bow arm about its own elbow, leaving a drawn
        // bow untouched and keeping the grip rigid relative to the wrist.
        if (cls_ == 3) {
            const Matrix chest = skin(0);
            const Vec axis = unit(column(w,2));
            const Vec side = unit(column(chest,0)), up = unit(column(chest,1)), front = unit(column(chest,2));
            const Vec elbow = transform(skin(f.forearm),{.82417536f,3.3082979f,-.295801f});
            const Vec arm = (elbow-grip)*inv;
            const float across = ease(.05f,.265f,dot(head,side))*ease(.32f,.60f,-dot(axis,front))*ease(.16f,.36f,dot(arm,up));
            const float tuck = ease(.49f,.66f,dot(arm,side))*ease(.04f,.31f,dot(axis,front))*ease(-.01f,.18f,dot(arm,up))*ease(.82f,.62f,-dot(head,front));
            const float lift = ease(.57f,.48f,length(head))*ease(.77f,.81f,dot(arm,side));
            const float waist = ease(.74f,.825f,dot(axis,side))*ease(.30f,.38f,dot(axis,front))*ease(.65f,.47f,-dot(head,front))*ease(.10f,.23f,dot(arm,side));
            if (across+tuck+lift+waist > 0.f) {
                const Vec angle = side*(-.29f*(tuck+lift+waist))+up*(.29f*(across+tuck+lift+waist))+front*(.29f*(tuck-across));
                for (unsigned j : {f.forearm,f.wrist,f.item}) swivel(output[j],elbow,angle);
            }
        }
        if (cls_ == 11) tigress(output,skin,scale);
        if (cls_ == 5 || cls_ == 13) mace(output,skin,scale);
        if (cls_ == 6) sorceress(output,skin,scale);
        if (cls_ == 8) { guard(output,skin,scale); horns(output,skin,scale); }
    }

public:
    Support support;

    bool affects(unsigned joint) const {
        if (!count_) return false;
        if (joint == fit_.item || joint == fit_.forearm) return true;
        if (cls_ == 4 && (joint == 7 || joint == 8 || joint == 10)) return true;
        if (cls_ == 12) return joint == 8 || joint == 10 || joint == 12 ||
                               joint == 22 || joint == 24 || joint == 26;
        if (cls_ == 5 && (joint == 6 || joint == 8 || joint == 10 || joint == 12 ||
                          joint == 21 || joint == 28)) return true; // Knight guard
        if (cls_ == 15 && (joint == 13 || joint == 14)) return true; // Hyena club arm
        if (cls_ == 8 && (joint == 4 || joint == 7 || joint == 8 || joint == 13)) return true; // Minotaur's arms, clear of the horns
        if (cls_ == 2 || cls_ == 10) return false;
        return joint == fit_.wrist || joint == fit_.forearm;
    }

    template<class Figure> void prepare(unsigned cls, unsigned held, const Figure& figure) {
        support.prepare(held,figure);
        hammerPoints_.clear();
        count_ = 0;
        cls_ = cls;
        fit_ = profile(cls, held);
        if (!fit_.skull || fit_.item != held || figure.size() < 25000) return;
        struct Bin { Vec sum; unsigned n = 0; float width = 0.f; };
        std::array<Bin,32> bins{};
        Vec hand{}, arm{};
        unsigned hands=0, arms=0, head=0, tools=0;
        bool fittedHood = false;
        for (const auto& v : figure) {
            const Vec p{v.place[0],v.place[1],v.place[2]};
            if (!finite(p)) return;
            if (v.node[0] == fit_.head && v.weight[0] >= 60) ++head;
            if (cls==15 && v.node[0]==1 && p.y>6.10f) fittedHood = true;
            if (v.weight[0] < 180) continue;
            if (v.node[0] == fit_.wrist) { hand += p; ++hands; }
            if (v.node[0] == fit_.forearm) { arm += p; ++arms; }
            if (v.node[0] != held || v.weight[0] != 255) continue;
            if (cls == 4) hammerPoints_.push_back(p);
            ++tools;
            const Vec offset = p-fit_.grip;
            if (std::abs(offset.z) >= 2.75f) continue;
            auto& bin = bins[blade() ? unsigned(std::floor(offset.z/.19f)+16) :
                                     unsigned((offset.z+2.75f)*4.f)];
            bin.sum += p;
            ++bin.n;
            bin.width = std::max(bin.width,length({offset.x,offset.y,0}));
        }
        // Do not operate on an arcade cage, an alternate skeleton, or a
        // pack lacking a separate held rigid mesh in this grip region.
        if (cls==15 && !fittedHood) return;
        if (tools < 500 || hands < 40 || arms < 40 || head < 40 ||
            length(hand*(1.f/hands)-fit_.grip) > .38f) return;
        arm_ = arm*(1.f/arms);
        // Blade poses frequently graze the wide upper part of the bracer.
        // Keep the anatomical center of the fitted sleeve as fur trim changes.
        if (cls_ == 11) arm_ = {.88081455f,3.08302259f,-.23207931f};
        if (cls_ == 1) arm_ = {1.18f,3.15f,.07f};
        if (cls_ == 5) arm_ = {1.27f,3.15f,.275f};
        // Keep the forearm landmark independent of the green leather cuff.
        if (cls_ == 6) arm_ = {.671013f,3.641684f,.04689f};
        if (cls_ == 9) arm_ = {1.22f,3.16f,-.08f};
        for (const auto& bin : bins) if (bin.n) {
            float width = std::clamp(bin.width*.60f,.065f,.25f);
            if (blade()) width = cls_ != 5 && bin.width > .30f ? .14f : std::clamp(bin.width*.77f,.065f,.32f);
            shaft_[count_++] = {bin.sum*(1.f/bin.n), width};
        }
        // The curved guard on these two swords extends across the blade.
        // The average of opposite tips would put both on the center line.
        if (count_ && (cls_ == 1 || cls_ == 9)) {
            const float z = cls_ == 1 ? .325f : .48f;
            for (float sign : {-1.f,1.f}) {
                shaft_[count_++] = {fit_.grip+Vec{-.055f*sign,.285f*sign,z},.086f};
                shaft_[count_++] = {fit_.grip+Vec{-.088f*sign,.457f*sign,z},.061f};
            }
        }
    }

    float apply(ensemble::Rig& pose, const DrapeData& d, float scale,
               float ground = std::numeric_limits<float>::quiet_NaN()) const {
        const auto skin = [&](unsigned j) { return join(pose[j],d.back[j]); };
        solve(pose,skin,scale,ground);
        if (count_ && scale > 0.f) unwind(pose,skin);
        float lift=support.landing(skin,scale,ground);
        // Bombs and nocked bows stay aligned. Other items turn in the
        // hand at contact without dragging the planted feet upwards.
        if (count_ && cls_ != 3 && cls_ != 7 && cls_ != 11 && cls_ != 15 &&
            scale>0.f && std::isfinite(ground)) {
            const Vec pivot = transform(skin(fit_.item),fit_.grip);
            swivel(pose[fit_.item],pivot,support.roll(skin,pivot,scale,ground-lift));
        }
        if (count_ && cls_==4 && scale>0.f) {
            // The bevel between support samples can still cross the floor
            // in a steep chop. Check the rigid surface only near the ground.
            const Matrix hammer=skin(fit_.item);
            const float plane=ground+.002f*scale;
            float low=std::numeric_limits<float>::infinity();
            if (std::isfinite(ground) && support.lowest(hammer)<ground+.25f*scale)
                for (Vec p : hammerPoints_) low=std::min(low,transform(hammer,p).y);
            // Seat the striking hand first so that the support hand braces
            // the corrected hammer. Either wrist may transfer its load to
            // the body during a fall. Re-evaluate support after each move.
            for (int i=0; i<4; ++i) {
                const float rise=plane-lift-low;
                if (rise>1.e-6f*scale) {
                    pose[fit_.item][10]+=rise;
                    pose[fit_.wrist][10]+=rise;
                    pose[fit_.forearm][10]+=.5f*rise;
                    low+=rise;
                } else if (i) break;
                if (!i) dwarfBrace(pose,skin,scale);
                lift=support.landing(skin,scale,ground);
            }
        }
        return lift;
    }
};
} // namespace gdl::hero
