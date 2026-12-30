/* pet_view.h */
#ifndef PET_VIEW_H
#define PET_VIEW_H

#include <stdint.h>
#include "pet_allocator.h"
#include <stdio.h>
#include <stddef.h>

#include "esp_err.h"
#include "esp_log.h"
#include "esp_partition.h"
#include "lvgl.h"

#ifdef __cplusplus
extern "C" {
#endif

#define PET_VIEW_PART_NAME        "pets"
#define PET_VIEW_IMG_W            192u
#define PET_VIEW_IMG_H            208u
#define PET_VIEW_STRIDE           384u
#define PET_VIEW_FRAME_BYTES      (PET_VIEW_IMG_W * PET_VIEW_IMG_H * 2u)

#define PET_VIEW_ST_IDLE          0u
#define PET_VIEW_ST_WAVE          1u
#define PET_VIEW_ST_WAIT          2u
#define PET_VIEW_ST_WORKING       3u

#define PET_VIEW_POS_X            137
#define PET_VIEW_POS_Y            62

#include <string.h>
#include "esp_heap_caps.h"
#include "miniz.h"

#define PET_VIEW_CELLS 88u
#include "esp_rom_crc.h"
#include "nvs.h"
#include <limits.h>
static const esp_partition_t *pet_view_part;
static esp_partition_mmap_handle_t pet_view_mmap_handle;
static const uint8_t *pet_view_mmap_base;      /* selected pet payload, first byte = cell 0 */
static uint32_t pet_view_off[PET_VIEW_CELLS + 1u]; /* partition-relative, selected pet */
static uint8_t *pet_view_buf[2];               /* alternating PSRAM frame buffers */
static lv_image_dsc_t pet_view_dsc[2];
static tinfl_decompressor *pet_view_infl;
static unsigned pet_view_cur;                  /* buffer currently set as src */
static uint32_t pet_view_shown;                /* cell index in pet_view_buf[pet_view_cur], UINT32_MAX = none */
static lv_obj_t *pet_view_img;
static lv_timer_t *pet_view_timer;
static unsigned pet_view_sel;
static unsigned pet_view_st;
static unsigned pet_view_frame;

static inline uint32_t pet_view_ld32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static inline void pet_view_drop_cache(void)
{
    for (unsigned i = 0; i < 2u; i++) {
        lv_image_cache_drop(&pet_view_dsc[i]);
    }
}

static inline void pet_view_unmap(void)
{
    if (pet_view_mmap_handle != 0) {
        esp_partition_munmap(pet_view_mmap_handle);
        pet_view_mmap_handle = 0;
    }
    pet_view_mmap_base = NULL;
    pet_view_shown = UINT32_MAX;
}

/* Lazy one-time allocations; kept for program lifetime, freed only on partial failure. */
static esp_err_t pet_view_alloc(void)
{
    for (unsigned i = 0; i < 2u; i++) {
        if (pet_view_buf[i] == NULL) {
            pet_view_buf[i] = heap_caps_aligned_alloc(64, PET_VIEW_FRAME_BYTES, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
            if (pet_view_buf[i] == NULL) {
                return ESP_ERR_NO_MEM;
            }
        }
    }
    if (pet_view_infl == NULL) {
        pet_view_infl = heap_caps_malloc(sizeof(tinfl_decompressor), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (pet_view_infl == NULL) {
            pet_view_infl = heap_caps_malloc(sizeof(tinfl_decompressor), MALLOC_CAP_8BIT);
        }
        if (pet_view_infl == NULL) {
            return ESP_ERR_NO_MEM;
        }
    }
    return ESP_OK;
}

typedef struct { char id[25], name[17]; } pet_entry_t;
static pet_entry_t pets[PET_SLOTS];
static unsigned builtins;
static uint32_t gallery_start;
typedef struct { uint32_t selected; pet_extent_t slots[PET_SLOTS]; } gallery_t;
static gallery_t gallery;
static bool occupied(unsigned i) { return i<PET_SLOTS && pets[i].id[0]; }
static unsigned pet_view_count(void) { return PET_SLOTS; }
static void set_upload_entry(unsigned i,pet_entry_t entry) {
    snprintf(entry.id,sizeof(entry.id),"upload-%u",i+1);
    pets[i]=entry;
}

// Validate all offsets and names before mapping a frame or offering the catalog.
static bool read_catalog(int slot, uint32_t limit, pet_entry_t *entries, unsigned *count)
{
    uint8_t header[16];
    uint32_t start = slot < 0 ? 0 : (uint32_t)slot;
    if (!pet_view_part || start>pet_view_part->size || limit>pet_view_part->size-start || limit < 16 ||
        esp_partition_read(pet_view_part,start,header,16) != ESP_OK ||
        memcmp(header,"XPT2",4) || pet_view_ld32(header+8) != 88) return false;
    unsigned n = pet_view_ld32(header+4), total = pet_view_ld32(header+12);
    if (!n || n > 10 || total > limit || (slot >= 0 && (n != 1 || total != limit))) return false;
    unsigned bytes = 4*(n*88+1);
    unsigned first = 16+bytes+n*sizeof(pet_entry_t);
    if (total <= first) return false;
    uint32_t *offset = malloc(bytes);
    if (!offset) return false;
    bool ok = esp_partition_read(pet_view_part,start+16,offset,bytes)==ESP_OK &&
              offset[0]==first && offset[n*88]==total;
    for (unsigned i=0; ok && i<n*88; i++) ok = offset[i]<offset[i+1];
    free(offset);
    if (!ok || esp_partition_read(pet_view_part,start+16+bytes,entries,n*sizeof(*entries))!=ESP_OK)
        return false;
    for (unsigned i=0; i<n; ++i) {
        pet_entry_t *e=entries+i;
        if (!*e->id || !*e->name || e->id[24] || e->name[16] ||
            strspn(e->id,"abcdefghijklmnopqrstuvwxyz0123456789-")!=strlen(e->id) ||
            ((slot>=0) != (strcmp(e->id,"uploaded")==0))) return false;
        for (char *p=e->name; *p; ++p) if (*p<32 || *p>126) return false;
        for (unsigned j=0; j<i; ++j) if (!strcmp(entries[j].id,e->id)) return false;
    }
    *count=n;
    return true;
}

static inline esp_err_t pet_view_map(unsigned index)
{
    if (!occupied(index)) return ESP_ERR_INVALID_ARG;
    bool user=gallery.slots[index].size!=0;
    uint32_t base=user ? gallery.slots[index].base : 0;
    uint32_t offsets[89];
    esp_err_t err = esp_partition_read(pet_view_part, base+16+(user?0:index*88*4),
                                        offsets,sizeof(offsets));
    if (err != ESP_OK) return err;
    uint32_t begin=base+offsets[0], end=base+offsets[88];
    err = pet_view_alloc();
    if (err != ESP_OK) {
        return err;
    }
    for (unsigned i = 0; i < 2u; i++) {
        pet_view_dsc[i].header.magic  = LV_IMAGE_HEADER_MAGIC;
        pet_view_dsc[i].header.cf     = LV_COLOR_FORMAT_RGB565;
        pet_view_dsc[i].header.flags  = 0;
        pet_view_dsc[i].header.w      = PET_VIEW_IMG_W;
        pet_view_dsc[i].header.h      = PET_VIEW_IMG_H;
        pet_view_dsc[i].header.stride = PET_VIEW_STRIDE;
        pet_view_dsc[i].data          = pet_view_buf[i];
        pet_view_dsc[i].data_size     = PET_VIEW_FRAME_BYTES;
    }

    /* Map only the selected pet payload. */
    const void *ptr = NULL;
    esp_partition_mmap_handle_t handle = 0;
    err = esp_partition_mmap(pet_view_part, begin, end - begin, ESP_PARTITION_MMAP_DATA, &ptr, &handle);
    if (err != ESP_OK) {
        return err;
    }
    pet_view_unmap();
    for (unsigned i=0; i<=88; ++i) pet_view_off[i]=offsets[i]-offsets[0];
    pet_view_mmap_handle = handle;
    pet_view_mmap_base   = (const uint8_t *)ptr;
    pet_view_shown       = UINT32_MAX;
    return ESP_OK;
}

/* Raw DEFLATE cell -> RGB565 LE frame. True only on a full exact-size inflate. */
static inline bool pet_view_decode(uint32_t cell, uint8_t *dst)
{
    const uint32_t begin = pet_view_off[cell];
    const uint32_t len   = pet_view_off[cell + 1u] - begin;
    size_t in_bytes = len, out_bytes = PET_VIEW_FRAME_BYTES;
    tinfl_init(pet_view_infl);
    tinfl_status st = tinfl_decompress(pet_view_infl, pet_view_mmap_base + begin, &in_bytes,
                                       dst, dst, &out_bytes, TINFL_FLAG_USING_NON_WRAPPING_OUTPUT_BUF);
    if (st != TINFL_STATUS_DONE || out_bytes != PET_VIEW_FRAME_BYTES) {
        ESP_LOGE("pet_view", "pet %u cell %u inflate failed: status %d, %u/%u bytes",
                 pet_view_sel, (unsigned)cell, (int)st, (unsigned)out_bytes, PET_VIEW_FRAME_BYTES);
        return false;
    }
    return true;
}

static inline void pet_view_show_frame(void)
{
    if (pet_view_img == NULL || pet_view_mmap_base == NULL || pet_view_infl == NULL ||
        pet_view_sel >= pet_view_count() || pet_view_frame >= PET_VIEW_CELLS) {
        return;
    }
    const uint32_t cell = pet_view_frame;
    if (cell == pet_view_shown &&
        lv_image_get_src(pet_view_img) == &pet_view_dsc[pet_view_cur]) {
        return;  /* already decoded and displayed */
    }
    const unsigned next = pet_view_cur ^ 1u;
    lv_image_cache_drop(&pet_view_dsc[next]);  /* before overwriting its buffer */
    if (!pet_view_decode(cell, pet_view_buf[next])) {
        return;  /* keep the previous frame on screen */
    }
    pet_view_cur   = next;
    pet_view_shown = cell;
    lv_image_set_src(pet_view_img, &pet_view_dsc[next]);
}

#include "pet_animation.h"
// Log the first two idle cycles for bench timing checks without logging user data.
static void pet_drawn(lv_event_t *event)
{
    static unsigned previous = UINT_MAX, count;
    static uint32_t last;
    if (pet_view_shown != pet_view_frame || count >= 13 || pet_view_st || pet_view_sel || pet_view_frame > 5 ||
        pet_view_frame == previous || lv_event_get_target(event) != pet_view_img) return;
    uint32_t now = lv_tick_get();
    ESP_LOGI("og-ui", "XPT2 idle frame=%u elapsed=%lu ms y=%d",
             (unsigned)pet_view_frame, (unsigned long)(count ? now - last : 0),
             (int)lv_obj_get_y(pet_view_img));
    last = now;
    previous = pet_view_frame;
    count++;
}

typedef struct { uint32_t size, crc; int slot; char id[25]; } pet_settings_t;
static bool save_gallery(const gallery_t *next)
{
    nvs_handle_t h;
    if (nvs_open("og_pet", NVS_READWRITE, &h)!=ESP_OK) return false;
    bool ok=nvs_set_blob(h,"gallery3",next,sizeof(*next))==ESP_OK && nvs_commit(h)==ESP_OK;
    nvs_close(h);
    return ok;
}

static void restore_gallery(void)
{
    nvs_handle_t h;
    if (nvs_open("og_pet",NVS_READONLY,&h)!=ESP_OK) return;
    gallery_t stored;
    size_t size=sizeof(stored);
    if (nvs_get_blob(h,"gallery3",&stored,&size)==ESP_OK && size==sizeof(stored)) {
        for (unsigned i=0;i<PET_SLOTS;i++) {
            pet_extent_t e=stored.slots[i];
            pet_entry_t entry;
            unsigned count;
            if (!e.size || e.base<gallery_start || e.base>INT32_MAX) continue;
            bool valid=e.base%4096==0 && e.size<=PET_MAX_SIZE &&
                e.base<=pet_view_part->size && pet_align(e.size)<=pet_view_part->size-e.base;
            for (unsigned j=0;j<i && valid;j++) {
                pet_extent_t prior=gallery.slots[j];
                if (prior.size && e.base<prior.base+prior.size && prior.base<e.base+e.size) valid=false;
            }
            if (!valid || !read_catalog(e.base,e.size,&entry,&count)) continue;
            gallery.slots[i]=e;
            set_upload_entry(i,entry);
        }
        if (occupied(stored.selected)) gallery.selected=stored.selected;
    } else {
        // A legacy phone upload takes the first unused position, or position ten.
        pet_settings_t pref;
        size=sizeof(pref);
        if (nvs_get_blob(h,"selection",&pref,&size)==ESP_OK && size==sizeof(pref) && !pref.id[24]) {
            unsigned count, i=builtins<PET_SLOTS?builtins:PET_SLOTS-1;
            pet_entry_t entry;
            if ((pref.slot==0 || pref.slot==1) && pref.size<=PET_MAX_SIZE) {
                uint32_t start=0xa00000u+pref.slot*0x290000u;
                if (read_catalog(start,pref.size,&entry,&count)) {
                    gallery.slots[i]=(pet_extent_t){start,pref.size,pref.crc};
                    set_upload_entry(i,entry);
                    if (!strcmp(pref.id,"uploaded")) gallery.selected=i;
                }
            }
            for (unsigned j=0;j<builtins;j++) if (!strcmp(pref.id,pets[j].id)) gallery.selected=j;
        }
    }
    nvs_close(h);
    pet_view_sel=gallery.selected;
}

static bool pet_view_select(unsigned index)
{
    if (pet_view_map(index)!=ESP_OK) return false;
    pet_view_sel=index;
    pet_view_start_row(pet_view_state_rows[pet_view_st],pet_view_st!=4);
    return pet_view_shown==pet_view_frame;
}

static void pet_view_create(lv_obj_t *parent)
{
    pet_view_part=esp_partition_find_first(ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_ANY, PET_VIEW_PART_NAME);
    if (!read_catalog(-1,0xa00000,pets,&builtins)) {
        ESP_LOGE("og-ui","Invalid XPT2 pack");
        return;
    }
    uint8_t total[4];
    if (esp_partition_read(pet_view_part,12,total,4)!=ESP_OK) return;
    gallery_start=pet_align(pet_view_ld32(total));
    restore_gallery();
    pet_view_img=lv_image_create(parent);
    lv_obj_set_pos(pet_view_img,PET_VIEW_POS_X,PET_VIEW_POS_Y);
    lv_obj_set_scrollable(pet_view_img,false);
    lv_obj_add_event_cb(pet_view_img,pet_drawn,LV_EVENT_DRAW_POST,NULL);
    pet_view_timer=lv_timer_create(pet_view_timer_cb,1680,NULL);
    if (!pet_view_select(pet_view_sel)) {
        ESP_LOGE("og-ui","XPT2 selection failed");
        pet_view_select(0);
    }
    ESP_LOGI("og-ui","XPT2 pets=%u frames=88 selected=%u",pet_view_count(),pet_view_sel);
}

#ifdef __cplusplus
}
#endif
#endif
