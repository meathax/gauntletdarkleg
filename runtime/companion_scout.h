#pragma once
// The squad's shared memory of a level, and where a companion could go next.
// Ground is a graph of coarse cells joined by steps the caller's Walk really
// made, so every distance here is a walking distance and a thin wall between
// two rooms separates them. No guest RAM, no clock, no random numbers.
#include "companion_intent.h"
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <unordered_map>
#include <vector>

namespace gdl::companion {
class ScoutMap {
public:
    static constexpr std::size_t MAX_PLACES=16;
    static constexpr int WALK_CALLS=160;            // hard cap on Walk calls in one propose()
    static constexpr int RECHECK_CALLS=64;         // share of them spent on ground already known
    static constexpr int MAX_VISITS=1600;           // cells taken from the queue by one search
    static constexpr std::size_t MAX_GROUND=8192;   // cells remembered
    static constexpr std::size_t MAX_FOES=64,MAX_FAILED=64;
    static constexpr unsigned REFRESH=10;           // frames a finished proposal is reused
    static constexpr unsigned REFRESH_PARTIAL=2;    // the same while the search is still growing
    static constexpr unsigned DEFER=6;              // frames a search may wait for a mate's
    static constexpr unsigned RECHECK_BLOCKED=90;   // frames until a shut way (door, gate) is tried again
    static constexpr unsigned RECHECK_OPEN=300;
    static constexpr unsigned FOE_MEMORY=450;       // a creature wanders off within 15 s
    static constexpr unsigned FAIL_FIRST=150;       // doubles with every further failure
    static constexpr unsigned FAIL_DOUBLINGS=4;
    static constexpr unsigned FAIL_FORGIVEN=5400;   // quiet time after which the count starts again
    static constexpr float STOREY=2.f;              // floors closer than this in one cell are the same floor
    static constexpr float DEFAULT_RANGE=16.f;      // when View::max_range is not set
    static constexpr float RANGE_SLACK=1.35f;       // nothing is proposed beyond max_range times this
    static constexpr float HORIZON=56.f;            // longest walk considered
    static constexpr float MIN_WALK=3.f;            // closer than this is not going anywhere
    static constexpr float SPACING=4.5f;            // between two proposals
    static constexpr float CLAIM=9.f;               // reach of a mate's claim on ground
    static constexpr float HEADING_FADE=600.f;      // frames
    static constexpr float KEEP_OFF=3.f;            // stay off the exit or key itself: it is the human's
    static constexpr float BRANCH=6.f;              // walk from the leader that names the branch taken

    void reset(){*this=ScoutMap{};}

    void observe(unsigned frame,const Vec& hero,bool leader,float sight=10.f){
        if(!usable(hero))return;
        make_room();
        const int own=record(hero,frame);
        Ground& g=ground[std::size_t(own)];
        g.walked[leader?0:1]=g.seen[leader?0:1]=frame+1;
        // Only ground joined to the hero, and not round a corner, counts as seen.
        const int from=g.reached?own:nearest(hero);
        if(from>=0){
            flood(near_by,{{from,0.f}},sight);
            for(const int i:near_by.order){
                Ground& q=ground[std::size_t(i)];
                if(near_by.at(i)>1.2f*flat(q.at,hero)+pitch)continue;
                q.seen[leader?0:1]=frame+1;q.touched=frame;
            }
        }
        // Someone stands where a creature was last seen, and it is not there.
        for(std::size_t i=0;i<foes.size();)
            if(!foes[i].spawner&&age(frame,foes[i].frame)>30&&flat(foes[i].at,hero)<4.f&&
               std::fabs(foes[i].at.y-hero.y)<STOREY){foes.erase(foes.begin()+std::ptrdiff_t(i));++version;}
            else ++i;
    }

