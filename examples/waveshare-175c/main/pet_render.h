#pragma once
#include <stdint.h>
#include <stdbool.h>
#include <string.h>

// Both sizes leave the top and bottom labels clear. Custom frames can
// contain opaque corners, so their full diagonal must fit the circle.
#define PET_CANVAS_W 336
#define PET_CANVAS_H 364
typedef struct { int x0,y0,x1,y1; } pet_rect_t;

// Compare before scaling. The return value is an exclusive pixel rectangle.
// LVGL draws from this stable RGB565 canvas under the display lock.
static bool pet_render(uint16_t *canvas,int w,int h,const uint16_t *src,
                       const uint16_t *old,pet_rect_t *dirty)
{
    int left=192,right=0,top=208,bottom=0;
    if (!old) {
        left=top=0;right=192;bottom=208;
    } else {
        for (int y=0;y<208;y++) {
            const uint16_t *a=src+y*192, *b=old+y*192;
            if (!memcmp(a,b,384)) continue;
            if (top>y) top=y;
            bottom=y+1;
            int x=0;
            while (x<left && a[x]==b[x]) ++x;
            left=x;
            x=192;
            while (x>right && a[x-1]==b[x-1]) --x;
            right=x;
        }
        if (!bottom) return false;
    }
    int x0=(left*w+191)/192, x1=(right*w+191)/192;
    int y0=(top*h+207)/208, y1=(bottom*h+207)/208;
    *dirty=(pet_rect_t){x0,y0,x1,y1};
    uint16_t col[PET_CANVAS_W];
    for (int x=x0;x<x1;x++) col[x]=x*192/w;
    int last=-1;
    for (int y=y0;y<y1;y++) {
        int sy=y*208/h;
        uint16_t *out=canvas+y*w;
        if (sy==last) memcpy(out+x0,out-w+x0,(x1-x0)*2);
        else {
            const uint16_t *row=src+sy*192;
            for (int x=x0;x<x1;x++) out[x]=row[col[x]];
        }
        last=sy;
    }
    return true;
}
