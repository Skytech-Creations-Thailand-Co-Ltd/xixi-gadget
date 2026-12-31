#pragma once
#include <stdint.h>
// 50 = unity. Gentle compression above 70% of full scale.
static int16_t headset_sample(int16_t sample, int percent)
{
    if (percent<=50) return (int32_t)sample*percent/50;
    int a=sample<0 ? -(int)sample : sample;
    int x=a*percent/50;
    if (x>23000) {
        int excess=x-23000;
        x=23000+9500*excess/(9500+excess);
    }
    return sample<0 ? -x : x;
}

// Optional voice compression for the two highest playback settings.
// Use the available 20 ms block as lookahead. The existing limiter retains
// peak headroom, while quieter words receive additional gain.
#include <stddef.h>
static void voice_block(int16_t *out,const int16_t *in,size_t n,int level,int *envelope)
{
    if (!n) return;
    if (level<=80) {
        *envelope=80;
        for (size_t i=0;i<n;i++) out[i]=headset_sample(in[i],level);
        return;
    }
    int peak=0;
    for(size_t i=0;i<n;i++) {
        int a=in[i]<0?-(int)in[i]:in[i];
        if(a>peak)peak=a;
    }
    int target=level+((level-80)*7);
    if(peak<180) target=level;
    else if(target*peak>1200000)target=1200000/peak;
    if(target<level)target=level;
    int start=*envelope;
    int end=target>start ? start+(target-start+3)/4 : target;
    if(start>end)start=end;
    for(size_t i=0;i<n;i++)out[i]=headset_sample(in[i],start+(end-start)*(int)(i+1)/(int)n);
    *envelope=end;
}