    void saw_foe(unsigned frame,std::uint32_t id,const Vec& at,bool spawner){
        if(!usable(at))return;
        for(auto& f:foes)if(f.id==id){f.at=at;f.frame=frame;f.spawner=spawner;return;}
        if(foes.size()>=MAX_FOES){
            // Oldest creature first; a spawner only when nothing else is left.
            auto old=std::min_element(foes.begin(),foes.end(),[](const Sighting& a,const Sighting& b){
                return a.spawner!=b.spawner?b.spawner:a.frame<b.frame;});
            if(old->spawner&&!spawner)return;
            foes.erase(old);
        }
        foes.push_back({id,at,frame,spawner});++version;
    }
    void foe_gone(std::uint32_t id){
        const auto end=std::remove_if(foes.begin(),foes.end(),[&](const Sighting& f){return f.id==id;});
        if(end!=foes.end()){foes.erase(end,foes.end());++version;}
    }

    void failed(unsigned frame,std::uint32_t place_key){
        Failure* f=nullptr;
        for(auto& q:failures)if(q.key==place_key)f=&q;
        if(f&&frame<f->until)return;   // one failure reported by several frames or mates
        if(!f){
            if(failures.size()>=MAX_FAILED)
                failures.erase(std::min_element(failures.begin(),failures.end(),
                    [](const Failure& a,const Failure& b){return a.until<b.until;}));
            failures.push_back({});f=&failures.back();f->key=place_key;
            for(const auto& g:ground)if(g.reached&&g.key==place_key){f->at=g.at;f->placed=true;break;}
        }else if(frame-f->until>FAIL_FORGIVEN)f->count=0;
        f->until=frame+(FAIL_FIRST<<std::min(f->count,FAIL_DOUBLINGS));
        ++f->count;++version;
    }

    // Walk: bool(const Vec& from,const Vec& to,Vec& landed,float& cost). to.y is only a hint (the height walked from);
    // landed is the floor reached. May be called every decision: the answer is reused for a few frames.
    template<class Walk> void propose(const View& v,const Vec* objective,float step,Walk&& walk,std::vector<Place>& out){
        out.clear();
        if(!usable(v.self)||!usable(v.leader)||!(step>0))return;
        step=std::clamp(step,1.f,4.f);
        if(step!=pitch){ground.clear();columns.clear();for(auto& c:cache)c={};pitch=step;}
        if(v.leader_heading.x!=0||v.leader_heading.z!=0){
            heading=unit(v.leader_heading.x,v.leader_heading.z);headed=v.frame;
        }
        Cache& c=cache[v.seat&3u];
        if(fresh(c,v,objective)){out=c.places;return;}
        // One search a frame for the whole squad, as long as the last answer still serves.
        if(c.valid&&searched&&v.frame==last_search&&v.frame>=c.frame&&v.frame-c.frame<REFRESH+DEFER&&
           c.version==version&&flat(c.self,v.self)<8.f&&std::fabs(c.self.y-v.self.y)<STOREY){out=c.places;return;}
        searched=true;last_search=v.frame;
        make_room();

        const float range=v.max_range>0?v.max_range:DEFAULT_RANGE;
        const float apart=std::max(v.leader_walk,flat(v.self,v.leader));
        calls=WALK_CALLS;rechecks=RECHECK_CALLS;partial=false;
        const int start=explore(v,std::min(HORIZON,apart+range*RANGE_SLACK),walk);
        if(start>=0)rank(v,objective,range,c.places,out);
        c.valid=true;c.partial=partial;c.frame=v.frame;c.version=version;c.self=v.self;c.leader=v.leader;
        c.aimed=objective!=nullptr;c.objective=objective?*objective:Vec{};c.claims=claims(v);c.places=out;
    }

