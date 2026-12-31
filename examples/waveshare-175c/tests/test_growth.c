#include "growth_pack.h"
#include <stdio.h>
#include <assert.h>
#include <stdlib.h>
#include <zlib.h>
static uint32_t word(const uint8_t *p){uint32_t v; memcpy(&v,p,4);return v;}
int main(int argc,char **argv){
 assert(argc==2);
 FILE *f=fopen(argv[1],"rb");assert(f);
 fseek(f,0,SEEK_END);long n=ftell(f);rewind(f);
 assert(n>0&&n<=5242880);
 uint8_t *b=malloc(n);assert(b&&fread(b,1,n,f)==(size_t)n);fclose(f);
 uint32_t o[8];assert(growth_index(b,n,o));
 for(int i=0;i<7;i++){
  const uint8_t *x=b+o[i];
  assert(!memcmp(x,"XPT2",4)&&word(x+4)==1&&word(x+8)==88&&word(x+12)==o[i+1]-o[i]);
  assert(!memcmp(x+372,"uploaded",9));
  for(int j=0;j<88;j++){
    uint32_t a=word(x+16+j*4),end=word(x+20+j*4);
    assert(end>a&&a>=414&&end<=o[i+1]-o[i]);
    uint8_t pcm[192*208*2];
    z_stream z={0};z.next_in=(void*)(x+a);z.avail_in=end-a;z.next_out=pcm;z.avail_out=sizeof pcm;
    assert(inflateInit2(&z,-15)==Z_OK);
    assert(inflate(&z,Z_FINISH)==Z_STREAM_END&&z.avail_in==0&&z.avail_out==0);
    inflateEnd(&z);
  }
 }
 for(int i=0;i<8;i++){uint8_t tmp[36];memcpy(tmp,b,36);memset(tmp+4+i*4,255,4);assert(!growth_index(tmp,n,o));}
 printf("7 stages, 616 frames decoded, %ld bytes, rejected 8 corrupt offsets\n",n);free(b);
}
