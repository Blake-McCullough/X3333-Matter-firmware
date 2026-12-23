#include "../main/color_math.h"
#include <cassert>
#include <cstdio>
int main(){using namespace x3333;auto r=hsv(0,1),g=hsv(120,1),b=hsv(240,1),w=hsv(0,0);
assert(r.r==1&&r.g==0&&r.b==0);assert(g.g==1&&g.r==0&&g.b==0);assert(b.b==1&&b.r==0&&b.g==0);assert(w.r==1&&w.g==1&&w.b==1);
assert(duty(1,254,true)==8191&&duty(1,254,false)==0&&duty(0,254,true)==0);assert(duty(1,1,true)==0);assert(duty(1,4,true)>0);
for(int i=0;i<255;i++) if(i>0) assert(duty(1,i,true)>=duty(1,i-1,true));
for(int m=154;m<=500;m++){auto c=temperature(m);assert(c.r>=0&&c.r<=1&&c.g>=0&&c.g<=1&&c.b>=0&&c.b<=1);}
auto white=xy(.3127f,.3290f);assert(white.r>.98f&&white.g>.98f&&white.b>.98f);LightState lights[3];
auto off=output_duties(r,lights);for(auto d:off) assert(d==0);
lights[0]={true,254};lights[1]={true,127};lights[2]={true,254};
auto all=output_duties(r,lights);
assert(all[0]==8191&&all[1]==0&&all[2]==0&&all[3]==duty(1,127,true)&&all[4]==8191);
lights[1].on=false;auto c_off=output_duties(r,lights);
assert(c_off[3]==0&&c_off[0]==all[0]&&c_off[4]==all[4]);
lights[2].level=64;auto w_dim=output_duties(g,lights);
assert(w_dim[0]==0&&w_dim[1]==8191&&w_dim[3]==0&&w_dim[4]==duty(1,64,true));
lights[0].on=false;auto rgb_off=output_duties(g,lights);
assert(rgb_off[0]==0&&rgb_off[1]==0&&rgb_off[2]==0&&rgb_off[4]==w_dim[4]);
puts("RGB conversion, PWM and independent light tests passed");}