    // For tests and the decision log.
    std::size_t ground_count() const {return ground.size();}
    std::size_t foe_count() const {return foes.size();}
    int walk_calls() const {return WALK_CALLS-calls;}   // used by the last search
    bool complete() const {return !partial;}            // the last search was not cut by a cap

private:
    struct Ground {
        Vec at;
        std::uint32_t key=0;
        int cx=0,cz=0,below=-1;            // next record of the same column
        int link[8]={-1,-1,-1,-1,-1,-1,-1,-1};
        float cost[8]={};
        std::uint8_t known=0;              // links tried since `checked`
        bool reached=false;                // Walk landed here
        unsigned checked=0,touched=0;
        unsigned seen[2]={},walked[2]={};  // leader, companions: frame+1, 0 never
    };
    struct Sighting {std::uint32_t id;Vec at;unsigned frame;bool spawner;};
    struct Failure {std::uint32_t key=0;Vec at;bool placed=false;unsigned count=0,until=0;};
    struct Cache {
        bool valid=false,partial=false,aimed=false;
        unsigned frame=0,version=0;
        std::uint32_t claims=0;
        Vec self,leader,objective;
        std::vector<Place> places;
    };
    struct Dir {float x=0,z=0;};
    struct Seed {int cell;float cost;};
    struct Open {float cost;int cell;};
    struct Search {                        // walking distances from some ground
        std::vector<float> cost;
        std::vector<int> via,order;
        void begin(std::size_t n){cost.assign(n,-1.f);via.assign(n,-1);order.clear();}
        float at(int i) const {return i>=0&&std::size_t(i)<cost.size()?cost[std::size_t(i)]:-1.f;}
    };
    static constexpr int DX[8]={0,1,1,1,0,-1,-1,-1},DZ[8]={-1,-1,0,1,1,1,0,-1};

    float pitch=2.f;
    Dir heading;                           // the leader's last, kept while it stands
    unsigned headed=0;
    std::vector<Ground> ground;
    std::unordered_map<std::uint64_t,int> columns;   // looked up only, never iterated
    std::vector<Sighting> foes;
    std::vector<Failure> failures;
    Cache cache[4];
    unsigned version=0,last_search=0;
    bool searched=false;
    int calls=0,rechecks=0;
    bool partial=false;
    Search mine,lead,aim,hunted,near_by;
    std::vector<Open> open;

    static bool usable(const Vec& v){return std::fabs(v.x)<1e5f&&std::fabs(v.y)<1e5f&&std::fabs(v.z)<1e5f;}
    static float flat(const Vec& a,const Vec& b){return std::hypot(a.x-b.x,a.z-b.z);}
    static Dir unit(float x,float z){const float d=std::hypot(x,z);return d>0.01f?Dir{x/d,z/d}:Dir{};}
    static unsigned age(unsigned now,unsigned then){return now>then?now-then:0;}
    static std::uint64_t column(int cx,int cz){return std::uint64_t(std::uint32_t(cx))<<32|std::uint32_t(cz);}
    int grid(float v) const {return int(std::floor(v/pitch));}
    static std::uint32_t name(int cx,int cz,float y){
        const auto key=(std::uint32_t(cx)&0xFFFu)<<20|(std::uint32_t(cz)&0xFFFu)<<8|
            (std::uint32_t(std::lround(y/STOREY))&0xFFu);
        return key?key:0xFFFFFFFFu;        // 0 means no place
    }

    int find(int cx,int cz,float y,bool reached=false) const {
        const auto it=columns.find(column(cx,cz));
        int best=-1;float gap=STOREY;
        for(int i=it==columns.end()?-1:it->second;i>=0;i=ground[std::size_t(i)].below){
            const Ground& g=ground[std::size_t(i)];
            const float d=std::fabs(g.at.y-y);
            if(d<gap&&(g.reached||!reached)){gap=d;best=i;}
        }
        return best;
    }
    int record(const Vec& at,unsigned frame){
        const int cx=grid(at.x),cz=grid(at.z);
        int i=find(cx,cz,at.y);
        if(i<0){
            i=int(ground.size());
            Ground g;g.at=at;g.cx=cx;g.cz=cz;
            const auto [slot,added]=columns.try_emplace(column(cx,cz),i);
            if(!added){g.below=slot->second;slot->second=i;}
            ground.push_back(g);
        }
        ground[std::size_t(i)].touched=frame;
        return i;
    }
    // Reached ground under or beside a point, for things that never walked the graph themselves.
    int nearest(const Vec& p) const {
        const int cx=grid(p.x),cz=grid(p.z);
        int best=find(cx,cz,p.y,true);
        if(best>=0)return best;
        float gap=1e9f;
        for(int d=0;d<8;++d){
            const int i=find(cx+DX[d],cz+DZ[d],p.y,true);
            if(i<0)continue;
            const float g=flat(ground[std::size_t(i)].at,p);
            if(g<gap){gap=g;best=i;}
        }
        return best;
    }
    // Forget the half not used for longest once the memory is nearly full.
    void make_room(){
        if(ground.size()+std::size_t(WALK_CALLS)+1<MAX_GROUND)return;
        std::vector<int> by_age(ground.size()),moved(ground.size(),-1);
        for(std::size_t i=0;i<by_age.size();++i)by_age[i]=int(i);
        std::sort(by_age.begin(),by_age.end(),[&](int a,int b){
            const unsigned ta=ground[std::size_t(a)].touched,tb=ground[std::size_t(b)].touched;
            return ta!=tb?ta>tb:a<b;});
        by_age.resize(MAX_GROUND/2);
        std::sort(by_age.begin(),by_age.end());
        std::vector<Ground> kept;
        kept.reserve(MAX_GROUND);
        for(const int i:by_age){moved[std::size_t(i)]=int(kept.size());kept.push_back(ground[std::size_t(i)]);}
        columns.clear();
        for(std::size_t i=0;i<kept.size();++i){
            Ground& g=kept[i];
            for(int d=0;d<8;++d)if(g.link[d]>=0){
                g.link[d]=moved[std::size_t(g.link[d])];
                if(g.link[d]<0)g.known=std::uint8_t(g.known&~(1u<<d));
            }
            g.below=-1;
            const auto [slot,added]=columns.try_emplace(column(g.cx,g.cz),int(i));
            if(!added){g.below=slot->second;slot->second=int(i);}
        }
        ground.swap(kept);
    }

