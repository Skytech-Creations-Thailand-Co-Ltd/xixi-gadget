#pragma once
#include "egg_pixels.h"
static lv_image_dsc_t shell_image;
static uint16_t *shell_pixels;
static void shell_draw(unsigned phase,int scene){
    static int last=-1;
    int key=scene*4+phase;
    if(last==key || phase>=4 || !pet_view_infl)return;
    if(!shell_pixels){
        shell_pixels=heap_caps_aligned_alloc(64,240*256*2,MALLOC_CAP_SPIRAM|MALLOC_CAP_8BIT);
        if(!shell_pixels)return;
        shell_image.header.magic=LV_IMAGE_HEADER_MAGIC;
        shell_image.header.cf=LV_COLOR_FORMAT_RGB565;
        shell_image.header.w=240;shell_image.header.h=256;shell_image.header.stride=480;
        shell_image.data_size=240*256*2;shell_image.data=(const uint8_t*)shell_pixels;
    }
    size_t in=egg_index[phase+1]-egg_index[phase],out=240*256*2;
    tinfl_init(pet_view_infl);
    uint8_t *buf=(uint8_t*)shell_pixels;
    if(tinfl_decompress(pet_view_infl,egg_bits+egg_index[phase],&in,buf,buf,&out,TINFL_FLAG_USING_NON_WRAPPING_OUTPUT_BUF)!=TINFL_STATUS_DONE||out!=240*256*2)return;
    for(int y=0;y<256;y++)for(int x=0;x<240;x++){
        uint16_t *px=shell_pixels+y*240+x;
        if(*px==0x43)*px=sky?sky[(y+105)*466+x+113]:0x43;
    }
    lv_image_cache_drop(&shell_image);
    lv_image_set_src(egg,&shell_image);lv_obj_center(egg);lv_obj_invalidate(egg);
    last=key;
}
