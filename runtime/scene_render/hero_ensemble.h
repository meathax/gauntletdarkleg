#pragma once
// Optional colour-specific Blender exports for the seven other standard classes.
#include "hero_model.h"
#include "hero_alter_motion.h"
#include "hero_serpents.h"
#include "hero_medusa.h"
#include "hero_flights.h"
#include "hero_gait.h"
#include "hero_dwarf_fibres.h"
#include <string_view>
#include <limits>

namespace gdl::hero::ensemble {
constexpr int joints=40;
using Rig=std::array<Matrix,joints>;
struct Vertex {
    Vec p,n;
    float u,v;
    Vec colour;
    uint16_t bone,metal;
    uint16_t guide[4];
    float weight[4];
    uint16_t second,blend;
};
struct Anchor {
    Vec p;
    uint16_t bone,kind; // 1 fabric, 2 hair, 3 beard or Hyena cap, 4 soft trim
    float free,range;
};
struct Edge { uint16_t a,b; float length,stiffness; };
struct Contact { Vec a,b; float radius; unsigned bone; };
static_assert(sizeof(Vertex)==76 && sizeof(Anchor)==24 && sizeof(Edge)==12 && sizeof(Contact)==32);
struct Model {
    Gait gait;
    DwarfFibres fibres;
    uint64_t mask=0;
    Rig inverse{};
    std::array<Vec,joints> bind_pivot{};
    bool filter_at_pivot=false;
    struct Foot {
        unsigned joint=0;
        Vec forward{};
        std::vector<unsigned> pad;
        float radius=0;
    };
    std::array<Foot,2> feet{};
    unsigned alterPelvis=joints;
    // Drag, fibre coupling and damping for the fitted materials.
    struct Drape {float cloth,locks,coupling,damping;};
    Drape fabricResponse{1,1,1,0};
    struct Rest {
        float halfWidth=0,stagger=0,advance=0,toe=0;
        float turn=0,rise=0,bend=.129f;
    } rest;
    bool jackal=false,tigress=false,ogre=false;
    AlterMotion motion;
    SerpentRig serpents;
    MedusaFit medusa;
    FlightRig flights;
    struct Tuft { unsigned first,rows,skin; };
    std::vector<Tuft> legFur;
    void bind_leg_fur(unsigned cls){
        legFur.clear();
        if((cls!=8&&cls!=15)||contacts.size()<8||alterPelvis>=joints)return;
        // Groom.coat exports tapered pairs in root-to-tip order. Bind
        // each root to the skinned pelt so a moving knee carries its fur.
        for(unsigned link:{2u,3u,6u,7u}){
            bool calf=link&1;
            if(calf&&cls==15)continue;
            unsigned bone=contacts[link].bone,rows=calf?5:4;
            std::vector<unsigned> pelt,fur;
            for(unsigned i=0;i<vertices.size();++i){
                auto& v=vertices[i];
                if(v.bone!=bone)continue;
                if(v.metal==4)pelt.push_back(i);
                if(v.metal==3)fur.push_back(i);
            }
            if(pelt.empty()||fur.empty()||fur.size()%(2*rows)||fur.back()-fur.front()+1!=fur.size())continue;
            for(unsigned j=0;j<fur.size();j+=2*rows){
                unsigned first=fur[j],tip=first+2*rows-2;
                auto center=[&](unsigned i){return (vertices[i].p+vertices[i+1].p)*.5f;};
                Vec root=center(first);
                if(length(vertices[tip].p-vertices[tip+1].p)>.001f||length(center(tip)-root)>.36f)continue;
                unsigned nearest=pelt.front();
                float best=1.e9f;
                for(unsigned i:pelt){
                    Vec d=vertices[i].p-root;
                    if(dot(d,d)<best){best=dot(d,d);nearest=i;}
                }
                legFur.push_back({first,rows,nearest});
            }
        }
    }
    struct Bell { unsigned cone,start,end; Vec centre; float radius; };
    std::vector<Bell> bells;
    void load_bells(unsigned cls){
        bells.clear();
        if(cls!=15||contacts.size()!=10)return;
        const auto head=contacts[9].bone;
        // Each of the three cap cones ends in a one-particle metal bell.
        // Older packs have no kind-3 head guides and retain their old fit.
        constexpr unsigned none=~0u;
        unsigned cone=none;
        for(unsigned i=0;i<vertices.size();){
            const auto& v=vertices[i];
            if(v.bone!=head||!v.weight[0]||anchors[v.guide[0]].kind!=3){++i;continue;}
            if(cone==none)cone=i;
            if(v.metal!=1||v.weight[0]!=1||v.guide[0]!=v.guide[3]){++i;continue;}
            unsigned start=i;
            Vec centre{};
            while(i<vertices.size()){
                const auto& t=vertices[i];
                if(t.bone!=head||t.metal!=1||t.guide[0]!=v.guide[0]||t.weight[0]!=1)break;
                centre+=t.p;
                ++i;
            }
            if(i-start<32)continue; // End stitches on the cone.
            centre=centre*(1.f/(i-start));
            float radius=0;
            for(unsigned j=start;j<i;++j)radius=std::max(radius,length(vertices[j].p-centre));
            bells.push_back({cone,start,i,centre,radius});
            cone=none;
        }
        if(bells.size()!=3)bells.clear();
    }
    unsigned flightSkirt=0;
    std::vector<unsigned> upperLegs;
    bool valkyrie=false;
    bool dwarf=false,knight=false;
    struct GuideBlend { unsigned bone=0; float amount=0; };
    std::vector<GuideBlend> guideBlend;
    std::vector<unsigned> cape,beard,soles,held;
    struct LegFit { Vec hip,knee,ankle,across; };
    std::array<LegFit,2> legs{};
    std::vector<Vertex> vertices;
    std::vector<unsigned> indices;
    std::vector<unsigned> drape, folds;
    std::vector<Anchor> anchors;
    std::vector<Edge> edges;
    struct Link { uint16_t a,b; float distance,u,v; };
    std::vector<Link> links;
    struct alignas(16) LinkGroup { uint16_t a[4],b[4]; F4 distance,u,v; };
    std::vector<LinkGroup> linkGroups;   // links, scheduled four wide (schedule_links)
    // Guides of one bone share the collision set that leaves that bone's own capsules out.
    std::vector<unsigned> contactBones;
    std::vector<uint8_t> contactSet;     // per guide, index into contactBones
    void bind_solver(){
        const uint16_t spare=uint16_t(anchors.size());   // a guide at rest: both ends of an unused lane
        linkGroups.clear();
        for(const auto& g:schedule_links(links,anchors.size())){
            LinkGroup out{{spare,spare,spare,spare},{spare,spare,spare,spare},{},{},{}};
            for(int j=0;j<4;++j)if(g[j]>=0){
                const auto& e=links[g[j]];
                out.a[j]=e.a;out.b[j]=e.b;out.distance[j]=e.distance;out.u[j]=e.u;out.v[j]=e.v;
            }
            linkGroups.push_back(out);
        }
        contactBones.clear();contactSet.clear();
        for(const auto& a:anchors){
            auto at=std::find(contactBones.begin(),contactBones.end(),a.bone);
            contactSet.push_back(uint8_t(at-contactBones.begin()));
            if(at==contactBones.end())contactBones.push_back(a.bone);
        }
    }
    // What skinning reads of a vertex, packed: the full record is 76 bytes.
    struct SkinVertex {
        Vec p;float blend;
        Vec n;uint8_t bone,secondOrRun,kind,guides;   // kind: 0 one bone, 1 blended, 2 needs the special cases in animate()
    };
    static_assert(sizeof(SkinVertex)==32);
    std::vector<SkinVertex> skin;
    void bind_skin(){
        const bool sash=gait.role==6&&torso<joints;
        skin.resize(vertices.size());
        for(size_t i=0;i<skin.size();++i){
            const auto& v=vertices[i];
            auto& s=skin[i];
            s={v.p,v.blend/65535.f,v.n,uint8_t(v.bone),uint8_t(v.second),uint8_t(v.blend?1:0),0};
            while(s.guides<4&&v.weight[s.guides]>0)++s.guides;
            if((jester&&v.blend&&((v.bone==27&&v.second==26)||(v.bone==26&&v.second==27)))||
               (v.blend&&v.blend<65535&&kneeSide[v.bone])||
               (dwarf&&v.metal==1&&v.weight[0]>0&&anchors[v.guide[0]].kind==3)||
               (sash&&v.bone==torso&&v.weight[0]>0&&anchors[v.guide[0]].kind==1))s.kind=2;
        }
        // Rigid vertices need no second bone. Reuse its byte for the number
        // of consecutive vertices that can share one transform, capped at 255.
        unsigned run=0;
        for(size_t i=skin.size();i--;){
            auto& s=skin[i];
            if(s.kind||s.guides){run=0;continue;}
            if(run&&skin[i+1].bone!=s.bone)run=0;
            s.secondOrRun=uint8_t(std::min(255u,++run));
        }
    }
    std::vector<AirGuide> air;
    void bind_air(){
        air.resize(anchors.size());
        std::vector<float> best(air.size());
        for(unsigned i=0;i<air.size();i++)air[i]={uint16_t(i),uint16_t(i)};
        // Strong edges follow the actual garment or strand. Prefer the
        // rootward direction, then find a transverse neighbour on the sheet.
        for(auto& e:edges)for(auto i:{e.a,e.b}){
            auto j=i==e.a?e.b:e.a;
            const auto& a=anchors[i];const auto& b=anchors[j];
            float score=(a.free>b.free?1.5f:1.f)*e.stiffness/(e.length+.01f);
            if(score>best[i]){air[i].along=j;best[i]=score;}
        }
        std::fill(best.begin(),best.end(),0.f);
        for(auto& e:edges)for(auto i:{e.a,e.b}){
            auto j=i==e.a?e.b:e.a;
            Vec p=anchors[i].p;
            Vec d=cross(unit(anchors[air[i].along].p-p),unit(anchors[j].p-p));
            float score=dot(d,d)*e.stiffness/(e.length+.035f);
            if(score>best[i]){air[i].across=j;best[i]=score;}
        }
    }
    std::vector<Contact> contacts;
    struct Support {unsigned index; Vec left,right; float side,gain;};
    std::vector<Support> skirt;
    unsigned left_leg=0,right_leg=0;
    // Separate the actual hem and body from the cloth guides and belt.
    // Old multi-panel exports use the original collision settings.
    std::vector<unsigned> skirt_body,skirt_vertices;
    bool silk=false;
    // The spell shares the casting wrist, independently of the staff. The
    // unweighted second joint names the original CFGLOW attachment.
    std::vector<unsigned> spell;
    std::vector<unsigned> robeSilk,robeLegs,spellHand,staffGrip;
    struct WizardArm { unsigned index,side; float elbow,wrist; };
    std::vector<WizardArm> bracers;
    Vec spellCenter{},palmAxis{},fingerAxis{};
    unsigned element=0;
    struct ArmPoint { unsigned index; float gain; bool surface; };
    std::array<std::vector<ArmPoint>,2> arms;
    std::array<bool,2> fittedCuff{};
    std::array<Vec,2> handAdvance{};
    std::array<bool,2> fist{};
    std::array<std::vector<unsigned>,2> palms,cuffs;
    struct Armlet {
        // 13 rows of 40 segments, two five-sided welts and six studs.
        static constexpr unsigned count=13*41+2*5*41+6*7*6;
        unsigned first=0,bone=0,side=0;
        Vec center;
        struct Point {unsigned index;Vec offset;float gain;};
        std::vector<Point> skin;
    };
    std::vector<Armlet> armlets;
    void fit_armlets(){
        for(unsigned side=0;side<2;++side){
            unsigned bone=contacts[4*side].bone;
            unsigned first=0;
            bool found=false;
            for(unsigned i=0;i<vertices.size();){
                unsigned start=i;
                while(i<vertices.size()&&vertices[i].bone==bone&&vertices[i].metal==1)++i;
                if(i-start==Armlet::count){first=start;found=true;break;}
                ++i;
            }
            if(!found)continue;
            const auto* ring=&vertices[first];
            auto center=[&](unsigned row){
                Vec sum{};
                for(unsigned j=0;j<40;++j)sum+=ring[41*row+j].p;
                return sum*(1.f/40);
            };
            Vec c=center(6);
            Vec axis=unit(cross(ring[0].p-ring[20].p,ring[10].p-ring[30].p));
            float half=.5f*dot(center(12)-center(0),axis);
            if(half<.04f||half>.07f||length(ring[0].p-ring[40].p)>.01f)continue;
            // Leave space for the armpit to fold when the arm comes forward.
            Vec target=c+axis*(fittedCuff[side]?.085f:.09f);
            float radius=0;
            for(unsigned j=0;j<40;++j)radius+=length(ring[6*41+j].p-c);
            radius=radius/40-.006f;
            if(radius<.12f||radius>.19f)continue;
            Armlet band{first,bone,side,target,{}};
            // The Sorceress's coarser triangles span farther beyond the
            // welt. Pin their far edge too, then ease back to free skin.
            float seat=half+(fittedCuff[side]?.043f:.016f);
            for(unsigned i=0;i<vertices.size();++i){
                auto& v=vertices[i];
                if(v.metal!=2||(v.bone!=bone&&v.second!=bone))continue;
                Vec p=v.p-target;
                float z=dot(p,axis);
                Vec r=p-axis*z;
                if(length(r)>radius+.09f||length(r)<.03f)continue;
                float t=std::clamp(1.f+(seat-std::abs(z))/.10f,0.f,1.f);
                if(t>0)band.skin.push_back({i,axis*z+unit(r)*(radius-.011f),t*t*(3-2*t)});
            }
            if(band.skin.size()<30)continue;
            // Keep the relief and round piping while truing the underlying
            // metal. The last point in each row repeats the UV seam.
            std::array<Vec,13*41> movement;
            for(unsigned j=0;j<Armlet::count;++j){
                auto& v=vertices[first+j];
                if(j<13*41){
                    Vec d=v.p-c;
                    float z=dot(d,axis);
                    Vec ray=unit(d-axis*z);
                    auto dest=target+axis*z+ray*radius;
                    movement[j]=dest-v.p;
                    v.p=dest;
                    v.n=ray;
                }else{
                    unsigned sample=j<13*41+2*5*41?(j-13*41)/5%41:((j-13*41-2*5*41)/42)*8;
                    unsigned row=j<13*41+2*5*41?(j<13*41+5*41?0:12):5;
                    v.p+=movement[41*row+sample];
                }
            }
            for(auto& point:band.skin)skinSurface.push_back(point.index);
            armlets.push_back(std::move(band));
        }
    }
    struct BendPoint {unsigned index;float weight,fade;};
    std::array<std::vector<BendPoint>,2> bends;
    struct SkinPoint {unsigned index,begin,end;float gain;};
    std::vector<SkinPoint> jointSkin;
    struct SkinEdge {unsigned a,b;float rest,moveA,moveB;};
    std::vector<SkinEdge> armEdges;
    std::vector<unsigned> neighbours;
    // One-based side by shin joint. Zero leaves unrelated blends alone.
    std::array<unsigned,joints> kneeSide{};
    // Re-centre the visible skin on each fitted femur. The skirt fit
    // compresses the two sides differently, particularly the Knight's
    // inner thigh. Preserve the cuff, pelvis seam and palette-specific cloth.
    void fit_thighs(){
        kneeSide={};
        if(valkyrie){kneeSide[15]=1;kneeSide[22]=2;}
        const unsigned role=gait.role;
        bool archer=role==3,sorceress=role==6;
        if(!(archer||sorceress||knight||dwarf)||contacts.size()<8||gait.keys.empty())return;
        const auto& b=gait.bones;
        auto smooth=[](float t){
            t=std::clamp(t,0.f,1.f);
            return t*t*(3-2*t);
        };
        for(int i=0;i<2;++i){
            const auto& upper=contacts[2+4*i];
            const auto& lower=contacts[3+4*i];
            if(upper.bone!=b[3+i]||lower.bone!=b[5+i])continue;
            Vec hip=mix(upper.a,upper.b,-.12f/.76f);
            Vec joint=mix(lower.a,lower.b,-.12f/.76f);
            Vec ankle=mix(lower.a,lower.b,.88f/.76f);
            Vec axis=unit(hip-joint),side=unit(cross(axis,cross(contacts[6].a-contacts[2].a,{0,1,0})));
            Vec front=cross(side,axis);
            float span=length(hip-joint);
            if(span<.45f||span>1.6f||length(side)<.99f||length(ankle-joint)<.1f)continue;
            legs[i].hip=hip;legs[i].knee=joint;legs[i].ankle=ankle;
            kneeSide[lower.bone]=i+1;
            unsigned material=variant==2&&!sorceress?0:(knight||dwarf?5:2);
            for(unsigned j=0;j<vertices.size();++j){
                auto& v=vertices[j];
                if((v.bone!=upper.bone&&v.bone!=lower.bone)||v.metal!=material||v.weight[0])continue;
                float t=dot(v.p-joint,axis)/span;
                if(t<-.45f||t>.92f)continue;
                float influence=smooth((t+.02f)/.16f)*(1-smooth((t-.57f)/.28f));
                // Restore the radius progressively towards the hip, keeping
                // the quadriceps fuller just above the moving knee.
                float inner=archer?.035f+(variant==2?0.f:.05f)*smooth((t-.27f)/.23f):
                    knight?.023f+.137f*smooth(t/.48f):dwarf?.087f+.064f*smooth(t/.48f):.025f;
                Vec center=joint+axis*(t*span);
                Vec ray=unit(v.p-center-side*(i?-inner:inner));
                float quad=smooth((t-.02f)/.49f),back=smooth((t-.09f)/.52f);
                float width=knight?.187f+.063f*quad:dwarf?.158f+.092f*quad:
                            sorceress?.154f+.054f*quad:.157f+(variant==2?.082f:.068f)*quad;
                float depth=knight?.212f+.062f*back:dwarf?.181f+.09f*back:
                            sorceress?.171f+.053f*back:.178f+.07f*back;
                Vec contour=side*(dot(ray,side)*width)+front*(dot(ray,front)*depth+.036f*quad-.024f*back);
                v.p=mix(v.p,center+contour,influence);
                skinSurface.push_back(j);
                if(!sorceress){
                    // Each greave is a tilted cylinder. Seat the leg inside
                    // the trim in that frame, not at a fixed world height.
                    Vec shin=ankle-joint;
                    float down=dot(v.p-joint,shin)/dot(shin,shin);
                    Vec d=v.p-joint-shin*down;
                    float clearance=archer?.148f:dwarf?.192f:.207f;
                    float r=length(d);
                    if(t<.12f&&r>clearance)
                        v.p+=d*((clearance/r-1)*smooth((down+.015f)/.092f));
                    if(t>0)knee[i].push_back(j);
                }
                if(t<.31f){
                    // The exposed skin turns about the knee. Keep the boot
                    // and its rigid trim on the shin, even at full flexion.
                    float h=dot(v.p-joint,unit(hip-ankle));
                    float amount=smooth((h+.12f*span)/(.30f*span));
                    v.bone=lower.bone;v.second=upper.bone;
                    v.blend=uint16_t(std::lround(65535.f*amount));
                }else if(t<.70f){
                    v.bone=upper.bone;v.second=b[0];
                    v.blend=uint16_t(std::lround(65535.f*smooth((t-.54f)/.30f)));
                }
            }
        }
    }
    void joint_surface(){
        jointSkin.clear();neighbours.clear();armEdges.clear();
        if(armlets.empty()&&!knight&&!dwarf)return;
        std::vector<float> mobility(vertices.size(),1);
        for(auto& band:armlets)for(auto p:band.skin)mobility[p.index]=1-p.gain;
        std::vector<int> mapping(vertices.size(),-1);
        if(!armlets.empty())for(unsigned i=0;i<vertices.size();++i){
            const auto& v=vertices[i];
            if(v.metal!=2)continue;
            for(unsigned side=0;side<2;++side){
                unsigned humerus=contacts[4*side].bone;
                auto upper=contacts[4*side];
                float shoulder=length(v.p-mix(upper.a,upper.b,-.12f/.76f));
                float elbow=length(v.p-mix(upper.a,upper.b,.88f/.76f));
                bool arm=v.bone==humerus||v.second==humerus;
                bool chest=v.bone==torso||(!fittedCuff[side]&&v.second==torso&&v.blend>61000);
                if(!arm&&(!chest||shoulder>.33f))continue;
                float w=std::max(std::clamp((.39f-shoulder)/.14f,0.f,1.f),
                                 std::clamp((.23f-elbow)/.11f,0.f,1.f));
                if(w>0||arm){
                    mapping[i]=int(jointSkin.size());
                    jointSkin.push_back({i,0,0,w*(fittedCuff[side]?.62f:.19f)});
                    skinSurface.push_back(i);
                }
                break;
            }
        }
        // Share the smoothing pass with the knee crease. The cuff
        // stretch constraints below apply to the arm patch only.
        const size_t armCount=jointSkin.size();
        for(unsigned i:skinSurface){
            const auto& v=vertices[i];
            unsigned side=kneeSide[v.bone];
            if(!side||v.second!=contacts[4*side-2].bone||!v.blend||v.blend==65535)continue;
            float t=v.blend/65535.f;
            mapping[i]=int(jointSkin.size());
            jointSkin.push_back({i,0,0,1.92f*t*(1-t)});
        }
        std::vector<std::vector<unsigned>> adjacent(jointSkin.size());
        for(size_t k=0;k<indices.size();k+=3)for(int j=0;j<3;++j){
            auto id=mapping[indices[k+j]];
            if(id<0)continue;
            adjacent[id].push_back(indices[k+(j+1)%3]);
            adjacent[id].push_back(indices[k+(j+2)%3]);
        }
        for(size_t i=0;i<jointSkin.size();++i){
            auto& list=adjacent[i];
            std::sort(list.begin(),list.end());
            jointSkin[i].begin=unsigned(neighbours.size());
            neighbours.insert(neighbours.end(),list.begin(),std::unique(list.begin(),list.end()));
            jointSkin[i].end=unsigned(neighbours.size());
            if(i>=armCount)continue;
            auto a=jointSkin[i].index;
            for(auto j=jointSkin[i].begin;j<jointSkin[i].end;++j){
                auto b=neighbours[j];
                if(b<a&&mapping[b]>=0)continue;
                float x=mobility[a],y=mapping[b]<0?0:mobility[b];
                if(x+y>.01f)armEdges.push_back({a,b,length(vertices[a].p-vertices[b].p),
                                                x/(x+y),y/(x+y)});
            }
        }
    }
    void fit_palm(unsigned side,unsigned hand,unsigned elbow,Vec wrist,Vec axis){
        // The fitted hand consists of a palm, a carpal section, an optional
        // palm heel and five digits. Leave other layouts at their own pivot.
        unsigned palm=0,carpus=0,heel=0;
        auto skin=[&](const auto& v){return v.bone==hand&&!v.second&&v.metal==2;};
        for(unsigned i=0;i<vertices.size();){
            if(!skin(vertices[i])){++i;continue;}
            unsigned start=i;
            while(i<vertices.size()&&skin(vertices[i]))++i;
            switch(i-start){
                case 7*16:palm=start;break;
                case 7*15:carpus=start;break;
                case 7*11:heel=start;break;
            }
        }
        if(!palm||!carpus||length(vertices[carpus].p-wrist)>.16f)return;
        float advance=side?.13f:.10f;
        handAdvance[side]=axis*advance;
        // The fingers originate at the old wrist. Centre the open palm on
        // their knuckles and flatten it across the plane of the fingers.
        if(!side){
            Vec center=wrist+Vec{.003f,-.029f,.01f};
            for(unsigned i=palm;i<palm+7*16;++i){
                auto& v=vertices[i];
                Vec n=v.n;
                v.p=center+Vec{n.x*.081f,n.y*.092f,n.z*.052f};
                v.n=unit({n.x/.081f,n.y/.092f,n.z/.052f});
            }
            if(heel)for(unsigned i=heel;i<heel+7*11;++i){
                auto& v=vertices[i];
                v.p=mix(wrist,center,float(i-heel)/66.f)+v.n*.046f;
            }
        }
        // Span the distance to the palm with a tapered wrist. Its far
        // end sits inside the palm even when the wrist turns back.
        for(unsigned i=carpus;i<carpus+7*15;++i){
            auto& v=vertices[i];
            float t=float((i-carpus)/15)/6;
            Vec radial=unit(v.n-axis*dot(axis,v.n));
            float radius=.084f-.023f*t;
            if(t==0||t==1)radius=.015f;
            v.p=wrist+axis*(-.125f+(.161f+advance)*t)+radial*radius;
            v.n=unit(radial+axis*(t==0?-1.f:t==1?1.f:.08f));
            v.bone=elbow;
        }
    }
    void bind_elbow(unsigned side,float sleeve){
        const auto& forearm=contacts[4*side+1];
        unsigned upper=contacts[4*side].bone,elbow=forearm.bone;
        Vec d=(forearm.b-forearm.a)*(1.f/.76f),joint=forearm.a-d*.12f;
        if(dot(d,d)<.16f)return;
        // Older Valkyrie and Archer packs have a painted liner split away
        // from the skin. Leave those sections on their shared bone weights.
        if(!fittedCuff[side])for(const auto& v:vertices)
            if(v.bone==elbow&&v.second==upper&&v.blend&&v.metal!=2)return;
        for(unsigned i=0;i<vertices.size();++i){
            auto& v=vertices[i];
            if(v.metal!=2)continue;
            float w=v.blend/65535.f;
            if(v.bone==elbow)w=v.second==upper?1-w:1;
            else if(v.bone!=upper||v.second!=elbow)continue;
            float u=std::clamp((sleeve-dot(v.p-joint,d)/dot(d,d))/.14f,0.f,1.f);
            if(u>0)bends[side].push_back({i,w,u*u*(3-2*u)});
        }
    }
    void fit_cuffs(){
        for(unsigned side=0;side<2;++side){
            const unsigned hand=side?26:15,elbow=side?24:17;
            auto& forearm=contacts[side?5:1];
            if(forearm.bone!=elbow)continue;
            // The fitted cuff has 28 segments and a repeated UV seam.
            // Its hand-side rim is 0.028 units beyond the carpus. Derive
            // the rotation centre from each outfit's own two end rings.
            Vec rim{},base{};
            unsigned a=0,b=0;
            for(const auto& v:vertices){
                if(v.bone!=elbow||v.second!=hand||v.metal!=4)continue;
                if(v.blend==65535&&a++<28)rim+=v.p;
                if(!v.blend&&b++<28)base+=v.p;
            }
            if(a!=29||b!=29)continue;
            rim=rim*(1.f/28);base=base*(1.f/28);
            Vec axis=unit(rim-base),wrist=rim-axis*.028f;
            Vec joint=mix(forearm.a,forearm.b,-.12f/.76f);
            if(length(rim-base)<.15f||length(rim-base)>.27f||
               length(wrist-bind_pivot[hand])>.4f||length(wrist-joint)<.4f)continue;
            forearm.a=mix(joint,wrist,.12f);
            forearm.b=mix(joint,wrist,.88f);
            if(!fist[side])fit_palm(side,hand,elbow,wrist,axis);
            // Shorten the sleeve from its distal edge. Keep the edging,
            // leather and skin underneath together as the hand turns.
            for(auto& v:vertices){
                if(v.bone==elbow&&v.second==hand){
                    if((v.metal==4||v.metal==1)&&(fist[side]||length(handAdvance[side])>0)){
                        float t=std::clamp(dot(v.p-base,axis)/length(rim-base),0.f,1.f);
                        v.p=v.p-axis*(t*(side?.075f:.057f));
                    }
                    v.blend=0;
                }else if(!fist[side]&&v.bone==hand&&v.second==elbow&&v.metal==2){
                    v.bone=elbow;v.second=0;v.blend=0;
                }
            }
            fittedCuff[side]=true;
            bind_elbow(side,.82f);
        }
    }
    std::vector<unsigned> jaw,shoulders,skinTriangles,skinSurface;
    std::vector<unsigned> valkyrieJaw;
    // The four fitted Valkyries share a portrait and a chest-mounted
    // choker. The arcade head pivot is well forward of the neck column.
    static constexpr Vec nape{-.076f,4.50f,.040f};
    void fit_neck(){
        auto smooth=[](float t){
            t=std::clamp(t,0.f,1.f);
            return t*t*(3-2*t);
        };
        for(unsigned i=0;i<vertices.size();++i){
            auto& v=vertices[i];
            auto& p=v.p;
            if(v.bone==11&&v.metal==2&&v.second==1){
                // The rolled edge closes inside the throat. Keep it with
                // the jaw so its old chest weights cannot pull it upwards.
                v.blend=0;
                if(p.y>4.455f&&p.y<4.56f)valkyrieJaw.push_back(i);
            }
            if(v.bone!=1||p.y<4.09f)continue;
            if((v.metal==4||v.metal==1)&&p.y>4.30f){
                // Lower the band, both rims and cabochon together.
                p.y=4.285f+(p.y-4.372f)*.73f;
                p.x=nape.x+(p.x-nape.x)*.94f;
                p.z=nape.z+(p.z-nape.z)*.94f;
            }else if(v.metal==2){
                Vec radial{p.x-nape.x,0,p.z-nape.z};
                float r=length(radial);
                if(r>=.62f)continue;
                float rise=smooth((p.y-4.09f)/.18f);
                float weight=rise*smooth((.46f-r)/.19f);
                // Ease the trapezius into the shorter column. Fade the arm
                // weights out below the rim so a raised arm cannot tug it.
                v.blend=uint16_t(std::lround(v.blend*(1-weight)));
                if(!v.blend)v.second=0; // Exclude the throat from arm stretch constraints.
                // Above the choker, carry the taper into the moving skull.
                if(p.y>4.37f){
                    v.second=11;
                    v.blend=uint16_t(std::lround(65535*smooth((p.y-4.37f)/.18f)));
                }
                float taper=smooth((p.y-4.37f)/.20f)*weight;
                p-=radial*(.34f*taper);
                p.z-=.030f*taper;
                // Long shoulder triangles span the lower rim. Give their
                // outer ends room to rise without crossing the braid.
                float slope=smooth((r-.13f)/.12f);
                float drop=.061f+.025f*slope-.051f*smooth((p.y-4.37f)/.19f);
                p.y-=rise*smooth((.62f-r)/.28f)*drop;
                skinSurface.push_back(i);
            }
        }
    }
    std::array<std::vector<unsigned>,2> knee;
    struct SurfaceBatch {unsigned bone,count=0,vertex[32]{};};
    std::vector<SurfaceBatch> surfaces;
    unsigned armStart=0,armStride=0,torso=joints,item=joints;
    std::array<unsigned,2> hands{};
    // The revised Jester exports two pinned, zero-travel ankle guides.
    bool jester=false;
    struct PointChain { unsigned first,count; };
    std::vector<PointChain> points;
    std::vector<unsigned> tabs,breeches;
    unsigned variant=0;
    Map atlas;
    bool load(const std::filesystem::path& path,unsigned cls,unsigned player){
        MeshFile in(path);
        auto read=[&](auto* v,size_t n){return bool(in.read(reinterpret_cast<char*>(v),sizeof(*v)*n));};
        char tag[8];
        unsigned id,colour,n,ni,na,ne,nc,w,h;
        if(!read(tag,8)||std::string_view(tag,8)!="GDLCAST2"||!read(&id,1)||!read(&colour,1)||
           id!=cls||colour!=player||!read(&n,1)||!read(&ni,1)||!read(&na,1)||!read(&ne,1)||
           !read(&nc,1)||!read(&w,1)||!read(&h,1)||!n||n>165000||!ni||ni%3||ni>825000||
           !na||na>4096||!ne||ne>42000||!nc||nc>32||w<64||w>2048||h<64||h>2048)return false;
        vertices.resize(n);indices.resize(ni);anchors.resize(na);edges.resize(ne);contacts.resize(nc);
        if(!read(inverse.data(),joints)||!read(vertices.data(),n)||!read(indices.data(),ni)||
           !read(anchors.data(),na)||!read(edges.data(),ne)||!read(contacts.data(),nc))return false;
        for(auto& m:inverse)for(float x:m)if(!std::isfinite(x)||std::abs(x)>32)return false;
        // Only the fitted Knights have the extended chest-mounted mantle.
        knight=cls==5&&nc==10&&contacts[4].bone==21&&contacts[5].bone==23&&
               contacts[8].bone==28&&contacts[9].bone==6&&
               std::any_of(anchors.begin(),anchors.end(),[](const Anchor& a){
                   return a.kind==1&&a.bone==28&&a.range>.48f;
               });
        filter_at_pivot=knight||cls==1||cls==2||cls==3||cls==4||cls==6||cls==7||(cls>=8&&cls<16);
        if(filter_at_pivot)for(int j=0;j<joints;++j){
            // The inverse bind is rigid. Its inverse translation gives the
            // joint origin in the mesh's coordinate system.
            const auto& b=inverse[j];
            Vec shift{-b[9],-b[10],-b[11]};
            auto axis=[&](int k){return dot(shift,{b[k],b[k+1],b[k+2]});};
            bind_pivot[j]={axis(0),axis(3),axis(6)};
        }
        mask=0;
        for(auto i:indices)if(i>=n)return false;
        for(auto& v:vertices){
            if(v.bone>=joints||v.second>=joints||v.metal>5||!finite(v.p)||length(v.p)>16||!finite(v.n)||length(v.n)>2||
               !finite(v.colour)||length(v.colour)>7||!std::isfinite(v.u)||!std::isfinite(v.v))return false;
            mask|=1ull<<v.bone;
            float sum=0;
            for(int k=0;k<4;++k){
                if(v.guide[k]>=na||!(v.weight[k]>=0&&v.weight[k]<=1.001f))return false;
                sum+=v.weight[k];
            }
            if(sum>1.002f)return false;
        }
        for(auto& v:vertices)if(v.blend&&!(mask&(1ull<<v.second)))return false;
        for(auto& a:anchors)
            if(a.bone>=joints||!(mask&(1ull<<a.bone))||a.kind<1||a.kind>4||!finite(a.p)||
               length(a.p)>16||!(a.free>=0&&a.free<=1&&a.range>=0&&a.range<=1))return false;
        // Keep the authored orientation of two-sided fabric. Only re-light
        // animated textile triangles, never skin, hair cards or metalwork.
        drape.clear();folds.clear();
        std::vector<bool> soft(n);
        for(unsigned i=0;i<n;++i){
            const auto& v=vertices[i];
            if(!v.metal&&v.weight[0]>0&&anchors[v.guide[0]].kind==1){
                soft[i]=true;drape.push_back(i);
            }
        }
        for(unsigned i=0;i<ni;i+=3){
            unsigned a=indices[i],b=indices[i+1],c=indices[i+2];
            if(!soft[a]||!soft[b]||!soft[c])continue;
            Vec d=cross(vertices[b].p-vertices[a].p,vertices[c].p-vertices[a].p);
            if(dot(d,vertices[a].n)<0)std::swap(b,c);
            folds.insert(folds.end(),{a,b,c});
        }
        links.clear();
        for(auto& e:edges){
            if(e.a>=na||e.b>=na||!(e.length>0&&e.length<5&&e.stiffness>0&&e.stiffness<=1))return false;
            float u=anchors[e.a].free,v=anchors[e.b].free;
            if(u+v>0)links.push_back({e.a,e.b,e.length,e.stiffness*u/(u+v),e.stiffness*v/(u+v)});
        }
        for(auto& c:contacts)
            if(c.bone>=joints||!(mask&(1ull<<c.bone))||!finite(c.a)||!finite(c.b)||!(c.radius>0&&c.radius<2))return false;
        air.clear();
        if(cls>0&&cls<16)bind_air();
        static constexpr Drape fabrics[]={
            {.91f,1.06f,1.24f,-.003f},// Valkyrie, layered skirt and long waves
            {.88f,.83f,1.21f,-.005f}, // Wizard, floor-length robe and beard
            {1.04f,1.10f,1.16f,0},    // Archer, short tunic and flowing locks
            {.81f,.74f,1.29f,-.008f}, // Dwarf, heavy mantle and bundled beard
            {.90f,.85f,1.13f,-.006f}, // Knight, lined cape
            {1.09f,.99f,1.18f,-.002f},// Sorceress, silk and pinned curls
            {1.07f,.92f,1.11f,-.004f},// Jester, motley with weighted bells
            {.84f,.73f,1.30f,-.007f}, // Minotaur, heavy hide and a dense ruff
            {1.12f,.86f,1.17f,-.002f},// Falconess, silk and layered feathers
            {1.16f,.84f,1.08f,.001f}, // Jackal, linen and short fur
            {1.06f,.92f,1.12f,.000f}, // Tigress, light wraps
            {.76f,.69f,1.36f,-.009f}, // Ogre, thick apron
            {.96f,1.17f,.84f,.003f},  // Unicorn, long mane
            {1.09f,.78f,1.05f,.001f}, // Medusa, the crown has a separate solve
            {1.08f,1.04f,.92f,.002f}  // Hyena, motley and soft hat
        };
        fabricResponse=cls>0&&cls<=std::size(fabrics)?fabrics[cls-1]:Drape{1,1,1,0};
        // Cloth at the pelvis must follow the stride before solving inertia.
        // These are the two thigh segments emitted by Sculpt.contacts. The
        // long blue robe rig has no ankle joints, hence no calf segments.
        skirt.clear();
        const unsigned stride=(cls==2&&player==1)?3:4;
        static constexpr unsigned pelvis[]={16,18,20,18,30,27,28,26,15,17,18,19,28,28,26,26};
        // Wizard robes also carry a leading prop contact and five extra
        // upper-body contacts. Route the folds around the actual knees.
        bool robed=cls==2&&nc==2*stride+8;
        if(cls<std::size(pelvis)&&(nc==2*stride+2||robed)){
            left_leg=robed?3:2;right_leg=left_leg+stride;
            auto& left=contacts[left_leg];
            auto& right=contacts[right_leg];
            Vec side=unit((right.a-left.a)-Vec{0,right.a.y-left.a.y,0});
            Vec middle=(left.a+right.a)*.5f;
            auto sample=[](const Contact& c,float y){
                float t=(c.a.y-y)/std::max(.08f,c.a.y-c.b.y);
                return mix(c.a,c.b,std::clamp(t,-.15f,1.08f));
            };
            for(unsigned i=0;i<na;++i){
                auto& a=anchors[i];
                if(a.kind!=1||a.bone!=pelvis[cls]||a.free<=0)continue;
                float t=std::clamp(.5f+dot(a.p-middle,side)*2.35f,0.f,1.f);
                skirt.push_back({i,sample(left,a.p.y),sample(right,a.p.y),t*t*(3-2*t),
                                 std::min(1.f,3.25f*a.free)});
            }
        }
        skirt_body.clear();skirt_vertices.clear();
        for(auto& arm:arms)arm.clear();
        for(auto& ring:knee)ring.clear();
        variant=player;
        jaw.clear();shoulders.clear();skinTriangles.clear();skinSurface.clear();
        // Identify the fitted stance from the thigh/calf contact centres.
        // Older packs use the original wide stance and need no retargeting.
        valkyrie=cls==1&&!skirt.empty()&&contacts[2].bone==14&&contacts[6].bone==21;
        // Blue's left upper arm and thigh have different bone numbers.
        dwarf=cls==4&&nc==10&&!skirt.empty()&&contacts[2].bone==(player==1?13u:14u)&&contacts[6].bone==24&&
              std::any_of(anchors.begin(),anchors.end(),[](const Anchor& a){
                  return a.bone==31&&a.kind==1&&a.range>.44f;
              });
        if(valkyrie||dwarf||knight){
            // Contact ends are inset 12% along each link by the exporter.
            auto start=[](Contact c){return c.a+(c.a-c.b)*(.12f/.76f);};
            Vec span=start(contacts[6])-start(contacts[2]);
            Vec u=unit(span);
            Vec front=cross(u,{0,1,0});
            for(int i=0;i<2;++i){
                auto& leg=legs[i];
                leg.hip=start(contacts[2+4*i]);
                leg.knee=start(contacts[3+4*i]);
                leg.ankle=contacts[3+4*i].b+(contacts[3+4*i].b-leg.knee)*(.12f/.88f);
                float sign=i?1.f:-1.f;
                leg.across=unit(u-front*((dwarf?.142f:.085f)*sign));
                if(valkyrie&&(std::abs(length(span)-.596f)>.002f||std::abs(leg.knee.y-leg.hip.y+1.245f)>.002f||
                   std::abs(leg.ankle.y-leg.hip.y+2.422f)>.002f))
                    valkyrie=false;
            }
        }
        // Some fitted exports extend the pelvis influence down through the
        // kneecap. In a lunge that stretches individual triangles all the
        // way back to the hip. Keep separate knee and hip blend regions.
        if(valkyrie||dwarf||knight||(cls==2&&nc==16)){
            for(unsigned side=0;side<2;++side){
                unsigned thigh=contacts[(cls==2?3:2)+4*side].bone;
                unsigned shin=contacts[(cls==2?4:3)+4*side].bone;
                unsigned pelvis=valkyrie?18:dwarf?30:knight?27:20;
                if(cls==2&&(thigh!=(side?23u:16u)||shin!=thigh+1))continue;
                for(unsigned index=0;index<vertices.size();++index){
                    auto& v=vertices[index];
                    if((v.bone!=thigh&&v.bone!=shin)||v.weight[0]>0)continue;
                    float y=v.p.y;
                    auto ramp=[&](float lo,float hi){
                        float u=std::clamp((y-lo)/(hi-lo),0.f,1.f);
                        return uint16_t(std::lround(65535.f*u*u*(3-2*u)));
                    };
                    if(valkyrie){
                        if(y<=.85f||y>=2.4f)continue;
                        const auto& leg=legs[side];
                        if(v.metal==2){
                            // The original waist reduction pulled the middle of each
                            // thigh inwards. Refit the skin around the fitted femur,
                            // leaving the knee crease and pelvic seam in place.
                            Vec up=unit(leg.hip-leg.knee);
                            Vec offset=v.p-leg.knee;
                            float h=dot(offset,up);
                            auto smooth=[](float t){
                                t=std::clamp(t,0.f,1.f);
                                return t*t*(3-2*t);
                            };
                            float fit=smooth((h+.025f)/.19f)*(1-smooth((h-.75f)/.255f));
                            if(fit>0){
                                Vec sideAxis=unit(cross(up,cross(legs[1].hip-legs[0].hip,{0,1,0})));
                                Vec front=cross(sideAxis,up);
                                // Recover the angular direction from the compressed
                                // sections before adding volume along the thigh.
                                float inward=(side?-.125f:.125f)*smooth((h+.12f)/.78f);
                                Vec radial=unit(offset-up*h-sideAxis*inward);
                                // The quadriceps fill out earlier in front than
                                // the hamstrings do behind the knee.
                                float quad=smooth((h-.035f)/.58f);
                                float back=smooth((h-.12f)/.64f);
                                float depth=.174f+.045f*quad+.039f*back;
                                Vec shape=sideAxis*(dot(radial,sideAxis)*(.161f+.068f*quad))+
                                          front*(dot(radial,front)*depth+.045f*quad-.034f*back);
                                v.p=mix(v.p,leg.knee+up*h+shape,fit);
                            }
                            skinSurface.push_back(index);
                        }
                        if(y<1.8f){
                            v.bone=shin;v.second=thigh;v.blend=0;
                            if(v.metal==2){
                                // The greave is round in the shin frame, tilted
                                // differently on each leg. Keep the calf inside
                                // its lip and start bending above the gold band.
                                Vec axis=leg.ankle-leg.knee;
                                float t=dot(v.p-leg.knee,axis)/dot(axis,axis);
                                Vec radial=v.p-leg.knee-axis*t;
                                float radius=length(radial);
                                float u=std::clamp((t+.055f)/.16f,0.f,1.f);
                                if(radius>.001f)v.p+=radial*((.164f/radius-1)*u*u*(3-2*u));
                                float height=dot(v.p-leg.knee,unit(leg.hip-leg.ankle));
                                float bend=std::clamp((height+.14f)/.38f,0.f,1.f);
                                v.blend=uint16_t(std::lround(65535.f*bend*bend*(3-2*bend)));
                                if(height>0)knee[side].push_back(index);
                            }
                        }else{
                            // Keep the visible thigh on the femur. Blend into
                            // the waist only under the upper skirt.
                            v.bone=thigh;v.second=pelvis;
                            v.blend=v.metal==2?ramp(2.13f,2.39f):ramp(2.f,2.43f);
                        }
                    }else if(v.second==pelvis||((knight||cls==2)&&
                             ((v.bone==shin&&v.second==thigh)||(v.bone==thigh&&v.second==shin)))){
                        if(y<(dwarf?1.13f:knight?2.02f:1.95f)){
                            v.bone=shin;v.second=thigh;
                            v.blend=dwarf?ramp(.68f,1.03f):knight?ramp(1.26f,1.8f):ramp(1.18f,1.68f);
                        }else{
                            v.bone=thigh;v.second=pelvis;
                            v.blend=dwarf?ramp(1.14f,1.50f):knight?ramp(2.10f,2.64f):ramp(2.26f,2.86f);
                        }
                    }
                }
            }
        }
        if(dwarf||knight){
            // The fitted collar narrows toward the neck, but some vertices
            // still carry sleeve weights from the wider original shoulders.
            // Fade that influence out across the clavicle, on both sides.
            const unsigned chest=knight?28:31;
            for(unsigned side=0;side<2;++side){
                const auto& arm=contacts[side*4];
                Vec joint=mix(arm.a,arm.b,-.12f/.76f);
                for(auto& v:vertices){
                    if(v.weight[0])continue;
                    // Use one height curve on both sides of the boot cuff.
                    unsigned foot=side?26:9,shin=contacts[3+4*side].bone;
                    if(knight&&((v.bone==foot&&v.second==shin)||(v.bone==shin&&v.second==foot))){
                        float t=std::clamp((v.p.y-legs[side].ankle.y+.11f)/.42f,0.f,1.f);
                        float w=t*t*(3-2*t);
                        v.blend=uint16_t(std::lround(65535.f*(v.bone==foot?w:1-w)));
                    }
                    if(v.metal!=(knight?5:2))continue;
                    if(v.bone!=chest||v.second!=arm.bone)continue;
                    float t=std::clamp((length(v.p-joint)-.17f)/.54f,0.f,1.f);
                    v.blend=uint16_t(std::lround(v.blend*(1-.74f*t*t*(3-2*t))));
                }
            }
        }
        if(dwarf){
            // Use the inside of the doublet for contact. The accessory
            // bounds include the cape and the forward shoulder.
            contacts[8]={{.006f,2.067f,.076f},{.025f,2.535f,.10f},.372f,31};
        }
        fibres.load(*this);
        guideBlend.clear();held.clear();cape.clear();beard.clear();soles.clear();
        if(dwarf||knight){
            const unsigned chest=knight?28:31,pelvisBone=knight?27:30,head=knight?6:7,rightFoot=knight?26:28;
            // Complete the ten exported torso and limb segments with the
            // ends of the fitted boots and gloves. Sweep them at solver rate.
            for(unsigned side=0;side<2;++side){
                auto& leg=legs[side];
                Vec toe=cross(leg.across,{0,1,0});
                Vec p=leg.ankle-Vec{0,.097f,0};
                contacts.push_back({p-toe*.091f,p+toe*.432f,.246f,side?rightFoot:9u});
            }
            if(knight){
                for(unsigned j:{1u,5u}){
                    const auto& link=contacts[j];
                    Vec p=mix(link.a,link.b,.88f/.76f);
                    contacts.push_back({p,p+unit(link.b-link.a)*.114f,.19f,j==1?8u:25u});
                }
            }else{
                contacts.push_back({mix(contacts[1].a,contacts[1].b,.88f/.76f),{-.603f,1.083f,1.18f},.223f,8});
                contacts.push_back({{1.09f,3.25f,-.34f},{1.29f,3.29f,-.26f},.208f,27});
            }
            guideBlend.resize(na);
            std::vector<float> total(na);
            for(unsigned i=0;i<n;++i){
                auto& v=vertices[i];
                if((knight&&v.bone==30)||(dwarf&&v.bone==33))held.push_back(i);
                if((v.bone==9||v.bone==rightFoot)&&v.p.y<.12f)soles.push_back(i);
                if((v.bone==contacts[2].bone||v.bone==11||v.bone==contacts[6].bone||v.bone==contacts[7].bone)&&v.p.y<1.61f)
                    skirt_body.push_back(i);
                if(!v.weight[0])continue;
                const auto& guide=anchors[v.guide[0]];
                if(guide.kind==1&&guide.bone==pelvisBone)skirt_vertices.push_back(i);
                if(guide.kind==1&&guide.bone==chest){
                    cape.push_back(i);
                    if(knight&&v.second==pelvisBone){
                        // Spread the shoulder-to-hip twist over the length
                        // of the cloak. The sewn yoke stays chest-bound.
                        float t=std::clamp((4.11f-v.p.y)/2.72f,0.f,1.f);
                        v.blend=uint16_t(65535.f*t*t*(3-2*t));
                    }
                }
                else if(guide.kind==3&&guide.bone==head)beard.push_back(i);
                else continue;
                // Reconstruct the skinning of each simulation guide from its
                // parent surface, excluding jewellery attached to a lock.
                if(v.bone!=guide.bone||v.second!=(guide.kind==3?chest:pelvisBone))continue;
                for(int j=0;j<4&&v.weight[j]>0;++j){
                    unsigned g=v.guide[j];
                    guideBlend[g].bone=v.second;
                    guideBlend[g].amount+=v.weight[j]*(v.blend/65535.f);
                    total[g]+=v.weight[j];
                }
            }
            for(unsigned j=0;j<na;++j)if(total[j]>0)guideBlend[j].amount/=total[j];
        }
        valkyrieJaw.clear();
        if(valkyrie)fit_neck();
        if(valkyrie)for(unsigned i=0;i<n;++i){
            const auto& v=vertices[i];
            if(v.bone==18&&v.weight[0]>0&&anchors[v.guide[0]].kind==1)skirt_vertices.push_back(i);
            if(v.metal==2&&v.p.y<2.96f&&(v.bone==18||v.bone==14||v.bone==21||v.bone==15||v.bone==22))
                skirt_body.push_back(i);
        }
        fittedCuff={};handAdvance={};fist={};
        // Closed hands keep the wrist visibility joint but all of the
        // 1,636 vertices of the continuous hand follow the forearm. Older
        // open palms and unrelated layouts still articulate.
        if(nc==10&&(cls==3||cls==6||cls==7)){
            unsigned side=cls==7,hand=side?25:cls==6?15:player==3?10:16;
            unsigned lower=contacts[side*stride+1].bone;
            fist[side]=std::count_if(vertices.begin(),vertices.end(),[&](const auto& v){
                return v.bone==hand&&v.second==lower&&v.blend==65535;
            })==1636;
        }
        for(auto& group:palms)group.clear();
        for(auto& group:cuffs)group.clear();
        for(auto& points:bends)points.clear();
        // The continuous Sorceress skirt ends with 19 closed rings of
        // 64 guides. Earlier costumes have separate, overlapping flaps.
        constexpr unsigned rings=19, columns=64;
        silk=cls==6&&nc==10&&na>=rings*columns&&!skirt.empty();
        for(unsigned i=0;silk&&i<rings*columns;++i){
            auto& a=anchors[na-rings*columns+i];
            silk=a.kind==1&&a.bone==28&&((a.free==0)==(i<2*columns));
        }
        if(cls==6&&!skirt.empty()){
            if(nc==10)fit_cuffs();
            for(unsigned i=0;i<n;++i){
                auto& v=vertices[i];
                // The low shoes share their ankle with exposed skin. Stop
                // the foot rotation at the cuff instead of halfway up the calf.
                if((player==1||player==2)&&((v.bone==16&&v.second==18)||
                                             (v.bone==27&&v.second==25))){
                    float t=std::clamp((v.p.y-.375f)/.255f,0.f,1.f);
                    v.blend=uint16_t(std::lround(65535.f*t*t*(3-2*t)));
                }
                // Smooth the underside of the jaw across both portrait and
                // nape UV islands. The bottom necklace ring stays chest-bound.
                if(v.metal==2&&v.bone==29&&v.second==13){
                    float h=(v.p.y-4.797f)/.136f,depth=(v.p.z-.112f)/.153f;
                    float t=std::clamp(.5f*(h+depth+std::hypot(h-depth,.12f)),0.f,1.f);
                    v.blend=uint16_t(std::lround(65535.f*t*t*(3-2*t)));
                    if(v.p.y<4.952f&&v.p.z<.295f)skinSurface.push_back(i);
                }
                if(v.metal==2&&v.bone==21&&v.p.y>4.79f){
                    float t=std::clamp((v.p.y-4.79f)/.075f,0.f,1.f);
                    Vec center={.021f,4.79f,.032f};
                    v.p=mix(v.p,center+(v.p-center)*.48f,t*t*(3-2*t));
                }
                if(v.bone==28&&(v.metal==0||(v.weight[0]>0&&anchors[v.guide[0]].kind==1)))
                    skirt_vertices.push_back(i);
                for(unsigned side=0;side<2;++side){
                    const unsigned elbow=side?24:17,hand=side?26:15;
                    if(fittedCuff[side]){
                        if(v.bone==hand&&v.metal==2){
                            // The continuous fist includes the wrist lining
                            // under its own sleeve. Test the exposed palm.
                            const auto& arm=contacts[side?5:1];
                            Vec wrist=mix(arm.a,arm.b,.88f/.76f);
                            if(!fist[side]||dot(v.p-wrist,unit(arm.b-arm.a))>0)
                                palms[side].push_back(i);
                        }
                        if(v.bone==elbow&&v.second==hand&&(v.metal==4||v.metal==1))
                            cuffs[side].push_back(i);
                    }
                    if(v.bone==hand||(side&&v.bone==30)){
                        arms[side].push_back({i,1.f,v.bone==hand});
                    }else if(v.bone==elbow){
                        const auto& forearm=contacts[side?5:1];
                        Vec d=forearm.b-forearm.a;
                        float t=dot(v.p-forearm.a,d)/std::max(.001f,dot(d,d));
                        float u=std::clamp((t+.21f)*1.35f,0.f,1.f);
                        arms[side].push_back({i,.71f+.29f*u*u*(3-2*u),true});
                    }else if(v.bone==(side?22:19)||(v.bone==29&&v.second==(side?22:19))){
                        const auto& upper=contacts[side?4:0];
                        Vec d=upper.b-upper.a;
                        float t=dot(v.p-upper.a,d)/std::max(.001f,dot(d,d));
                        float u=std::clamp((t-.13f)*1.25f,0.f,1.f);
                        float w=v.bone==29?v.blend/65535.f:v.second==29?1-v.blend/65535.f:1.f;
                        arms[side].push_back({i,.71f*u*u*(3-2*u)*w,false});
                    }
                }
                if(silk&&v.metal!=2&&(v.bone==16||v.bone==27||v.bone==18||v.bone==25))
                    skirt_body.push_back(i);
                if(v.metal!=2)continue;
                // The underside of the neck is attached to the chest. Testing
                // it as rigid skull lifts even an upright head off the collar.
                if((v.bone==13||(v.second==13&&v.blend>61000))&&v.p.y<5.16f)jaw.push_back(i);
                if(v.bone==19||v.bone==22||v.second==19||v.second==22)
                    shoulders.push_back(i);
                if((player==0||player==3)&&v.p.y>1.78f&&v.p.y<2.34f){
                    if(v.bone==18||v.bone==20)knee[0].push_back(i);
                    if(v.bone==25||v.bone==23)knee[1].push_back(i);
                }
                switch(v.bone){
                case 29:
                    if(v.p.y>3.58f)break;
                    [[fallthrough]];
                case 28: case 20: case 23: case 18: case 25: case 16: case 27:
                    skirt_body.push_back(i);break;
                }
            }
        }
        jester=cls==7&&na>=2&&nc==10&&anchors[na-2].bone==12&&anchors.back().bone==24;
        if(jester)for(unsigned i=na-2;i<na;++i)
            if(anchors[i].kind!=4||anchors[i].free||anchors[i].range)jester=false;
        points.clear();
        if(jester){
            unsigned count=player==0?15:12;
            for(unsigned i=0;i<na-2;++i){
                if(anchors[i].bone!=7||anchors[i].kind!=4)continue;
                if(i+count>na-2)return false;
                for(unsigned j=0;j<count;++j){
                    auto& a=anchors[i+j];
                    if(a.bone!=7||a.kind!=4||(j<2&&a.free))return false;
                }
                points.push_back({i,count});
                i+=count-1;
            }
        }
        tabs.clear();breeches.clear();
        if(jester)for(unsigned i=0;i<n;++i){
            auto& v=vertices[i];
            if(v.bone==17||v.bone==21)breeches.push_back(i);
            if(v.bone==26&&v.p.y<2.90f&&anchors[v.guide[0]].bone==26&&
               anchors[v.guide[0]].kind==1&&(v.guide[0]||v.weight[0]>0))tabs.push_back(i);
        }
        // The Wizard exports a staff contact before the arm chains. Blue
        // also omits the two ankle joints. Green Archer has a shorter rig.
        armStart=cls==2?1:0;
        armStride=stride;
        torso=hands[0]=hands[1]=item=joints;
        if(cls==1&&valkyrie){torso=1;hands={17,24};item=25;}
        spell.clear();robeSilk.clear();robeLegs.clear();spellHand.clear();staffGrip.clear();bracers.clear();
        if(robed){
            torso=3;hands={19,26};item=1;
            element=player;
            for(unsigned i=0;i<n;++i){
                const auto& v=vertices[i];
                if(v.bone==19&&v.second==2&&!v.blend&&v.metal==1&&!v.weight[0]&&v.guide[0]<=4)
                    spell.push_back(i);
            }
            if(!spell.empty()){
                // Blender aligns the spell heart with the open palm. Its
                // pole rings give the authored normal and centre at load.
                Vec bottom{},top{};
                constexpr unsigned ring=19;
                unsigned core=0;
                for(unsigned i:spell)if(!vertices[i].guide[0]){
                    if(core<ring)bottom+=vertices[i].p;
                    if(core>=6*ring)top+=vertices[i].p;
                    ++core;
                }
                if(core!=7*ring||length(top-bottom)<.01f)return false;
                spellCenter=(top+bottom)*(.5f/ring);
                palmAxis=unit(top-bottom);
                Vec radial=spellCenter-bind_pivot[19];
                radial=radial-palmAxis*dot(radial,palmAxis);
                // Undo the small offset toward the thumb in conjure().
                fingerAxis=unit(radial*.295f-cross(radial,palmAxis)*.012f);
                for(unsigned i=0;i<n;++i){
                    const auto& v=vertices[i];
                    if(v.bone==20&&v.second==2&&!v.blend)robeSilk.push_back(i);
                    if(v.bone==16||v.bone==17||v.bone==23||v.bone==24||v.bone==14||v.bone==21)
                        robeLegs.push_back(i);
                    if(v.bone==19)spellHand.push_back(i);
                    if(v.bone==15||v.bone==22||v.bone==18||v.bone==25){
                        // The staff grip sits behind the original shaft pivot.
                        // Finish the blend before the lip of each bracer.
                        unsigned side=v.bone>=22;
                        Vec elbow=bind_pivot[side?22:15];
                        Vec shoulder=bind_pivot[side?25:18];
                        Vec wrist=side?bind_pivot[26]+Vec{.101f,0,-.235f}:bind_pivot[19];
                        auto weight=[&](Vec a,Vec b){
                            Vec d=b-a;
                            float t=std::clamp(dot(v.p-a,d)/dot(d,d),0.f,1.f);
                            return t*t*(3-2*t);
                        };
                        bool upper=v.bone==18||v.bone==25;
                        bracers.push_back({i,side,upper?weight(shoulder,mix(shoulder,elbow,.83f)):1.f,
                                           upper?0.f:weight(elbow,mix(elbow,wrist,.76f))});
                    }
                    if(v.bone==26||v.bone==1)staffGrip.push_back(i);
                }
            }
        }
        if(cls==3&&nc==10){
            torso=0;
            unsigned shift=player==3?6:0;
            hands={16-shift,24-shift};item=26-shift;
        }
        if(cls==6&&nc==10){torso=29;hands={15,26};item=30;}
        if(jester){torso=27;hands={13,25};item=29;}
        motion.load(path,cls);
        alterPelvis=joints;
        rest={};
        jackal=cls==10;
        tigress=cls==11;
        ogre=cls==12;
        flightSkirt=0;
        upperLegs.clear();
        feet={};
        if(jester){
            // Include the curled toe when bounding a mid-air turn.
            for(unsigned i=0;i<2;++i){
                auto& foot=feet[i];
                foot.joint=i?24:12;
                for(unsigned j=0;j<n;++j)if(vertices[j].bone==foot.joint){
                    foot.pad.push_back(j);
                    foot.radius=std::max(foot.radius,length(vertices[j].p-bind_pivot[foot.joint]));
                }
            }
        }
        if(cls>=8&&cls<16&&nc==10){
            // Chest, left wrist, right wrist, optional held object. IDs come
            // from the colour-only models, independently of their base rig.
            static constexpr unsigned arms[][4]={
                {0,8,14,17},{0,16,23,25},{1,17,24,26},{1,17,25,26},
                {29,8,26,31},{29,12,26,30},{27,13,24,29},{27,13,25,31}};
            const auto& row=arms[cls-8];
            torso=row[0];hands={row[1],row[2]};item=row[3];
            // Long axes measured on the actual hooves, paws and soles.
            struct Pair {unsigned left,right;float lx,lz,rx,rz;};
            static constexpr Pair pads[]={
                {3,9,.405f,.914f,.662f,.750f},{11,18,.272f,.962f,.899f,.437f},
                {12,19,-.197f,.980f,-.108f,.994f},{12,20,.426f,.905f,.993f,.123f},
                {9,27,-.209f,.978f,.988f,-.157f},{13,27,.867f,.499f,.989f,-.146f},
                {14,25,.261f,.965f,.455f,.891f},{12,24,.520f,.854f,.917f,.398f}};
            auto p=pads[cls-8];
            feet[0].joint=p.left;feet[0].forward={p.lx,0,p.lz};
            feet[1].joint=p.right;feet[1].forward={p.rx,0,p.rz};
            for(auto& foot:feet)for(unsigned i=0;i<n;++i){
                auto& v=vertices[i];
                if(v.bone==foot.joint&&!v.blend&&!v.weight[0]){
                    foot.pad.push_back(i);
                    foot.radius=std::max(foot.radius,length(v.p-bind_pivot[foot.joint]));
                }
            }
            if(!feet[0].pad.empty()&&!feet[1].pad.empty()&&(mask&(1ull<<pelvis[cls])))
                alterPelvis=pelvis[cls];
            // Half span, lead, centre offset and toe splay, then the
            // relaxed pelvic turn, height adjustment and knee lead.
            static constexpr Rest poses[]={
                {.602f,-.096f,.125f,.168f,-.174f,.076f,.124f},// Minotaur
                {.372f,-.064f,.218f,.116f,-.18f,0,.104f},     // Falconess
                {.381f,.098f,.178f,.128f,.028f,0,.110f},      // Jackal
                {.359f,-.067f,.129f,.121f,-.19f,0,.103f},     // Tigress
                {.523f,-.081f,.063f,.186f,-.111f,.221f,.103f},// Ogre
                {.421f,-.104f,.145f,.126f,-.144f,0,.109f},    // Unicorn
                {.338f,.082f,.120f,.114f,-.072f,0,.092f},     // Medusa
                {.395f,-.106f,.133f,.131f,-.19f,.093f,.134f}  // Hyena
            };
            if(alterPelvis<joints)rest=poses[cls-8];
            // Recognise the eight fitted gores, four piped seams and two
            // hem rows from Alter.belt. Other pack layouts use the generic fit.
            if(cls==9&&alterPelvis==17){
                constexpr unsigned block=24*31+4*24*5+2*31*5;
                for(unsigned i=1;i+8*block<=n;++i){
                    if(vertices[i].bone!=17||vertices[i].metal||!vertices[i-1].metal||
                       std::abs(vertices[i].p.y-2.909f)>.001f)continue;
                    unsigned j=0;
                    for(;j<8*block;++j){
                        auto& v=vertices[i+j];
                        if(v.bone!=17||v.metal!=(j%block>=24*31))break;
                    }
                    if(j==8*block){flightSkirt=i;break;}
                }
                if(flightSkirt)for(unsigned i=0;i<n;++i)
                    if((vertices[i].bone==13||vertices[i].bone==20)&&vertices[i].p.y>1.83f)
                        upperLegs.push_back(i);
            }
        }
        if(torso<joints){
            for(auto j:{torso,hands[0],hands[1],item})
                if(!(mask&(1ull<<j)))torso=joints;
        }
        // Chain rows and fibre ribbons stay adjacent in the export.
        // Group them for a cheap rejection against distant limbs.
        serpents.load(*this,cls);
        medusa.load(*this,cls);
        flights.load(*this,cls);
        load_bells(cls);
        bind_leg_fur(cls);
        std::vector<bool> strand;
        if(!legFur.empty()){
            strand.resize(n);
            for(auto tuft:legFur)for(unsigned i=0;i<2*tuft.rows;++i)strand[tuft.first+i]=true;
        }
        surfaces.clear();
        for(unsigned i=0;i<n;++i){
            const auto& v=vertices[i];
            if(!v.weight[0])continue;
            auto& a=anchors[v.guide[0]];
            if(a.kind==4||a.free<=0||(!strand.empty()&&strand[i]))continue;
            // The fitted skirt already resolves against the skinned thighs.
            // A second pass against the wider arcade pivots opens its seams.
            if((flightSkirt||medusa.panels)&&a.bone==alterPelvis&&a.kind==1)continue;
            // The skull and closed neck ring are projected as one rigid piece.
            if(v.guide[0]>=serpents.first&&(v.guide[0]-serpents.first)%SerpentRig::stride>=SerpentRig::skull)continue;
            if((knight||dwarf)&&((a.kind==1&&a.bone==contacts[8].bone)||a.kind==3))continue;
            if(surfaces.empty()||surfaces.back().bone!=a.bone||surfaces.back().count==32)
                surfaces.push_back({a.bone});
            auto& batch=surfaces.back();
            batch.vertex[batch.count++]=i;
        }
        armlets.clear();
        if(nc==10&&(valkyrie||cls==3||cls==6))fit_armlets();
        if(valkyrie||cls==3)for(const auto& band:armlets)bind_elbow(band.side,.65f);
        gait.load(path,cls,player,mask,vertices);
        fit_thighs();
        joint_surface();
        std::sort(skinSurface.begin(),skinSurface.end());
        skinSurface.erase(std::unique(skinSurface.begin(),skinSurface.end()),skinSurface.end());
        if(!skinSurface.empty()){
            std::vector<bool> affected(n);
            for(auto i:skinSurface)affected[i]=true;
            for(unsigned i=0;i<ni;i+=3){
                unsigned a=indices[i],b=indices[i+1],c=indices[i+2];
                if(!affected[a]&&!affected[b]&&!affected[c])continue;
                Vec normal=cross(vertices[b].p-vertices[a].p,vertices[c].p-vertices[a].p);
                if(dot(normal,vertices[a].n)<0)std::swap(b,c);
                skinTriangles.insert(skinTriangles.end(),{a,b,c});
            }
        }
        bind_solver();
        bind_skin();
        atlas.w=w;atlas.h=h;atlas.rgba.resize(w*h*4);
        return read(atlas.rgba.data(),atlas.rgba.size())&&in.peek()==std::char_traits<char>::eof();
    }
};

struct State {
    std::array<FlightRig::Hinge,2> hinges{};
    struct Particle { Vec last,target,x,velocity,before,offset,carry,stepTarget; };
    std::vector<Particle> particles;
    std::vector<Vec> positions,normals;
    std::array<Capsule,32> old{},body{};
    float time=-1,remainder=0,scale=1,peak_hair=0,peak_cloth=0;
    Vec centre{},lastCentre{},stepCentre{};   // of all guide targets: now, at the last solve, at the last step
    uint64_t steps=0;
    // Cloth and hair physics off (settings hero_physics): every guide sits on its target, nothing is simulated.
    bool rigid=false;
    // Solver scratch, meaningless between calls: a copy of the state leaves it behind.
    struct Scratch {
        std::vector<F4> xs,goals,offsets;
        std::vector<ClearTest<32>> contacts;
        PointLanes hem,arm;
        std::vector<F4> gain;
        struct Touch { const Model::SurfaceBatch* batch; int count,full; std::array<uint8_t,32> order; };
        std::vector<Touch> touches;
        Scratch()=default;
        Scratch(const Scratch&){}
        Scratch& operator=(const Scratch&){return *this;}
    } scratch;
    VertexWorkers* team=nullptr;   // during animate()
    Rig smoothed{};
    const Model* lastModel=nullptr;
    Rig lastPose{};
    float lastBaseY=0;
    int lastSequence=-1;
    AlterFollow follow;
    JointMotion articulated;
    Vec magic{},palmNormal{},palmForward{};
    float fingerTension=0;

