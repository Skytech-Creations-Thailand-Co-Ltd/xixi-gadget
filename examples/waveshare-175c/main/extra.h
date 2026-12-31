#pragma once
#define BONUS 52
static uint32_t fx_off[7][BONUS+1];
static uint32_t fx_data;

static bool extra_active(void){return fx_data && !gallery.slots[pet_view_sel].size;}
static void load_extra(void){
    uint32_t h[2];
    if(esp_partition_read(pet_view_part,flight_size,h,sizeof h)!=ESP_OK || memcmp(h,"FXD1",4))return;
    uint32_t start=flight_size+8+sizeof fx_off;
    if(h[1]<=start||h[1]>pet_view_part->size)return;
    if(esp_partition_read(pet_view_part,flight_size+8,fx_off,sizeof fx_off)!=ESP_OK)return;
    uint32_t next=0;
    for(int i=0;i<7;i++){
        if(fx_off[i][0]!=next)return;
        for(int j=1;j<=BONUS;j++){
            if(fx_off[i][j]<=next)return;
            next=fx_off[i][j];
        }
    }
    if(next!=h[1]-start)return;
    gallery_start=pet_align(h[1]);
    fx_data=start;
}