    template<class Walk> bool walked(const Vec& from,const Vec& to,Vec& landed,float& cost,Walk& walk){
        if(calls<=0){partial=true;return false;}
        --calls;
        landed=to;cost=0;
        if(!walk(from,to,landed,cost)||!usable(landed))return false;
        if(!(cost>0))cost=flat(from,landed)+0.3f*std::fabs(landed.y-from.y);
        return true;
    }
    // One step into a cell. A passage narrower than the cell may miss its centre, so try both sides of it too.
    template<class Walk> int enter(const Vec& from,int cx,int cz,int dx,int dz,unsigned frame,float& cost,Walk& walk){
        const Vec centre{(float(cx)+0.5f)*pitch,from.y,(float(cz)+0.5f)*pitch};
        Vec tries[4];int count=0;
        const int old=find(cx,cz,from.y,true);
        if(old>=0)tries[count++]=ground[std::size_t(old)].at;
        if(old<0||flat(centre,tries[0])>0.1f*pitch)tries[count++]=centre;
        if(!dx||!dz){
            const float side=0.25f*pitch;
            tries[count++]={centre.x+(dx?0:side),from.y,centre.z+(dx?side:0)};
            tries[count++]={centre.x-(dx?0:side),from.y,centre.z-(dx?side:0)};
        }
        for(int t=0;t<count;++t){
            Vec landed;
            if(!walked(from,tries[t],landed,cost,walk)){if(calls<=0)break;continue;}
            const int known=find(grid(landed.x),grid(landed.z),landed.y,true);
            if(known>=0&&flat(ground[std::size_t(known)].at,landed)>0.1f*pitch){
                // A thin wall can split one cell: the two halves must really meet.
                Vec met;float extra;
                if(!walked(landed,ground[std::size_t(known)].at,met,extra,walk)||
                   std::fabs(met.y-ground[std::size_t(known)].at.y)>=STOREY)continue;
                cost+=extra;
            }
            const int i=record(landed,frame);
            Ground& g=ground[std::size_t(i)];
            if(!g.reached){g.reached=true;g.at=landed;g.key=name(g.cx,g.cz,landed.y);}
            return i;
        }
        return -1;
    }
    template<class Walk> void expand(int i,unsigned frame,Walk& walk){
        bool again=false;
        {
            Ground& g=ground[std::size_t(i)];
            g.touched=frame;
            if(g.known==0xFF){
                bool shut=false;
                for(int d=0;d<8;d+=2)shut|=g.link[d]<0;
                if(age(frame,g.checked)<(shut?RECHECK_BLOCKED:RECHECK_OPEN))return;
                // Old links stay in use until their turn comes: rechecking must not shorten the view.
                if(rechecks<=0)return;
                g.known=0;again=true;
            }
            if(!g.known)g.checked=frame;
        }
        const int before=calls;
        for(int pass=0;pass<2;++pass)for(int d=pass;d<8;d+=2){
            const Ground g=ground[std::size_t(i)];   // enter() may move the records
            if(g.known>>d&1u)continue;
            int to=-1;float cost=0;
            // Both sides of a diagonal must be open, as in the route planner.
            if(!pass||(g.link[d-1]>=0&&g.link[(d+1)&7]>=0))
                to=enter(g.at,g.cx+DX[d],g.cz+DZ[d],DX[d],DZ[d],frame,cost,walk);
            if(to<0&&calls<=0){partial=true;return;}
            Ground& now=ground[std::size_t(i)];
            now.link[d]=to==i?-1:to;now.cost[d]=cost;now.known=std::uint8_t(now.known|1u<<d);
            if(to<0||to==i)continue;
            // Level ground is walked both ways: spare the call from the other side.
            Ground& q=ground[std::size_t(to)];
            const int back=(d+4)&7;
            if(q.cx==now.cx+DX[d]&&q.cz==now.cz+DZ[d]&&std::fabs(q.at.y-now.at.y)<1.f&&!(q.known>>back&1u)){
                if(!q.known)q.checked=frame;
                q.link[back]=i;q.cost[back]=cost;q.known=std::uint8_t(q.known|1u<<back);
            }
        }
        if(again)rechecks-=before-calls;
    }

