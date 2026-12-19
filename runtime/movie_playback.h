#ifndef GDL_MOVIE_PLAYBACK_H
#define GDL_MOVIE_PLAYBACK_H
// HD movies at playback (docs/HD_MOVIES.md). The game is not changed: MoviePlayFrame
// (0x80053C58) keeps uploading its 256 x 256 frame into the movie blit, and every renderer keeps drawing it.
// The simulation thread reports, from guest RAM (read only), which movie frame that blit shows and its fade;
// the platform layer then draws the same frame of the HD set (movie_pack.h, decoded on a worker
// thread) in the picture's 4:3 rectangle, pillarboxed, under the menus, tinted by the blit's fade. So the
// frame timing, the fades and the rate stay the game's own.
//
// Text the game prints over a movie (the CREDITS counter of the attract screens, the version lines over
// movie 0, the 3dfx message) stays visible: the box of each queued text line is left out of the Enhanced
// frame, so the game's own picture (original frame and text) shows there. The soundtrack is the game's own
// (the sound CPU plays it as before). HD movies = Original (setting `hd_movies`) or no pack: nothing is drawn.
#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <cstring>
#include <cstdint>
#include <filesystem>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>
struct ImTextureData;
namespace gdl::movies {struct HdFrame;}
namespace gdl {

struct MovieShown {
    bool valid=false;       // a movie blit is up with a known movie and frame
    std::string name;       // folder on the disk: "movie_garm"
    int32_t frame=-1;       // texture index (= frame of textures.rom)
    int fade=255;           // blit transparency: 0 opaque .. 255 invisible
    uint32_t elapsed=0;     // MoviePlay.elapsed: changes every logic frame while MoviePlayFrame runs
    uint32_t rate=0;        // MovieDef.rate, before enough reports arrive to measure the cadence
    uint64_t cycles=0;      // game time of the report (250 MHz cycles)
    bool text=false;        // the game prints text this frame (over the movie)
    // Rows (arcade screen, 0..384 from the top) of the text lines over the movie: left out of the Enhanced frame.
    // Boxes (arcade screen 512 x 384, rows from the top) of the text lines over the movie: left out of the
    // Enhanced frame.
    struct Box {int16_t x0,y0,x1,y1;};
    static constexpr int kMaxBoxes=24;
    int boxes=0;Box box[kMaxBoxes]={};
    int reject=0;           // diagnostics: which test failed (0 = none)
    uint32_t raw[4]={};     // diagnostics: model, blit, frame, movie
    int text_count=0;
};

// Guest addresses (src/game/movie.h, runtime/scene/scene_capture.cpp).
namespace movie_guest {
constexpr uint32_t kFonts=0x80204330u,kFontSpace=0x80204380u,kTextQueue=0x802053C8u,kMovies=0x8015463Cu,kMovie=0x8021CEA0u,kPlay=0x80192500u,kTextCount=0x80208758u,kTextLastCount=0x8020875Cu;
constexpr int kMovieCount=36;
}
// Reads the movie on the screen. `word(address)` returns the aligned 32-bit guest word (little-endian
// guest); it must return 0 for an unmapped address. Read only.
template<class Word> MovieShown read_movie_shown(Word word,uint64_t cycles) {
    using namespace movie_guest;
    MovieShown s;s.cycles=cycles;
    auto byte=[&](uint32_t a)->uint32_t{return (word(a&~3u)>>((a&3u)*8))&0xFFu;};
    const uint32_t model=word(kPlay),blit=word(kPlay+4),elapsed=word(kPlay+8);
    const int32_t frame=int32_t(word(kPlay+12)),movie=int32_t(word(kMovie));
    s.raw[0]=model;s.raw[1]=blit;s.raw[2]=uint32_t(frame);s.raw[3]=uint32_t(movie);
    s.reject=1;
    if(blit<0x80000000u||blit>=0x80800000u||movie<0||movie>=kMovieCount||frame<0)return s;
    // The blit is drawn (byte +4 zero) and still shows the movie model (texture word: model << 16).
    s.reject=2;
    if(byte(blit+4)!=0||(word(blit)>>16)!=(model&0xFFFFu))return s;
    s.reject=3;
    const uint32_t def=kMovies+uint32_t(movie)*0x28u;
    const uint32_t first=word(def+4),last=word(def+8);
    if(int32_t(frame)<int32_t(first)||int32_t(frame)>int32_t(last))return s;
    const uint32_t str=word(def);
    if(str<0x80000000u||str>=0x80800000u)return s;
    std::string path;
    for(uint32_t i=0;i<48;++i){const char c=char(byte(str+i));if(!c)break;path+=c;}
    s.reject=4;
    if(path.rfind("movies/",0)!=0||path.size()<8)return s;
    s.reject=0;
    s.name=path.substr(7);s.frame=frame;s.fade=int(byte(blit+5));s.elapsed=elapsed;s.rate=word(def+12);
    const int32_t tc=int32_t(word(kTextCount)),tl=int32_t(word(kTextLastCount));
    s.text_count=std::max(tc,tl);
    s.text=s.text_count>0;
    // Text queue (MBFlushText 0x800AE304, as runtime/scene/scene_capture.cpp reads it): entries of 0x2C bytes,
    // x +0 (left), y +4 (rows from the top), string +0xC, x scale +0x10, advance +0x14, y scale +0x18 (floats),
    // font +0x20, transparency +0x28; glyph records of 0x28 bytes (width +0xC, height +0xE) in the font table.
    // Each line's box: from x over its glyphs, y plus and minus the tallest glyph, 2 pixels of margin.
    auto f32=[&](uint32_t a){const uint32_t v=word(a);float f;std::memcpy(&f,&v,4);return f;};
    auto s16=[&](uint32_t a){const uint32_t v=word(a&~3u);return int(int16_t((a&2u)?(v>>16):(v&0xFFFFu)));};
    for(int k=0;k<std::min(s.text_count,300);++k){
        const uint32_t e=kTextQueue+uint32_t(k)*0x2Cu,sp=word(e+0xC);
        if(byte(e+0x28)>=255||sp<0x80000000u||sp>=0x80800000u||!byte(sp))continue;
        const int32_t y=int32_t(word(e+4)),font=int32_t(word(e+0x20));
        float xscale=f32(e+0x10),adv=f32(e+0x14),yscale=f32(e+0x18);
        if(!(xscale>0.0f&&xscale<16.0f))xscale=1.0f;
        if(!(adv>0.0f&&adv<16.0f))adv=1.0f;
        if(!(yscale>0.0f&&yscale<16.0f))yscale=1.0f;
        double x=double(int32_t(word(e))),x0=x,x1=x;int h=16;
        const uint32_t fp=(font>=0&&font<20)?word(kFonts+4u*uint32_t(font)):0;
        if(fp>=0x80000000u&&fp<0x80800000u){
            const uint32_t glyphs=word(fp+4),count=word(fp+8);
            const double space=double(int32_t(word(kFontSpace+4u*uint32_t(font))));
            int tallest=0;
            for(uint32_t i=0;i<200;++i){
                const uint32_t ch=byte(sp+i);if(!ch)break;if(ch>=count)continue;
                const uint32_t g=glyphs+ch*0x28u;const int gw=s16(g+0xC),gh=s16(g+0xE);
                if(gw==0){if(ch==0x20)x+=space*adv;continue;}
                x0=std::min(x0,x);x1=std::max(x1,x+double(gw)*xscale);tallest=std::max(tallest,gh);
                x+=double(gw)*adv;
            }
            if(tallest>0&&tallest<128)h=int(float(tallest)*yscale+0.5f);
        }else x1=x0+512;   // unknown font: the whole row
        // Clamped to the int16 range before the cast (guest x/y are raw 32-bit words): same boxes for every on-screen value.
        const int64_t ya=int64_t(y)-h-2,yb=int64_t(y)+h+2;
        MovieShown::Box b{int16_t(std::clamp(x0-2,0.0,32767.0)),int16_t(std::clamp<int64_t>(ya,0,32767)),
                          int16_t(std::clamp(x1+2,-32768.0,512.0)),int16_t(std::clamp<int64_t>(yb,-32768,384))};
        if(b.x1<=b.x0||b.y1<=b.y0)continue;
        bool merged=false;   // overlapping boxes become one
        for(int q=0;q<s.boxes;++q){auto &o=s.box[q];
            if(b.x0<=o.x1&&b.x1>=o.x0&&b.y0<=o.y1&&b.y1>=o.y0){o.x0=std::min(o.x0,b.x0);o.y0=std::min(o.y0,b.y0);o.x1=std::max(o.x1,b.x1);o.y1=std::max(o.y1,b.y1);merged=true;break;}}
        if(!merged&&s.boxes<MovieShown::kMaxBoxes)s.box[s.boxes++]=b;
    }
    s.valid=true;
    return s;
}

class MovieOverlay {
public:
    MovieOverlay();
    ~MovieOverlay();
    MovieOverlay(const MovieOverlay&)=delete;
    MovieOverlay &operator=(const MovieOverlay&)=delete;
    // UI thread: loads the HD movies manifest of `folder` (movie_pack.h enhanced_folder(); none: nothing drawn).
    void load_pack(const std::filesystem::path &folder);
    bool available() const;
    // Setting `hd_movies`: true for Enhanced.
    void set_enabled(bool enhanced);
    bool enabled() const {return enabled_;}
    // Simulation thread, once per host poll.
    void submit(const MovieShown &shown);
    // UI thread, before the ImGui frame starts: whether draw() will draw now.
    bool active();
    // UI thread, inside an ImGui frame (after NewFrame): updates the texture and draws the frame into the
    // background draw list. `integer` and the display pixel size choose the 4:3 rectangle like the picture.
    void draw(bool integer_scaling);
    // Must be called with the ImGui context current, before it is destroyed.
    void shutdown_imgui();
    // Scene renderer (import/movie_frames.h hd_frame_hook, render thread): the HD frame for `frame` of `name`, never
    // waiting for the decoder except for the first frame of a movie (so the arcade frame never shows in between).
    bool hd_frame(const char *name,int32_t frame,movies::HdFrame &out);
    // Diagnostics: what is shown ("" when nothing), and a per-movie-start log line (GDL_MOVIE_LOG=1).
    std::string showing() const;
    // GDL_MOVIE_TEST_CAPTURE: the frame (of the movie now shown) at which a check captures, and the name of
    // the picture; empty when none is due. Taken once per movie and frame.
    std::string capture_due();
private:
    struct Decoded {std::string name;int32_t frame=-1;int width=0,height=0;std::shared_ptr<const std::vector<uint8_t>> rgba;};
    const Decoded *decoded(const std::string &name,int32_t frame) const; // mutex held, never a future frame
    void worker();
    // decode: the frame is wanted decoded (also while the blit is still invisible, so it is ready when the fade starts);
    // otherwise drawn by this overlay (visible, and the scene renderer is not drawing the HD frames itself).
    bool want(MovieShown &out,bool decode=false) const;
    void request(const std::string &name,int32_t frame);
    mutable std::mutex mutex_;std::condition_variable cv_;
    bool stale() const;   // the shown movie has not advanced for too long (mutex_ held)
    std::atomic<bool> shown_valid_{false};   // shown_.valid, for submit's early return without the lock
    MovieShown shown_;uint32_t last_elapsed_=0;uint64_t last_change_=0,change_interval_=0;std::string last_name_;int last_reject_=-1;uint32_t last_raw_blit_=0;
    std::map<std::string,unsigned> frames_;std::filesystem::path folder_;
    bool enabled_=false;
    std::string request_name_;int32_t request_frame_=-1;
    std::vector<Decoded> ready_;     // decoded frames (requested and prefetched)
    std::map<std::string,Decoded> first_; // the first frame of every movie, decoded ahead when the pack loads (no wait at a movie start)
    std::thread thread_;bool stop_=false;
    // UI thread only.
    std::unique_ptr<ImTextureData> texture_;std::string tex_name_;int32_t tex_frame_=-1;bool registered_=false;
    // Replaced textures (frame size changed): still registered so the backend sees WantDestroy and frees its copy;
    // unregistered and deleted in draw() once their Status is Destroyed.
    std::vector<std::unique_ptr<ImTextureData>> retired_;
    std::string showing_;
    uint64_t draws_=0,behind_draws_=0;int32_t max_behind_=0; // playback lag: draws that showed an older frame than the game
    // Scene renderer requests (hd_frame): served, served an older frame, decoded on the spot (movie start), refused.
    uint64_t hd_served_=0,hd_behind_=0,hd_sync_=0,hd_refused_=0;int32_t hd_max_behind_=0;
    std::string captures_dir_;std::vector<int> capture_frames_;std::map<std::string,int> captured_;
};
}
#endif
