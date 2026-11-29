#ifndef GDL_IMPORT_MOVIE_FRAMES_H
#define GDL_IMPORT_MOVIE_FRAMES_H
// HD movies (docs/HD_MOVIES.md): the link between the scene renderer and the HD movie decoder
// (runtime/movie_playback.h), header-only so the renderer has no pack or WebP dependency.
//
// The scene renderer draws the movie blit (BlitClass kBlitMovie) with the HD frame in place of the arcade
// texture, so placement, fades, widescreen backdrop, post effects and the game's text over the movie are
// exactly those of the original; the soundtrack is the game's own. The platform layer installs `hd_frame_hook`;
// when the hook is absent, the setting is Original or the frame is not decoded yet, the arcade texture is drawn.
#include <atomic>
#include <chrono>
#include <cstdint>
#include <memory>
#include <vector>
namespace gdl::movies {
struct HdFrame {
    std::shared_ptr<const std::vector<uint8_t>> rgba; // width * height * 4 bytes, alpha 255
    uint32_t width=0,height=0;
    int32_t frame=-1;   // the frame these pixels are (the newest decoded one at or before the frame asked for)
};
// Render thread: the HD pixels for frame `frame` of movie `name` (folder on the disk, e.g. "movie_garm"), or false.
// Never blocks: it also asks the decoder for this frame and the ones after it.
using HdFrameHook=bool(*)(const char *name,int32_t frame,HdFrame &out);
inline std::atomic<HdFrameHook> hd_frame_hook{nullptr};
// Set by the scene renderer every frame it draws (steady clock, ms): while it is recent, the renderer shows the
// HD frames itself and the platform's fallback overlay (software presenter, scene renderer off) stays off.
inline std::atomic<int64_t> renderer_heartbeat_ms{0};
inline int64_t now_ms(){
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
}
}
#endif
