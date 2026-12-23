#include "../main/color_math.h"
#include <cassert>
#include <cstdio>
int main(){using namespace x3333;auto r=hsv(0,1),g=hsv(120,1),b=hsv(240,1),w=hsv(0,0);
assert(r.r==1&&r.g==0&&r.b==0);assert(g.g==1&&g.r==0&&g.b==0);assert(b.b==1&&b.r==0&&b.g==0);assert(w.r==1&&w.g==1&&w.b==1);
assert(duty(1,254,true)==8191&&duty(1,254,false)==0&&duty(0,254,true)==0);assert(duty(1,1,true)==0);assert(duty(1,4,true)>0);
for(int i=0;i<255;i++) if(i>0) assert(duty(1,i,true)>=duty(1,i-1,true));
for(int m=154;m<=500;m++){auto c=temperature(m);assert(c.r>=0&&c.r<=1&&c.g>=0&&c.g<=1&&c.b>=0&&c.b<=1);}
auto white=xy(.3127f,.3290f);assert(white.r>.98f&&white.g>.98f&&white.b>.98f);puts("RGB conversion and PWM tests passed");}
