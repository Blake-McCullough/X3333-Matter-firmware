#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
namespace x3333 {
struct RGB { float r,g,b; };
inline float clamp(float x) { return std::clamp(x, 0.f, 1.f); }
inline RGB normalize(RGB v) {
    v = {std::max(v.r,0.f),std::max(v.g,0.f),std::max(v.b,0.f)};
    float m=std::max({v.r,v.g,v.b});
    if(m>0) return {v.r/m,v.g/m,v.b/m};
    return {0,0,0};
}
inline RGB hsv(float h,float s) {
    h=std::fmod(h,360.f); if(h<0) h+=360.f; s=clamp(s);
    float c=s, x=c*(1-std::fabs(std::fmod(h/60.f,2.f)-1)), m=1-c;
    RGB out;
    if(h<60) out={c,x,0}; else if(h<120) out={x,c,0}; else if(h<180) out={0,c,x};
    else if(h<240) out={0,x,c}; else if(h<300) out={x,0,c}; else out={c,0,x};
    return {out.r+m,out.g+m,out.b+m};
}
inline RGB xy(float x,float y) {
    if(y<0.0001f || x<0 || x+y>1.001f) return {1,1,1};
    float X=x/y, Y=1, Z=std::max(0.f,1-x-y)/y;
    return normalize({3.2406f*X-1.5372f*Y-0.4986f*Z,
        -0.9689f*X+1.8758f*Y+0.0415f*Z,0.0557f*X-0.2040f*Y+1.0570f*Z});
}
inline RGB temperature(uint16_t mired) {
    // Approximate CCT via black-body xy. RGB strip has no actual white emitter.
    float t=std::clamp(1000000.f/std::max<uint16_t>(mired,1), 2000.f,6500.f);
    float x;
    if(t<=4000) x=-0.2661239e9f/(t*t*t)-0.2343580e6f/(t*t)+0.8776956e3f/t+0.179910f;
    else x=-3.0258469e9f/(t*t*t)+2.1070379e6f/(t*t)+0.2226347e3f/t+0.240390f;
    float y;
    if(t<=2222) y=-1.1063814f*x*x*x-1.34811020f*x*x+2.18555832f*x-0.20219683f;
    else if(t<=4000) y=-0.9549476f*x*x*x-1.37418593f*x*x+2.09137015f*x-0.16748867f;
    else y=3.0817580f*x*x*x-5.8733867f*x*x+3.75112997f*x-0.37001483f;
    return xy(x,y);
}
inline uint32_t duty(float channel,uint8_t level,bool on) {
    if(!on) return 0;
    float l=clamp(level/254.f);
    // Perceptual dimming with 13-bit PWM to retain very low light levels.
    return static_cast<uint32_t>(std::lround(clamp(channel)*l*l*8191.f));
}
struct LightState { bool on=false; uint8_t level=64; };
inline std::array<uint32_t,5> output_duties(RGB rgb,const LightState (&lights)[3]) {
    return {duty(rgb.r,lights[0].level,lights[0].on),
            duty(rgb.g,lights[0].level,lights[0].on),
            duty(rgb.b,lights[0].level,lights[0].on),
            duty(1.f,lights[1].level,lights[1].on),
            duty(1.f,lights[2].level,lights[2].on)};
}
}