    void push(float cost,int cell){
        open.push_back({cost,cell});
        std::push_heap(open.begin(),open.end(),later);
    }
    Open pop(){
        std::pop_heap(open.begin(),open.end(),later);
        const Open o=open.back();open.pop_back();return o;
    }
    static bool later(const Open& a,const Open& b){return a.cost!=b.cost?a.cost>b.cost:a.cell>b.cell;}
    void relax(Search& s,const Open& o,float limit){
        const Ground& g=ground[std::size_t(o.cell)];
        if(s.cost.size()<ground.size()){s.cost.resize(ground.size(),-1.f);s.via.resize(ground.size(),-1);}
        for(int d=0;d<8;++d){
            const int to=g.link[d];
            if(to<0)continue;
            const float cost=o.cost+g.cost[d];
            float& best=s.cost[std::size_t(to)];
            if(cost>limit||(best>=0&&cost>=best-0.0001f))continue;
            best=cost;s.via[std::size_t(to)]=o.cell;push(cost,to);
        }
    }
    void settle(Search& s,float limit,int visits){
        while(!open.empty()&&visits-->0){
            const Open o=pop();
            if(o.cost>s.at(o.cell))continue;
            s.order.push_back(o.cell);
            relax(s,o,limit);
        }
        open.clear();
    }
    // Distances over ground already known; no Walk calls.
    void flood(Search& s,const std::vector<Seed>& from,float limit){
        s.begin(ground.size());open.clear();
        for(const Seed& q:from)if(q.cost<=limit&&(s.at(q.cell)<0||q.cost<s.at(q.cell))){
            s.cost[std::size_t(q.cell)]=q.cost;push(q.cost,q.cell);
        }
        settle(s,limit,MAX_VISITS);
    }
    template<class Walk> int explore(const View& v,float limit,Walk& walk){
        open.clear();
        const int cx=grid(v.self.x),cz=grid(v.self.z);
        float cost=0;
        int start=enter(v.self,cx,cz,0,0,v.frame,cost,walk);
        for(int d=0;d<8&&start<0&&calls>0;++d)start=enter(v.self,cx+DX[d],cz+DZ[d],DX[d],DZ[d],v.frame,cost,walk);
        if(start<0)return -1;
        mine.begin(ground.size());
        mine.cost[std::size_t(start)]=cost;push(cost,start);
        int visits=MAX_VISITS;
        while(!open.empty()){
            if(visits--<=0){partial=true;break;}
            const Open o=pop();
            if(o.cost>mine.at(o.cell))continue;
            mine.order.push_back(o.cell);
            expand(o.cell,v.frame,walk);
            relax(mine,o,limit);
            if(o.cell!=start||mine.order.size()>1)continue;
            // The hero need not pass the middle of its own cell first.
            for(const int to:ground[std::size_t(start)].link)if(to>=0){
                const Vec& q=ground[std::size_t(to)].at;
                const float direct=flat(v.self,q)+0.3f*std::fabs(q.y-v.self.y);
                float& best=mine.cost[std::size_t(to)];
                if(direct<best){best=direct;push(direct,to);}
            }
        }
        open.clear();
        return start;
    }

