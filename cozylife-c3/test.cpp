#include "main/dimmer_math.h"
#include <cstdio>
#include <cstdlib>
#define CHECK(x) do{ if(!(x)){ std::printf("failed: %s\n",#x); return EXIT_FAILURE; } }while(0)
int main(){
    using dimmer::duty;
    CHECK(duty(254,false)==0); CHECK(duty(254,true)==8191); CHECK(duty(255,true)==8191); CHECK(duty(1,true)==1);
    for(int i=1;i<255;i++) CHECK(duty(i,true)>=duty(i-1,true));
    std::puts("dimmer tests passed");
}
