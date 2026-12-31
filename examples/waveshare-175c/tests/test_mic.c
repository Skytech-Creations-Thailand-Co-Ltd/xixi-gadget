#include "mic_ring.h"
#include <assert.h>
#include <stdio.h>
int main(void){
 int16_t ring[4096],in[5200],out[320];
 uint32_t h=UINT32_MAX-160,t=h;
 unsigned generated=0,next=0;
 for(int i=0;i<30000;i++){
    unsigned n=i%257==0?5200:(i*37)%641;
    for(unsigned k=0;k<n;k++)in[k]=(int16_t)generated++;
    size_t lost=mic_push(ring,4096,&h,&t,in,n);
    next+=lost;assert(h-t<=4096&&generated-next==h-t);
    size_t read=mic_pull(ring,4096,h,&t,out,320);
    for(size_t j=0;j<read;j++)assert(out[j]==(int16_t)next++);
 }
 puts("30000 bursts including overflow and uint32 wrap passed");
}
