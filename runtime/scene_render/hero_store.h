#pragma once
// The fitted hero packs of this process, read and baked once. A pack is 30 to 40 MB to read and check, so the renderers
// share it: a renderer rebuilt for changed options, or a player who comes back, does not read it again. Everything here may
// run on any thread; a finished pack never changes.
#include "hero_dress.h"
#include "viewmodel.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <filesystem>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace gdl::hero {
struct Pack {
    std::unique_ptr<const Model> warrior;             // one of the two
    std::unique_ptr<const ensemble::Model> outfit;
    unsigned held=0;                                  // attachment id of the held item
    std::vector<uint8_t> cavity;                      // per vertex: baked contact shade, light energy in the high bits
    float glow=0;
    unsigned focus_bone=0,book=0,fuse=0;
    std::array<unsigned,2> focus{};
    bool has_focus=false;

    size_t size()const{return warrior?warrior->points.size():outfit->vertices.size();}
    const std::vector<uint32_t>& indices()const{return warrior?warrior->indices:outfit->indices;}
    bool held_vertex(unsigned i)const{return (warrior?warrior->points[i].bone[0]:outfit->vertices[i].bone)==held;}
};

// Bake soft contact shade once from the fitted mesh. Probe the outward
// hemisphere at two distances in bind space. This follows the skin and
// avoids screen-space noise around eyebrows, seams and the rolled collar.
template<class Points>
std::vector<uint8_t> bake_cavities(const Points& points){
    constexpr int side=128;
    std::vector<uint8_t> occupied(side*side*side);
    auto grid=[](Vec p){return p*16.f+Vec{64,10,64};};
    auto index=[](Vec p){
        int x=int(p.x),y=int(p.y),z=int(p.z);
        return (unsigned(x)<side&&unsigned(y)<side&&unsigned(z)<side)?(z*side+y)*side+x:-1;
    };
    for(auto& v:points){
        int k=index(grid(v.p));
        if(k>=0)occupied[k]=1;
    }
    std::vector<uint8_t> out(points.size());
    for(size_t i=0;i<points.size();++i){
        auto& v=points[i];
        Vec p=grid(v.p),n=unit(v.n);
        Vec s=unit(cross(n,std::abs(n.y)<.9f?Vec{0,1,0}:Vec{1,0,0}));
        Vec t=cross(n,s);
        int sum=0;
        for(Vec dir:{n*1.7f,n*1.35f+s,n*1.35f-s,n*1.35f+t,n*1.35f-t}){
            int a=index(p+dir),b=index(p+dir*1.82f);
            sum+=a>=0&&occupied[a]?2:b>=0&&occupied[b]?1:0;
        }
        out[i]=uint8_t(sum);
    }
    return out;
}

