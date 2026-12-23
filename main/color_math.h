#pragma once
// Pure colour, calibration and dimming maths. No ESP-IDF dependencies so it runs in host tests.
// All RGB values are linear light, where (1,1,1) is the strip's own white with every channel full on.
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include "settings.h"
namespace x3333 {
constexpr float kMaxDuty=8191.f; // 13-bit PWM
struct RGB { float r,g,b; };
struct XY { float x,y; };
struct HS { uint8_t hue,sat; }; // Matter units, 0-254
struct LightState { bool on=false; uint8_t level=64; };

inline float clamp01(float v){ return std::clamp(v,0.f,1.f); }
inline RGB normalize(RGB v){
    const float m=std::max({v.r,v.g,v.b});
    return m>0?RGB{v.r/m,v.g/m,v.b/m}:RGB{1,1,1};
}
inline float srgb_decode(float v){ return v<=0.04045f?v/12.92f:std::pow((v+0.055f)/1.055f,2.4f); }
inline float srgb_encode(float v){ return v<=0.0031308f?v*12.92f:1.055f*std::pow(v,1/2.4f)-0.055f; }

// Matrix between linear RGB and XYZ for a set of primaries and a white point.
struct Gamut {
    float m[3][3],inv[3][3]; bool ok=false;
    static Gamut make(const uint16_t (&p)[3][2],const uint16_t (&w)[2]){
        Gamut g; float a[3][3],ai[3][3];
        for(int c=0;c<3;c++){
            const float x=p[c][0]/10000.f,y=p[c][1]/10000.f;
            if(y<=0) return g;
            a[0][c]=x/y;a[1][c]=1;a[2][c]=(1-x-y)/y;
        }
        if(!invert(a,ai) || w[1]==0) return g;
        const float wx=w[0]/10000.f,wy=w[1]/10000.f,W[3]={wx/wy,1,(1-wx-wy)/wy};
        for(int c=0;c<3;c++){
            const float s=ai[c][0]*W[0]+ai[c][1]*W[1]+ai[c][2]*W[2];
            if(s<=0) return g; // white point outside the primaries
            for(int r=0;r<3;r++) g.m[r][c]=a[r][c]*s;
        }
        g.ok=invert(g.m,g.inv);
        return g;
    }
    static bool invert(const float (&a)[3][3],float (&o)[3][3]){
        const float d=a[0][0]*(a[1][1]*a[2][2]-a[1][2]*a[2][1])-a[0][1]*(a[1][0]*a[2][2]-a[1][2]*a[2][0])+a[0][2]*(a[1][0]*a[2][1]-a[1][1]*a[2][0]);
        if(std::fabs(d)<1e-6f) return false;
        for(int r=0;r<3;r++) for(int c=0;c<3;c++){
            const int r1=(c+1)%3,r2=(c+2)%3,c1=(r+1)%3,c2=(r+2)%3;
            o[r][c]=(a[r1][c1]*a[r2][c2]-a[r1][c2]*a[r2][c1])/d;
        }
        return true;
    }
    XY to_xy(RGB v) const {
        const float X=m[0][0]*v.r+m[0][1]*v.g+m[0][2]*v.b,Y=m[1][0]*v.r+m[1][1]*v.g+m[1][2]*v.b,Z=m[2][0]*v.r+m[2][1]*v.g+m[2][2]*v.b,s=X+Y+Z;
        return s>0?XY{X/s,Y/s}:XY{0.3127f,0.3290f};
    }
    // Chromaticity to RGB at full output. A colour the LEDs cannot make moves straight towards white
    // until they can, which keeps its hue. (Clipping negatives to zero would shift the hue.)
    RGB from_xy(XY c) const {
        if(c.y<0.0001f || c.x<0 || c.x+c.y>1.001f) return {1,1,1};
        const float X=c.x/c.y,Z=std::max(0.f,1-c.x-c.y)/c.y;
        RGB v{inv[0][0]*X+inv[0][1]+inv[0][2]*Z,inv[1][0]*X+inv[1][1]+inv[1][2]*Z,inv[2][0]*X+inv[2][1]+inv[2][2]*Z};
        const float lo=std::min({v.r,v.g,v.b,0.f});
        return normalize({v.r-lo,v.g-lo,v.b-lo});
    }
    bool contains(XY c) const {
        if(c.y<0.0001f) return false;
        const float X=c.x/c.y,Z=(1-c.x-c.y)/c.y;
        for(int i=0;i<3;i++) if(inv[i][0]*X+inv[i][1]+inv[i][2]*Z<-0.001f) return false;
        return true;
    }
};
inline Gamut srgb_gamut(){ return Gamut::make({{6400,3300},{3000,6000},{1500,600}},{3127,3290}); }

// Hue and saturation use the usual gamma-encoded HSV wheel, so orange looks orange and not yellow.
inline RGB hs_to_linear(HS c){
    float h=c.hue*360.f/254.f; if(h>=360) h-=360;
    const float s=clamp01(c.sat/254.f),x=s*(1-std::fabs(std::fmod(h/60.f,2.f)-1)),m=1-s;
    RGB o;
    if(h<60) o={s,x,0}; else if(h<120) o={x,s,0}; else if(h<180) o={0,s,x};
    else if(h<240) o={0,x,s}; else if(h<300) o={x,0,s}; else o={s,0,x};
    return {srgb_decode(o.r+m),srgb_decode(o.g+m),srgb_decode(o.b+m)};
}
inline HS linear_to_hs(RGB v){
    v=normalize(v);
    const float r=srgb_encode(clamp01(v.r)),g=srgb_encode(clamp01(v.g)),b=srgb_encode(clamp01(v.b));
    const float hi=std::max({r,g,b}),lo=std::min({r,g,b}),d=hi-lo;
    if(d<0.002f) return {0,0};
    float h=hi==r?std::fmod((g-b)/d+6.f,6.f):hi==g?(b-r)/d+2:(r-g)/d+4;
    const long hue=std::lround(h*60.f*254.f/360.f);
    return {static_cast<uint8_t>(hue>=254?0:hue),static_cast<uint8_t>(std::lround(d/hi*254.f))};
}
// Approximate black-body chromaticity (Kim et al.). An RGB strip has no real white emitter.
inline XY temperature_xy(uint16_t mired){
    const float t=std::clamp(1000000.f/std::max<uint16_t>(mired,1),2000.f,6500.f);
    const float x=t<=4000?-0.2661239e9f/(t*t*t)-0.2343580e6f/(t*t)+0.8776956e3f/t+0.179910f
                         :-3.0258469e9f/(t*t*t)+2.1070379e6f/(t*t)+0.2226347e3f/t+0.240390f;
    const float y=t<=2222?-1.1063814f*x*x*x-1.34811020f*x*x+2.18555832f*x-0.20219683f
                 :t<=4000?-0.9549476f*x*x*x-1.37418593f*x*x+2.09137015f*x-0.16748867f
                         :3.0817580f*x*x*x-5.8733867f*x*x+3.75112997f*x-0.37001483f;
    return {x,y};
}
inline XY xy_from_matter(uint16_t x,uint16_t y){ return {x/65536.f,y/65536.f}; }
inline uint16_t xy_to_matter(float v){ return static_cast<uint16_t>(std::clamp(std::lround(v*65536.f),0L,0xFEFFL)); }

// Everything Matter reports about the RGB light's colour. mode: 0 hue/sat, 1 XY, 2 temperature.
struct ColorState { uint8_t mode=2,hue=0,sat=0; uint16_t x=20495,y=21561,mired=250; };

class ColorEngine {
public:
    explicit ColorEngine(const Settings &s=Settings{}){ configure(s); }
    void configure(const Settings &s){
        led_=Gamut::make(s.primary,s.white);
        const Settings d{};
        if(!led_.ok) led_=Gamut::make(d.primary,d.white);
        reference_hs_=s.hs_reference;
    }
    // Colour to render for the active mode, before gain and gamma.
    RGB render(const ColorState &c) const {
        if(c.mode==0){
            const RGB v=hs_to_linear({c.hue,c.sat});
            return normalize(reference_hs_?led_.from_xy(srgb_.to_xy(v)):v);
        }
        return led_.from_xy(c.mode==1?xy_from_matter(c.x,c.y):temperature_xy(c.mired));
    }
    // Fill in the representations the active mode does not own, so all of them describe one colour.
    // The active mode's own values are never touched: controllers must read back what they set.
    ColorState synchronized(ColorState c) const {
        if(c.mode==0){
            const RGB v=hs_to_linear({c.hue,c.sat});
            const XY p=(reference_hs_?srgb_:led_).to_xy(v);
            c.x=xy_to_matter(p.x);c.y=xy_to_matter(p.y);
            return c;
        }
        const XY p=c.mode==1?xy_from_matter(c.x,c.y):temperature_xy(c.mired);
        if(c.mode==2){ c.x=xy_to_matter(p.x);c.y=xy_to_matter(p.y); }
        const HS hs=linear_to_hs((reference_hs_?srgb_:led_).from_xy(p));
        c.hue=hs.hue;c.sat=hs.sat;
        return c;
    }
    const Gamut &gamut() const { return led_; }
private:
    Gamut led_,srgb_=srgb_gamut();
    bool reference_hs_=false;
};

// Matter level (1-254) to relative output, honouring curve and brightness limits.
inline float brightness(const LightState &l,const LightSettings &s){
    if(!l.on) return 0;
    const float t=std::max<uint8_t>(l.level,1)/254.f;
    const float lo=s.min_permille/1000.f,hi=std::max(lo,s.max_permille/1000.f);
    // "On" is never completely dark.
    return std::max(1.f/kMaxDuty,lo+(hi-lo)*std::pow(clamp01(t),s.curve_x100/100.f));
}
inline uint32_t to_duty(float v){ return static_cast<uint32_t>(std::lround(clamp01(v)*kMaxDuty)); }
inline std::array<uint32_t,5> output_duties(RGB rgb,const LightState (&lights)[3],const Settings &s){
    const float b=brightness(lights[0],s.light[0]),c[3]={rgb.r,rgb.g,rgb.b};
    std::array<uint32_t,5> out{};
    for(int i=0;i<3;i++) out[i]=to_duty(b*std::pow(clamp01(c[i]),s.gamma_x100[i]/100.f)*s.gain_permille[i]/1000.f);
    if(lights[0].on && !out[0] && !out[1] && !out[2]) out[c[0]>=c[1]&&c[0]>=c[2]?0:c[1]>=c[2]?1:2]=1;
    out[3]=to_duty(brightness(lights[1],s.light[1]));
    out[4]=to_duty(brightness(lights[2],s.light[2]));
    return out;
}
}
