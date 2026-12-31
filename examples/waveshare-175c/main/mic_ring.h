#pragma once
#include <stdint.h>
#include <string.h>
// Power-of-two capacity keeps cursor wrap valid. Caller holds the mic lock.
static inline size_t mic_push(int16_t *ring,uint32_t cap,uint32_t *head,uint32_t *tail,const int16_t *in,size_t n){
    size_t skipped=n>cap?n-cap:0;
    n-=skipped;in+=skipped;
    uint32_t space=cap-(*head-*tail);
    if(n>space){*tail+=n-space;skipped+=n-space;}
    size_t start=*head&(cap-1),a=n<cap-start?n:cap-start;
    memcpy(ring+start,in,a*sizeof(*in));memcpy(ring,in+a,(n-a)*sizeof(*in));
    *head+=n;
    return skipped;
}
static inline size_t mic_pull(const int16_t *ring,uint32_t cap,uint32_t head,uint32_t *tail,int16_t *out,size_t n){
    if(n>head-*tail)n=head-*tail;
    size_t start=*tail&(cap-1),a=n<cap-start?n:cap-start;
    memcpy(out,ring+start,a*sizeof(*out));memcpy(out+a,ring,(n-a)*sizeof(*out));
    *tail+=n;
    return n;
}
