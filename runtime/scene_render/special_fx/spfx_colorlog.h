#pragma once
// special_fx per-piece colour log (fxcore5): makes the rim-hue gate (effect colour within 10 degrees of the art palette)
// measurable per move. Off unless GDL_SPFX_COLOR_LOG=<path> (a file, written from the start of the run) or GDL_SPFX_LOG>=4
// (to stderr). Plain text, one record per line, colours as linear 0..1 rgb (hue / saturation are left to the reader):
//   F <frame> <game time> <quality>                                         once per frame (core, after finish)
//   E <frame> <emitter> <category> <class> <tier> <part> <weight> <owner> <move lead> <rank> <flags> <intensity>
//     <screen radius px> <entry> <recipe> art <r g b> rim <r g b> core <r g b> light <r g b>
//       art   = the rim colour extracted from the piece's own texture (before any recipe palette / hue_shift)
//       rim   = the rim colour the layers get (after the recipe palette / hue_shift)
//       core  = the core colour the layers get
//       light = the colour of the piece's L2 light (and hero rim sheen tint) before the saturation clamp
//   G <frame> <emitter> <kind> <count> <brightness> rim <r g b> core <r g b>    one per emitted L3 particle group: the
//       colours the particles are drawn with (rim after the layer's element correction)
// The reader (build/agent_fxcore5/metric.py) joins E and G records of a frame by emitter index.

#include <cstdio>
#include <cstdlib>

namespace gdl::spfx {

inline std::FILE* spfx_color_log() {
    static std::FILE* const f = [] () -> std::FILE* {
        if (const char* p = std::getenv("GDL_SPFX_COLOR_LOG"); p && *p) {
            std::FILE* x = std::fopen(p, "w");
            if (x) std::setvbuf(x, nullptr, _IOFBF, 1 << 16);
            else std::fprintf(stderr, "spfx: GDL_SPFX_COLOR_LOG %s cannot be written\n", p);
            return x;
        }
        const char* l = std::getenv("GDL_SPFX_LOG");
        return l && std::atoi(l) >= 4 ? stderr : nullptr;
    }();
    return f;
}

} // namespace gdl::spfx