    void cup_spell(const Model& m,float dt,bool cut,float ready){
        Vec previous=palmForward;
        auto& hand=smoothed[19];
        Vec pivot=transform(hand,m.bind_pivot[19]);
        const auto& elbow=m.contacts[m.armStart+1];
        auto& forearm=smoothed[elbow.bone];
        Vec arm=unit(rotate(forearm,elbow.b-elbow.a));
        Vec forward=unit(rotate(hand,m.fingerAxis));
        Vec axis=cross(forward,arm);
        float bend=std::atan2(length(axis),dot(forward,arm));
        // Let the elbow help support the light. Ease the remaining bend
        // into a relaxed extension without twisting the palm or fingers.
        if(bend>.12f&&length(axis)>.0001f){
            axis=unit(axis);
            float extra=bend-.12f;
            float correction=extra*extra/(extra+.21f);
            float lift=std::min(.34f,(.58f+.08f*ready)*correction);
            if(lift>0){
                Vec joint=transform(forearm,m.bind_pivot[elbow.bone]);
                Gait::turn(forearm,joint,axis,-lift);
                pivot=transform(forearm,m.bind_pivot[19]);
                JointMotion::place(hand,m.bind_pivot[19],pivot);
            }
            Gait::turn(hand,pivot,axis,correction-lift);
        }
        palmForward=unit(rotate(hand,m.fingerAxis));
        // Preserve the original wrist roll, including face-down casts.
        palmNormal=unit(rotate(hand,m.palmAxis));
        // Close gently around the light on a fast turn, then relax the
        // fingers independently of animation frame rate.
        if(cut)fingerTension=0;
        else if(dt>0){
            float speed=length(palmForward-previous)/dt;
            fingerTension+=(std::min(1.f,speed*.12f)-fingerTension)*(1-std::exp(-13.f*dt));
        }
    }