    std::uint32_t claims(const View& v) const {
        std::uint32_t h=2166136261u;
        for(const Mate& m:v.mates){
            const bool claim=m.active&&(m.goal==Goal::Scout||m.goal==Goal::Wait);
            h=(h^(claim?name(grid(m.place.x),grid(m.place.z),m.place.y):m.active?1u:0u))*16777619u;
        }
        return h;
    }
    bool fresh(const Cache& c,const View& v,const Vec* objective) const {
        return c.valid&&v.frame>=c.frame&&v.frame-c.frame<(c.partial?REFRESH_PARTIAL:REFRESH)&&c.version==version&&
            flat(c.self,v.self)<3.5f&&std::fabs(c.self.y-v.self.y)<STOREY&&flat(c.leader,v.leader)<3.5f&&
            c.aimed==(objective!=nullptr)&&(!objective||flat(*objective,c.objective)<0.5f)&&c.claims==claims(v);
    }

    float novelty_of(const Ground& g,unsigned frame) const {
        const unsigned walked=std::max(g.walked[0],g.walked[1]),seen=std::max(g.seen[0],g.seen[1]);
        auto stale=[&](unsigned then,float span){return std::min(1.f,float(age(frame,then-1))/span);};
        if(walked)return 0.05f+0.35f*stale(walked,1800.f);
        if(seen)return 0.3f+0.3f*stale(seen,900.f);
        return 1.f;
    }
    // Opposite ways out of a fork part within a few steps of the leader.
    int branch(int i) const {
        while(i>=0&&lead.at(i)>BRANCH){
            const int up=lead.via[std::size_t(i)];
            if(up<0)break;
            i=up;
        }
        return lead.at(i)>=0.5f*BRANCH?i:-1;
    }
    void rank(const View& v,const Vec* objective,float range,const std::vector<Place>& before,std::vector<Place>& out){
        const float limit=range*RANGE_SLACK;
        // A leader that has stood for long may go anywhere next.
        const float sure=std::max(0.35f,1.f-float(age(v.frame,headed))/HEADING_FADE);
        const int leader=nearest(v.leader);
        std::vector<Seed> seeds;
        if(leader>=0)seeds.push_back({leader,flat(ground[std::size_t(leader)].at,v.leader)});
        flood(lead,seeds,limit);

        seeds.clear();
        const int target=objective&&usable(*objective)?nearest(*objective):-1;
        if(target>=0)seeds.push_back({target,0.f});
        flood(aim,seeds,HORIZON);
        const bool routed=leader>=0&&aim.at(leader)>=0;   // otherwise the straight line has to do

        seeds.clear();
        foes.erase(std::remove_if(foes.begin(),foes.end(),[&](const Sighting& f){
            return !f.spawner&&age(v.frame,f.frame)>FOE_MEMORY;}),foes.end());
        for(const Sighting& f:foes){
            const int at=nearest(f.at);
            if(at>=0)seeds.push_back({at,f.spawner?0.f:2.f+4.f*float(age(v.frame,f.frame))/float(FOE_MEMORY)});
        }
        constexpr float SCENT=9.f;
        flood(hunted,seeds,SCENT);

        struct Claim {Vec at;int branch;};
        Claim taken[4];int mates=0;
        for(unsigned i=0;i<4;++i){
            const Mate& m=v.mates[i];
            if(!m.active||i==v.seat||(m.goal!=Goal::Scout&&m.goal!=Goal::Wait&&m.goal!=Goal::Hunt))continue;
            const Vec at=m.goal==Goal::Hunt?m.at:m.place;
            const int cell=nearest(at);
            taken[mates++]={at,cell>=0&&lead.at(cell)>=0?branch(cell):-1};
        }

        std::vector<Place> all;
        all.reserve(mine.order.size());
        for(const int i:mine.order){
            const Ground& g=ground[std::size_t(i)];
            const float walk=mine.at(i);
            if(!g.reached||walk<MIN_WALK)continue;
            float away=lead.at(i);
            if(away<0){
                if(leader>=0&&!partial)continue;      // the leader cannot walk there within range
                away=std::max(flat(g.at,v.leader),v.leader_walk>0?std::fabs(walk-v.leader_walk):0.f);
            }
            if(away>=limit)continue;
            if(objective&&flat(g.at,*objective)<KEEP_OFF&&std::fabs(g.at.y-objective->y)<STOREY+1.f)continue;

            float sour=1.f;
            for(const Failure& f:failures)if(v.frame<f.until){
                if(f.key==g.key){sour=0;break;}
                if(f.placed&&flat(f.at,g.at)<1.6f*pitch&&std::fabs(f.at.y-g.at.y)<STOREY)sour=0.35f;
            }
            if(sour<=0)continue;

            float fresh=0;int ways=0;
            for(const int q:g.link)if(q>=0){fresh+=novelty_of(ground[std::size_t(q)],v.frame);++ways;}
            const float own=novelty_of(g,v.frame);
            const float novelty=ways?0.5f*own+0.5f*fresh/float(ways):own;

            // Half by position, half by the way the route leaves the leader: ground ahead on
            // the map can still mean turning round.
            const int way=lead.at(i)>=0?branch(i):-1;
            const Dir line=unit(g.at.x-v.leader.x,g.at.z-v.leader.z);
            const Dir exit=way>=0?unit(ground[std::size_t(way)].at.x-v.leader.x,ground[std::size_t(way)].at.z-v.leader.z):line;
            const float ahead=0.5f*sure*(line.x*heading.x+line.z*heading.z+exit.x*heading.x+exit.z*heading.z);

            const float reach=std::min(1.f,away/(0.45f*range));
            // Going forward into a known dead end is no progress.
            float base=0.5f*novelty+0.28f*(0.5f+0.5f*ahead)*(0.4f+0.6f*novelty)+0.12f*reach;
            float whole=0.9f;
            if(objective){
                const float from=routed&&aim.at(i)>=0?aim.at(leader):flat(v.leader,*objective);
                const float to=routed&&aim.at(i)>=0?aim.at(i):flat(g.at,*objective);
                base+=0.2f*(0.5f+0.5f*std::clamp((from-to)/range,-1.f,1.f));whole+=0.2f;
            }
            float value=0.75f*base/whole;                 // the rest is for known foes
            if(hunted.at(i)>=0)value+=0.35f*(1.f-hunted.at(i)/SCENT);

            float claimed=0;
            for(int m=0;m<mates;++m){
                if(std::fabs(taken[m].at.y-g.at.y)<STOREY+1.f)
                    claimed=std::max(claimed,1.f-flat(taken[m].at,g.at)/CLAIM);
                if(way>=0&&taken[m].branch>=0&&
                   flat(ground[std::size_t(way)].at,ground[std::size_t(taken[m].branch)].at)<4.f)
                    claimed=std::max(claimed,0.45f);
            }
            value*=sour*(1.f-0.6f*claimed)*(1.f-0.4f*std::max(0.f,-ahead))*(1.f-0.15f*std::min(1.f,walk/HORIZON));
            if(away>range)value*=std::max(0.f,0.5f*(limit-away)/(limit-range));
            value*=0.92f+0.01f*float(ways);           // clear of walls and ledges
            for(const Place& p:before)if(p.key==g.key){value+=0.03f;break;}   // settle on one spot of a room
            all.push_back({g.at,std::clamp(value,0.f,1.f),walk,g.key});
        }
        std::sort(all.begin(),all.end(),[](const Place& a,const Place& b){
            return a.value!=b.value?a.value>b.value:a.key<b.key;});
        std::vector<Place> picked;
        for(const Place& s:all){
            if(picked.size()>=MAX_PLACES)break;
            bool near=false;
            for(const Place& p:picked)near|=flat(p.at,s.at)<SPACING&&std::fabs(p.at.y-s.at.y)<STOREY&&
                std::fabs(p.walk-s.walk)<2.f*SPACING;
            if(!near)picked.push_back(s);
        }
        out=std::move(picked);
    }
};
}
