#pragma once
#include <stdint.h>
#define LAND 466
// Static pixel scenery. Draw only on stage, gift or lighting changes.
static void patch(uint16_t *dst,int x,int y,int w,int h,uint16_t ink){
    for(int j=y;j<y+h;j++)if((unsigned)j<LAND)
        for(int i=x;i<x+w;i++)if((unsigned)i<LAND)dst[j*LAND+i]=ink;
}
static int daylight(int minute){
    if(minute<360 || minute>=1140)return 0;
    if(minute<420 || minute>=1080)return 1;
    return 2;
}
static void landscape(uint16_t *dst,int light,int gifts,int sleeping){
    int night=light==0;
    for(int y=0;y<LAND;y++){
        unsigned d=(y>275?275:y)/22;
        unsigned shade=night?0x0884+d*0x21:light==1?0x91ef+d*0x821:0x553c+d*0x820;
        patch(dst,0,y,LAND,1,shade);
    }
    for(int y=-21;y<=21;y++)for(int x=-21;x<=21;x++)
        if(x*x+y*y<=441 && (!night || (x-9)*(x-9)+(y+6)*(y+6)>360))
            patch(dst,113+x,110+y,1,1,night?0xffdc:0xff66);
    if(!night)for(int i=0;i<3;i++){
        int x=290+18*i,y=116+(i==1?0:7);
        for(int v=-11;v<=11;v++)for(int u=-17;u<=17;u++)
            if(u*u*121+v*v*289<=34969)patch(dst,x+u,y+v,1,1,0xfffe);
    }
    if(night)for(int i=1;i<37;i++){
        int x=i*71%LAND,y=91+i*53%145;
        patch(dst,x,y,3,3,0xb69d);
        if(i%5==0){patch(dst,x-3,y+1,9,1,0xff16);patch(dst,x+1,y-3,1,9,0xff16);}
    }
    for(int i=0;i<60;i++){
        int x=8*i,h=i%16-8;
        patch(dst,x,260+(h<0?-h:h)*5,8,130,night?0x1909:0x1acb);
    }
    for(int side=0;side<2;side++)for(int i=0;i<3;i++){
        int x=side?438-i*33:28+i*33, y=189+((i+side)%3)*28;
        patch(dst,x-4,y+45,8,110,0x51c6);
        for(int j=0;j<7;j++)patch(dst,x-5-j*5,y+13*j,10+10*j,14,
              night?0x1169:j<3?0x4cf2:0x33cd);
    }
    patch(dst,0,330,466,136,0x10e5);patch(dst,0,330,466,7,night?0x19aa:0x44ad);
    for(int i=0;i<19;i++)patch(dst,27*i,339+i%3*5,11,4,0x22c9);
    if(gifts>=5){
        patch(dst,42,263,82,67,0xd50c);
        for(int j=0;j<8;j++)patch(dst,76-6*j,215+j*7,14+12*j,8,gifts>=8?0x45be:0xcaa9);
        patch(dst,51,279,21,22,0xff76);patch(dst,82,280,23,50,0x7287);
        if(gifts>=8){patch(dst,110,216,14,30,0xf5ef);patch(dst,108,211,18,7,0x53b1);}
    }
    if(gifts>=7)for(int j=0;j<4;j++){
        int x=335+19*j,y=298+(j%3)*5;
        patch(dst,x,y,4,330-y,0x4d6a);patch(dst,x-5,y-5,14,10,j%2?0xf3b4:0xfe88);
        patch(dst,x,y-2,4,4,0xff97);
    }
    if(gifts>=2 && sleeping){
        if(gifts>=3)patch(dst,110,302,246,30,0x9cef);
        patch(dst,126,284,85,31,0xff58);
    }
}
