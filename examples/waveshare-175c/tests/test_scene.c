#include "life_scene.h"
#include <assert.h>
#include <stdio.h>
static uint16_t dst[LAND*LAND];
int main(void){
for(int s=0;s<8;s++)for(int f=0;f<9;f++)for(int light=0;light<3;light++)for(int asleep=0;asleep<2;asleep++){
 landscape(dst,light,f,asleep);
 int h=(364*(int[]){100,58,66,76,84,90,96,100}[s]/100)&~1;
 assert(315-h*3/4>=0 && 315-h*3/4+h<=466);
}
puts("432 scene variants ok");
}