    void cast_spell(const Model& m,float now,float size){
        constexpr float speeds[]={2.9f,-5.6f,4.1f,2.1f};
        float phase=now*speeds[m.element];
        Vec anchor=transform(smoothed[19],m.spellCenter);
        magic=anchor+palmNormal*(size*(.024f+.012f*std::sin(phase*1.31f)));
        Vec knuckle=transform(smoothed[19],m.bind_pivot[19]+m.fingerAxis*.269f);
        Vec side=cross(palmForward,palmNormal);
        for(unsigned i:m.spellHand){
            if(m.vertices[i].metal!=2)continue;
            Vec d=positions[i]-knuckle;
            float s=std::clamp(dot(d,palmForward)/(.144f*size),0.f,1.f);
            if(s==0)continue;
            float a=.122f*fingerTension*s*s*(3-2*s);
            auto curl=[&](Vec v){return v+cross(side,v)*std::sin(a)+cross(side,cross(side,v))*(1-std::cos(a));};
            positions[i]=knuckle+curl(d);
            normals[i]=curl(normals[i]);
        }
        float c[5],s[5];
        for(unsigned i=0;i<5;++i){
            float a=phase*(i==2?-.71f:i==4?.42f:1.f+.13f*i);
            c[i]=std::cos(a);s[i]=std::sin(a);
        }
        for(unsigned i:m.spell){
            unsigned k=m.vertices[i].guide[0];
            auto spin=[&](Vec d){
                return d*c[k]+cross(palmNormal,d)*s[k]+palmNormal*(dot(d,palmNormal)*(1-c[k]));
            };
            positions[i]=magic+spin(positions[i]-anchor);
            normals[i]=spin(normals[i]);
        }
    }
    std::array<Vec,2> previousPads{};
    float groundShift=0;
    void reset(){time=-1;steps=0;peak_hair=peak_cloth=0;}
    void seat_valkyrie(const Model& m){
        auto& head=smoothed[11];
        const auto& chest=smoothed[1];
        Vec up=unit(rotate(chest,{0,1,0}));
        Vec root=transform(chest,Model::nape);
        Vec pivot=transform(head,Model::nape);
        // Retain the recorded turn and a little of the reach, with a
        // slight chin tuck and the ear just forward of the shoulder line.
        Gait::turn(head,pivot,unit(rotate(head,{1,0,0})),.045f);
        // Extreme bends on the arcade rig would need a long neck just
        // to clear the collar. Ease the tilt without losing the turn.
        Vec axis=unit(rotate(head,{0,1,0}));
        Vec level=cross(axis,up);
        float excess=std::atan2(length(level),dot(axis,up))-.52f;
        if(excess>0)Gait::turn(head,pivot,unit(level),excess-.24f*std::tanh(excess/.24f));
        Vec seat=root-pivot+limit(pivot-root,.024f*scale)+rotate(chest,{0,-.105f,.019f});
        // Let the jaw clear the sloping rim even on deep forward nods.
        float lift=0;
        for(unsigned i:m.valkyrieJaw){
            Vec d=transform(head,m.vertices[i].p)+seat-root;
            float h=dot(d,up);
            float outside=std::max(0.f,length(d-up*h)-.194f*scale);
            lift=std::max(lift,-.158f*scale-h-outside);
        }
        seat+=up*lift;
        head[9]+=seat.x;head[10]+=seat.y;head[11]+=seat.z;
    }
    // All contact distances below are in Sorceress bind-pose units. Carry
    // the whole head and groom when the jaw would dip into the necklace.
    Vec seat_jaw(const Model& m){
        if(m.jaw.empty())return {};
        const auto& chest=smoothed[29];
        Vec axis=unit(rotate(chest,{0,1,0}));
        Vec center=transform(chest,{.021f,4.818f,.032f});
        Vec pivot={.021f,4.853f,.052f};
        Vec error=transform(smoothed[13],pivot)-transform(chest,pivot);
        Vec seat=limit(error,.034f*scale)-error;
        float lift=0.f;
        for(unsigned i:m.jaw){
            Vec d=transform(smoothed[13],m.vertices[i].p)+seat-center;
            float h=dot(d,axis);
            float clearance=std::max(0.f,length(d-axis*h)-.239f*scale);
            lift=std::max(lift,-h-clearance);
        }
        return seat+axis*std::min(lift,.32f*scale);
    }

