#include "../main/color_math.h"
#include "../main/ota_check.h"
#include <cstdio>
#include <cstdlib>
#include <vector>
using namespace x3333;
#define CHECK(x) do{ if(!(x)){ std::printf("%s:%d failed: %s\n",__func__,__LINE__,#x); std::exit(1); } }while(0)
static bool near(float a,float b,float e){ return std::fabs(a-b)<=e; }
static int hue_gap(int a,int b){ int d=std::abs(a-b); return std::min(d,254-d); }

static void outputs(){
    Settings s; LightState l[3]; const RGB red{1,0,0},green{0,1,0};
    for(auto d:output_duties(red,l,s)) CHECK(d==0);
    l[0]={true,254};l[1]={true,127};l[2]={true,254};
    auto a=output_duties(red,l,s);
    CHECK(a[0]==8191&&a[1]==0&&a[2]==0&&a[3]>1900&&a[3]<2200&&a[4]==8191);
    l[1].on=false; auto b=output_duties(red,l,s); CHECK(b[3]==0&&b[0]==a[0]&&b[4]==a[4]);
    l[2].level=64; auto c=output_duties(green,l,s); CHECK(c[0]==0&&c[1]==8191&&c[3]==0&&c[4]>0&&c[4]<b[4]);
    l[0].on=false; auto d=output_duties(green,l,s); CHECK(!d[0]&&!d[1]&&!d[2]&&d[4]==c[4]);
}
static void curves(){
    LightSettings s; float last=0;
    for(int i=1;i<255;i++){ float v=brightness({true,uint8_t(i)},s); CHECK(v>=last&&v>0); last=v; }
    CHECK(near(last,1,1e-6f)); CHECK(brightness({false,254},s)==0);
    CHECK(to_duty(brightness({true,1},s))==1);   // lowest level is still on
    s.min_permille=100;s.max_permille=600;
    CHECK(near(brightness({true,254},s),.6f,1e-4f)); CHECK(brightness({true,1},s)>=.1f&&brightness({true,1},s)<.101f);
    s=LightSettings{};s.curve_x100=100; CHECK(near(brightness({true,127},s),.5f,1e-3f));
    Settings all; all.gain_permille[0]=all.gain_permille[1]=all.gain_permille[2]=50; LightState l[3]; l[0]={true,1};
    auto d=output_duties({1,.2f,0},l,all); CHECK(d[0]==1&&d[1]==0); // heavy gain never turns "on" into dark
}
static void round_trips(){
    for(int ref=0;ref<2;ref++){
        Settings s; s.hs_reference=ref; ColorEngine e(s); CHECK(e.gamut().ok);
        for(int h=0;h<254;h+=3) for(int sat=40;sat<=254;sat+=7){
            ColorState c; c.mode=0;c.hue=h;c.sat=sat;
            const auto xy=e.synchronized(c); CHECK(xy.hue==h&&xy.sat==sat&&xy.mode==0); // active values untouched
            ColorState back=xy; back.mode=1; back.hue=back.sat=0;
            const auto hs=e.synchronized(back); CHECK(hs.x==xy.x&&hs.y==xy.y);
            CHECK(hue_gap(hs.hue,h)<=2); CHECK(std::abs(hs.sat-sat)<=2);
            const RGB p=e.render(c),q=e.render(back); // both modes light the LEDs the same way
            CHECK(near(p.r,q.r,.01f)&&near(p.g,q.g,.01f)&&near(p.b,q.b,.01f));
        }
        ColorState w; w.mode=0; w.sat=0; const auto ws=e.synchronized(w); CHECK(near(ws.x/65536.f,.3127f,.001f)&&near(ws.y/65536.f,.3290f,.001f));
        for(int m=154;m<=500;m++){
            ColorState t; t.mode=2;t.mired=m; const RGB r=e.render(t); CHECK(r.r>=0&&r.g>=0&&r.b>=0&&near(std::max({r.r,r.g,r.b}),1,1e-5f));
            auto x=e.synchronized(t); CHECK(x.mired==m); x.mode=1; const RGB q=e.render(x); CHECK(near(r.r,q.r,.01f)&&near(r.g,q.g,.01f)&&near(r.b,q.b,.01f));
        }
    }
    const RGB red=hs_to_linear({0,254}); CHECK(red.r==1&&red.g==0&&red.b==0);
    CHECK(linear_to_hs({1,1,1}).sat==0);
}
static void gamut_mapping(){
    ColorEngine e; const Gamut &g=e.gamut(); const XY w{.3127f,.3290f};
    const RGB white=g.from_xy(w); CHECK(near(white.r,1,.002f)&&near(white.g,1,.002f)&&near(white.b,1,.002f));
    for(int i=0;i<=65;i++) for(int j=1;j<=65;j++){ // any request is renderable and keeps its hue
        const XY c{i/65.f*.8f,j/65.f*.9f}; if(c.x+c.y>1) continue;
        const RGB v=g.from_xy(c); CHECK(std::isfinite(v.r+v.g+v.b)); CHECK(v.r>=0&&v.g>=0&&v.b>=0&&near(std::max({v.r,v.g,v.b}),1,1e-4f));
        const XY o=g.to_xy(v); CHECK(g.contains(o));
        if(g.contains(c)){ CHECK(near(o.x,c.x,.002f)&&near(o.y,c.y,.002f)); continue; }
        const float ax=c.x-w.x,ay=c.y-w.y,bx=o.x-w.x,by=o.y-w.y,n=std::hypot(ax,ay)*std::hypot(bx,by);
        if(n>1e-4f){ CHECK(std::fabs(ax*by-ay*bx)/n<.01f); CHECK(ax*bx+ay*by>0); }
    }
    for(auto c:{XY{0,0},XY{.9f,.9f},XY{-1,.3f}}){ const RGB v=g.from_xy(c); CHECK(v.r==1&&v.g==1&&v.b==1); }
}
static void calibration(){
    Settings s; s.gain_permille[1]=500; s.gamma_x100[2]=200; LightState l[3]; l[0]={true,254};
    auto d=output_duties({1,1,.5f},l,s); CHECK(d[0]==8191&&std::abs(int(d[1])-4096)<=1&&std::abs(int(d[2])-2048)<=1);
    // The same white in every mode gets the same calibrated output.
    ColorEngine e(s); ColorState a; a.mode=0; ColorState b=e.synchronized(a); b.mode=1;
    auto p=output_duties(e.render(a),l,s),q=output_duties(e.render(b),l,s); for(int i=0;i<3;i++) CHECK(std::abs(int(p[i])-int(q[i]))<60);
    // With reference hue/sat, strips with different LEDs aim for the same chromaticity.
    Settings x,y; x.hs_reference=y.hs_reference=1; const uint16_t other[3][2]={{6800,3200},{2100,7100},{1450,500}}; std::memcpy(y.primary,other,sizeof other); y.white[0]=2900;y.white[1]=3100;
    CHECK(y.valid()); ColorEngine ex(x),ey(y); ColorState c; c.mode=0;c.hue=20;c.sat=150;
    const XY u=ex.gamut().to_xy(ex.render(c)),v=ey.gamut().to_xy(ey.render(c)); CHECK(near(u.x,v.x,.003f)&&near(u.y,v.y,.003f));
}
static void settings(){
    Settings s; CHECK(s.valid());
    CHECK(set_field(s,"gain_r","800")&&s.gain_permille[0]==800); CHECK(set_field(s,"gamma_b","220")&&s.gamma_x100[2]==220);
    CHECK(set_field(s,"py_g","6900")&&s.primary[1][1]==6900); CHECK(set_field(s,"l2_curve","150")&&s.light[2].curve_x100==150);
    CHECK(set_field(s,"hs_ref","1")); CHECK(s.valid());
    for(auto k:{"gain_","gain_x","l3_min","l0_nope","p","px_q","","gamma_"}) CHECK(!set_field(s,k,"1"));
    for(auto v:{"","-1","1.5","70000","12a","99999999999999999999"}) CHECK(!set_field(s,"gain_r",v));
    CHECK(!set_field(s,"l0_start","256"));
    const auto bad=[](const char *k,const char *v){ Settings t; return set_field(t,k,v)&&!t.valid(); };
    CHECK(bad("gain_r","0"));CHECK(bad("l0_start","4"));CHECK(bad("l1_level","0"));CHECK(bad("l0_max","5"));CHECK(bad("white_x","8000"));CHECK(bad("start_hue","255"));CHECK(bad("l0_curve","0"));
    Settings m; m.magic=0; CHECK(!m.valid()); m=Settings{}; m.size--; CHECK(!m.valid());
    char body[]="a=1&bb=22&c="; int n=0; CHECK(for_each_pair(body,[&](const char*,const char*){n++;return true;})&&n==3);
    char broken[]="a=1&b"; CHECK(!for_each_pair(broken,[](const char*,const char*){return true;}));
}
static void startup(){
    LightSettings s; auto is=[&](bool p,int a,int b){ auto x=startup_plan(s,p); return x.on_off==a&&x.level==b; };
    CHECK(is(true,-1,-1)); s.startup=1; CHECK(is(true,0,-1)&&is(false,-1,-1)); s.startup=2; CHECK(is(true,1,-1));
    s.startup=3;s.startup_level=90; CHECK(is(true,1,90)&&is(false,-1,-1)); s.startup=77; CHECK(is(true,-1,-1));
}
static void ota(){
    std::vector<uint8_t> d(kOtaHeaderBytes); d[0]=0xE9; const uint8_t app[]={0x32,0x54,0xCD,0xAB}; std::memcpy(&d[32],app,4); std::strcpy(reinterpret_cast<char*>(&d[80]),"x3333-matter");
    const size_t part=0x180000; auto chk=[&](size_t total=1300000){ return check_ota_header(d.data(),d.size(),total,part,"x3333-matter"); };
    CHECK(chk()==OtaCheck::Ok); CHECK(chk(part)==OtaCheck::Ok); CHECK(chk(part+1)==OtaCheck::TooLarge); CHECK(chk(1000)==OtaCheck::TooSmall);
    CHECK(check_ota_header(d.data(),100,1300000,part,"x3333-matter")==OtaCheck::TooSmall);
    auto k=d; d[12]=5; CHECK(chk()==OtaCheck::WrongChip); d=k; d[32]=0; CHECK(chk()==OtaCheck::NotApplication); d=k; d[80]='w'; CHECK(chk()==OtaCheck::WrongProject);
    d=k; std::memset(&d[80],'x',32); CHECK(chk()==OtaCheck::WrongProject); d=k; d[0]=0; CHECK(chk()==OtaCheck::NotFirmware);
    const uint8_t m[]={0x1E,0xF1,0xEE,0x1B}; std::memcpy(&d[0],m,4); CHECK(chk()==OtaCheck::MatterContainer);
}
int main(){ outputs();curves();round_trips();gamut_mapping();calibration();settings();startup();ota(); std::puts("all host tests passed"); }
