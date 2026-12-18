#ifndef GDL_PRESENTATION_EFFECTS_H
#define GDL_PRESENTATION_EFFECTS_H
#include "settings.h"
#include <array>
#include <cstdint>
#include <memory>
#include <vector>

namespace gdl {
struct PresentationRect { float x=0,y=0,width=0,height=0; };
// Integer scaling uses whole native-pixel multiples. Below 1x it falls back
// to a centred fit, keeping the complete image visible in small windows.
PresentationRect presentation_rect(int output_width,int output_height,int source_width,int source_height,const PcSettings&);
class PresentationEffects {
public:
    PresentationEffects();
    ~PresentationEffects();
    // Host-only RGBA postprocessing. It never writes the guest framebuffer.
    // An empty effects selection returns the original pointer and pitch.
    const void *process(const void *rgba,int width,int height,int pitch,const PcSettings&);
    int output_pitch() const {return pitch_;}
private:
    std::vector<uint8_t> image_,scratch_;
    struct Workers;
    std::unique_ptr<Workers> workers_;
    std::array<std::vector<float>,4> luma_rows_;
    std::array<uint8_t,256> gamma_lut_{},scanline_lut_{};
    float lut_gamma_=-1,lut_scanline_=-1;
    int pitch_=0;
};
}
#endif
