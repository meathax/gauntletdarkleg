#pragma once
// Authored panel grids and hair guides. Particle state belongs to a player, never to the shared model.
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <vector>
#include "hero_simd.h"

namespace gdl::hero {
struct Vec {
    float x=0,y=0,z=0;
    Vec operator+(Vec b) const { return {x+b.x,y+b.y,z+b.z}; }
    Vec operator-(Vec b) const { return {x-b.x,y-b.y,z-b.z}; }
    Vec operator*(float k) const { return {x*k,y*k,z*k}; }
    Vec& operator+=(Vec b) { return *this=*this+b; }
    Vec& operator-=(Vec b) { return *this=*this-b; }
};
inline float dot(Vec a,Vec b) { return a.x*b.x+a.y*b.y+a.z*b.z; }
inline Vec cross(Vec a,Vec b) { return {a.y*b.z-a.z*b.y,a.z*b.x-a.x*b.z,a.x*b.y-a.y*b.x}; }
inline float length(Vec a) { return std::sqrt(dot(a,a)); }
inline Vec unit(Vec a) { return a*(1.f/std::max(1.e-7f,length(a))); }
inline Vec limit(Vec a,float r) { return dot(a,a)>r*r?unit(a)*r:a; }
inline Vec mix(Vec a,Vec b,float t) { return a+(b-a)*t; }
inline bool finite(Vec a) { return std::isfinite(a.x)&&std::isfinite(a.y)&&std::isfinite(a.z); }
using Matrix=std::array<float,12>;
inline Vec rotate(const Matrix& m,Vec p) {
    return {m[0]*p.x+m[3]*p.y+m[6]*p.z,m[1]*p.x+m[4]*p.y+m[7]*p.z,m[2]*p.x+m[5]*p.y+m[8]*p.z};
}
inline Vec transform(const Matrix& m,Vec p) { return rotate(m,p)+Vec{m[9],m[10],m[11]}; }
// The same products and sums, in the same order, on whole vectors (lane 3 is unused).
inline F4 wide(Vec a,float w=0) { return F4{a.x,a.y,a.z,w}; }
inline Vec narrow(F4 a) { return {a[0],a[1],a[2]}; }
struct Matrix4 {
    F4 x,y,z,w;
    Matrix4()=default;
    explicit Matrix4(const Matrix& m):x{m[0],m[1],m[2],0},y{m[3],m[4],m[5],0},z{m[6],m[7],m[8],0},w{m[9],m[10],m[11],0}{}
    F4 rotate(const Vec& p) const { return x*splat(p.x)+y*splat(p.y)+z*splat(p.z); }
    F4 transform(const Vec& p) const { return rotate(p)+w; }
};
using Pose=std::array<Matrix,18>;
struct Patch { unsigned start,nx,ny,bone; bool wrap,hair; };
constexpr Patch sections[]={{0,9,17,16,false,false},{153,9,17,16,false,false},
                            {306,48,7,16,true,false},{642,28,9,3,false,true}};
constexpr unsigned count=894;
using Grid=std::array<Vec,count>;

// Air pressure across a sheet depends on its current orientation. A lock
// sheds flow along its length. Sample the same two neighbours for every
// substep, before integrating any guide, to avoid an order-dependent bias.
struct AirGuide {
    uint16_t along=0,across=0;
    Vec force(Vec p,Vec a,Vec b,Vec velocity,Vec wind,float scale,bool strand)const{
        Vec line=unit(a-p);
        Vec flow=limit(wind-velocity*(.54f/scale),6.f);
        if(strand){
            Vec normalFlow=flow-line*dot(flow,line);
            return normalFlow*(1.6f+.44f*length(normalFlow))+flow*.38f;
        }
        Vec n=unit(cross(a-p,b-p));
        float u=dot(flow,n);
        // Two sided pressure, plus drag even when a fold is edge-on.
        return n*(u*(1.38f+.63f*std::abs(u)))+flow*.58f;
    }
};

// Cloth and hair live in the moving frame of the body. How far a guide rides along when its resting place moves by step
// while the whole body travels by travel: only a small share of the travel, and a larger one of each limb's own swing, is
// left as lag. A running hero covers many times the length of a cape per second, and all of that as lag held the guides
// hard against their travel limit, where the cloth bunched up and snapped from side to side.
inline Vec carry_guide(Vec step,Vec travel,float free) {
    return travel*(1.f-.07f*free)+(step-travel)*(1.f-.2f*free);
}
// The pull home grows towards the travel limit, which is left as a stop for rare extremes.
inline float guide_strain(Vec away,float reach) { return 1.f+3.f*std::min(dot(away,away)/(reach*reach),1.5f); }

struct Capsule {
    Vec a,b;
    float radius;
    Vec nearest(Vec p) const {
        const Vec ab=b-a;
        return a+ab*std::clamp(dot(p-a,ab)/std::max(dot(ab,ab),1.e-9f),0.f,1.f);
    }
    void separate(Vec& p,Vec ref,float margin) const {
        Vec c=nearest(p),d=p-c;
        float target=radius+margin;
        if(dot(d,d)>=target*target)return;
        if(dot(d,d)<1.e-10f)d=ref-nearest(ref);
        if(dot(d,d)<1.e-10f)d={0,0,1};
        p=c+unit(d)*target;
    }
};
using Body=std::array<Capsule,10>;
// Contacts with overlapping colliders can push a point back into the previous one.
// First solve the local contact manifold. At a trapped fold, follow the outward ray
// to the exit of the union, avoiding oscillation between the two thighs.
template<std::size_t N>
inline void clear_surface(Vec& p,Vec rest,Vec outward,const std::array<Capsule,N>& body,int first,int end,float margin){
    for(int it=0;it<4;++it){
        bool moved=false;
        for(int j=first;j<end;++j){
            const auto& c=body[j];
            Vec d=p-c.nearest(p);
            float r=c.radius+margin;
            if(dot(d,d)<r*r*.9999f){
                c.separate(p,rest,margin);
                moved=true;
            }
        }
        if(!moved)return;
    }
    if(dot(outward,outward)<.5f)outward={0,1,0};
    for(int it=first;it<end;++it){
        bool done=true;
        for(int j=first;j<end;++j){
            const auto& c=body[j];
            Vec d=p-c.nearest(p);
            float r=c.radius+margin;
            if(dot(d,d)>=r*r*.999f)continue;
            float lo=0,hi=2*r+length(c.b-c.a)+.001f;
            for(int n=0;n<12;++n){
                float mid=.5f*(lo+hi);Vec q=p+outward*mid;
                Vec gap=q-c.nearest(q);
                if(dot(gap,gap)<r*r)lo=mid;else hi=mid;
            }
            p+=outward*hi;done=false;
        }
        if(done)break;
    }
}
// The distance test of Capsule::separate and clear_surface against a fixed set
// of capsules, four at a time. The per-capsule terms are evaluated once and the
// arithmetic is that of Capsule::nearest, so a clear point is exactly one that
// the scalar routines would leave unchanged.
template<std::size_t N>
struct ClearTest {
    struct Lanes { F4 ax,ay,az,dx,dy,dz,denom,radius; };
    std::array<Lanes,(N+3)/4> lanes;
    int count=0;
    ClearTest()=default;
    ClearTest(const std::array<Capsule,N>& body,int first,int end){
        for(int j=first;j<end;++j)add(body[j]);
    }
    void add(const Capsule& c){
        auto& l=lanes[count/4];
        // Unused lanes hold a point capsule far from everything.
        if(count%4==0)l={splat(1.e15f),{},{},{},{},{},splat(1.f),{}};
        const int k=count++%4;
        const Vec ab=c.b-c.a;
        l.ax[k]=c.a.x;l.ay[k]=c.a.y;l.az[k]=c.a.z;
        l.dx[k]=ab.x;l.dy[k]=ab.y;l.dz[k]=ab.z;
        l.denom[k]=std::max(dot(ab,ab),1.e-9f);
        l.radius[k]=c.radius;
    }
    // Whether p is outside every capsule grown by margin (slack scales the squared distance).
    bool outside(Vec p,float margin,float slack) const {
        const F4 px=splat(p.x),py=splat(p.y),pz=splat(p.z),grow=splat(margin),k=splat(slack);
        for(int j=0;j<(count+3)/4;++j){
            const auto& l=lanes[j];
            const F4 t=clamp4(((px-l.ax)*l.dx+(py-l.ay)*l.dy+(pz-l.az)*l.dz)/l.denom,0.f,1.f);
            const F4 x=px-(l.ax+l.dx*t),y=py-(l.ay+l.dy*t),z=pz-(l.az+l.dz*t);
            const F4 r=l.radius+grow;
            if(any4((I4)(x*x+y*y+z*z<r*r*k)))return false;
        }
        return true;
    }
    // separate(p,...,margin) of every capsule would return without changing p.
    bool untouched(Vec p,float margin) const { return outside(p,margin,1.f); }
    // clear_surface(p,...) with these capsules and margin would return without changing p.
    bool clear(Vec p,float margin) const { return outside(p,margin,.9999f); }
};
// Groups distance links four wide for the Gauss-Seidel passes. A link goes into
// the first group with room after the last group that touches either endpoint:
// links that share a guide keep their order, so a pass over the groups gives
// exactly the result of the one-by-one pass. Dependent groups stay up to three
// apart, so the processor can overlap them, as far as the groups still fill up.
// Unused lanes hold -1.
template<class Links>
inline std::vector<std::array<int,4>> schedule_links(const Links& links,size_t guides,unsigned gap=3){
    std::vector<std::array<int,4>> groups;
    std::vector<unsigned> after(guides),next;   // next: skips full groups
    std::vector<uint8_t> used;
    for(size_t i=0;i<links.size();++i){
        const auto& link=links[i];
        unsigned g=std::max(after[link.a],after[link.b]);
        while(g<groups.size()&&used[g]==4){
            if(next[g]<groups.size()&&used[next[g]]==4)next[g]=next[next[g]];
            g=next[g];
        }
        while(g>=groups.size()){groups.push_back({-1,-1,-1,-1});used.push_back(0);next.push_back(unsigned(groups.size()));}
        groups[g][used[g]++]=int(i);
        after[link.a]=after[link.b]=g+gap;
    }
    if(gap>1&&groups.size()*4*.85f>links.size())return schedule_links(links,guides,gap-1);
    return groups;
}
// Four links: their ends as vectors and the gaps between them as lanes.
struct LinkEnds {
    F4 a[4],b[4],d[4],x,y,z;
    LinkEnds(const F4* p,const uint16_t* i,const uint16_t* j){
        for(int k=0;k<4;++k){a[k]=p[i[k]];b[k]=p[j[k]];d[k]=b[k]-a[k];}
        x=d[0];y=d[1];z=d[2];F4 w=d[3];
        transpose4(x,y,z,w);
    }
    // Move the ends of link k along its gap: a by gap*f*u, b back by gap*f*v.
    template<int k>
    void move(F4* p,const uint16_t* i,const uint16_t* j,F4 f,F4 u,F4 v) const {
        const F4 c=d[k]*__builtin_shufflevector(f,f,k,k,k,k);
        p[i[k]]=a[k]+c*__builtin_shufflevector(u,u,k,k,k,k);
        p[j[k]]=b[k]-c*__builtin_shufflevector(v,v,k,k,k,k);
    }
    void apply(F4* p,const uint16_t* i,const uint16_t* j,F4 f,F4 u,F4 v) const {
        move<0>(p,i,j,f,u,v);move<1>(p,i,j,f,u,v);move<2>(p,i,j,f,u,v);move<3>(p,i,j,f,u,v);
    }
};
// unit() of four vectors at once, written back to consecutive Vecs.
inline void store_units(F4 a,F4 b,F4 c,F4 d,Vec* out){
    transpose4(a,b,c,d);
    const F4 k=splat(1.f)/max4(splat(1.e-7f),sqrt4(a*a+b*b+c*c));
    a*=k;b*=k;c*=k;d=F4{};
    transpose4(a,b,c,d);
    out[0]=narrow(a);out[1]=narrow(b);out[2]=narrow(c);out[3]=narrow(d);
}
// Points as lanes, for support tests along many directions.
struct PointLanes {
    std::vector<F4> x,y,z;
    size_t count=0;
    void clear(){x.clear();y.clear();z.clear();count=0;}
    void add(Vec p){
        // A started group repeats its first point in the lanes still unused.
        if(count%4==0){x.push_back(splat(p.x));y.push_back(splat(p.y));z.push_back(splat(p.z));}
        else{x.back()[count%4]=p.x;y.back()[count%4]=p.y;z.back()[count%4]=p.z;}
        ++count;
    }
    F4 along(size_t group,Vec axis) const { return x[group]*splat(axis.x)+y[group]*splat(axis.y)+z[group]*splat(axis.z); }
    float highest(Vec axis,float floor) const {
        F4 h=splat(floor);
        for(size_t i=0;i<x.size();++i)h=max4(h,along(i,axis));
        return std::max(std::max(h[0],h[1]),std::max(h[2],h[3]));
    }
    float lowest(Vec axis,float ceiling) const {
        F4 l=splat(ceiling);
        for(size_t i=0;i<x.size();++i)l=min4(l,along(i,axis));
        return std::min(std::min(l[0],l[1]),std::min(l[2],l[3]));
    }
};
// p=goal+limit(p-goal,reach) for four guides. Lane 3 of each goal holds its reach.
inline void limit_travel(F4* x,const F4* goal){
    F4 gx=goal[0],gy=goal[1],gz=goal[2],r=goal[3],px=x[0],py=x[1],pz=x[2],pw=x[3];
    transpose4(gx,gy,gz,r);transpose4(px,py,pz,pw);
    const F4 dx=px-gx,dy=py-gy,dz=pz-gz,d2=dx*dx+dy*dy+dz*dz;
    const I4 apart=(I4)(d2>r*r);
    if(any4(apart)){
        const F4 k=splat(1.f)/max4(splat(1.e-7f),sqrt4(d2));
        px=gx+select4(apart,dx*k*r,dx);py=gy+select4(apart,dy*k*r,dy);pz=gz+select4(apart,dz*k*r,dz);
    }else{px=gx+dx;py=gy+dy;pz=gz+dz;}
    transpose4(px,py,pz,pw);
    x[0]=px;x[1]=py;x[2]=pz;x[3]=pw;
}
inline Body colliders(const Pose& m,float s) {
    auto segment=[&](int j, Vec a,Vec b,float r){
        return Capsule{transform(m[j],a),transform(m[j],b),r*s};
    };
    return {{
        segment(6,{-.25f,2.70f,.20f},{-.443f,1.62f,.88f},.322f),
        segment(12,{.26f,2.70f,-.156f},{.70f,1.49f,-.09f},.322f),
        segment(7,{-.44f,1.60f,.89f},{-.661f,.43f,.77f},.244f),
        segment(13,{.70f,1.47f,-.09f},{.416f,.43f,-.53f},.244f),
        segment(16,{-.18f,2.71f,.18f},{.18f,2.71f,-.074f},.341f),
        segment(1,{.076f,3.27f,.108f},{.157f,4.09f,.20f},.422f),
        segment(1,{-.33f,4.17f,.632f},{.67f,4.17f,-.131f},.31f),
        segment(3,{.185f,4.83f,.389f},{.185f,5.107f,.389f},.274f),
        segment(8,{-.428f,4.19f,.72f},{-.80f,3.387f,.868f},.264f),
        segment(14,{.69f,4.21f,-.18f},{.78f,3.41f,-.65f},.266f)
    }};
}

struct Cloth {
    struct Link { uint16_t a,b; float rest,k; };
    std::vector<Link> links;
    struct alignas(16) Group { uint16_t a[4],b[4]; F4 rest,k,u,v; };
    std::vector<Group> groups;   // the links with a free end, scheduled four wide
    static constexpr unsigned lanes=(count+3)/4*4;
    Grid pos{},velocity{},anchor{},previous{},offset{};
    std::array<AirGuide,count> air{};
    std::array<float,count> free{};
    Body last_body{};
    float time=-1, remainder=0, scale=1;
    unsigned steps=0;
    // Cloth and hair physics off (settings hero_physics): no simulation, zero guide offsets. rested restarts the solver
    // from the body once it is switched on again.
    bool rigid=false, rested=false;
    static constexpr float dt=1.f/120.f;
    Grid bound{};
    // Travel limit of a fully free guide: cape, skirt, hair.
    static float reach_of(unsigned i){return i<306?.52f:i<642?.144f:.262f;}
    static Vec centre(const Grid& g){Vec sum{};for(const Vec& p:g)sum+=p;return sum*(1.f/count);}
    void bind(const Grid& bind) {
        // Every cut restarts from the same fitted grid.
        if(!links.empty()&&std::memcmp(&bound,&bind,sizeof bound)==0)return;
        bound=bind;
        links.clear();
        for(auto patch:sections) {
            auto id=[&](unsigned x,unsigned y){return uint16_t(patch.start+y*patch.nx+x%patch.nx);};
            auto edge=[&](uint16_t a,uint16_t b,float k){
                links.push_back({a,b,length(bind[a]-bind[b]),k});
            };
            for(unsigned y=0;y<patch.ny;++y) for(unsigned x=0;x<patch.nx;++x) {
                const auto i=id(x,y);
                air[i]={id(x,y?y-1:1),id(x?x-1:(patch.wrap?patch.nx-1:1),y)};
                // Clamp the crown, the waistband and the two rows beneath the buckle.
                free[i]=std::clamp((float(y)-(patch.ny==17?1.f:0.f))/(patch.ny-1),0.f,1.f);
                if(y+1<patch.ny)edge(i,id(x,y+1),.94f);
                if(y+2<patch.ny)edge(i,id(x,y+2),patch.hair?.35f:.22f);
                if(patch.hair)continue;  // neighboring locks must be able to separate
                if(x+1<patch.nx||patch.wrap){
                    edge(i,id(x+1,y),.91f);
                    if(y+1<patch.ny){
                        edge(i,id(x+1,y+1),.46f);
                        edge(id(x+1,y),id(x,y+1),.46f);
                    }
                }
                if(x+2<patch.nx||patch.wrap)edge(i,id(x+2,y),.19f);
            }
        }
        std::vector<Link> moving;
        for(auto link:links)if(free[link.a]+free[link.b]>0)moving.push_back(link);
        groups.clear();
        for(const auto& g:schedule_links(moving,count)){
            // Guide `count` is a spare at rest: both ends of an unused lane.
            Group out{{count,count,count,count},{count,count,count,count},splat(1),{},splat(1),splat(1)};
            for(int j=0;j<4;++j)if(g[j]>=0){
                const auto& link=moving[g[j]];
                out.a[j]=link.a;out.b[j]=link.b;out.rest[j]=link.rest;out.k[j]=link.k;
                out.u[j]=free[link.a];out.v[j]=free[link.b];
            }
            groups.push_back(out);
        }
    }
    void update(const Grid& bind,const Pose& pose,float now,Vec wind) {
        // A player slot can switch Warrior variants. Each has a different
        // fitted grid, so the old rest lengths expire with the pose history.
        if(rigid){
            scale=std::clamp(length(rotate(pose[16],{1,0,0})),.08f,8.f);
            offset.fill({});
            time=now;remainder=0;rested=true;
            return;
        }
        if(rested){time=-1;rested=false;}
        if(time<0||links.empty())this->bind(bind);
        const float s=std::clamp(length(rotate(pose[16],{1,0,0})),.08f,8.f);
        const Body body=colliders(pose,s);
        Grid target;
        for(auto q:sections) for(unsigned i=q.start;i<q.start+q.nx*q.ny;++i)
            target[i]=transform(pose[q.bone],bind[i]);
        const float elapsed=now-time;
        bool reset=time<0||elapsed<0||elapsed>.1f||std::abs(s-scale)>.16f*s||
                   length(target[0]-anchor[0])>2.5f*s||length(target[642]-anchor[642])>2.5f*s;
        if(reset){
            pos=previous=anchor=target;
            velocity.fill({});
            last_body=body;
            time=now;
            remainder=0;
            scale=s;
        }
        if(!reset&&elapsed>0) {
            const float total=remainder+elapsed;
            int n=std::min(13,int((total+1.e-7f)/dt));
            Grid goal,before;
            for(int pass=0;pass<n;++pass){
                float t=std::clamp(((pass+1)*dt-remainder)/elapsed,0.f,1.f);
                Body swept;
                for(size_t k=0;k<body.size();++k)
                    swept[k]={mix(last_body[k].a,body[k].a,t),mix(last_body[k].b,body[k].b,t),body[k].radius};
                for(unsigned i=0;i<count;++i)goal[i]=mix(anchor[i],target[i],t);
                const Vec travel=centre(goal)-centre(previous);
                // Carry every guide before any of them samples its neighbours.
                for(unsigned i=0;i<count;++i)if(free[i])pos[i]+=carry_guide(goal[i]-previous[i],travel,free[i]);
                before=pos;
                for(unsigned i=0;i<count;++i){
                    const float w=free[i];
                    const bool hair=i>=642,skirt=i>=306&&!hair;
                    if(!w){pos[i]=goal[i];continue;}
                    const float gust=.79f+.21f*std::sin((time+elapsed*t)*5.4f+goal[i].x*.94f+goal[i].z*.62f+goal[i].y*2.f);
                    const auto& g=air[i];
                    Vec drag=g.force(before[i],before[g.along],before[g.across],velocity[i],wind*gust,s,hair);
                    const Vec force=drag*(hair?1.12f:skirt?.54f:.91f)+Vec{0,hair?-8.f:-19.5f,0};
                    const float spring=(skirt?142.f:hair?75.f:43.f)+80.f*(1-w);
                    const Vec away=goal[i]-pos[i];
                    const Vec accel=away*(spring*guide_strain(away,reach_of(i)*s*w))+force*(s*w);
                    // Dampen the sewn rows and roots more than loose tips.
                    float damping=hair?.884f+.066f*w:.928f+.028f*w;
                    // Viscous coupling between adjacent locks dies away at the
                    // tips. The roots share motion without tying the ends.
                    Vec speed=velocity[i];
                    if(hair&&w<1.f){
                        unsigned other=(i-642)%28==27?i:i+1;
                        Vec nearby=(velocity[g.across]+velocity[other])*.5f;
                        speed=mix(speed,nearby,.12f*(1-w));
                    }
                    pos[i]+=speed*(dt*damping)+accel*(dt*dt);
                }
                // The constraint passes work on padded copies. Lane 3 of a goal is the guide's travel limit.
                std::array<F4,lanes> x{},reach{};
                for(unsigned i=0;i<count;++i){
                    x[i]=wide(pos[i]);
                    reach[i]=wide(goal[i],reach_of(i)*s*free[i]);
                }
                const ClearTest<10> legs(swept,0,6),head(swept,5,10);
                // Gauss-Seidel distance constraints: warp, weft, diagonal shear and second-neighbor bending.
                const F4 size=splat(s),tiny=splat(1.e-7f);
                for(int it=0;it<5;++it) {
                    for(const auto& g:groups){
                        const LinkEnds e(x.data(),g.a,g.b);
                        const F4 len=sqrt4(e.x*e.x+e.y*e.y+e.z*e.z);
                        const F4 f=select4((I4)(len<tiny),F4{},(len-g.rest*size)*g.k/((g.u+g.v)*len));
                        e.apply(x.data(),g.a,g.b,f,g.u,g.v);
                    }
                    for(unsigned i=0;i<lanes;i+=4)limit_travel(&x[i],&reach[i]);
                    if(it==1||it==4)for(unsigned i=0;i<count;++i) if(free[i]){
                        // A small air gap covers the render surface between samples. Do not dislodge pins.
                        const bool hair=i>=642;
                        const float margin=(hair?.024f:.036f)*s;
                        const Vec p=narrow(x[i]);
                        if((hair?head:legs).untouched(p,margin))continue;
                        Vec corrected=p;
                        for(unsigned k=hair?5:0;k<(hair?10:6);++k)swept[k].separate(corrected,goal[i],margin);
                        x[i]=wide(p+limit(corrected-p,.045f*s*free[i]));
                    }
                }
                // Limit strain before feeding corrected positions back as velocity. The final
                // render surface handles remaining contact thickness independently of the cage.
                const F4 stretch=splat(1.08f),one=splat(1.f);
                for(int it=0;it<3;++it)for(const auto& g:groups){
                    const LinkEnds e(x.data(),g.a,g.b);
                    const F4 r=g.rest*size*stretch,d2=e.x*e.x+e.y*e.y+e.z*e.z;
                    const I4 over=(I4)(d2>r*r);
                    if(!any4(over))continue;
                    const F4 f=select4(over,(one-r/sqrt4(d2))/(g.u+g.v),F4{});
                    e.apply(x.data(),g.a,g.b,f,g.u,g.v);
                }
                for(unsigned i=0;i<count;++i)if(free[i])pos[i]=narrow(x[i]);
                for(unsigned i=0;i<count;++i){
                    if(!finite(pos[i]))pos[i]=goal[i];
                    velocity[i]=free[i]?limit((pos[i]-before[i])*(1.f/dt),14*s):Vec{};
                }
                previous=goal;
                ++steps;
            }
            remainder=std::max(0.f,total-n*dt);
            time=now; anchor=target; last_body=body; scale=s;
        }
        const Vec travel=centre(anchor)-centre(previous);
        for(unsigned i=0;i<count;++i) {
            // Skinning already follows the current joint. Only extrapolate the
            // guide's motion relative to that joint between fixed ticks. Limit
            // corrections when a new animation key arrives just before a tick.
            const Vec since=anchor[i]-previous[i];
            const Vec relative=velocity[i]*remainder+carry_guide(since,travel,free[i])-since;
            offset[i]=free[i]?pos[i]-previous[i]+limit(relative,28.f*s*remainder):Vec{};
        }
    }
};
} // namespace gdl::hero
