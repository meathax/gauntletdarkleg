#ifndef GDL_COLOUR_ASSIST_H
#define GDL_COLOUR_ASSIST_H
// Colour-blind assist (settings colour_assist; agent options_extras, 2026-11-26). Header only, no dependencies.
//
// One fixed 3x3 matrix per deficiency, applied by the presenter to the final picture and the HUD in linear light
// (runtime/gpu/presenter.cpp picture_controls, runtime/post/post_chain.cpp for the CRT path). Each matrix has the form
// I + E (I - S), where S simulates the deficiency (Machado, Oliveira and Fernandes 2009, severity 1.0, linear RGB) and
// E moves the lost part of a colour into channels the viewer still sees. E was searched (build receipt, 20000 random
// steps) for the largest smallest CIE76 distance between the four arcade player colours (red, blue, yellow, green, as
// the HUD and the party pop-ups draw them) as the viewer sees them, with greys kept grey, the four colours inside the
// gamut and the matrix as close to identity as the gain allows. tests/options_extras_tests.cpp checks the result.
#include <array>
#include <cmath>
#include <string>

namespace gdl::colour_assist {

using Matrix=std::array<float,9>; // row-major, linear RGB
enum class Mode { Off, Protanopia, Deuteranopia, Tritanopia };

inline Mode mode_of(const std::string &value){
    return value=="protanopia"?Mode::Protanopia:value=="deuteranopia"?Mode::Deuteranopia:value=="tritanopia"?Mode::Tritanopia:Mode::Off;
}
inline constexpr Matrix identity(){return {1,0,0, 0,1,0, 0,0,1};}
// What a viewer with the deficiency sees (Machado 2009, severity 1).
inline constexpr Matrix simulation(Mode mode){
    switch(mode){
    case Mode::Protanopia:  return {0.152286f,1.052583f,-0.204868f, 0.114503f,0.786281f,0.099216f, -0.003882f,-0.048116f,1.051998f};
    case Mode::Deuteranopia:return {0.367322f,0.860646f,-0.227968f, 0.280085f,0.672501f,0.047413f, -0.011820f,0.042940f,0.968881f};
    case Mode::Tritanopia:  return {1.255528f,-0.076749f,-0.178779f, -0.078411f,0.930809f,0.147602f, 0.004733f,0.691367f,0.303900f};
    default:return identity();
    }
}
// The assist transform the presenter applies.
inline constexpr Matrix correction(Mode mode){
    switch(mode){
    case Mode::Protanopia:  return {1.0008f,0.0021f,-0.0028f, -0.0477f,1.0041f,0.0436f, -0.0421f,0.0483f,0.9938f};
    case Mode::Deuteranopia:return {0.5925f,0.5506f,-0.1431f, -0.0585f,1.0878f,-0.0293f, -0.0430f,0.0645f,0.9784f};
    case Mode::Tritanopia:  return {0.9839f,-0.0393f,0.0554f, -0.0600f,1.4288f,-0.3687f, 0.0139f,-0.0210f,1.0072f};
    default:return identity();
    }
}

struct Rgb { float r=0,g=0,b=0; };
inline Rgb apply(const Matrix &m,Rgb c){
    return {m[0]*c.r+m[1]*c.g+m[2]*c.b, m[3]*c.r+m[4]*c.g+m[5]*c.b, m[6]*c.r+m[7]*c.g+m[8]*c.b};
}
inline float clamp01(float v){return v<0?0:v>1?1:v;}
// 8-bit display value -> linear light (gamma 2.2, as the presenter's picture controls) and back.
inline Rgb linear(int r,int g,int b){return {std::pow(r/255.0f,2.2f),std::pow(g/255.0f,2.2f),std::pow(b/255.0f,2.2f)};}
inline Rgb display(Rgb c){return {std::pow(clamp01(c.r),1/2.2f),std::pow(clamp01(c.g),1/2.2f),std::pow(clamp01(c.b),1/2.2f)};}
// CIELAB (D65) of a linear sRGB colour, and the CIE76 distance.
struct Lab { float l=0,a=0,b=0; };
inline Lab lab(Rgb c){
    c={clamp01(c.r),clamp01(c.g),clamp01(c.b)};
    const float x=(0.4124f*c.r+0.3576f*c.g+0.1805f*c.b)/0.9505f,y=0.2126f*c.r+0.7152f*c.g+0.0722f*c.b,z=(0.0193f*c.r+0.1192f*c.g+0.9505f*c.b)/1.089f;
    auto f=[](float t){return t>0.008856f?std::cbrt(t):7.787f*t+16.0f/116.0f;};
    return {116*f(y)-16,500*(f(x)-f(y)),200*(f(y)-f(z))};
}
inline float delta_e(Lab p,Lab q){return std::sqrt((p.l-q.l)*(p.l-q.l)+(p.a-q.a)*(p.a-q.a)+(p.b-q.b)*(p.b-q.b));}
// The four arcade player colours (runtime/ui/party_toasts.h slot_color).
inline constexpr std::array<std::array<int,3>,4> player_colours(){return {{{226,64,52},{64,128,236},{240,200,56},{72,190,90}}};}
// Smallest distance between two player colours as a viewer with `deficiency` sees them through `transform`.
inline float smallest_player_distance(Mode deficiency,const Matrix &transform){
    const auto colours=player_colours();const Matrix sim=simulation(deficiency);
    float best=1e9f;
    for(size_t i=0;i<colours.size();++i)for(size_t j=i+1;j<colours.size();++j){
        const Rgb a=apply(sim,apply(transform,linear(colours[i][0],colours[i][1],colours[i][2])));
        const Rgb b=apply(sim,apply(transform,linear(colours[j][0],colours[j][1],colours[j][2])));
        best=std::fmin(best,delta_e(lab(a),lab(b)));
    }
    return best;
}

}
#endif