    // The robe spans both legs. Use the actual posed boots and breeches
    // for support, then gather the long folds when the knees lift together.
    void drape_wizard(const Model& m,float floor){
        auto& pelvis=smoothed[20];
        HemContact hem(pelvis,scale);
        hem.step=.18f;
        Vec waist=mix(m.bind_pivot[16],m.bind_pivot[23],.5f);
        Vec hip=transform(pelvis,waist);
        Vec rest=hem.up;
        Vec thighs=unit(body[m.left_leg].a-body[m.left_leg].b+body[m.right_leg].a-body[m.right_leg].b);
        Vec axis=cross(rest,thighs);
        float angle=std::clamp(std::atan2(length(axis),dot(rest,thighs))-.28f,0.f,1.4f);
        axis=unit(axis);
        // Most stitches turn by the full angle.
        const float sinAngle=std::sin(angle),cosAngle=std::cos(angle);
        auto turn=[&](Vec v,float a){
            const bool whole=a==angle;
            return v+cross(axis,v)*(whole?sinAngle:std::sin(a))+cross(axis,cross(axis,v))*(1-(whole?cosAngle:std::cos(a)));
        };
        hem.up=turn(rest,angle);
        for(auto& ray:hem.axes)ray=turn(ray,angle);
        hem.bind_axes();
        hem.center=hip-hem.up*(scale*3.05f);
        hem.sample_all(team,m.robeLegs,positions,.158f*scale,[&](unsigned i){return m.vertices[i].p.y<1.6f;});
        for(int pass=0;pass<2;++pass){
            for(int r=1;r<HemContact::levels-1;++r)for(int j=0;j<HemContact::directions;++j){
                float& e=hem.slice[r].extent[j];
                e=std::max(e,.5f*(hem.slice[r-1].extent[j]+hem.slice[r+1].extent[j]));
            }
        }
        const float gather=std::min(1.f,angle*1.15f);
        for_stitches(team,m.robeSilk.size(),[&](size_t stitch){
            const unsigned i=m.robeSilk[stitch];
            const auto& v=m.vertices[i];
            float drop=std::max(0.f,waist.y+.227f-v.p.y);
            float loose=std::min(1.f,drop*1.51f);
            Vec radial=turn(unit(rotate(pelvis,{v.p.x-waist.x,0,v.p.z-waist.z})),angle);
            Vec bind=transform(pelvis,v.p)-hip;
            Vec drift=positions[i]-hip-bind;
            Vec d=turn(bind+rest*(scale*.36f*gather*drop)+drift*(1-.8f*gather),angle*loose);
            float y=dot(d,hem.up);
            Vec flat=d-hem.up*y;
            Vec dir=unit(mix(flat,radial*(scale*.76f),.24f+.67f*gather));
            Vec point=hip+hem.up*y+dir*std::max(.29f*scale,dot(flat,dir));
            if(std::isfinite(floor)&&drop>1.f&&dot(hem.up,{0,1,0})>.72f)
                point.y=std::max(point.y,floor+.018f*scale);
            hem.separate(point,dir,.081f+.077f*loose,3.1f);
            positions[i]=point;
        });
        fit_surfaces(m);
        // The generic contact step can force a pleat between a raised
        // knee and the torso. Slide trapped stitches along the leg envelope
        // until both the skinned surface and the moving capsules are clear.
        ClearTest<32> limbs;
        for(unsigned k=0;k<m.contacts.size();++k)limbs.add(body[k]);
        for_stitches(team,m.robeSilk.size(),[&](size_t stitch){
            const unsigned i=m.robeSilk[stitch];
            Vec p=positions[i];
            Vec d=p-hip;
            Vec ray=unit(d-hem.up*dot(d,hem.up));
            Vec q=p;
            hem.separate(q,ray,.092f,3.1f);
            if(dot(q-p,q-p)<1.e-10f)return;
            auto clear=[&](Vec candidate){return limbs.untouched(candidate,.002f*scale);};
            if(clear(q)){positions[i]=q;return;}
            Vec tangent=cross(ray,hem.up);
            for(int j=1;j<=16;++j){
                float step=.046f*j*scale;
                bool found=false;
                for(Vec dir:{tangent,tangent*(-1),hem.up*(-1),hem.up,ray}){
                    Vec candidate=q+dir*step;
                    hem.separate(candidate,ray,.09f,3.1f);
                    if(clear(candidate)){positions[i]=candidate;found=true;break;}
                }
                if(found)break;
            }
        });
    }

    // Find a supporting plane of the posed cloth, including its metallic
    // hem. Prefer a small turn around the grip to dragging the wrist away
    // from the elbow. The spell, its origin and the fingers move as one.
    void clear_wizard_hands(const Model& m){
        const auto& staff=body[0];
        Vec along=unit(staff.b-staff.a);
        Vec grip=staff.a+along*(3.405f*scale);
        float best=1.e6f,clearance=1.e6f;
        Vec axis{},push{},slide{};
        float turn=0;
        auto& robe=scratch.hem;auto& hand=scratch.arm;
        robe.clear();hand.clear();
        for(unsigned i:m.robeSilk)robe.add(positions[i]);
        for(unsigned i:m.spellHand)hand.add(positions[i]);
        auto plane=[&](Vec normal){
            if(length(normal)<.99f)return;
            const float edge=robe.highest(normal,-1.e8f);
            if(clearance>0){
                const float low=hand.lowest(normal,dot(normal,magic)-.218f*scale);
                float gap=std::max(0.f,edge+.019f*scale-low);
                if(gap<clearance){clearance=gap;slide=normal*gap;}
            }
            if(best<=0)return;
            float room=(dot(grip,normal)-edge)/scale-.103f;
            float vertical=std::clamp(dot(along,normal),-1.f,1.f);
            float required=std::max(3.405f*vertical,-1.549f*vertical);
            if(room>=required){turn=0;push={};best=0;return;}
            float shift=std::max(0.f,-room);
            float limit=(room+shift)/(vertical<0?-1.549f:3.405f);
            float angle=std::asin(vertical)-std::asin(std::clamp(limit,-1.f,1.f));
            Vec dir=cross(normal,along);
            if(length(dir)<.001f)return;
            float cost=std::abs(angle)+shift*2.2f;
            if(cost<best){best=cost;turn=angle;axis=unit(dir);push=normal*(shift*scale);}
        };
        Vec up=unit(rotate(smoothed[20],{0,1,0}));
        Vec side=unit(rotate(smoothed[20],{1,0,0}));
        Vec front=cross(side,up);
        plane(up);
        for(int j=0;j<16&&(best>0||clearance>0);++j){
            float a=j*.39269908f;
            Vec outward=side*std::cos(a)+front*std::sin(a);
            plane(outward);
            if(best>0||clearance>0)plane(unit(outward+up*.72f));
        }
        // Avoid snapping the arms to the other side of a deep fall.
        slide=limit(slide,.79f*scale);
        push=limit(push,.88f*scale);
        turn=std::clamp(turn,-1.16f,1.16f);
        float c=std::cos(turn),s=std::sin(turn);
        auto rotateGrip=[&](Vec d){return d*c+cross(axis,d)*s+axis*(dot(axis,d)*(1-c));};
        // Both hands cross during the turning cast. Check the final
        // position of the shaft and carry the light with the open palm.
        Capsule shaft{grip+push+rotateGrip(staff.a-grip),grip+push+rotateGrip(staff.b-grip),staff.radius};
        Vec raised=magic+slide;
        shaft.separate(raised,raised+palmNormal*scale,.261f*scale);
        slide=raised-magic;
        if(length(slide)>0){
            for(unsigned i:m.spellHand)positions[i]+=slide;
            magic+=slide;
        }
        if(turn!=0||length(push)>0){
            for(unsigned i:m.staffGrip){
                const auto& v=m.vertices[i];
                if(v.bone==26&&v.second==22&&v.blend){
                    // Apply the robe correction before skinning the grip.
                    // The part tucked inside the cuff stays on the forearm.
                    float w=v.blend/65535.f;
                    Vec p=grip+rotateGrip(transform(smoothed[26],v.p)-grip);
                    positions[i]=push+mix(p,transform(smoothed[22],v.p),w);
                    normals[i]=unit(mix(rotateGrip(rotate(smoothed[26],v.n)),rotate(smoothed[22],v.n),w));
                }else{
                    positions[i]=grip+push+rotateGrip(positions[i]-grip);
                    normals[i]=rotateGrip(normals[i]);
                }
            }
        }
        if(length(slide)>0||length(push)>0){
            // Share large displacements with the upper arm. Otherwise a
            // deep combo can fold the leather back through the wrist.
            Vec reach[2]={limit(slide,.14f*scale),limit(push,.10f*scale)};
            Vec elbow[2]={slide-reach[0],push-reach[1]};
            for(auto& p:m.bracers)
                positions[p.index]+=elbow[p.side]*p.elbow+reach[p.side]*p.wrist;
        }
    }

    void fit_elbows(const Model& m){
        // The forearm can roll nearly 180 degrees relative to the biceps.
        // Carry the elbow skin through the swing only, then return to the
        // full wrist rotation inside the cuff. Fade near ambiguous half turns.
        for(unsigned side=0;side<2;++side){
            if(m.bends[side].empty())continue;
            auto& fore=m.contacts[side*4+1];
            auto& upper=smoothed[m.contacts[side*4].bone];
            Vec d=fore.b-fore.a;
            Vec src=unit(rotate(upper,d)),dst=unit(rotate(smoothed[fore.bone],d));
            Vec axis=cross(src,dst);
            float angle=std::atan2(length(axis),dot(src,dst));
            float fade=std::clamp((3.12f-angle)/.44f,0.f,1.f);
            if(fade==0)continue;
            axis=unit(axis);
            Vec joint=mix(fore.a,fore.b,-.12f/.76f);
            Vec center=transform(upper,joint);
            for(auto [i,w,f]:m.bends[side]){
                auto& v=m.vertices[i];
                float c=std::cos(angle*w),s=std::sin(angle*w);
                auto swing=[&](Vec vector){
                    Vec p=rotate(upper,vector);
                    return p*c+cross(axis,p)*s+axis*(dot(axis,p)*(1-c));
                };
                positions[i]=mix(positions[i],center+swing(v.p-joint),f*fade);
                normals[i]=unit(mix(normals[i],swing(v.n),f*fade));
            }
        }
    }

    std::vector<Vec> jointBuffer;
    void seat_armlets(const Model& m){
        for(const auto& band:m.armlets){
            unsigned side=band.side;
            const auto& upper=smoothed[band.bone];
            Vec offset{};
            float weight=0;
            for(auto p:band.skin)if(p.gain>.95f){
                offset+=positions[p.index]-transform(upper,m.vertices[p.index].p);
                weight+=1;
            }
            offset=offset*(1.f/std::max(weight,1.f));
            auto fit=upper;
            if(m.fittedCuff[side]){
                Vec u=(body[4*side].b-body[4*side].a)*(1.f/.76f);
                Vec v=u+hemShift[side]*.71f;
                Vec axis=cross(u,v);
                if(length(axis)>.00001f)
                    Gait::turn(fit,transform(upper,band.center),unit(axis),std::atan2(length(axis),dot(u,v)));
                // A cross-body pose brings the inner rim up against the
                // clasp. Move the whole ring with the skin it encloses.
                if(m.torso<joints&&m.variant!=1&&(!side||m.variant!=2)){
                    auto& chest=smoothed[m.torso];
                    Vec neck=transform(chest,{.021f,4.748f,.032f});
                    Vec right=unit(rotate(chest,{.871f,0,-.491f}));
                    Vec up=unit(rotate(chest,{0,1,0})),front=cross(right,up);
                    Vec out=right*(side?1.f:-1.f);
                    float lift=0;
                    for(auto p:band.skin)if(p.gain>.5f){
                        Vec d=(transform(fit,band.center+p.offset)+offset-neck)*(1.f/scale);
                        float falloff=std::max(0.f,-dot(d,up)-.34f)+
                                      std::max(0.f,std::abs(dot(d,front)-.20f)-.265f);
                        lift=std::max(lift,.48f-1.4f*falloff-dot(d,out));
                    }
                    offset+=out*(std::min(lift,.31f)*scale);
                }
            }
            for(unsigned i=band.first;i<band.first+Model::Armlet::count;++i){
                positions[i]=transform(fit,m.vertices[i].p)+offset;
                normals[i]=unit(rotate(fit,m.vertices[i].n));
            }
            for(auto p:band.skin){
                Vec seat=transform(fit,band.center+p.offset)+offset;
                positions[p.index]=mix(positions[p.index],seat,p.gain);
            }
        }
        // Share excess stretch across the surrounding skin while leaving
        // the contact strip under the metal fixed.
        for(int pass=0;pass<7;++pass)for(auto e:m.armEdges){
            Vec d=positions[e.b]-positions[e.a];
            float cap=(e.rest*1.12f+.009f)*scale;
            if(dot(d,d)<=cap*cap)continue;
            Vec shift=d*(.67f*(1-cap/length(d)));
            positions[e.a]+=shift*e.moveA;
            positions[e.b]+=shift*(-e.moveB);
        }
    }
    void relax_joints(const Model& m){
        // Smooth sharp folds only in the selected joint patches. Read
        // a whole pass before moving any point to avoid mesh-order bias.
        if(m.jointSkin.empty())return;
        jointBuffer.resize(m.jointSkin.size());
        for(int pass=0;pass<3;++pass){
            unsigned i=0;
            for(auto p:m.jointSkin){
                Vec d{};
                for(unsigned k=p.begin;k<p.end;++k)d+=positions[m.neighbours[k]]-positions[p.index];
                jointBuffer[i++]=limit(d*(p.gain/std::max(1u,p.end-p.begin)),.035f*scale);
            }
            i=0;
            for(auto p:m.jointSkin)positions[p.index]+=jointBuffer[i++];
        }
    }
    void clear_fittings(const Model& m){
        // Project the backs of folded knees above the fluted boot rims.
        // The shoe and sandal variants do not populate the knee lists.
        for(int side=0;side<2;++side){
            if(m.knee[side].empty())continue;
            if(m.valkyrie||m.dwarf||m.knight||m.gait.role==3){
                // The chased rim sits 11.8% down the fitted shin. Let the
                // rear thigh slide around its outside edge at full flexion.
                const auto& leg=m.legs[side];
                const auto& shin=smoothed[m.contacts[3+4*side].bone];
                Vec rim=transform(shin,mix(leg.knee,leg.ankle,.118f));
                Vec up=unit(rotate(shin,leg.knee-leg.ankle));
                for(unsigned i:m.knee[side]){
                    Vec d=positions[i]-rim;
                    float h=dot(d,up);
                    Vec radial=d-up*h;
                    float r=length(radial);
                    // A folded thigh passes beside the boot. Pushing the
                    // whole thigh up to the cap hollows out the hamstring.
                    // Round the corner from the lip to the cylindrical wall.
                    // Leave space for the long triangles crossing the
                    // broad armour rims as the knee folds around them.
                    float radius=m.knight?.334f:m.dwarf?.326f:m.valkyrie?.230f:.237f;
                    float top=(m.valkyrie?.035f:(m.knight||m.dwarf)?.072f:.054f)*scale-h,wall=radius*scale-r;
                    if(top<=0||wall<=0)continue;
                    float slide=std::clamp((top-wall+.055f*scale)/(.11f*scale),0.f,1.f);
                    slide=slide*slide*(3-2*slide);
                    positions[i]+=up*((1-slide*slide)*top)+unit(radial)*(slide*(2-slide)*wall);
                }
                continue;
            }
            const auto& shin=smoothed[side?25:18];
            Vec rim=transform(shin,side?Vec{.497f,1.80f,.18f}:Vec{-.04f,1.756f,.15f});
            Vec up=unit(rotate(shin,{0,1,0}));
            for(unsigned i:m.knee[side]){
                Vec d=positions[i]-rim;
                float h=dot(d,up);
                float r=length(d-up*h);
                float gap=std::max(0.f,r-.242f*scale);
                if(h+gap<0)positions[i]+=up*std::min(-h-gap,.29f*scale);
            }
        }
        if(m.shoulders.empty())return;
        const auto& chest=smoothed[29];
        Vec neck=transform(chest,{.021f,4.748f,.032f});
        Vec up=unit(rotate(chest,{0,1,0}));
        // The shoulder joints cross the neckline on the old casting keys.
        // Keep the deltoid on its own side of the clasp, tapering the
        // correction towards the armpit and outside the jewellery.
        Vec bindSide{.871f,0,-.491f};
        Vec side=unit(rotate(chest,bindSide));
        Vec front=cross(side,up);
        for(unsigned i:m.shoulders){
            Vec& pos=positions[i];
            Vec d=(pos-neck)*(1.f/scale);
            float lateral=dot(m.vertices[i].p-Vec{.021f,4.748f,.032f},bindSide);
            float sign=lateral<0?-1.f:1.f;
            float influence=std::clamp((std::abs(lateral)-.37f)/.145f,0.f,1.f);
            // The forearm is supposed to cross the chest in attack recovery.
            // A trace of upper-arm weight near the elbow must not drag those
            // vertices back across the necklace independently of the wrist.
            unsigned arm=sign<0?19:22;
            const auto& v=m.vertices[i];
            float reach=length(v.p-m.bind_pivot[arm]);
            float fall=std::clamp((.76f-reach)/.30f,0.f,1.f);
            influence*=fall*fall*(3-2*fall);
            unsigned lower=sign<0?17:24;
            if(v.bone==lower||v.second==lower){
                float weight=v.blend/65535.f;
                if(v.bone!=lower)weight=1-weight;
                influence*=weight*weight*(3-2*weight);
            }
            bool clasp=m.variant!=1&&(sign<0||m.variant!=2);
            float height=dot(d,up),depth=dot(d,front);
            float radius=clasp?.454f:.278f;
            float falloff=std::max(0.f,-height-.34f)+std::max(0.f,std::abs(depth-.20f)-.265f);
            float margin=radius-1.4f*falloff-dot(d,side)*sign;
            pos+=side*(sign*std::clamp(margin,0.f,.43f)*influence*scale);
        }
    }

    // A crossed arm can roll the inner deltoid through an armhole, even
    // when the elbow capsule clears the waist. Keep the soft tissue on
    // its side of the seam, fading away from the shoulder and armband.
    void clear_bodice(const Model& m){
        if(m.gait.role!=6||m.torso>=joints||m.armlets.size()!=2)return;
        auto& chest=smoothed[m.torso];
        auto socket=[&](unsigned side){
            const auto& arm=m.contacts[4*side];
            return mix(arm.a,arm.b,-.12f/.76f);
        };
        Vec middle=mix(socket(0),socket(1),.5f);
        Vec across=unit(socket(1)-socket(0));across.y=0;across=unit(across);
        Vec axis=unit(rotate(chest,across));
        Vec up=unit(rotate(chest,{0,1,0}));
        Vec center=transform(chest,middle);
        auto fade=[](float t){t=std::clamp(t,0.f,1.f);return t*t*(3-2*t);};
        for(unsigned side=0;side<2;side++){
            float sign=side?1.f:-1.f;
            for(auto p:m.arms[side]){
                auto& v=m.vertices[p.index];
                if(p.surface||v.metal!=2)continue;
                float rest=sign*dot(v.p-middle,across);
                if(rest<.31f)continue;
                Vec& point=positions[p.index];
                Vec local=(point-center)*(1/scale);
                float high=dot(local,up),sideways=sign*dot(local,axis);
                float travel=rest-sideways;
                if(travel<=.009f||high<-.52f||high>.24f)continue;
                float edge=.483f-.032f*fade((high+.23f)/.17f);
                float weight=fade((rest-.31f)/.093f)*fade((travel-.009f)/.045f)*
                             fade((high+.52f)/.18f)*fade((.24f-high)/.13f);
                point+=axis*(sign*scale*weight*std::clamp(edge-sideways,0.f,.23f));
            }
        }
    }
    void clear_wrists(const Model& m){
        // A raised guard can bring the fingers through the opposite sleeve.
        // Separate the two silhouettes along their line of centres, sharing
        // the correction between arms and fading it towards each shoulder.
        auto center=[&](const auto& group){
            Vec sum{};
            for(auto i:group)sum+=positions[i];
            return sum*(1.f/group.size());
        };
        for(unsigned side=0;side<2;++side){
            auto& hand=m.palms[side];
            auto& cuff=m.cuffs[1-side];
            if(hand.empty()||cuff.empty())continue;
            Vec d=center(hand)-center(cuff);
            if(dot(d,d)>.25f*scale*scale)continue;
            Vec axis=unit(d);
            float low=1.e12f,high=-1.e12f;
            for(auto i:hand)low=std::min(low,dot(positions[i],axis));
            for(auto i:cuff)high=std::max(high,dot(positions[i],axis));
            float gap=high-low+.009f*scale;
            if(gap<=0)continue;
            Vec shift=axis*(.5f*std::min(gap,.19f*scale));
            for(auto p:m.arms[side])positions[p.index]+=shift*p.gain;
            for(auto p:m.arms[1-side])positions[p.index]+=shift*(-p.gain);
        }
    }
    std::array<Vec,2> hemShift{};
    void fit_skirt(const Model& m,bool cut,float dt){
        if(m.skirt_vertices.empty())return;
        const auto& pelvis=smoothed[m.knight?27:m.dwarf?30:m.valkyrie?18:28];
        HemContact hem(pelvis,scale);
        // The front panel needs room to turn with the thighs during
        // take-off. Keep the waistband fixed and rotate the lower rows
        // in the plane of the bend before projecting the final surface.
        const Vec waist=m.knight?m.bind_pivot[27]+Vec{0,.31f,0}:m.dwarf?m.bind_pivot[30]+Vec{0,.209f,0}:
                       m.valkyrie?m.bind_pivot[18]+Vec{0,.289f,0}:Vec{-.011f,3.143f,.009f};
        const Vec hip=transform(pelvis,waist);
        Vec rest=hem.up;
        Vec lift=unit(body[m.left_leg].a-body[m.left_leg].b+body[m.right_leg].a-body[m.right_leg].b);
        Vec turn=cross(rest,lift);
        float angle=std::min(1.32f,std::max(0.f,std::atan2(length(turn),dot(rest,lift))-.42f));
        Vec axis=unit(turn);
        const float sinAngle=std::sin(angle),cosAngle=std::cos(angle);
        auto tilt=[&](Vec d,float t){
            const bool whole=t==angle;
            return d+cross(axis,d)*(whole?sinAngle:std::sin(t))+cross(axis,cross(axis,d))*(1.f-(whole?cosAngle:std::cos(t)));
        };
        hem.up=tilt(rest,angle);
        for(auto& d:hem.axes)d=tilt(d,angle);
        hem.bind_axes();
        if(m.silk)hem.step=.119f;
        hem.center=hip-hem.up*((m.dwarf||m.knight?1.12f:m.silk?2.008f:1.353f)*scale);
        // Folded shins can present long, nearly horizontal faces to
        // the hem. Cover both adjacent slices at the cuff and instep.
        hem.sample_all(team,m.skirt_body,positions,.085f*scale,[&](unsigned i){return m.vertices[i].p.y<1.85f;});
        if(m.silk){
            // Include the collision capsules when building the support
            // envelope so a projection cannot snap behind a raised leg.
            for(unsigned joint:{2u,3u,6u,7u}){
                const auto& c=body[joint];
                for(int j=0;j<=20;++j){
                    auto q=mix(c.a,c.b,j/20.f);
                    auto d=(q-hem.center)*(1.f/scale);
                    float h=dot(d,hem.up);
                    for(int k=0;k<HemContact::levels;++k){
                        float dh=k*hem.step-h;
                        float r=c.radius/scale+.012f;
                        if(std::abs(dh)>r)continue;
                        float distance=std::sqrt(r*r-dh*dh);
                        for(int a=0;a<HemContact::directions;++a){
                            auto& extent=hem.slice[k].extent[a];
                            extent=std::max(extent,dot(d,hem.axes[a])+distance);
                        }
                    }
                }
            }
            // Spread knee and shoe contact across neighbouring rows. A
            // folded limb must not push a single stitch out on its own.
            for(int pass=0;pass<2;++pass){
                for(int j=1;j<HemContact::levels-1;++j)for(int k=0;k<HemContact::directions;++k){
                    auto& v=hem.slice[j].extent[k];
                    v=std::max(v,(hem.slice[j-1].extent[k]+hem.slice[j+1].extent[k])*.5f);
                }
            }
        }
        for_stitches(team,m.skirt_vertices.size(),[&](size_t stitch){
            const unsigned i=m.skirt_vertices[stitch];
            const auto& v=m.vertices[i];
            Vec d=v.p-waist;
            Vec radial=unit(rotate(pelvis,{d.x,0,d.z}));
            if(m.dwarf){
                // All panels share a single contact envelope. Evaluate the
                // inner surface once at this height and angle, then carry
                // the same radial displacement through the piping.
                float t=std::clamp((waist.y-v.p.y-.045f)/.59f,0.f,1.f);
                float drop=t*t*(3-2*t);
                Vec side=unit(m.legs[1].hip-m.legs[0].hip);
                Vec front=cross(side,{0,1,0});
                float u=dot(d,side)/(.533f+.15f*drop);
                float f=dot(d,front)/(.427f+.084f*drop);
                float radius=std::sqrt(u*u+f*f);
                Vec offset=rotate(pelvis,{d.x,0,d.z});
                Vec base=tilt(transform(pelvis,v.p)-hip,std::min(angle,.29f)*drop);
                Vec ray=tilt(offset,std::min(angle,.29f)*drop);
                Vec inner=hip+base+ray*(1.f/std::max(radius,.1f)-1);
                Vec test=inner;
                hem.separate(test,unit(ray),.043f,.48f*t);
                for(unsigned k:{2u,3u,6u,7u})body[k].separate(test,inner,.021f*scale);
                // Lift the whole fold over a rising instep before testing
                // individual stitches. Avoid trapping the hem under a cuff.
                float rise=0;
                for(unsigned j:{10u,11u}){
                    const auto& shoe=body[j];
                    Vec delta=test-shoe.nearest(test);
                    float height=dot(delta,rest);
                    Vec flat=delta-rest*height;
                    float amount=(shoe.radius+.07f*scale)-height;
                    float distance=dot(flat,flat)/(scale*scale);
                    rise=std::max(rise,amount*std::clamp(1.32f-distance*5.6f,0.f,1.f));
                }
                test+=rest*(std::min(rise,.32f*scale)*drop);
                positions[i]=hip+base+(test-inner);
                return;
            }
            if(m.silk){
                // Gather the long pleats over the knee as the legs fold
                // towards the torso. Keep the binding in the belt plane.
                float drop=std::clamp(3.325f-v.p.y,0.f,1.75f);
                float free=std::min(1.f,drop*2.8f);
                float gather=std::clamp((angle-.24f)*1.25f,0.f,1.f);
                Vec bind=transform(pelvis,v.p)-hip;
                Vec drift=positions[i]-hip-bind;
                Vec cloth=bind+rest*(scale*.48f*gather*drop);
                positions[i]=hip+tilt(cloth+drift*(1-.87f*gather),free*angle);
                radial=tilt(radial,angle);
                Vec offset=positions[i]-hip;
                float depth=dot(offset,hem.up);
                Vec flat=offset-hem.up*depth;
                Vec ray=unit(mix(flat,radial*(.54f*scale),.51f+.44f*gather));
                float width=std::max(.30f*scale,dot(flat,ray));
                Vec origin=hip+hem.up*depth;
                Vec envelope=origin+ray*(width-.017f*scale);
                hem.separate(envelope,ray,.045f+.045f*free,2.3f);
                positions[i]=envelope;
                return;
            }else if(angle>0){
                float ratio=std::clamp(((m.valkyrie||m.dwarf||m.knight?waist.y:3.36f)-v.p.y)*2.1f,0.f,1.f);
                Vec bind=transform(pelvis,v.p)-hip;
                Vec target=hip+tilt(bind,ratio*angle);
                positions[i]=mix(positions[i],target,std::min(m.valkyrie||m.dwarf||m.knight?.58f:1.f,angle*1.18f));
                radial=tilt(radial,angle);
            }
            if(m.valkyrie||m.dwarf||m.knight){
                // Leave the stitched waist fixed and retain the separation
                // between layers as a raised knee pushes the fabric forward.
                float free=std::clamp((waist.y-v.p.y)*3.f,0.f,1.f);
                hem.separate(positions[i],radial,.042f,.55f*free);
            }else{
                // Let the Sorceress's sash sit against the hip. Increase
                // clearance towards the hem as a knee comes through.
                float drape=std::clamp((waist.y-v.p.y)/.665f,0.f,1.f);
                positions[i]-=radial*(.027f*scale*(1-drape));
                hem.separate(positions[i],radial,.048f+.03f*drape,1.89f);
            }
        });
        // Test the actual final hem after resolving the leg contacts.
        if(!m.arms[0].empty())fit_surfaces(m);
        auto& cloth=scratch.hem;auto& limb=scratch.arm;auto& gains=scratch.gain;
        cloth.clear();
        if(!m.arms[0].empty()||!m.arms[1].empty())for(unsigned i:m.skirt_vertices)cloth.add(positions[i]);
        // Find a separating plane for each lower arm against the cloth.
        // Keep grip, rings and focus together. Fade the correction along the upper arm.
        for(unsigned side=0;side<2;++side){
            const auto& arm=m.arms[side];
            if(arm.empty())continue;
            Vec upper=(body[4*side].b-body[4*side].a)*(1.f/.76f);
            Vec outward=unit(rotate(smoothed[29],Vec{.871f,0,-.491f}))*(side?1.f:-1.f);
            Vec prev=cut?Vec{}:hemShift[side];
            float best=1.e9f;
            Vec shift{},plane{};
            limb.clear();gains.clear();
            for(auto p:arm)if(p.surface){
                const float gain=std::max(p.gain,.001f);
                if(limb.count%4==0)gains.push_back(splat(gain));
                else gains.back()[limb.count%4]=gain;
                limb.add(positions[p.index]);
            }
            auto test=[&](Vec axis){
                const float low=limb.lowest(axis,1.e12f),high=cloth.highest(axis,-1.e12f);
                if(high+.012f*scale<low){best=0;shift=plane={};return;}
                F4 most{};
                for(size_t i=0;i<gains.size();++i){
                    const F4 depth=splat(high+.012f*scale)-limb.along(i,axis);
                    most=max4(most,select4((I4)(depth>F4{}),depth/gains[i],F4{}));
                }
                const float need=std::max(std::max(most[0],most[1]),std::max(most[2],most[3]));
                // Avoid pushing the elbow straight back into the shoulder
                // when a rotating skirt crosses the arm during a tumble.
                float h=dot(upper,axis),z=h+need*.71f;
                Vec tangent=upper-axis*h;
                float reach=std::sqrt(std::max(0.f,dot(upper,upper)-z*z));
                Vec delta=axis*need+limit(unit(tangent)*reach-tangent,.30f*scale)*(1.f/.71f);
                float stretch=std::abs(length(upper+delta*.71f)-length(upper));
                float score=length(delta)+stretch*2.4f+need*.85f*(1-dot(outward,axis))
                            +length(delta-prev)*1.4f+10*std::max(0.f,length(delta)-.78f*scale);
                if(score<best){best=score;shift=delta;plane=axis;}
            };
            test(hem.up);
            if(best>0)test(outward);
            if(best>0&&length(prev)>.03f*scale)test(unit(prev));
            for(int j=0;j<HemContact::directions&&best>0;j+=2){
                test(hem.axes[j]);
                if(best>0)test(unit(hem.axes[j]+hem.up));
                if(best>0)test(unit(hem.axes[j]-hem.up));
                if(best>.4f*scale)test(unit(hem.axes[j]+hem.up*2.f));
            }
            Vec delta=shift;
            if(!cut&&dt>0){
                delta=prev+limit(delta-prev,scale*dt*10.f);
                delta+=plane*std::max(0.f,dot(shift-delta,plane));
            }
            float depth=std::min(dot(shift,plane),1.15f*scale);
            delta=plane*depth+limit(delta-plane*dot(delta,plane),.45f*scale);
            hemShift[side]=delta;
            if(dot(delta,delta)>0)for(auto p:arm)positions[p.index]+=delta*p.gain;
        }
    }
    // Heel-strike offsets are shared with fit_steps below.
    static constexpr float dwarfWalk=.045f,dwarfRun=.085f,knightWalk=.065f,knightRun=.080f;

