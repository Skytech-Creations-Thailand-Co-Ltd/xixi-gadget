#pragma once
#include <stdint.h>
#include <stdbool.h>
#include <string.h>
// XPG1 = magic, eight LE offsets, seven self-contained single XPT2 sheets.
static bool growth_index(const uint8_t *p,uint32_t size,uint32_t off[8]){
    if(size<36 || memcmp(p,"XPG1",4))return false;
    for(int i=0;i<8;i++){
        const uint8_t *b=p+4+i*4;
        off[i]=(uint32_t)b[0]|((uint32_t)b[1]<<8)|((uint32_t)b[2]<<16)|((uint32_t)b[3]<<24);
        if(off[i]>size || (i && off[i]<off[i-1]+414))return false;
    }
    return off[0]==36 && off[7]==size;
}
