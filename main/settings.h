#pragma once
// User settings, stored as one small NVS blob. Pure code, covered by host tests.
#include <cstdint>
#include <cstdlib>
#include <cstring>
namespace x3333 {
enum class Startup : uint8_t { Previous=0, Off=1, On=2, Level=3 };
struct LightSettings {
    uint8_t startup=0,startup_level=127;       // Startup, and level 1-254 for Startup::Level
    uint16_t min_permille=0,max_permille=1000; // output at the lowest and highest Matter level
    uint16_t curve_x100=200;                   // dimming exponent; 1.00 is linear
};
struct Settings {
    uint32_t magic=0x33335831;
    uint16_t version=1,size=sizeof(Settings);
    LightSettings light[3];
    uint16_t gain_permille[3]={1000,1000,1000};
    uint16_t gamma_x100[3]={100,100,100};
    // Typical RGB LED chromaticities x10000: an assumption, not a measurement of any strip.
    uint16_t primary[3][2]={{6900,3080},{1700,7000},{1350,600}};
    uint16_t white[2]={3127,3290};             // colour of the strip with all three channels full on
    uint8_t hs_reference=0;                    // 0: hue/sat use the strip's own range. 1: sRGB, to match other strips
    uint8_t startup_color=0,startup_hue=0,startup_sat=0; // startup_color 0: previous, 1: fixed
    bool valid() const {
        const auto in=[](unsigned v,unsigned lo,unsigned hi){return v>=lo&&v<=hi;};
        if(magic!=0x33335831||version!=1||size!=sizeof(Settings)) return false;
        for(const auto &l:light)
            if(l.startup>3||!in(l.startup_level,1,254)||l.max_permille>1000||l.max_permille<10||l.min_permille>500||
               l.min_permille>=l.max_permille||!in(l.curve_x100,50,400)) return false;
        for(int i=0;i<3;i++) if(!in(gain_permille[i],50,1000)||!in(gamma_x100[i],50,300)) return false;
        for(const auto &p:primary) if(!in(p[0],100,8000)||!in(p[1],100,9000)||p[0]+p[1]>10000) return false;
        // The white point must sit inside the triangle of primaries.
        const auto side=[&](int a,int b){
            return (long(primary[b][0])-primary[a][0])*(long(white[1])-primary[a][1])-(long(primary[b][1])-primary[a][1])*(long(white[0])-primary[a][0]);
        };
        const long a=side(0,1),b=side(1,2),c=side(2,0);
        if(!((a>0&&b>0&&c>0)||(a<0&&b<0&&c<0))) return false;
        return hs_reference<=1&&startup_color<=1&&startup_hue<=254&&startup_sat<=254;
    }
};
// Parse a plain decimal number. Returns false on anything else.
inline bool parse_uint(const char *s,unsigned max,unsigned &out){
    if(!*s) return false;
    unsigned long v=0;
    for(;*s;s++){ if(*s<'0'||*s>'9') return false; v=v*10+(*s-'0'); if(v>max) return false; }
    out=v; return true;
}
// Set one named field. Range checks happen afterwards, on the whole struct, in valid().
inline bool set_field(Settings &s,const char *key,const char *value){
    unsigned v; if(!parse_uint(value,65535,v)) return false;
    const auto eq=[&](const char *k){return !strcmp(key,k);};
    if(key[0]=='l'&&key[1]>='0'&&key[1]<='2'&&key[2]=='_'){
        auto &l=s.light[key[1]-'0']; const char *k=key+3;
        if(!strcmp(k,"start")){ if(v>255) return false; l.startup=v; }
        else if(!strcmp(k,"level")){ if(v>255) return false; l.startup_level=v; }
        else if(!strcmp(k,"min")) l.min_permille=v;
        else if(!strcmp(k,"max")) l.max_permille=v;
        else if(!strcmp(k,"curve")) l.curve_x100=v;
        else return false;
        return true;
    }
    static const char ch[]="rgb";
    if(strlen(key)==6&&!strncmp(key,"gain_",5)){ const char *p=strchr(ch,key[5]); if(!p||!*p) return false; s.gain_permille[p-ch]=v; return true; }
    if(strlen(key)==7&&!strncmp(key,"gamma_",6)){ const char *p=strchr(ch,key[6]); if(!p||!*p) return false; s.gamma_x100[p-ch]=v; return true; }
    if(strlen(key)==4&&key[0]=='p'&&(key[1]=='x'||key[1]=='y')&&key[2]=='_'){ const char *p=strchr(ch,key[3]); if(!p||!*p) return false; s.primary[p-ch][key[1]=='y']=v; return true; }
    if(eq("white_x")) { s.white[0]=v; return true; }
    if(eq("white_y")) { s.white[1]=v; return true; }
    if(v>255) return false;
    if(eq("hs_ref")) s.hs_reference=v;
    else if(eq("start_color")) s.startup_color=v;
    else if(eq("start_hue")) s.startup_hue=v;
    else if(eq("start_sat")) s.startup_sat=v;
    else return false;
    return true;
}
// Walk "a=1&b=2" in place, calling f(key,value). Values here never need percent-decoding.
template<class F> inline bool for_each_pair(char *body,F f){
    for(char *p=body;p&&*p;){
        char *next=strchr(p,'&'); if(next) *next++=0;
        char *eq=strchr(p,'='); if(!eq) return false;
        *eq=0; if(!f(static_cast<const char*>(p),static_cast<const char*>(eq+1))) return false;
        p=next;
    }
    return true;
}
// What to write to Matter's StartUpOnOff and StartUpCurrentLevel. -1 is null: keep the previous value.
struct StartupPlan { int on_off,level; };
inline StartupPlan startup_plan(const LightSettings &s,bool power_was_lost){
    // A crash, watchdog reset or update must not visibly change the lights.
    if(!power_was_lost) return {-1,-1};
    switch(static_cast<Startup>(s.startup)){
        case Startup::Off: return {0,-1};
        case Startup::On: return {1,-1};
        case Startup::Level: return {1,s.startup_level};
        default: return {-1,-1};
    }
}
}