    // The fitted left sleeves have a different resting bend from the
    // captured rigs. Work in chest space so the elbow still tracks a turn.
    float freeBend=0;
    void fit_free_arm(const Model& m,Gait::Contact ground,bool cut,float dt){
        const auto& upper=m.contacts[0];
        const auto& lower=m.contacts[1];
        auto& arm=smoothed[upper.bone];
        auto& fore=smoothed[lower.bone];
        const auto& chest=smoothed[m.knight?28:31];
        Vec span=m.contacts[4].a-upper.a;
        Vec out=unit(rotate(chest,{-span.x,0,-span.z}));
        Vec up=unit(rotate(chest,{0,1,0}));
        Vec front=cross(up,out);
        Vec a=unit(rotate(arm,upper.b-upper.a));
        Vec b=unit(rotate(fore,lower.b-lower.a));
        Vec u=a,v=b;
        bool moving=ground.cycle>=0;
        float weight=moving?ground.confidence:ground.ready+ground.guard;
        if(weight>0){
            bool run=moving&&ground.weight<.6f*ground.confidence;
            float phase=ground.cycle+(m.knight?(run?knightRun:knightWalk):(run?dwarfRun:dwarfWalk));
            float beat=moving?-std::cos(6.2831853f*phase):0;
            // The Knight shares identical running keys with shield run.
            float guard=(ground.guard>0||(m.dwarf&&ground.shield))?1.f:0.f;
            float swing=beat*(run?.54f:.32f)*(1-.47f*guard);
            float reach=m.knight?.26f:.35f;
            // Make room for the raised knee and tunic on the backswing.
            float back=m.dwarf&&moving&&!ground.shield?.5f*(1-beat):0;
            Vec upperAim=unit(out*(reach+.15f*back)-up+front*(swing-.15f+.36f*guard));
            float lift=(run?.04f:moving?-.78f:(m.knight?-.64f:-.55f))+.39f*swing+.47f*guard;
            if(m.dwarf&&!moving&&!guard){upperAim=unit(out*.295f-up-front*.175f);lift=-.94f;}
            Vec lowerAim=unit(front+up*(lift+.28f*back)-out*(.23f+.15f*guard-.42f*back));
            u=unit(mix(a,upperAim,.89f*weight));
            v=unit(mix(b,lowerAim,.91f*weight));
        }
        // Release the shoulder on raised gestures. Ease a hanging or
        // reversed forearm toward a forward bend on the way back down.
        float low=std::clamp((.40f-dot(u,up))/.76f,0.f,1.f);
        float ease=low*(1-weight);
        u=unit(u+out*(ease*std::max(0.f,.23f-dot(u,out))));
        // Bias flexion forward at the side and upward in a reach.
        // A hand passing in front of the belt needs room for the glove.
        Vec pole=front*(.88f-dot(u,up))+up*dot(u,front)-out*.27f;
        float open=std::clamp((dot(u,v)-.18f)/.74f,0.f,1.f);
        v=unit(v+pole*(ease*(.11f+.36f*open)));
        Vec reach=u*length(upper.b-upper.a)+v*length(lower.b-lower.a);
        float inside=std::clamp((-dot(reach,out)-.08f)*3.f,0.f,1.f);
        float close=std::clamp((.61f-dot(reach,front))*3.f,0.f,1.f);
        v=unit(v+front*(inside*close*.86f*ease));

        // Bound flexion speed on abrupt attack keys. Use the elbow's
        // existing plane except near extension, where it is ill-defined.
        float cosine=std::clamp(dot(u,v),-1.f,1.f);
        Vec tangent=v-u*cosine;
        if(cosine>.85f)tangent+=(pole-u*dot(pole,u))*(cosine-.85f)*2.f;
        float angle=std::acos(std::clamp(cosine,-.72f,.92f));
        float limit=10.5f*std::max(0.f,dt);
        freeBend=cut?angle:freeBend+std::clamp(angle-freeBend,-limit,limit);
        if(length(tangent)>.001f)v=u*std::cos(freeBend)+unit(tangent)*std::sin(freeBend);
        auto aim=[](Matrix& pose,Vec from,Vec to){
            Vec axis=cross(from,to);
            float sine=length(axis);
            if(sine>.00001f)Gait::turn(pose,{},unit(axis),std::atan2(sine,dot(from,to)));
        };
        aim(arm,a,u);
        aim(fore,b,v);
        // The Dwarf's broad chest can swallow the glove in a shove.
        // Swing both links together to clear the torso without straightening.
        if(m.dwarf){
            const auto& body=m.contacts[8];
            Vec root=mix(upper.a,upper.b,-.12f/.76f);
            Vec tip=(u*length(upper.b-upper.a)+v*length(lower.b-lower.a))*(1.f/.76f);
            Vec base=rotate(chest,body.a-root)*(1.f/scale);
            Vec axis=rotate(chest,body.b-body.a)*(1.f/scale);
            Vec delta=tip-base-axis*std::clamp(dot(tip-base,axis)/std::max(.0001f,dot(axis,axis)),0.f,1.f);
            float gap=body.radius+.50f-length(delta);
            if(gap>0){
                Vec to=unit(tip+(front+out*.46f)*(1.4f*gap));
                aim(arm,unit(tip),to);
                aim(fore,unit(tip),to);
                v=unit(rotate(fore,lower.b-lower.a));
            }
        }
        // Turn the palm toward the body in the relaxed poses. Project
        // the glove's local palm axis perpendicular to the forearm so
        // the correction is pure roll and cannot change wrist position.
        if(weight>0){
            auto plane=[&](Vec d){return unit(d-v*dot(d,v));};
            Vec palm=plane(rotate(fore,{1,0,0}));
            Vec inward=plane(up*.12f-out);
            float roll=std::atan2(dot(cross(palm,inward),v),dot(palm,inward));
            Gait::turn(fore,{},v,weight*roll);
        }
        // The glove and cuff share a wrist. Seat their translations
        // along with the rest of the chain in the character's arm fit.
        smoothed[8]=fore;
    }

    // The lowered glove and its cuff no longer share the arcade wrist
    // origin. Chain the fitted shoulder, elbow and wrist before skinning.
    float elbowAngle=0;
    void fit_knight_arms(const Model& m,bool cut,float dt){
        // Retain the animated swing and roll, but rebuild each link from
        // the fitted shoulder. The arcade elbow sat behind the new torso.
        auto place=[](Matrix& t,Vec rest,Vec goal){
            Vec shift=goal-rotate(t,rest);
            t[9]=shift.x;t[10]=shift.y;t[11]=shift.z;
        };
        auto swing=[](Matrix& t,Vec source,Vec target){
            Vec axis=cross(source,target);
            float divisor=1+dot(source,target);
            if(divisor<.001f)return;
            for(int j=0;j<9;j+=3){
                Vec v{t[j],t[j+1],t[j+2]};
                v+=cross(axis,v)+cross(axis,cross(axis,v))*(1/divisor);
                t[j]=v.x;t[j+1]=v.y;t[j+2]=v.z;
            }
        };
        for(unsigned i:{0u,4u}){
            auto upper=m.contacts[i],lower=m.contacts[i+1];
            unsigned hand=i?25:8;
            auto& arm=smoothed[upper.bone];
            auto& forearm=smoothed[lower.bone];
            Vec shoulder=mix(upper.a,upper.b,-.12f/.76f);
            Vec elbow=mix(lower.a,lower.b,-.12f/.76f);
            Vec wrist=mix(lower.a,lower.b,.88f/.76f);
            Vec root=transform(smoothed[28],shoulder);
            if(i){
                Vec u=elbow-shoulder,v=wrist-elbow;
                Vec oldU=m.bind_pivot[23]-m.bind_pivot[21];
                Vec oldV=m.bind_pivot[25]-m.bind_pivot[23];
                Vec a=unit(rotate(arm,u)),b=unit(rotate(forearm,v));
                Vec d=unit(rotate(arm,oldU)),e=unit(rotate(forearm,oldV));
                Vec restU=unit(rotate(smoothed[28],oldU));
                Vec restV=unit(rotate(smoothed[28],oldV));
                float reach=std::clamp((length(d-restU)+length(e-restV))*.55f,0.f,1.f);

                Vec side=unit(rotate(smoothed[28],{.841f,0,-.541f}));
                Vec goal=unit(mix(a,d,reach*.76f));
                goal=unit(goal+side*std::max(0.f,.075f-dot(goal,side)));
                Vec aim=unit(mix(b,e,reach*.83f));
                // Keep a little flex at full extension and avoid folding
                // the forearm through the biceps on short attack keys.
                float cosine=dot(goal,aim);
                Vec tangent=aim-goal*cosine;
                if(length(tangent)<.001f)tangent=cross(goal,std::abs(goal.y)<.9f?Vec{0,1,0}:Vec{1,0,0});
                float angle=std::acos(std::clamp(cosine,-.805f,.977f));
                // Bound angular speed through abrupt combo keys. A cut
                // starts at the recorded angle and a paused pose stays put.
                float change=14.f*std::max(0.f,dt);
                elbowAngle=cut?angle:elbowAngle+std::clamp(angle-elbowAngle,-change,change);
                float bend=std::cos(elbowAngle);
                aim=goal*bend+unit(tangent)*std::sqrt(1-bend*bend);
                swing(arm,a,goal);
                swing(forearm,b,aim);
                swing(smoothed[hand],b,aim);
                swing(smoothed[30],b,aim);
                // Rotate the chain about the shoulder to keep the grip
                // and its rigid attachment outside the turning helmet.
                Vec head=transform(smoothed[6],{.145f,5.215f,.14f});
                Vec toward=unit(head-root);
                Vec tip=rotate(arm,u)+rotate(forearm,v);
                // At full reach the ornament can swing back beside the
                // shoulder. Clear that short lever at the wrist first,
                // keeping the glove and attachment on the same arc.
                auto clear_wrist=[&](Vec offset,float margin){
                    float reach=length(offset);
                    // Ease the clearance down when the wrist folds back.
                    // A hard cutoff lets a single deep bend bypass the pad.
                    float gap=std::min(margin*scale,reach-.20f*scale);
                    if(gap<=0)return false;
                    Vec axis=unit(offset),nearest{};
                    float limit=gap+.02f*scale;
                    for(unsigned index:m.held){
                        Vec p=rotate(smoothed[30],m.vertices[index].p-wrist);
                        float test=length(p-offset);
                        if(test<gap){nearest=p;gap=test;}
                    }
                    float r=length(nearest);
                    if(r<.001f*scale)return false;
                    float cosine=std::clamp((reach*reach+r*r-limit*limit)/(2*reach*r),-1.f,1.f);
                    Vec away=nearest-axis*dot(nearest,axis);
                    if(length(away)<.001f*scale)away=side-axis*dot(side,axis);
                    Vec target=axis*cosine+unit(away)*std::sqrt(1-cosine*cosine);
                    for(int j:{25,30})swing(smoothed[j],unit(nearest),target);
                    return true;
                };
                Vec toElbow=rotate(forearm,v)*(-1.f);
                for(int pass=0;pass<5;++pass){
                    bool moved=clear_wrist(toElbow,.325f);
                    moved|=clear_wrist(mix(toElbow,tip*(-1.f),.5f),.405f);
                    moved|=clear_wrist(tip*(-1.f),.52f);
                    if(!clear_wrist(head-root-tip,.72f)&&!moved)break;
                }
                float clearance=.72f*scale;
                for(int pass=0;pass<6;++pass){
                    Vec nearest=tip;
                    float gap=length(root+tip-head)-clearance;
                    if(length(root+tip-head)<2.5f*scale){
                        for(unsigned index:m.held){
                            Vec p=tip+rotate(smoothed[30],m.vertices[index].p-wrist);
                            float test=length(root+p-head)-.68f*scale;
                            if(test<gap){nearest=p;gap=test;}
                        }
                    }
                    if(gap>=0)break;
                    Vec away=unit(nearest-toward*dot(toward,nearest));
                    Vec from=unit(nearest),to=unit(nearest-away*(gap*1.35f));
                    for(int j:{21,23,25,30})swing(smoothed[j],from,to);
                    tip=rotate(arm,u)+rotate(forearm,v);
                }
            }
            place(arm,shoulder,root);
            place(forearm,elbow,transform(arm,elbow));
            Vec target=transform(forearm,wrist);
            place(smoothed[hand],wrist,target);
            if(i)place(smoothed[30],wrist,target);
        }
    }

    // The Archer and Sorceress carry their free left arm near the waist.
    // The Jester keeps his signature raised right arm, even with a fist.
    void relax_left_arm(const Model& m,Gait::Contact ground,Vec shoulder,Vec elbow,Vec wrist){
        bool moving=ground.weight>0;
        float gain=moving?ground.confidence:ground.ready+ground.guard;
        if(gain<=0)return;
        auto& bones=m.gait.bones;
        Vec up{0,1,0},front=cross(ground.across,up),out=ground.across*(-1.f);
        // The forward foot draws the opposite arm forward. Keep some of
        // the original shoulder action and bend more deeply at a run.
        float run=moving&&ground.weight<.6f*gain?1.f:0.f;
        auto foot=[&](int i){return transform(smoothed[bones[i]],m.bind_pivot[bones[i]]);};
        float phase=moving?std::tanh(dot(foot(8)-foot(7),front)/scale):0;
        float swing=phase*(.32f+.22f*run);
        float guard=ground.guard;
        // Keep the free fist outside the fitted corset on the forward
        // half of a running stride. The wrist still follows the forearm.
        float room=m.gait.role==6&&moving?.19f*run:0.f;
        Vec arm=unit(out*(.24f+room)-up+front*(swing-.13f+.34f*guard));
        Vec fore=unit(front*(.74f+.28f*run+.36f*swing)-up*(.75f-.59f*run-.89f*guard-.43f*swing)
                      -out*(.12f+.27f*guard-room));
        unsigned i=m.armStart;
        auto aim=[&](unsigned joint,Vec rest,Vec target){
            auto& pose=smoothed[joint];
            Vec direction=unit(rotate(pose,rest));
            Vec axis=cross(direction,target);
            if(length(axis)<.0001f)return;
            float angle=std::atan2(length(axis),dot(direction,target));
            Gait::turn(pose,{},unit(axis),gain*.79f*angle);
        };
        aim(m.contacts[i].bone,elbow-shoulder,arm);
        aim(m.contacts[i+1].bone,wrist-elbow,fore);
    }
    // The closed left hand follows the sleeve, so reach to the centre of
    // the knuckles rather than the wrist. Keep the elbow outside the ribs
    // and a little behind the hip, even when the torso turns in READY.
    void rest_on_hip(const Model& m,float ready,Vec shoulder,Vec elbow){
        if(ready<=0||m.palms[0].empty())return;
        auto& upper=smoothed[m.contacts[0].bone];
        auto& lower=smoothed[m.contacts[1].bone];
        const auto& hip=smoothed[28];
        Vec palm{};
        for(unsigned i:m.palms[0])palm+=m.vertices[i].p;
        palm=palm*(1.f/m.palms[0].size());
        Vec root=transform(upper,shoulder);
        Vec goal=mix(transform(lower,palm),transform(hip,{-.359f,3.465f,.36f}),ready);
        Vec line=goal-root;
        float a=length(rotate(upper,elbow-shoulder)),b=length(rotate(lower,palm-elbow));
        if(std::min({a,b,length(line)})<.001f*scale)return;
        float d=std::clamp(length(line),std::abs(a-b)+.0001f*scale,a+b-.0001f*scale);
        Vec axis=unit(line);
        Vec pole=mix(transform(upper,elbow)-root,rotate(hip,{-.89f,0,.20f}),ready);
        float along=(a*a+d*d-b*b)/(2*d);
        Vec bend=root+axis*along+unit(pole-axis*dot(pole,axis))*std::sqrt(std::max(0.f,a*a-along*along));
        JointMotion::aim(upper,shoulder,elbow,root,bend);
        JointMotion::aim(lower,elbow,palm,bend,root+axis*d);
    }
    void seat_arms(const Model& m,Gait::Contact ground){
        auto seat=[&](unsigned bone,Vec rest,Vec target){
            auto& t=smoothed[bone];
            Vec shift=target-transform(t,rest);
            t[9]+=shift.x;t[10]+=shift.y;t[11]+=shift.z;
            return shift;
        };
        for(unsigned side=0;side<2;++side){
            unsigned i=m.armStart+side*m.armStride;
            auto& upper=m.contacts[i];
            auto& lower=m.contacts[i+1];
            Vec shoulder=mix(upper.a,upper.b,-.12f/.76f);
            Vec elbow=mix(lower.a,lower.b,-.12f/.76f);
            Vec wrist=mix(lower.a,lower.b,.88f/.76f);
            if(side==0&&m.fist[side])relax_left_arm(m,ground,shoulder,elbow,wrist);
            Vec socket=shoulder;
            // Let the pauldrons settle in the resting stance. The elbow,
            // hand and held item follow the same shoulder displacement.
            if(m.valkyrie)socket.y-=.040f*std::max(ground.ready,ground.guard);
            seat(upper.bone,shoulder,transform(smoothed[m.torso],socket));
            seat(lower.bone,elbow,transform(smoothed[upper.bone],elbow));
            if(!side&&m.silk&&m.fist[0])rest_on_hip(m,ground.ready,shoulder,elbow);
            Vec shift=seat(m.hands[side],wrist,transform(smoothed[lower.bone],wrist+m.handAdvance[side]));
            if(side&&m.item<joints){
                auto& t=smoothed[m.item];
                t[9]+=shift.x;t[10]+=shift.y;t[11]+=shift.z;
            }
        }
        if(m.jester||!m.bells.empty())settle_motley(m);
    }

    // Correct each collision at the bell's centre before the final surface
    // pass. Spread the correction back into the cone, including its piping.
    void fit_bells(const Model& m){
        for(const auto& bell:m.bells){
            const auto& first=m.vertices[bell.start];
            const auto& head=smoothed[first.bone];
            Vec rest=transform(head,bell.centre);
            Vec original=rest+positions[bell.start]-transform(head,first.p);
            Vec centre=original;
            Vec outward=unit(rest-transform(head,m.bind_pivot[first.bone]));
            clear_surface(centre,rest,outward,body,0,9,(bell.radius+.014f)*scale);
            Vec push=centre-original;
            if(dot(push,push)<1.e-12f)continue;
            for(unsigned i=bell.cone;i<bell.start;++i){
                const auto& v=m.vertices[i];
                if(!v.weight[0])continue;
                float t=std::clamp((.64f-length(v.p-bell.centre))/.54f,0.f,1.f);
                positions[i]+=push*(t*t*(3-2*t));
            }
            for(unsigned i=bell.start;i<bell.end;++i)positions[i]+=push;
        }
    }