// Cavities, the local light mask and the points the effects follow.
inline void bake_pack(Pack& a,unsigned cls,unsigned colour){
    a.cavity=a.warrior?bake_cavities(a.warrior->points):bake_cavities(a.outfit->vertices);
    // Bake a local light mask into the spare high bits once. The optional
    // item is culled with its glow and follows the actual hand transform.
    a.focus_bone=(cls==7||cls==15)?13:a.held;
    a.has_focus=false;
    // The Jester and Hyena carry a wand on the left hand. The item
    // in the throwing hand can disappear independently of the wand.
    if(cls==2||cls==6||cls==7||cls==10||cls==14||cls==15){
        unsigned bone=a.focus_bone;
        Vec origin=a.outfit->bind_pivot[bone];
        Vec center=origin;
        float radius=.14f,elongation=0;
        switch(cls){
        case 2:
            center={1.065f,5.34f,.56f};
            if(!a.outfit->spell.empty()){
                auto& shaft=a.outfit->contacts.front();
                center=origin+unit(shaft.b-shaft.a)*1.875f;
            }
            radius=.34f;elongation=.52f;a.glow=4.f+colour;break;
        case 6:  center={.96f,5.09f,.61f};radius=.21f;elongation=.44f;a.glow=2;break;
        case 7:  center=origin+Vec{0,.036f,-.011f}+unit({0,1,.391f})*1.918f;
                 radius=.19f;elongation=.36f;a.glow=2;break;
        case 10: center={1.056f,5.302f,.513f};radius=.47f;a.glow=1;break;
        case 14: center={.912f,4.916f,.598f};radius=.29f;elongation=.62f;a.glow=2;break;
        case 15: center={-.9f,3.48f,1.98f};radius=.18f;a.glow=3;break;
        }
        Vec axis=unit(center-origin);
        if(cls==14)center+=axis*.27f;
        // Sample opposite faces of the crystal from the final skinned
        // buffer. This includes grip corrections made after bone posing.
        float nearest=radius*radius*4;
        float gutter=1.e6f;
        for(size_t i=0;i<a.cavity.size();i++){
            auto& pt=a.outfit->vertices[i];
            if((cls==7||cls==15)&&pt.bone==a.held&&
               (!a.fuse||pt.p.y>a.outfit->vertices[a.fuse].p.y))a.fuse=unsigned(i);
            if(cls==10&&pt.bone==17){
                Vec offset=pt.p-(a.outfit->bind_pivot[17]+Vec{-.085f,.291f,.125f});
                if(dot(offset,offset)<gutter){gutter=dot(offset,offset);a.book=unsigned(i);}
            }
            if(pt.bone!=bone)continue;
            Vec d=pt.p-center;
            if(dot(d,d)<nearest){
                nearest=dot(d,d);
                a.has_focus=true;
                a.focus[0]=unsigned(i);
            }
            d-=axis*(dot(axis,d)*elongation);
            float fade=std::clamp(1.f-length(d)/radius,0.f,1.f);
            bool jewel=cls<8?pt.metal==1:pt.metal==3;
            float energy=jewel?std::min(1.f,fade*1.85f):fade*fade*.55f;
            a.cavity[i]|=uint8_t(std::lround(energy*15.f)<<4);
        }
        if(a.has_focus){
            Vec opposite=center*2-a.outfit->vertices[a.focus[0]].p;
            float best=1.e6f;
            for(unsigned i=0;i<a.outfit->vertices.size();++i){
                auto& pt=a.outfit->vertices[i];
                if(pt.bone!=bone)continue;
                Vec d=pt.p-opposite;
                if(dot(d,d)<best){best=dot(d,d);a.focus[1]=i;}
            }
        }
    }else{
        // An edge glint belongs on the outer silhouette of the item.
        // Choose it only once, including the short green Archer rig.
        auto origin=a.warrior?a.warrior->pivot[a.held]:a.outfit->bind_pivot[a.held];
        float reach=.04f;
        for(unsigned i=0;i<a.cavity.size();++i)if(a.held_vertex(i)){
            auto d=(a.warrior?a.warrior->points[i].p:a.outfit->vertices[i].p)-origin;
            if(dot(d,d)>reach){reach=dot(d,d);a.focus={i,i};a.has_focus=true;}
        }
    }
    // Values 0..10 in the low nibble are ordinary cavity samples.
    // The remaining five values identify the heart and four orbits.
    if(a.outfit)for(unsigned i:a.outfit->spell)
        a.cavity[i]=uint8_t(11+a.outfit->vertices[i].guide[0]);
}

class PackStore {
public:
    struct Key{unsigned cls=0,colour=0;};
    // Never destroyed: a loading thread may outlive main().
    static PackStore& shared(){static auto* store=new PackStore;return *store;}
    // The pack of this file; null when it is missing or damaged. Reads it on the calling thread unless it is kept.
    std::shared_ptr<const Pack> get(const std::filesystem::path& path,unsigned cls,unsigned colour,unsigned held){
        if(auto kept=find(path))return kept;
        auto pack=std::make_shared<Pack>();
        pack->held=held;
        if(cls==0){
            auto model=std::make_unique<Model>();
            if(!model->load(path))return nullptr;
            pack->warrior=std::move(model);
        }else{
            auto model=std::make_unique<ensemble::Model>();
            if(!model->load(path,cls,colour))return nullptr;
            pack->outfit=std::move(model);
        }
        bake_pack(*pack,cls,colour);
        if(auto kept=find(path))return kept;     // another renderer was as fast
        std::lock_guard lock(mutex_);
        kept_.insert(kept_.begin(),Entry{path,{cls,colour},pack});
        if(kept_.size()>kKept)kept_.resize(kKept);
        return pack;
    }
    // What was asked for last, newest first: a new renderer loads these before its first picture.
    std::vector<Key> recent(){
        std::lock_guard lock(mutex_);
        std::vector<Key> keys;
        for(const auto& e:kept_)keys.push_back(e.key);
        return keys;
    }
private:
    static constexpr size_t kKept=4;      // one per player; about 35 to 45 MB each. Packs in use live on past this.
    struct Entry{std::filesystem::path path;Key key;std::shared_ptr<const Pack> pack;};
    std::shared_ptr<const Pack> find(const std::filesystem::path& path){
        std::lock_guard lock(mutex_);
        for(auto it=kept_.begin();it!=kept_.end();++it)if(it->path==path){
            std::rotate(kept_.begin(),it,it+1);
            return kept_.front().pack;
        }
        return nullptr;
    }
    std::mutex mutex_;
    std::vector<Entry> kept_;
};
} // namespace gdl::hero