    void fit_leg_fur(const Model& m){
        // Moving each edge independently against the other leg can
        // stretch one ribbon across the entire stride. Keep its taper
        // and carry one bounded guide displacement along the strand.
        for(auto tuft:m.legFur){
            unsigned first=tuft.first,tip=first+2*tuft.rows-2;
            auto& bone=smoothed[m.vertices[first].bone];
            auto bind=[&](unsigned i){return transform(bone,m.vertices[i].p);};
            Vec shift=positions[tuft.skin]-bind(tuft.skin);
            Vec sway=(positions[tip]-bind(tip)+positions[tip+1]-bind(tip+1))*.5f;
            sway=limit(sway,.22f*length(bind(tip)-bind(first)));
            for(unsigned row=0;row<tuft.rows;++row){
                unsigned i=first+2*row;
                Vec offset=shift+sway*(float(row)/(tuft.rows-1));
                positions[i]=bind(i)+offset;
                positions[i+1]=bind(i+1)+offset;
            }
        }
    }
    void fit_surfaces(const Model& m){
        // First find the batches that touch a limb, in order: each keeps the capsule order the previous ones left.
        // A vertex belongs to one batch, so the contacts of the batches are then independent.
        auto& touches=scratch.touches;
        touches.clear();
        {
            unsigned bone=joints;
            std::array<uint8_t,32> order{};
            ClearTest<32> limbs;
            int full=0;
            for(const auto& batch:m.surfaces){
                if(bone!=batch.bone){
                    bone=batch.bone;
                    full=0;limbs.count=0;
                    for(size_t k=0;k<m.contacts.size();++k)
                        if(m.contacts[k].bone!=bone){order[full++]=uint8_t(k);limbs.add(body[k]);}
                }
                const Vec center=positions[batch.vertex[batch.count/2]];
                const F4 cx=splat(center.x),cy=splat(center.y),cz=splat(center.z);
                F4 most{};
                for(unsigned j=0;j<batch.count;j+=4){
                    const Vec* p[4];
                    for(unsigned k=0;k<4;++k)p[k]=&positions[batch.vertex[std::min(j+k,batch.count-1)]];
                    const F4 x=F4{p[0]->x,p[1]->x,p[2]->x,p[3]->x}-cx,y=F4{p[0]->y,p[1]->y,p[2]->y,p[3]->y}-cy,
                             z=F4{p[0]->z,p[1]->z,p[2]->z,p[3]->z}-cz;
                    most=max4(most,x*x+y*y+z*z);
                }
                const float extent=std::max(std::max(most[0],most[1]),std::max(most[2],most[3]));
                const float padding=std::sqrt(extent)+.012f*scale;
                if(limbs.outside(center,padding,1.0001f))continue;
                int count=0;
                for(int k=0;k<full;++k){
                    const auto& c=body[order[k]];
                    Vec d=center-c.nearest(center);
                    float radius=c.radius+padding;
                    if(dot(d,d)<=radius*radius){
                        if(k!=count)std::swap(order[k],order[count]);
                        ++count;
                    }
                }
                if(count)touches.push_back({&batch,count,full,order});
            }
        }
        for_groups(team,touches.size(),8,[&](size_t touch){
            const auto& batch=*touches[touch].batch;
            const int count=touches[touch].count,full=touches[touch].full;
            const unsigned bone=batch.bone;
            std::array<Capsule,32> nearby;
            for(int k=0;k<full;++k)nearby[k]=body[touches[touch].order[k]];
            // A point clear of the nearby capsules is left exactly where it
            // is by every step below except the bodice drape (and the
            // dwarf retry, which cannot fire for an unmoved point).
            const ClearTest<32> batchClear(nearby,0,count);
            const bool bodice=m.gait.role==6&&bone==m.torso;
            const bool still=!(m.dwarf&&bone==30&&0.f>.15f*scale);
            for(unsigned j=0;j<batch.count;++j){
                unsigned i=batch.vertex[j];
                if(m.dwarf&&m.fibres.covered[i])continue;
                Vec& p=positions[i];
                auto& v=m.vertices[i];
                if(still&&!(bodice&&m.anchors[v.guide[0]].kind==1)&&batchClear.clear(p,.009f*scale))continue;
                Vec rest=transform(smoothed[v.bone],v.p);
                Vec before=p;
                clear_surface(p,rest,normals[i],nearby,0,count,.009f*scale);
                // A projected fold can enter a neighbour outside the
                // original batch bounds during a deep crouch.
                if(full!=count&&dot(p-before,p-before)>0)
                    clear_surface(p,rest,normals[i],nearby,0,full,.009f*scale);
                if(m.gait.role==6&&bone==m.torso&&m.anchors[v.guide[0]].kind==1){
                    // Follow the curve of the left ribcage. When a limb
                    // presses on the drape, slide along the bias instead
                    // of letting the projection bury it in the lining.
                    auto exit_capsule=[](Vec& point,const Capsule& cap,float r,Vec dir){
                        float lo=0,hi=2*r+length(cap.b-cap.a);
                        for(int n=0;n<10;++n){
                            float mid=(lo+hi)*.5f;
                            Vec q=point+dir*mid,gap=q-cap.nearest(q);
                            if(dot(gap,gap)<r*r)lo=mid;else hi=mid;
                        }
                        point+=dir*hi;
                    };
                    auto& chest=smoothed[bone];
                    float drop=std::clamp((4.34f-v.p.y)/.35f,0.f,1.f);
                    Vec facing{.491f,0,.871f},across{.871f,0,-.491f};
                    Vec front=unit(rotate(chest,facing-across*(.57f*drop)-Vec{0,.38f*drop,0}));
                    for(int iter=0;iter<=full;++iter){
                        float depth=dot(rest-p,front);
                        if(depth<=.008f*scale)break;
                        p+=front*(depth-.007f*scale);
                        for(int k=0;k<full;++k){
                            auto& cap=nearby[k];
                            Vec d=p-cap.nearest(p);
                            float r=cap.radius+.006f*scale;
                            if(dot(d,d)>=r*r)continue;
                            auto tangent=d-front*dot(d,front);
                            Vec dir=length(tangent)>.001f*scale?unit(tangent):unit(rotate(chest,across));
                            exit_capsule(p,cap,r,dir);
                        }
                        clear_surface(p,rest,front,nearby,0,full,.001f*scale);
                    }
                    // In a deep fold two capsules can trap a pleat. Avoid
                    // sending it to the far end of either limb. Select a
                    // short exit on the visible side of the bodice.
                    if(length(p-rest)>.22f*scale){
                        Vec outward=unit(rotate(chest,facing));
                        Vec side=unit(rotate(chest,across));
                        Vec up=unit(rotate(chest,{0,1,0}));
                        float best=std::numeric_limits<float>::max();
                        for(Vec step:{Vec{},side,side*(-1),up,up*(-1)}){
                            Vec dir=unit(outward+step);
                            Vec at=rest;
                            for(int k=0;k<=full;++k){
                                bool done=true;
                                for(int l=0;l<full;++l){
                                    auto& cap=nearby[l];
                                    Vec dist=at-cap.nearest(at);
                                    float r=cap.radius+.005f*scale;
                                    if(dot(dist,dist)>=r*r)continue;
                                    exit_capsule(at,cap,r,dir);
                                    done=false;
                                }
                                if(done)break;
                            }
                            float cost=length(at-before)+.35f*length(at-rest);
                            if(cost<best){best=cost;p=at;}
                        }
                    }
                }
                if(m.dwarf&&bone==30&&length(p-before)>.15f*scale){
                    // A fold pinned between two limbs can escape along
                    // its normal through the far side of the other leg.
                    // Take the shortest clear path in pelvis space.
                    for(int k=0;k<3;++k)for(float sign:{1.f,-1.f}){
                        Vec axis=unit(rotate(smoothed[30],{k==0?sign:0,k==1?sign:0,k==2?sign:0}));
                        Vec trial=before+axis*(.08f*scale);
                        clear_surface(trial,rest,axis,nearby,0,full,.009f*scale);
                        if(length(trial-before)<length(p-before))p=trial;
                    }
                }
            }
        });
    }

#include "hero_dwarf.inl"
    void fit_dwarf_arms(const Model& m){
        auto end=[](const Contact& c,float t){return mix(c.a,c.b,(t-.12f)/.76f);};
        auto seat=[](Matrix& joint,Vec pivot,Vec goal){
            Vec delta=goal-transform(joint,pivot);
            joint[9]+=delta.x;joint[10]+=delta.y;joint[11]+=delta.z;
        };
        for(unsigned i:{0u,4u}){
            const auto& upper=m.contacts[i];
            const auto& lower=m.contacts[i+1];
            Vec shoulder=end(upper,0),elbow=end(lower,0),wrist=end(lower,1);
            auto& arm=smoothed[upper.bone];
            auto& forearm=smoothed[lower.bone];
            seat(arm,shoulder,transform(smoothed[31],shoulder));
            seat(forearm,elbow,transform(arm,elbow));
            if(i==0)seat(smoothed[8],wrist,transform(forearm,wrist));
            else{
                // Preserve the raised hand's attachment by translating the
                // entire held assembly with the wrist, never the hand alone.
                Vec target=transform(forearm,wrist);
                Vec delta=target-transform(smoothed[27],wrist);
                for(int bone:{27,33}){
                    auto& t=smoothed[bone];
                    t[9]+=delta.x;t[10]+=delta.y;t[11]+=delta.z;
                }
            }
            clear_dwarf_face(m,i/4,transform(arm,shoulder));
        }
    }

    void fit_mantle_layers(const Model& m){
        // Guides are spaced farther apart than the rendered fibres. Clear
        // the interpolated surface too, including the braid and hem trim.
        std::array<Capsule,13> obstacles;
        std::copy_n(body.begin(),9,obstacles.begin());
        std::copy_n(body.begin()+10,4,obstacles.begin()+9);
        const unsigned pelvis=m.knight?27:30;
        Vec front=unit(rotate(smoothed[m.knight?28:31],{.578f,0,.816f}));
        Vec back=unit(rotate(smoothed[pelvis],m.knight?Vec{-.315f,0,-.949f}:Vec{-.474f,0,-.881f}));
        // Carry a lifted heel under a whole fold. A nearest-point projection
        // alone lets adjacent triangles escape on opposite sides of a boot.
        Vec hip=transform(smoothed[pelvis],m.bind_pivot[pelvis]);
        Vec up=unit(rotate(smoothed[pelvis],{0,1,0}));
        // Use the lower boot as a moving support plane only while upright.
        // Limit the height in flight so the cloak can hang below bent legs.
        float floor=hip.y-1.18f*scale;
        for(unsigned i:m.soles)floor=std::min(floor,positions[i].y);
        float standing=std::clamp((up.y-.35f)*2.f,0.f,1.f);
        struct ContactPoints {F4 x,y,z,radius;};
        std::array<ContactPoints,4> hem{};
        int count=0;
        for(int j:{3,7,9,10}){
            const auto& c=obstacles[j];
            for(int step=0;step<4;++step){
                const Vec q=mix(c.a,c.b,step/3.f);
                hem[count].x[step]=q.x;hem[count].y[step]=q.y;hem[count].z[step]=q.z;
            }
            hem[count++].radius=splat(c.radius+.068f*scale);
        }
        Vec trail=unit({back.x,0,back.z});
        const ClearTest<13> clearance(obstacles,0,int(obstacles.size()));
        for_stitches(team,m.cape.size(),[&](size_t stitch){
            Vec& p=positions[m.cape[stitch]];
            F4 most{};
            for(const auto& sample:hem){
                const F4 dx=splat(p.x)-sample.x,dy=splat(p.y)-sample.y,dz=splat(p.z)-sample.z;
                const F4 height=dx*splat(back.x)+dy*splat(back.y)+dz*splat(back.z);
                const I4 close=(I4)(height<sample.radius);
                if(!any4(close))continue;
                // Feather further along the vertical grain than
                // across it so neighbouring rows move together.
                const F4 grain=splat(.51f)*(dx*splat(up.x)+dy*splat(up.y)+dz*splat(up.z));
                const F4 x=dx-splat(back.x)*height-splat(up.x)*grain,y=dy-splat(back.y)*height-splat(up.y)*grain,
                         z=dz-splat(back.z)*height-splat(up.z)*grain;
                const F4 falloff=clamp4(splat(1.25f)-(x*x+y*y+z*z)/splat(.33f*scale*scale),0.f,1.f);
                most=max4(most,select4(close,(sample.radius-height)*falloff*falloff*(splat(3.f)-splat(2.f)*falloff),F4{}));
            }
            const float lift=std::max(std::max(most[0],most[1]),std::max(most[2],most[3]));
            float gain=std::clamp((.74f-dot(p-hip,up)/scale)*1.62f,0.f,1.f);
            p+=back*(lift*gain);
            float rise=std::max(0.f,floor+.046f*scale-p.y)*standing;

            p+=trail*(rise*.52f);
            p.y+=rise;
            if(!clearance.clear(p,.016f*scale))
                clear_surface(p,p,back,obstacles,0,int(obstacles.size()),.016f*scale);
        });
        if(m.dwarf)m.fibres.fit(*this,m,obstacles,front);
        // Reject entire sections of a lock when their bounding sphere
        // misses every collider. The ribbon still gets per-vertex clearance.
        for(size_t first=0;first<m.beard.size();first+=16){
            size_t end=std::min(first+16,m.beard.size());
            Vec middle=positions[m.beard[(first+end)/2]];
            float extent=0;
            for(size_t j=first;j<end;++j){
                Vec d=positions[m.beard[j]]-middle;
                extent=std::max(extent,dot(d,d));
            }
            float padding=std::sqrt(extent)+.016f*scale;
            bool overlap=false;
            for(const auto& c:obstacles){
                Vec d=middle-c.nearest(middle);
                float r=c.radius+padding;
                if(dot(d,d)<r*r){overlap=true;break;}
            }

            if(!overlap)continue;
            for(size_t j=first;j<end;++j){
                if(m.dwarf&&m.fibres.covered[m.beard[j]])continue;
                Vec& p=positions[m.beard[j]];
                if(!clearance.clear(p,.016f*scale))
                    clear_surface(p,p,front,obstacles,0,int(obstacles.size()),.016f*scale);
            }
        }
    }

    // The short-robed Wizard has wider fitted leg joints than the
    // captured skeleton. Keep each child on its parent's fitted pivot
    // through crouches and turns, retaining the original joint rotations.
    void seat_wizard_legs(const Model& m){
        auto seat=[&](unsigned parent,unsigned child,Vec pivot){
            auto& mat=smoothed[child];
            Vec d=transform(smoothed[parent],pivot)-rotate(mat,pivot);
            mat[9]=d.x;mat[10]=d.y;mat[11]=d.z;
        };
        for(unsigned side=0;side<2;++side){
            const auto& thigh=m.contacts[3+side*4];
            const auto& shin=m.contacts[4+side*4];
            if(thigh.bone!=(side?23u:16u)||shin.bone!=thigh.bone+1)continue;
            seat(20,thigh.bone,mix(thigh.a,thigh.b,-.12f/.76f));
            seat(thigh.bone,shin.bone,mix(shin.a,shin.b,-.12f/.76f));
            seat(shin.bone,side?21:14,mix(shin.a,shin.b,.88f/.76f));
        }
    }

    // Carry a fitted resting stance into a stride.
    // Use the recorded knee and ankle targets, preserving foot roll even
    // when the toes point down. The feet rotate together in idle even when
    // the pelvis sways. Relative rotation also cancels camera movement.
    void fit_stride(const Model& m){
        const auto& pelvis=smoothed[m.knight?27:m.dwarf?30:18];
        float difference=0;
        for(int k=0;k<9;++k){
            float delta=smoothed[m.knight||m.dwarf?9:12][k]-smoothed[m.knight?26:m.dwarf?28:19][k];
            difference+=delta*delta;
        }
        // Chord length of the relative rotation. Ease in from 7 to 37 degrees.
        float chord=std::sqrt(.5f*difference)/scale;
        float t=std::clamp((chord-.12f)/.52f,0.f,1.f);
        if(t<=0&&!m.dwarf)return;
        t=t*t*(3-2*t);
        for(int i=0;i<2;++i){
            const auto& leg=m.legs[i];
            int thigh=i?21:14,shin=i?22:15,foot=i?19:12;
            if(m.dwarf||m.knight){thigh=m.contacts[2+i*4].bone;shin=m.contacts[3+i*4].bone;foot=i?(m.knight?26:28):9;}
            auto target=[&](int joint,Vec p){
                return transform(smoothed[joint],mix(p,m.bind_pivot[joint],t));
            };
            Vec hip=transform(pelvis,leg.hip);
            Vec knee=target(shin,leg.knee),ankle=target(foot,leg.ankle);
            // Both feet share the same sole height. The asymmetric ankle
            // heights in the bind pose include the idle weight shift.
            ankle+=rotate(pelvis,{0,(leg.ankle.y-(m.knight?.30f:m.dwarf?.235f:.27f))*t,0});
            auto place=[](Matrix& mat,Vec p,Vec goal){
                Vec d=goal-rotate(mat,p);
                mat[9]=d.x;mat[10]=d.y;mat[11]=d.z;
            };
            auto link=[&](Matrix& mat,Vec a,Vec b,Vec first,Vec last){
                Vec from=unit(rotate(mat,b-a)),to=unit(last-first);
                Vec axis=cross(from,to);
                float divisor=1+dot(from,to);
                if(divisor>.001f)for(int k=0;k<9;k+=3){
                    Vec v{mat[k],mat[k+1],mat[k+2]};
                    v+=cross(axis,v)+cross(axis,cross(axis,v))*(1/divisor);
                    mat[k]=v.x;mat[k+1]=v.y;mat[k+2]=v.z;
                }
                place(mat,a,first);
            };
            if(m.dwarf)dwarf_leg(m,i,hip,knee,ankle);
            link(smoothed[thigh],leg.hip,leg.knee,hip,knee);
            link(smoothed[shin],leg.knee,leg.ankle,knee,ankle);
            Matrix& boot=smoothed[foot];
            const auto& inv=m.inverse[foot];
            Vec side=unit({inv[0],0,inv[6]});
            float yaw=t*std::atan2(cross(leg.across,side).y,dot(leg.across,side));
            float cs=std::cos(yaw),sn=std::sin(yaw);
            for(int k=0;k<3;++k){
                float x=boot[k],z=boot[k+6];
                boot[k]=cs*x-sn*z;boot[k+6]=sn*x+cs*z;
            }
            place(boot,leg.ankle,ankle);
        }
    }

    // Fit the legs to a continuous step in player space. The original
    // key timing still determines which foot leads, including at loop joins.
    float fit_steps(const Model& m,Gait::Contact contact,const Rig& recorded){
        if(contact.cycle<0||contact.confidence<=0||length(contact.across)<.99f||m.gait.soles.empty())return 0;
        // Phase is measured from the left heel strike of each captured
        // cycle. The Wizard and Sorceress swap lead legs on shield runs.
        // The two sole axes are measured on the fitted boots in bind space.
        struct Style {
            float walk,run,shield;
            float sole,toe,heel;          // Distances from the ankle in model units
            float width,stride,lift,roll; // Multipliers for the shared step curve
            Vec forward[2];
        };
        static constexpr Style styles[]={
            {},                                                                                               // Warrior uses a separate rig
            { .00f,.075f,.075f, .198f,.51f,-.19f,1.06f,1.04f,1.03f,1.f, {{.405f,0,.914f},{.553f,0,.833f}}},   // Valkyrie
            { .50f,.535f,.035f, .308f,.59f,-.22f,1.12f,.89f,.78f,.88f, {{-.185f,0,.983f},{.004f,0,1.f}}},     // Wizard
            {.105f,.095f,.095f, .326f,.51f,-.19f,1.f,1.f,1.f,1.f, {{.358f,0,.934f},{.511f,0,.860f}}},         // Archer
            {dwarfWalk,dwarfRun,dwarfRun, .266f,.56f,-.24f,1.99f,.96f,.84f,.63f, {{.348f,0,.938f},{.591f,0,.807f}}},    // Dwarf
            {knightWalk,knightRun,knightRun, .297f,.51f,-.19f,1.23f,1.f,.95f,.96f, {{.258f,0,.966f},{.416f,0,.909f}}},     // Knight
            { .00f,.625f,.075f, .341f,.56f,-.09f,.79f,.98f,.97f,.95f, {{.345f,0,.939f},{.408f,0,.913f}}},     // Sorceress
            {.005f,.045f,.045f, .326f,.51f,-.19f,1.f,1.f,1.f,1.f, {{.443f,0,.897f},{.946f,0,.323f}}}          // Jester
        };
        unsigned role=m.gait.role;
        if(!role||role>=std::size(styles)||m.right_leg+1>=m.contacts.size()||m.armStride!=4)return 0;
        if((role==1&&!m.valkyrie)||(role==4&&!m.dwarf)||(role==5&&!m.knight)||(role==7&&!m.jester))return 0;
        if((role==2||role==3||role==6)&&m.torso==joints)return 0;
        const auto& style=styles[role];
        auto& bones=m.gait.bones;
        unsigned start[]={m.left_leg,m.right_leg};
        for(int i=0;i<2;++i)
            if(m.contacts[start[i]].bone!=bones[3+i]||m.contacts[start[i]+1].bone!=bones[5+i])return 0;
        const bool run=contact.weight<.6f*contact.confidence;
        const Vec up{0,1,0},across=contact.across,front=cross(across,up);
        float blend=contact.confidence;
        auto aim=[&](Matrix& pose,Vec from,Vec to){
            from=unit(from);to=unit(to);
            Vec axis=cross(from,to);
            float sine=length(axis);
            if(sine>.00001f)Gait::turn(pose,{},unit(axis),blend*std::atan2(sine,dot(from,to)));
        };
        auto seat=[&](Matrix& pose,Vec local,Vec goal,Vec old){
            Vec delta=mix(old,goal,blend)-rotate(pose,local);
            pose[9]=delta.x;pose[10]=delta.y;pose[11]=delta.z;
        };
        struct Leg {
            Vec hip,knee,ankle,root,target,oldFoot;
            float thigh,shin;
        };
        Leg leg[2];
        Vec center{};
        float lengthSum=0;
        for(int i=0;i<2;++i){
            const auto& a=m.contacts[start[i]];
            const auto& b=m.contacts[start[i]+1];
            auto& l=leg[i];
            l.hip=mix(a.a,a.b,-.12f/.76f);
            l.knee=mix(b.a,b.b,-.12f/.76f);
            l.ankle=mix(b.a,b.b,.88f/.76f);
            l.thigh=length(l.knee-l.hip)*scale;
            l.shin=length(l.ankle-l.knee)*scale;
            l.root=transform(smoothed[bones[0]],l.hip);
            center+=l.root*.5f;
            lengthSum+=.5f*(l.thigh+l.shin);
        }
        if(m.valkyrie||role==3||role==4||role==5||role==6){
            // Carry the captured leg directions onto the fitted segments.
            // This lets the trailing knee swing behind the hip at toe-off.
            float low=std::numeric_limits<float>::max(),support=low;
            for(int i=0;i<2;++i){
                const auto& l=leg[i];
                auto pivot=[&](int index){
                    unsigned j=bones[index+i];
                    return transform(recorded[j],m.bind_pivot[j]);
                };
                Vec a=pivot(3),b=pivot(5),c=pivot(7);
                auto sagittal=[&](Vec v){return unit(front*dot(v,front)+up*v.y);};
                auto& thigh=smoothed[bones[3+i]];
                auto& shin=smoothed[bones[5+i]];
                auto& boot=smoothed[bones[7+i]];
                Vec oldHip=transform(thigh,l.hip),oldKnee=transform(shin,l.knee);
                Vec oldFoot=transform(boot,l.ankle);
                float sign=i?1.f:-1.f;
                Vec lateral=across*(sign*(m.dwarf?.085f:.045f));
                Vec upper=sagittal(b-a),lower=sagittal(c-b);
                // Soften fully extended keys without changing the thigh
                // angle or letting a knee pop backwards on heel strike.
                float bend=std::atan2(dot(cross(upper,lower),across),dot(upper,lower));
                float extra=.5f*(.14f-bend+std::hypot(.14f-bend,.05f));
                lower=lower*std::cos(extra)+cross(across,lower)*std::sin(extra);
                aim(thigh,rotate(thigh,l.knee-l.hip),upper+lateral);
                seat(thigh,l.hip,l.root,oldHip);
                aim(shin,rotate(shin,l.ankle-l.knee),lower-lateral);
                seat(shin,l.knee,transform(thigh,l.knee),oldKnee);

                // Sample the boot's original local forward axis before
                // retargeting. Flatten small pitch changes in mid-stance
                // but let the toe point down fully during recovery.
                unsigned foot=bones[7+i];
                const auto& inv=m.inverse[foot];
                Vec toe=rotate(recorded[foot],{inv[2],inv[5],inv[8]});
                float pitch=std::atan2(-toe.y,dot(toe,front));
                pitch-=.14f*std::tanh(pitch/.17f);
                Vec heading=unit(front+across*(sign*.074f));
                aim(boot,rotate(boot,cross(up,style.forward[i])),cross(up,heading));
                aim(boot,rotate(boot,up),up*std::cos(pitch)+heading*std::sin(pitch));
                seat(boot,l.ankle,transform(shin,l.ankle),oldFoot);
                for(unsigned j:m.gait.soles)if(m.vertices[j].bone==foot)
                    low=std::min(low,transform(boot,m.vertices[j].p).y);
                support=std::min(support,c.y);
            }
            // Move the complete pose to the supporting sole. Both ankles
            // rise together in flight on the two running cycles.
            // The captured rigs have different ankle heights at toe-off.
            float release=m.dwarf?.395f:m.knight?.53f:role==3?.50f:role==6?(contact.shield?.62f:.545f):.49f;
            float flight=run?std::clamp(support-contact.floor-release*scale,0.f,.16f*scale):0.f;
            groundShift=(contact.floor+flight-low)*blend;
            for(int j=0;j<joints;++j)if(m.mask&(1ull<<j))smoothed[j][10]+=groundShift;
            return blend;
        }
        const float step=contact.cycle+(contact.shield?style.shield:run?style.run:style.walk);
        const float stance=run?.37f:.605f;
        float rise=(run?.944f:.953f)-(run?.041f:.024f)*std::cos(12.566371f*(step-(run?.14f:.06f)));
        float shift=contact.floor+style.sole*scale+lengthSum*rise-center.y;
        for(int i=0;i<2;++i){
            auto& l=leg[i];
            auto& boot=smoothed[bones[7+i]];
            l.oldFoot=transform(boot,l.ankle);
            float sign=i?1.f:-1.f;
            float t=step+.5f*i;
            t-=std::floor(t);
            auto smooth=[](float x){
                x=std::clamp(x,0.f,1.f);
                return x*x*(3-2*x);
            };
            // The planted foot travels back at constant speed. Match that
            // velocity at both ends of the recovery arc to avoid a hitch.
            float swing=std::max(0.f,(t-stance)/(1-stance));
            float travel=(run?.285f:.334f)+(run?.76f:.665f)*(smooth(swing)-t)/stance;
            float lift=std::sin(3.14159265f*swing);
            lift*=(run?.25f*(.57f+.43f*lift):.085f*lift)*(1.26f-.52f*swing);
            float heel=run?.075f:.195f;
            float pitch=-heel*(1-smooth(t/.105f));
            pitch+=(run?1.08f:.60f)*smooth((t-stance+.16f)/.312f);
            pitch-=(heel+(run?1.08f:.60f))*smooth((swing-.34f)/.55f);
            // The Dwarf's long shoes need less pitch for the same lift.
            pitch*=style.roll;
            Vec rest=style.forward[i];
            Vec heading=unit(front+across*(sign*.074f));
            Vec lateral=cross(up,heading);
            aim(boot,rotate(boot,cross(up,rest)),lateral);
            aim(boot,rotate(boot,up),up*std::cos(pitch)+heading*std::sin(pitch));
            float height=0;
            for(unsigned j:m.gait.soles){
                const auto& v=m.vertices[j];
                if(v.bone==bones[7+i])height=std::max(height,-rotate(boot,v.p-l.ankle).y);
            }
            float lever=pitch>0?style.toe:style.heel;
            float roll=lever*(1-std::cos(pitch))+style.sole*std::sin(pitch);
            l.target=center+across*(sign*(run?.078f:.106f)*lengthSum*style.width)+
                     front*(travel*lengthSum*style.stride+roll*scale);
            l.target.y=contact.floor+height+lengthSum*lift*style.lift;
            Vec d=l.target-l.root;
            // Ease into extension before the knee can lock. A hard reach
            // clamp produces a visible snap just ahead of heel strike.
            float reach=l.thigh+l.shin-.018f*scale;
            float ceiling=d.y+std::sqrt(std::max(0.f,reach*reach-d.x*d.x-d.z*d.z));
            float width=.105f*scale;
            float overlap=std::max(0.f,width-std::abs(ceiling-shift));
            shift=std::min(shift,ceiling)-.25f*overlap*overlap/width;
        }
        // Let the hips absorb the remaining vertical travel. Carry the
        // entire upper body with them, retaining the performance above it.
        groundShift=shift*blend;
        for(int j=0;j<joints;++j)if(m.mask&(1ull<<j))smoothed[j][10]+=groundShift;
        for(int i=0;i<2;++i){
            auto& l=leg[i];
            Vec hip=l.root+up*shift;
            Vec d=l.target-hip,axis=unit(d);
            float along=(l.thigh*l.thigh-l.shin*l.shin+dot(d,d))/(2*std::max(.001f,length(d)));
            Vec pole=front+across*(i?.115f:-.115f);
            Vec knee=hip+axis*along+unit(pole-axis*dot(pole,axis))*
                     std::sqrt(std::max(0.f,l.thigh*l.thigh-along*along));
            auto& thigh=smoothed[bones[3+i]];
            auto& shin=smoothed[bones[5+i]];
            auto& foot=smoothed[bones[7+i]];
            Vec oldHip=transform(thigh,l.hip)-up*(shift*blend);
            Vec oldKnee=transform(shin,l.knee)-up*(shift*blend);
            aim(thigh,rotate(thigh,l.knee-l.hip),knee-hip);
            aim(shin,rotate(shin,l.ankle-l.knee),l.target-knee);
            seat(thigh,l.hip,hip,oldHip);
            seat(shin,l.knee,knee,oldKnee);
            seat(foot,l.ankle,l.target,l.oldFoot);
        }
        return blend;
    }

    // The Jester's original right foot swings wide of the stride, even
    // on a planted step. Keep the original toe roll and ankle location.
    void fit_feet(const Model& m) {
        constexpr Vec up{0,1,0};
        auto forward=[&](unsigned bone){
            const auto& inv=m.inverse[bone];
            return unit(Vec{inv[2],0,inv[8]});
        };
        auto heading=[&](unsigned bone){
            Vec side=rotate(smoothed[bone],cross(up,forward(bone)));
            return unit(cross(side,up));
        };
        Vec left=heading(12),face=heading(7);
        float upright=unit(rotate(smoothed[7],up)).y;
        if(upright<.45f||dot(left,face)<.45f)return;
        Vec travel=unit(left*.67f+face*.33f);
        const float blend=std::clamp((upright-.45f)*3.f,0.f,1.f);
        for(unsigned i=0;i<2;++i){
            const auto& anchor=m.anchors[m.anchors.size()-2+i];
            Matrix& foot=smoothed[anchor.bone];
            Vec facing=heading(anchor.bone);
            if(dot(facing,travel)<-.35f)continue;
            Vec across=cross(up,travel);
            float angle=std::atan2(dot(facing,across),dot(facing,travel));
            float limit=i?.139f:.12f;
            float target=limit*std::tanh(angle/limit);
            float yaw=(target-angle)*blend;
            float cs=std::cos(yaw),sn=std::sin(yaw);
            Vec pivot=transform(foot,anchor.p);
            for(int j=0;j<9;j+=3){
                float x=foot[j],z=foot[j+2];
                foot[j]=cs*x+sn*z;foot[j+2]=cs*z-sn*x;
            }
            Vec delta=pivot-transform(foot,anchor.p);
            foot[9]+=delta.x;foot[10]+=delta.y;foot[11]+=delta.z;
        }
    }

    // Resolve the full thickness of the sewn points at render time. The
    // solver treats them as thin guides and skips same-bone contacts.
    void fit_cap(const Model& m){
        const auto& head=smoothed[7];
        const auto& hand=smoothed[13];
        Vec grip={-.877f,2.411f,1.521f},axis=unit(Vec{0,1,.391f});
        auto capsule=[&](const Matrix& mat,Vec a,Vec b,float r){
            return Capsule{transform(mat,a),transform(mat,b),scale*r};
        };
        std::array<Capsule,11> obstacles{
            capsule(head,{-.05f,4.39f,.535f},{-.05f,4.742f,.507f},.379f),
            body[0],body[1],body[4],body[5],
            capsule(hand,grip-axis*.33f,grip+axis*1.49f,.111f),
            capsule(hand,grip+axis*1.40f,grip+axis*1.64f,.251f),
            capsule(hand,grip+axis*1.73f,grip+axis*2.11f,.153f),
            capsule(smoothed[25],{.921f,4.221f,-1.137f},{1.292f,4.504f,-1.644f},.284f),
            capsule(hand,grip,grip,.204f),
            capsule(smoothed[18],{-.05f,3.835f,.355f},{-.05f,4.095f,.355f},.735f)
        };
        obstacles[1].radius=obstacles[3].radius=.34f*scale;
        obstacles[2].radius=obstacles[4].radius=.274f*scale;
        std::array<Capsule,32> neighbours;
        unsigned used=0;
        for(auto [first,number]:m.points){
            // The first two controls stay sewn to the crown. Each later
            // control inherits the bend of its parent, including the tassel.
            std::array<Vec,15> pos,rest;
            for(unsigned i=0;i<number;++i){
                auto& p=particles[first+i];
                pos[i]=p.target+p.offset;
                rest[i]=p.target;
            }
            for(int pass=0;pass<14;++pass){
                for(unsigned i=2;i<number;++i){
                    Vec d=pos[i]-pos[i-1];
                    float len=length(d),bind=length(rest[i]-rest[i-1]);
                    if(len<1.e-6f)continue;
                    Vec correction=d*(1.f-bind/len);
                    float parent=i==2?0.f:.43f;
                    pos[i-1]+=correction*parent;
                    pos[i]-=correction*(1.f-parent);
                }
                for(unsigned i=3;i<number;++i){
                    float r=scale*(i==11?.075f:i>11?.068f:i>=8?.056f:i>=6?.094f:.128f);
                    // Keep the pendulum and silk fringe outside their own
                    // fabric even when a sudden stop folds the tip back.
                    if(i>=11)for(unsigned j=5;j<10;++j){
                        float radius=(j==9?.030f:j>=7?.072f:.114f)*scale;
                        Capsule fabric{pos[j],pos[j+1],radius};
                        fabric.separate(pos[i],rest[i],r);
                    }
                    if(i>=5)for(unsigned k=0;k<used;++k)
                        neighbours[k].separate(pos[i],rest[i],r);
                    for(unsigned k=0;k<obstacles.size();++k){
                        if(k==0&&i<5)continue;
                        obstacles[k].separate(pos[i],rest[i],r);
                    }
                    // Keep both ends of a short fringe segment on the same
                    // side of the shaft. Two isolated point tests can miss
                    // the intervening string when the arms cross.
                    if(number==15&&i>=11){
                        const auto& shaft=obstacles[5];
                        Vec a=pos[i-1]-shaft.nearest(pos[i-1]);
                        Vec b=pos[i]-shaft.nearest(pos[i]);
                        float radius=shaft.radius+r;
                        if(length(a)<.35f*scale&&length(b)<.35f*scale){
                            Vec side=unit(a);
                            pos[i]+=side*std::max(0.f,radius-dot(b,side));
                        }
                    }
                }
            }
            for(unsigned i=5;i<12&&used<neighbours.size();++i){
                float radius=i==11?.078f:i>=8?.059f:.111f;
                neighbours[used++]={pos[i-1],pos[i],radius*scale};
            }
            for(unsigned i=2;i<number;++i){
                auto& p=particles[first+i];
                p.carry=pos[i]-(p.target+p.offset);
            }
        }
    }

    void fit_tabs(const Model& m){
        const Matrix& pelvis=smoothed[26];
        HemContact hem(pelvis,scale);
        hem.center=transform(pelvis,{0,1.51f,0});
        for(unsigned i:m.breeches)hem.sample(positions[i]);
        for(unsigned i:m.tabs){
            Vec p=m.vertices[i].p;
            // Keep the sewn roots under the belt. A raised thigh can
            // otherwise pull even a zero-weight tab across the buckle.
            float bottom=2.74f-.04f*p.x*p.z/std::max(.01f,p.x*p.x+p.z*p.z);
            float t=std::clamp((bottom-p.y)/.23f,0.f,1.f);
            Vec free=positions[i];
            // Separate the backing, velvet and gold trim in that order
            // so they don't all project onto the same thigh surface.
            auto material=m.vertices[i].metal;
            float gap=material==4?.026f:material==1?.064f:.056f;
            hem.separate(free,unit(rotate(pelvis,{p.x,0,p.z})),gap,1.45f);
            positions[i]=mix(transform(pelvis,p),free,t*t*(3-2*t));
        }
    }

    #include "hero_alter_stance.inl"

    // Ease the idle knee toward the hip-to-ankle line. Keep the actual
    // support points fixed, including an offset heel or an armoured sole.
    void settle_knees(const Model& m,const Gait::Contact& ground){
        const auto& g=m.gait;
        if(g.keys.empty()||m.armStride!=4||m.right_leg+1>=m.contacts.size())return;
        const float rest=ground.ready;
        if(rest<=0||g.role==1)return; // Valkyrie has a fitted neutral stance.
        static constexpr float flex[]={0,0,.077f,.114f,.152f,.121f,.107f,.139f};
        Vec forward=cross(ground.across,{0,1,0});
        for(int i=0;i<2;++i){
            unsigned k=i?m.right_leg:m.left_leg;
            auto& upper=m.contacts[k];
            auto& lower=m.contacts[k+1];
            if(upper.bone!=g.bones[3+i]||lower.bone!=g.bones[5+i])continue;
            Vec hip=mix(upper.a,upper.b,-.12f/.76f);
            Vec knee=mix(lower.a,lower.b,-.12f/.76f);
            Vec ankle=mix(lower.a,lower.b,.88f/.76f);
            auto& thigh=smoothed[upper.bone];
            auto& shin=smoothed[lower.bone];
            Vec a=transform(thigh,hip),b=transform(shin,knee),c=transform(shin,ankle);
            if(a.y-c.y<.7f*scale)continue;
            Vec line=mix(a,c,std::clamp((a.y-b.y)/(a.y-c.y),0.f,1.f));
            Vec goal=line+forward*(flex[g.role]*scale);
            Vec at=b+limit(goal-b,.118f*scale)*(.74f*rest);
            // Only change the length along the bone. A uniform scale
            // would also narrow the greave and the visible knee seam.
            auto join=[](Matrix& pose,Vec p,Vec q,Vec start,Vec end){
                JointMotion::aim(pose,p,q,start,end);
                Vec axis=q-p;
                Vec delta=(end-start-rotate(pose,axis))*(1/std::max(dot(axis,axis),1.e-6f));
                for(int j=0;j<9;j+=3){
                    Vec d=delta*(j==0?axis.x:j==3?axis.y:axis.z);
                    pose[j]+=d.x;pose[j+1]+=d.y;pose[j+2]+=d.z;
                }
                JointMotion::place(pose,p,start);
            };
            join(thigh,hip,knee,a,at);
            join(shin,knee,ankle,at,c);
        }
    }

    // Both jesters carry the wand on the left wrist. In the walk cycle
    // the original arms lock at shoulder height. Lower the elbows and
    // carry each forearm with its elbow without rolling the wand.
    float motleyRest=0;
    void update_motley(const Model& m,int sequence,float dt,bool cut){
        bool walk=sequence==5||sequence==6;
        float target=walk?1.f:(!m.jester&&sequence==0?.72f:0.f);
        // Preserve the Jester's authored first key on a hard cut. A
        // continuous stride keeps its elbow weight across the two halves.
        if(cut)motleyRest=m.jester?0.f:target;
        else motleyRest+=(target-motleyRest)*(1-std::exp(-22.f*dt));
    }
    void settle_motley(const Model& m){
        if(motleyRest<.001f)return;
        for(unsigned i=0;i<2;++i){
            auto& upper=m.contacts[i*4];
            auto& lower=m.contacts[i*4+1];
            auto& arm=smoothed[upper.bone];
            Vec shoulder=transform(arm,mix(upper.a,upper.b,-.12f/.76f));
            Vec elbow=mix(lower.a,lower.b,-.12f/.76f);
            Vec before=transform(arm,elbow);
            Vec axis=cross(unit(before-shoulder),Vec{0,-1,0});
            JointMotion::turn(arm,shoulder,axis*((i?.55f:.39f)*motleyRest));
            Vec shift=transform(arm,elbow)-before;
            for(unsigned k:{lower.bone,m.hands[i],i?m.item:unsigned(joints)})if(k<joints){
                auto& joint=smoothed[k];
                joint[9]+=shift.x;joint[10]+=shift.y;joint[11]+=shift.z;
            }
        }
    }

    void articulate_base(const Model& m,const Gait::Contact& ground,float dt,bool cut){
        const auto& g=m.gait;
        if(g.keys.empty()||(m.torso==joints&&!m.dwarf&&!m.knight))return;
        unsigned held=m.dwarf?33u:m.knight?30u:m.item;
        const auto& b=g.bones;
        for(unsigned i=0;i<2;++i){
            // Use the fitted socket centres. Some sleeves are offset from
            // their imported pivots, especially on the shorter Archer rig.
            unsigned index=m.armStart+i*m.armStride;
            const auto& upper=m.contacts[index];
            const auto& lower=m.contacts[index+1];
            Vec elbow=mix(lower.a,lower.b,-.12f/.76f);
            Vec shoulder=mix(upper.a,upper.b,-.12f/.76f);
            Vec wrist=mix(lower.a,lower.b,.88f/.76f);
            if(m.jester&&i&&ground.ready>0){
                // The off hand points backwards in READY. Keep a hint of
                // the theatrical flourish with a bent elbow at the waist.
                Vec up{0,1,0},side=unit(rotate(smoothed[b[2]],{.624f,0,-.781f}));
                Vec front=unit(cross(side,up));
                for(int j=0;j<2;++j){
                    auto& joint=smoothed[j?lower.bone:upper.bone];
                    Vec pivot=transform(joint,j?elbow:shoulder);
                    Vec current=unit(rotate(joint,j?wrist-elbow:elbow-shoulder));
                    Vec goal=unit(j?front*.823f+side*.156f-up*.51f:
                                      side*.469f-front*.23f-up);
                    Vec axis=cross(current,goal);
                    Vec delta=unit(axis)*(.84f*ground.ready*std::atan2(length(axis),dot(current,goal)));
                    if(!j)JointMotion::turn(smoothed[upper.bone],pivot,delta);
                    for(unsigned k:{lower.bone,m.hands[i],m.item})JointMotion::turn(smoothed[k],pivot,delta);
                }
            }
            if(g.role==1&&ground.ready>0){
                // Rest the elbows nearer the ribs. Transfer only translation
                // to the forearm so the shield keeps its original bearing.
                auto& arm=smoothed[upper.bone];
                Vec pivot=transform(arm,shoulder);
                Vec before=transform(arm,elbow);
                Vec axis=cross(unit(before-pivot),Vec{0,-1,0});
                JointMotion::turn(arm,pivot,axis*((i?.245f:.16f)*ground.ready));
                Vec shift=transform(arm,elbow)-before;
                for(unsigned k:{lower.bone,m.hands[i],i?m.item:unsigned(joints)})if(k<joints){
                    smoothed[k][9]+=shift.x;smoothed[k][10]+=shift.y;smoothed[k][11]+=shift.z;
                }
            }
            if(g.role==2&&!i&&ground.ready>0){
                // Let the forearm support the casting palm closer to the
                // ribs. The hand keeps its palm-up angle and spell origin.
                auto& arm=smoothed[lower.bone];
                Vec before=transform(arm,wrist);
                Vec along=unit(rotate(arm,wrist-elbow));
                Vec goal=unit(rotate(smoothed[b[2]],{-.27f,.17f,.95f}));
                Vec turn=cross(along,goal);
                JointMotion::turn(arm,transform(arm,elbow),unit(turn)*
                    (std::min(.251f,std::atan2(length(turn),dot(along,goal)))*ground.ready));
                auto& hand=smoothed[b[13]];
                JointMotion::place(hand,wrist,transform(hand,wrist)+(transform(arm,wrist)-before));
            }
            // Leave room for the final shoulder correction past the Dwarf's
            // knees on low-rate keys, without delaying the elbow or wrist.
            // The Knight's fitted elbow follows a longer arc than the source
            // rig. Limit the input step before enforcing the joint stops.
            float step=m.knight&&i?std::min(dt,.020f):dt;
            articulated.arm(i,smoothed,{shoulder,elbow,wrist},b[2],upper.bone,lower.bone,
                            b[13+i],i?held:unsigned(joints),step,cut,!i&&(m.dwarf||m.knight),
                            m.dwarf&&i?.019f:.1f);
            if(m.fittedCuff[i]){
                // Limit flexion after the joint filter has settled. Move
                // the wrist and attachment on the same arc as the forearm.
                Vec u=unit(rotate(smoothed[upper.bone],upper.b-upper.a));
                Vec v=unit(rotate(smoothed[lower.bone],lower.b-lower.a));
                Vec axis=cross(v,u);
                float bend=std::atan2(length(axis),dot(u,v));
                if(bend>2.22f&&length(axis)>.0001f){
                    float excess=bend-2.22f;
                    float correction=excess-.24f*std::tanh(excess/.24f);
                    Vec pivot=transform(smoothed[lower.bone],elbow);
                    for(auto bone:{lower.bone,m.hands[i],i?m.item:unsigned(joints)})
                        if(bone<joints)Gait::turn(smoothed[bone],pivot,unit(axis),correction);
                }
            }
        }
        // The Jester's cuff seal replaces a separate hand-effect quad.
        // Its original pivot moves independently on throws and landings.
        if(m.jester)smoothed[m.item]=smoothed[m.hands[1]];
        auto& head=smoothed[b[1]];
        Vec pivot=transform(head,m.bind_pivot[b[1]]);
        articulated.follow(articulated.neck,smoothed[b[2]],head,pivot,dt,cut,JointMotion::Joint::Head);
        if(g.role==6)JointMotion::turn(smoothed[12],pivot,articulated.neck.offset);
    }

    void animate(const Model& m,const Rig& pose,float now,Vec wind,float baseY=0,int sequence=-1,VertexWorkers* workers=nullptr){
        // Split views and paused frames can present one pose repeatedly.
        // Running contact fitting again feeds the previous pane's hem and
        // arm offsets back into the solver without advancing guest time.
        if(lastModel!=&m)reset();
        if(time>=0&&now==time&&sequence==lastSequence&&baseY==lastBaseY&&pose==lastPose)return;
        lastModel=&m;lastPose=pose;lastBaseY=baseY;lastSequence=sequence;
        team=workers;
        const size_t count=m.anchors.size();
        float dt=now-time;
        const Matrix& first=pose[m.anchors[0].bone];
        float size=std::clamp(length(rotate(first,{1,0,0})),.08f,8.f);
        bool cut=time<0||dt<0||dt>.10f||particles.size()!=count||std::abs(scale-size)>.16f*size;
        // A fast landing can reset world-space cloth anchors while the
        // local head and wrist rotations are still continuous.
        const bool resetFollow=cut;
        if(!cut)cut=length(transform(first,m.anchors[0].p)-particles[0].last)>2.5f*size;
        particles.resize(count);
        // A short, frame-rate-independent filter takes the edge off the original
        // 30 Hz joint keys. Apply it uniformly so hands keep their props.
        float mix_weight=cut?1.f:1.f-std::exp(-58.f*dt);
        for(int j=0;j<joints;++j)if(m.mask&(1ull<<j)){
            auto& s=smoothed[j];
            if((m.alterPelvis<joints||!m.gait.keys.empty())&&!cut){
                if(dt>0)AlterFollow::interpolate(s,pose[j],m.bind_pivot[j],mix_weight);
                continue;
            }
            for(int k=0;k<12;++k)s[k]+=(pose[j][k]-s[k])*mix_weight;
            if(cut)s=pose[j];
            else if(dt>0){
                // Linear matrix blends can shrink limbs and props mid-turn.
                // Save the blended joint location before restoring axis lengths.
                // Keeping the translation alone rotates limbs around mesh zero.
                const Vec pivot=m.bind_pivot[j];
                const Vec location=transform(s,pivot);
                Vec x=rotate(s,{1,0,0}),y=rotate(s,{0,1,0}),z=rotate(s,{0,0,1});
                x=unit(x);y=unit(y-x*dot(x,y));
                Vec normal=cross(x,y);
                if(dot(normal,normal)<.98f){s=pose[j];continue;}
                z=normal*(dot(normal,z)<0?-1.f:1.f);
                int k=0;
                for(Vec axis:{x,y,z}){
                    const auto& target=pose[j];
                    Vec result=axis*length({target[k],target[k+1],target[k+2]});
                    s[k]=result.x;s[k+1]=result.y;s[k+2]=result.z;k+=3;
                }
                if(m.filter_at_pivot){
                    Vec shift=location-rotate(s,pivot);
                    s[9]=shift.x;s[10]=shift.y;s[11]=shift.z;
                }
            }
        }
        scale=size;
        Rig filtered;
        bool retarget=m.dwarf||m.knight||m.valkyrie||m.torso<joints||!m.gait.keys.empty();
        if(retarget)filtered=smoothed;
        // Keep horizontal travel on the live pelvis. Filter the local
        // articulation, without dragging the entire body behind the player.
        if(!cut&&(m.alterPelvis<joints||!m.gait.keys.empty())){
            unsigned pelvis=m.alterPelvis<joints?m.alterPelvis:m.gait.bones[0];
            Vec pivot=m.bind_pivot[pelvis];
            Vec drift=transform(pose[pelvis],pivot)-transform(smoothed[pelvis],pivot);
            drift.y=0;
            drift=limit(drift,.16f*size);
            for(int j=0;j<joints;++j)if(m.mask&(1ull<<j)){
                smoothed[j][9]+=drift.x;
                smoothed[j][11]+=drift.z;
            }
        }
        auto ground=m.gait.apply(pose,smoothed,m.bind_pivot,m.mask,size,sequence);
        m.gait.archer_stride(ground,smoothed,m.bind_pivot,m.contacts,size);
        if(m.valkyrie||m.dwarf||m.knight)fit_stride(m);
        if(m.gait.role==2&&m.torso<joints&&m.armStride==4&&m.contacts.size()==16)seat_wizard_legs(m);
        if(m.flightSkirt||m.rest.halfWidth){
            float target=(sequence==0||sequence==11)?1.f:0.f;
            standing=cut?target:standing+std::clamp(target-standing,-dt*6.f,dt*5.f);
            if(std::isfinite(baseY))relax_stance(m,baseY,cut);
        }
        if(m.jester||!m.bells.empty())update_motley(m,sequence,dt,resetFollow);
        if(m.torso<joints)seat_arms(m,ground);
        if((m.jackal||m.tigress)&&m.alterPelvis<joints){
            float target=((sequence>=5&&sequence<=8)||sequence==10)?1.f:0.f;
            carryWeight=cut?target:carryWeight+(target-carryWeight)*(1-std::exp(-18.f*dt));
            carry_relics(m);
        }
        if(m.alterPelvis<joints&&std::isfinite(baseY)){
            fit_alter_stance(m,baseY,sequence);
            follow.fit_legs(m,smoothed,dt,resetFollow,baseY,size,m.alterPelvis);
        }
        if(m.alterPelvis<joints&&m.torso<joints)follow.apply(m,pose,smoothed,dt,resetFollow,size);
        if(m.dwarf){
            fit_dwarf_crouch(m);
            dwarf_ready(m,ground);
        }
        if(m.knight||m.dwarf){
            fit_free_arm(m,ground,resetFollow,dt);
            articulate_base(m,ground,dt,resetFollow);
        }
        if(m.dwarf){
            seat_dwarf_head();
            fit_dwarf_arms(m);
        }
        if(m.knight)fit_knight_arms(m,cut,dt);
        Matrix leftFoot{},rightFoot{};
        if(m.jester){
            leftFoot=smoothed[12];rightFoot=smoothed[24];
            fit_feet(m);
            float planted=std::max(ground.ready,ground.guard);
            if(planted>0)for(unsigned k:{12,24}){
                auto& foot=smoothed[k];
                float low=1.e6f;
                for(unsigned i:m.gait.soles)if(m.vertices[i].bone==k)
                    low=std::min(low,transform(foot,m.vertices[i].p).y);
                if(std::abs(low-ground.floor)<.15f*size)foot[10]+=planted*(ground.floor-low);
            }
        }
        groundShift=0;
        float stepWeight=fit_steps(m,ground,filtered);
        settle_knees(m,ground);
        if(m.jester&&std::isfinite(baseY))
            follow.fit_legs(m,smoothed,dt,resetFollow||stepWeight>0,baseY,size,26);
        if(!m.dwarf&&!m.knight)articulate_base(m,ground,dt,resetFollow);
        // A straight leg can flip around its own axis during a turn.
        // Filter only thigh roll about the fitted hip-to-knee line so the
        // knee, boot and ground contact stay exactly where the step put them.
        // The Jester has a separate airborne solve. Blue Wizard has no calf.
        if(!m.gait.keys.empty()&&!m.jester&&m.armStride==4&&m.right_leg<m.contacts.size()){
            const auto& b=m.gait.bones;
            for(int i=0;i<2;++i){
                const auto& c=m.contacts[i?m.right_leg:m.left_leg];
                if(c.bone!=b[3+i])continue;
                auto& thigh=smoothed[c.bone];
                follow.soften_roll(follow.legs[2*i],JointMotion::Frame(smoothed[b[0]]),thigh,
                    transform(thigh,c.a),transform(thigh,c.b),dt,resetFollow||stepWeight>0);
            }
        }
        if(m.silk&&!(sequence>=5&&sequence<=8)&&sequence!=10){
            // A folded thigh can pass through the abdomen on the old
            // skeleton. Roll the full leg about its hip only at the limit.
            Vec up=unit(rotate(smoothed[28],{0,1,0})+rotate(smoothed[29],{0,1,0}));
            for(unsigned i=0;i<2;++i){
                auto& c=m.contacts[i?6:2];
                auto& thigh=smoothed[c.bone];
                Vec axis=unit(rotate(thigh,c.b-c.a));
                float angle=std::acos(std::clamp(dot(axis,up),-1.f,1.f));
                if(angle>=1.94f)continue;
                Vec pivot=transform(thigh,m.bind_pivot[c.bone]);
                float amount=angle<1.70f?1.82f-angle:(1.94f-angle)*(1.94f-angle)/.48f;
                Vec turn=unit(cross(up,axis));
                for(unsigned bone:{c.bone,i?25u:18u,i?27u:16u})
                    Gait::turn(smoothed[bone],pivot,turn,amount);
            }
        }
        if(!m.robeSilk.empty()&&ground.cycle<0){
            // During the most compressed rolls the guest thighs swing up
            // through the fitted waist. Keep knee and ankle together while
            // easing out just the excess flexion.
            Vec up=unit(rotate(smoothed[20],{0,1,0})+rotate(smoothed[3],{0,1,0}));
            for(unsigned joint:{m.left_leg,m.right_leg}){
                auto& c=m.contacts[joint];
                auto& thigh=smoothed[c.bone];
                Vec axis=unit(rotate(thigh,c.b-c.a));
                float angle=std::acos(std::clamp(dot(axis,up),-1.f,1.f));
                if(angle>=1.985f)continue;
                Vec pivot=transform(thigh,mix(c.a,c.b,-.12f/.76f));
                float amount=angle<1.705f?1.845f-angle:(1.985f-angle)*(1.985f-angle)/.56f;
                Vec turn=unit(cross(up,axis));
                for(unsigned bone:{c.bone,c.bone+1,c.bone-2})
                    if(bone<unsigned(joints)&&(m.mask&(1ull<<bone)))Gait::turn(smoothed[bone],pivot,turn,amount);
            }
        }
        if(!m.gait.keys.empty()&&!m.valkyrie&&!m.silk&&!m.dwarf){
            const auto& b=m.gait.bones;
            auto& head=smoothed[b[1]];
            auto& chest=smoothed[b[2]];
            Vec pivot=m.bind_pivot[b[1]];
            Vec front=unit(rotate(chest,{0,0,1}));
            float reach=dot(transform(head,pivot)-transform(chest,pivot),front);
            float trim=.46f*std::clamp(reach-.025f*size,0.f,.118f*size);
            JointMotion::place(head,pivot,transform(head,pivot)-front*trim);
        }
        if(!m.spell.empty())cup_spell(m,dt,cut,ground.ready);
        if(!m.valkyrieJaw.empty())seat_valkyrie(m);
        const Vec raise=seat_jaw(m);
        auto offset_head=[&](float amount){
            for(int k:{12,13}){
                smoothed[k][9]+=raise.x*amount;
                smoothed[k][10]+=raise.y*amount;
                smoothed[k][11]+=raise.z*amount;
            }
        };
        offset_head(1);
        for(size_t j=0;j<m.contacts.size();++j){
            auto& c=m.contacts[j];auto& t=smoothed[c.bone];
            body[j]={transform(t,c.a),transform(t,c.b),scale*c.radius};
        }
        for(size_t j=0;j<count;++j){
            const auto& a=m.anchors[j];
            auto& p=particles[j];
            p.target=transform(smoothed[a.bone],a.p);
            if((m.dwarf||m.knight)&&m.guideBlend[j].amount>0){
                auto blend=m.guideBlend[j];
                p.target=mix(p.target,transform(smoothed[blend.bone],a.p),blend.amount);
            }
            p.carry={};
        }
        for(auto& support:m.skirt){
            auto& p=particles[support.index];
            auto& root=smoothed[m.anchors[support.index].bone];
            auto travel=[&](unsigned k,Vec v){
                return transform(smoothed[m.contacts[k].bone],v)-transform(root,v);
            };
            Vec rest=p.target;
            // The Jackal's full wrap bridges both legs. Carry most of the
            // shared stride, leaving the two side folds free at the knee.
            float side=m.jackal?.5f+.29f*(support.side-.5f):support.side;
            Vec shift=mix(travel(m.left_leg,support.left),travel(m.right_leg,support.right),side);
            Vec goal=rest+limit(shift,1.08f*size);
            for(unsigned leg:{m.left_leg,m.right_leg})body[leg].separate(goal,rest,.052f*size);
            p.carry=(goal-rest)*(support.gain*(m.jackal?.73f:1.f));
            p.target+=p.carry;
        }
        centre={};
        for(const auto& p:particles)centre+=p.target;
        centre=centre*(1.f/std::max<size_t>(1,count));
        if(cut||rigid)lastCentre=stepCentre=centre;
        if(cut)for(auto& p:particles){p.stepTarget=p.last=p.x=p.target;p.velocity=p.offset={};}
        // Rendered frames can fall between the 120 Hz steps. Carry the rig's
        // motion since the last *solver* target, even if intervening frames
        // updated p.last without advancing the guides.
        auto carried=[&](size_t j,float free,Vec step,Vec travel){
            if(j>=m.flights.first||j>=m.serpents.first)return step*(1.f-(j>=m.flights.first?.185f:.21f)*free);
            return carry_guide(step,travel,free);
        };
        constexpr float h=1.f/120.f;
        if(cut){old=body;remainder=0;dt=0;}
        if(rigid){
            // No simulation: the guides rest on the body, and resuming starts from rest.
            for(auto& p:particles){p.stepTarget=p.last=p.x=p.target;p.velocity={};}
            remainder=0;dt=0;
        }
        const float total=dt+remainder;
        int n=dt>0?std::clamp(int((total+1.e-7f)/h),0,13):0;
        for(int i=0;i<n;++i){
            float alpha=std::clamp(((i+1)*h-remainder)/dt,0.f,1.f);
            std::array<Capsule,32> swept;
            for(size_t j=0;j<m.contacts.size();++j){
                swept[j]={mix(old[j].a,body[j].a,alpha),mix(old[j].b,body[j].b,alpha),body[j].radius};
            }
            const Vec middle=mix(lastCentre,centre,alpha),travel=middle-stepCentre;
            stepCentre=middle;
            // Carry every guide before any of them samples its neighbours.
            for(size_t j=0;j<count;++j){
                const float free=m.anchors[j].free;
                if(!free)continue;
                auto& p=particles[j];
                const Vec goal=mix(p.last,p.target,alpha);
                p.x+=carried(j,free,goal-p.stepTarget,travel);
                p.stepTarget=goal;
            }
            for(auto& p:particles)p.before=p.x;
            for(size_t j=0;j<count;++j){
                const auto& a=m.anchors[j];
                auto& p=particles[j];
                Vec goal=mix(p.last,p.target,alpha);
                if(!a.free){p.x=goal;continue;}
                bool locks=a.kind==2||a.kind==3;
                Vec force=wind*(locks?2.9f:1.8f)+Vec{0,locks?-8.f:-17.f,0};
                Vec speed=p.velocity;
                // Flight shafts and serpent chains have their own carry and
                // wind rules. Never apply neighbouring strand drag to them.
                bool fluid=!m.air.empty()&&j<m.flights.first&&j<m.serpents.first;
                if(fluid){
                    const auto& guide=m.air[j];
                    const auto& u=particles[guide.along];
                    const auto& v=particles[guide.across];
                    Vec drag=guide.force(p.before,u.before,v.before,p.velocity,wind,scale,locks);
                    // Beards have more weight than loose hair. Let long panels
                    // lift more than the bindings and short, heavy trim.
                    float response=locks?(a.kind==3?.68f:1.f):(.53f+.45f*a.range);
                    response*=locks?m.fabricResponse.locks:m.fabricResponse.cloth;
                    force=drag*response+Vec{0,locks?(a.kind==3?-10.f:-8.f):-17.f,0};
                    if(locks){
                        // Reduce clump shear near the scalp, with free tips.
                        Vec shared=(u.velocity+v.velocity)*.5f;
                        speed=mix(speed,shared,(a.kind==3?.14f:.09f)*m.fabricResponse.coupling*(1-a.free*a.free));
                    }
                }
                const Vec away=goal-p.x;
                const float reach=std::max(a.range*a.free*scale,1.e-6f);
                const float strain=guide_strain(away,reach);
                Vec accel=away*(((locks?64.f:48.f)+134.f*(1-a.free))*strain)+force*(scale*a.free);
                // Absorb root motion close to the seam. Longer free
                // lengths retain more momentum than the short roots.
                float damping=locks?.884f+.066f*a.free:.928f+.028f*a.free;
                if(fluid)damping+=m.fabricResponse.damping*a.free;
                if(j>=m.flights.first||j>=m.serpents.first){
                    if(j>=m.flights.first)FlightRig::flex(p,a,accel,damping,goal,wind,scale);
                    else{
                        // Muscle tone supports the raised necks without
                        // overriding acceleration, head motion or live wind.
                        accel=(goal-p.x)*(102.f+120.f*(1-a.free))+
                              (wind*3.7f+Vec{0,-3.4f,0})*(scale*a.free);
                        damping=.92f+.022f*a.free;
                    }
                }
                p.x+=speed*(h*damping)+accel*(h*h);
            }
            // Stretch, shear and second-ring bend links use the same endpoints
            // as the fitted mesh. Stitching and lining share the guide field.
            // The constraint iterations work on compact, padded copies: positions and per-step goals, whose lane 3 holds
            // the guide's travel limit. A pinned guide has a limit of 0 and links that never move it. Links run four wide
            // in an order equivalent to one by one (schedule_links); same arithmetic as the scalar form.
            const size_t padded=(count+4)/4*4;   // at least one spare guide, at rest
            auto& xs=scratch.xs;auto& goals=scratch.goals;
            xs.assign(padded,F4{});goals.assign(padded,F4{});
            for(size_t j=0;j<count;++j){
                const auto& a=m.anchors[j];
                xs[j]=wide(particles[j].x);
                goals[j]=wide(mix(particles[j].last,particles[j].target,alpha),a.range*a.free*scale);
            }
            auto& sets=scratch.contacts;
            sets.assign(m.contactBones.size(),{});
            for(size_t g=0;g<sets.size();++g)for(size_t k=0;k<m.contacts.size();++k)
                if(m.contacts[k].bone!=m.contactBones[g])sets[g].add(swept[k]);
            const bool serpents=m.serpents.first<count;
            const size_t colliding=std::min<size_t>(count,m.flights.first);
            const F4 size4=splat(scale),tiny=splat(1.e-7f),one=splat(1.f);
            for(int it=0;it<5;++it){
                F4* x=xs.data();
                for(const auto& g:m.linkGroups){
                    const LinkEnds e(x,g.a,g.b);
                    const F4 l=sqrt4(e.x*e.x+e.y*e.y+e.z*e.z);
                    e.apply(x,g.a,g.b,select4((I4)(l<tiny),F4{},one-g.distance*size4/l),g.u,g.v);
                }
                const bool collide=it==1||it==4;
                if(collide)for(size_t j=0;j<colliding;++j){
                    const auto& a=m.anchors[j];
                    if(!a.free)continue;
                    Vec px=narrow(x[j]);
                    if(sets[m.contactSet[j]].untouched(px,.015f*scale))continue;
                    const Vec goal=narrow(goals[j]);
                    for(size_t k=0;k<m.contacts.size();++k)
                        if(m.contacts[k].bone!=a.bone)swept[k].separate(px,goal,.015f*scale);
                    x[j]=wide(px);
                }
                for(size_t j=0;j<padded;j+=4)limit_travel(x+j,goals.data()+j);
                if(serpents&&collide){
                    for(size_t j=0;j<count;++j)particles[j].x=narrow(xs[j]);
                    m.serpents.project(particles,m,smoothed[m.torso],previousPads,swept,scale,alpha);
                    for(size_t j=0;j<count;++j)xs[j]=wide(particles[j].x);
                }
            }
            for(size_t j=0;j<count;++j)particles[j].x=narrow(xs[j]);
            for(auto& p:particles)p.velocity=limit((p.x-p.before)*(1/h),14*scale);
            ++steps;
        }
        remainder=std::max(0.f,total-n*h);
        for(size_t j=0;j<count;++j){
            auto& p=particles[j];auto& a=m.anchors[j];
            Vec shown=p.x+p.velocity*remainder;
            if(a.free)shown+=carried(j,a.free,p.target-p.stepTarget,centre-stepCentre);
            p.offset=limit(shown-p.target,a.free*a.range*size);
            p.last=p.target;
            float& peak=(a.kind==2||a.kind==3)?peak_hair:peak_cloth;
            peak=std::max(peak,length(p.offset));
        }
        if(m.serpents.first<count){
            for(unsigned j=0;j<2;++j)
                previousPads[j]=transform(smoothed[m.torso],m.bind_pivot[m.contacts[4*j].bone]);
        }
        if(m.jester)fit_cap(m);
        time=now;old=body;lastCentre=centre;
        const bool sash=m.gait.role==6&&m.torso<joints;
        const Vec sashNormal=sash?unit(rotate(smoothed[m.torso],{.491f,0,.871f})):Vec{};
        // A linear blend of the Jester's chest and belt collapses the
        // doublet in a twist. Share a short arc through the waist across
        // the cloth, trim and lining. The two end rings remain rigid.
        std::array<Matrix,33> waist;
        if(m.jester){
            waist.front()=smoothed[27];
            waist.back()=smoothed[26];
            for(unsigned i=1;i<32;++i){
                waist[i]=waist.front();
                JointMotion::interpolate(waist[i],waist.back(),m.bind_pivot[27],i/32.f);
            }
        }
        positions.resize(m.vertices.size());normals.resize(m.vertices.size());
        std::array<Matrix4,joints> bones;
        for(int j=0;j<joints;++j)bones[j]=Matrix4(smoothed[j]);
        auto& offsets=scratch.offsets;
        offsets.resize(count);
        for(size_t j=0;j<count;++j)offsets[j]=wide(particles[j].offset+particles[j].carry);
        // One or two bones plus the guides. Same arithmetic as the general form below.
        auto skin=[&](size_t j,F4& at,F4& facing){
            const auto& s=m.skin[j];
            const auto& first=bones[s.bone];
            at=first.transform(s.p);facing=first.rotate(s.n);
            if(s.kind){
                const auto& other=bones[s.secondOrRun];
                const F4 w=splat(s.blend);
                at=at+(other.transform(s.p)-at)*w;
                facing=facing+(other.rotate(s.n)-facing)*w;
            }
            if(s.guides){
                const auto& v=m.vertices[j];
                for(int k=0;k<s.guides;++k)at+=offsets[v.guide[k]]*splat(v.weight[k]);
            }
        };
        auto general=[&](size_t j){
            auto& v=m.vertices[j];auto& mat=smoothed[v.bone];
            Vec p=transform(mat,v.p),normal=rotate(mat,v.n);
            if(m.jester&&v.blend&&((v.bone==27&&v.second==26)||(v.bone==26&&v.second==27))){
                float t=(v.bone==27?v.blend:65535-v.blend)*(32.f/65535);
                unsigned row=std::min(31u,unsigned(t));
                p=mix(transform(waist[row],v.p),transform(waist[row+1],v.p),t-row);
                normal=mix(rotate(waist[row],v.n),rotate(waist[row+1],v.n),t-row);
            }else if(v.blend&&v.blend<65535&&m.kneeSide[v.bone]&&
                     v.second==m.contacts[4*m.kneeSide[v.bone]-2].bone){
                // Follow an arc around the kneecap. Averaging the two
                // skinned positions cuts through the joint on a deep bend.
                Matrix bend=mat;
                JointMotion::interpolate(bend,smoothed[v.second],m.legs[m.kneeSide[v.bone]-1].knee,v.blend/65535.f);
                p=transform(bend,v.p);
                normal=rotate(bend,v.n);
            }else if(v.blend){
                float w=v.blend/65535.f;
                const auto& other=smoothed[v.second];
                p=mix(p,transform(other,v.p),w);
                normal=mix(normal,rotate(other,v.n),w);
            }
            // Rigid ferrules use the same head/chest blend as the lock
            // carrying them. Their visibility joint stays unchanged.
            if(m.dwarf&&v.metal==1&&v.weight[0]>0&&m.anchors[v.guide[0]].kind==3){
                float w=0;
                for(int k=0;k<4;++k)w+=v.weight[k]*m.guideBlend[v.guide[k]].amount;
                p=mix(transform(smoothed[7],v.p),transform(smoothed[31],v.p),w);
                normal=mix(rotate(smoothed[7],v.n),rotate(smoothed[31],v.n),w);
            }
            for(int k=0;k<4&&v.weight[k]>0;++k){
                const auto& guide=particles[v.guide[k]];
                p+=(guide.offset+guide.carry)*v.weight[k];
            }
            // The short pleated fall can lift from the chest but cannot
            // invert through its fitted backing during a spinning combo.
            if(sash&&v.bone==m.torso&&v.weight[0]>0&&m.anchors[v.guide[0]].kind==1){
                float depth=dot(transform(mat,v.p)-p,sashNormal);
                if(depth>.008f*size)p+=sashNormal*(depth-.008f*size);
            }
            positions[j]=p;
            normals[j]=unit(normal);
        };
        for_vertex_blocks(workers,m.vertices.size(),[&](size_t j,size_t end){
            F4 at[4],facing[4];
            while(j<end){
                const auto& v=m.skin[j];
                if(!v.kind&&!v.guides&&v.secondOrRun>=4&&j+4<=end){
                    const auto& bone=bones[v.bone];
                    const size_t stop=std::min(end,j+v.secondOrRun);
                    for(;j+4<=stop;j+=4){
                        for(int k=0;k<4;++k){
                            const auto& point=m.skin[j+k];
                            positions[j+k]=narrow(bone.transform(point.p));
                            facing[k]=bone.rotate(point.n);
                        }
                        store_units(facing[0],facing[1],facing[2],facing[3],&normals[j]);
                    }
                }else if(j+4<=end&&m.skin[j].kind<2&&m.skin[j+1].kind<2&&m.skin[j+2].kind<2&&m.skin[j+3].kind<2){
                    for(int k=0;k<4;++k){skin(j+k,at[k],facing[k]);positions[j+k]=narrow(at[k]);}
                    store_units(facing[0],facing[1],facing[2],facing[3],&normals[j]);
                    j+=4;
                }else if(m.skin[j].kind<2){
                    skin(j,at[0],facing[0]);
                    positions[j]=narrow(at[0]);normals[j]=unit(narrow(facing[0]));
                    ++j;
                }else general(j++);
            }
        });
        m.serpents.bend(*this);
        m.flights.fold(*this,m,baseY,dt,cut);
        if(!m.bells.empty())fit_bells(m);
        offset_head(-1);
        if(m.jester){
            // Keep the filter's history in the original pose space.
            smoothed[12]=leftFoot;smoothed[24]=rightFoot;
            fit_tabs(m);
        }
        fit_elbows(m);
        fit_skirt(m,cut,dt);
        clear_wrists(m);
        relax_joints(m);
        clear_fittings(m);
        clear_bodice(m);
        seat_armlets(m);
        if(m.knight||m.dwarf)fit_mantle_layers(m);
        if(m.flightSkirt)fit_flight_skirt(m);
        if(m.medusa.panels)m.medusa.fit(*this,m);
        if(m.jackal&&m.alterPelvis<joints)wrap_jackal(m);
        if(!m.robeSilk.empty())drape_wizard(m,baseY);
        else if(m.arms[0].empty())fit_surfaces(m);
        fit_leg_fur(m);
        m.flights.clear_floor(*this,baseY);
        if(!m.skinSurface.empty()){
            // Corrected arm and neck slopes can face away from the blended normals.
            for(auto i:m.skinSurface)normals[i]=normals[i]*(.00012f*size*size);
            for(size_t i=0;i<m.skinTriangles.size();i+=3){
                unsigned a=m.skinTriangles[i],b=m.skinTriangles[i+1],c=m.skinTriangles[i+2];
                Vec n=cross(positions[b]-positions[a],positions[c]-positions[a]);
                normals[a]+=n;normals[b]+=n;normals[c]+=n;
            }
            for(auto i:m.skinSurface)normals[i]=unit(normals[i]);
        }
        // Keep the final collision proxies with the displayed mesh. The
        // solver already stored its unshifted sweep endpoints in old.
        // The fitted steps already move both soles onto the ground. A
        // second plant here would erase the flight interval of a run.
        if(!m.spell.empty()){
            cast_spell(m,now,size);
            if(!m.robeSilk.empty())clear_wizard_hands(m);
        }
        float dy=m.gait.ground(ground,positions,size,stepWeight);
        groundShift+=dy;
        if(dy!=0)for(size_t i=0;i<m.contacts.size();++i){
            body[i].a.y+=dy;body[i].b.y+=dy;
        }
        if(!m.spell.empty())magic.y+=dy;
        if(retarget)smoothed=filtered;
        for(unsigned i:m.drape)normals[i]=normals[i]*(.000075f*size*size);
        for(size_t j=0;j<m.folds.size();j+=3){
            unsigned a=m.folds[j],b=m.folds[j+1],c=m.folds[j+2];
            Vec n=cross(positions[b]-positions[a],positions[c]-positions[a]);
            normals[a]+=n;normals[b]+=n;normals[c]+=n;
        }
        for(unsigned i:m.drape)normals[i]=unit(normals[i]);
    }
};
} // namespace gdl::hero::ensemble

namespace gdl::hero {
} // namespace gdl::hero
