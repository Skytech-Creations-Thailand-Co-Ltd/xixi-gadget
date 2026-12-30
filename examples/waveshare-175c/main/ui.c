#include "mode_settings.h"
#include "ui.h"
#include "wifi_store.h"
#include "pet_view.h"
#include "setup_ble.h"
#include "esp_sleep.h"
#include "driver/gpio.h"
#include "bsp/display.h"
#include <string.h>
static lv_obj_t *s_connection, *s_hub_link, *s_setup_button, *s_audio_text;
static bool setup_requested;
#include "bsp/esp32_s3_touch_amoled_1_75c.h"
#include "esp_log.h"
#include "nvs.h"
#include "lvgl.h"
#include <stdio.h>

static const char *TAG = "og-ui";

#include "cJSON.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
static bool ui_lock(void);
static void ui_unlock(void);
static lv_obj_t *s_home;
static lv_obj_t *s_settings, *mode_page, *mode_buttons[2], *mode_hint;
static lv_obj_t *s_pet_value;
static lv_obj_t *s_bubble, *s_hold_label;
static lv_obj_t *s_status;
static lv_obj_t *s_reply_bar;
static lv_obj_t *s_reply_time;
static size_t s_pet_index;

static lv_color_t color(uint32_t rgb) { return lv_color_hex(rgb); }

static void style_panel(lv_obj_t *obj, uint32_t bg, int32_t radius) {
    lv_obj_set_style_bg_color(obj, color(bg), 0);
    lv_obj_set_style_bg_opa(obj, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(obj, 0, 0);
    lv_obj_set_style_radius(obj, radius, 0);
    lv_obj_set_style_pad_all(obj, 0, 0);
}

static lv_obj_t *make_label(lv_obj_t *parent, const char *text,
                            uint32_t rgb, const lv_font_t *font) {
    lv_obj_t *label = lv_label_create(parent);
    lv_label_set_text(label, text);
    lv_obj_set_style_text_color(label, color(rgb), 0);
    lv_obj_set_style_text_font(label, font, 0);
    return label;
}

// A tap previews one original action. Hold to look at a point without swiping.
static void pet_interact(lv_event_t *event) {
    static const uint8_t actions[] = {3,4,1,2,7,6,8,5};
    static unsigned next;
    if (pet_view_st != PET_VIEW_ST_IDLE) return;
    lv_event_code_t code = lv_event_get_code(event);
    if (code == LV_EVENT_SHORT_CLICKED) {
        ESP_LOGI(TAG,"pet pressed");
        pet_view_play(actions[next], false);
        next = (next + 1) % sizeof(actions);
    } else if (code == LV_EVENT_LONG_PRESSED) {
        lv_point_t point;
        lv_area_t area;
        lv_indev_t *input = lv_event_get_indev(event);
        if (!input) return;
        lv_indev_get_point(input, &point);
        lv_obj_get_coords(pet_view_img, &area);
        pet_view_look(point.x - area.x1 - 96, point.y - area.y1 - 104);
    } else {
        pet_view_end_look();
    }
}

static void update_pet_labels(void)
{
    s_pet_index=pet_view_sel;
    const char *name=occupied(s_pet_index)?pets[s_pet_index].name:"No pack";

    lv_label_set_text(s_pet_value,name);
}

static bool change_pet(unsigned index)
{
    if (!pet_view_count() || index>=pet_view_count()) return false;
    gallery_t next=gallery;
    next.selected=index;
    if (!pet_view_select(index) || !save_gallery(&next)) return false;
    gallery=next;
    update_pet_labels();
    return true;
}

static void set_pet_value(void)
{
    unsigned prev=pet_view_sel;
    if (!change_pet(s_pet_index)) {
        pet_view_select(prev);
        update_pet_labels();
    }
}

int32_t gadget_allocate_pet(uint32_t size) {
    if (!pet_view_part || !gallery_start || !ui_lock()) return -1;
    int32_t base=pet_allocate(gallery.slots,gallery_start,pet_view_part->size,size);
    ui_unlock();
    return base;
}

bool gadget_install_slot(int slot,uint32_t base,uint32_t size,uint32_t crc)
{
    unsigned n;
    pet_entry_t entry;
    if (slot<0 || slot>=(int)PET_SLOTS || size>PET_MAX_SIZE ||
        gadget_allocate_pet(size)!=(int32_t)base ||
        !read_catalog(base,size,&entry,&n)) return false;
    const void *ptr;
    esp_partition_mmap_handle_t handle;
    if (esp_partition_mmap(pet_view_part,base,size,ESP_PARTITION_MMAP_DATA,&ptr,&handle)!=ESP_OK)
        return false;
    const uint8_t *data=ptr;
    uint8_t *buf=heap_caps_malloc(PET_VIEW_FRAME_BYTES,MALLOC_CAP_SPIRAM|MALLOC_CAP_8BIT);
    tinfl_decompressor *inf=heap_caps_malloc(sizeof(*inf),MALLOC_CAP_SPIRAM|MALLOC_CAP_8BIT);
    bool ok=buf && inf && esp_rom_crc32_le(0,data,size)==crc;
    for (unsigned i=0;ok && i<88;i++) {
        uint32_t start=pet_view_ld32(data+16+i*4);
        size_t len=pet_view_ld32(data+20+i*4)-start,out=PET_VIEW_FRAME_BYTES;
        tinfl_init(inf);
        ok=tinfl_decompress(inf,data+start,&len,buf,buf,&out,TINFL_FLAG_USING_NON_WRAPPING_OUTPUT_BUF)==TINFL_STATUS_DONE &&
           out==PET_VIEW_FRAME_BYTES;
        if (!(i%8)) vTaskDelay(1);
    }
    free(buf);
    free(inf);
    esp_partition_munmap(handle);
    if (!ok || !ui_lock()) return false;
    pet_entry_t previous=pets[slot];
    pet_extent_t old=gallery.slots[slot];
    gallery.slots[slot]=(pet_extent_t){base,size,crc};
    set_upload_entry(slot,entry);
    bool live=(unsigned)slot==pet_view_sel;
    ok=(!live || pet_view_select(slot)) && save_gallery(&gallery);
    if (!ok) {
        gallery.slots[slot]=old;
        pets[slot]=previous;
        if (live) pet_view_select(slot);
    }
    update_pet_labels();
    ui_unlock();
    return ok;
}

cJSON *gadget_pet_reply(const char *id)
{
    if (!ui_lock()) return NULL;
    unsigned n=pet_view_count(), i=0;
    if (id) {
        while (i<n && strcmp(id,pets[i].id)) ++i;
        unsigned prev=pet_view_sel;
        if (i==n || !change_pet(i)) {
            if (i<n) pet_view_select(prev);
            ui_unlock();
            return NULL;
        }
    }
    cJSON *root=occupied(pet_view_sel)?cJSON_CreateObject():NULL;
    if (root) {
        cJSON_AddStringToObject(root,"selected",pets[pet_view_sel].id);
        cJSON_AddNumberToObject(root,"slot_count",PET_SLOTS);
        unsigned lo=0,hi=PET_MAX_SIZE/4096;
        while (lo<hi) {
            unsigned mid=(lo+hi+1)/2;
            if (pet_allocate(gallery.slots,gallery_start,pet_view_part->size,mid*4096)>=0) lo=mid;
            else hi=mid-1;
        }
        cJSON_AddNumberToObject(root,"max_upload",lo*4096);
        cJSON *list=cJSON_AddArrayToObject(root,"pets");
        for (i=0;list && i<n;i++) {
            if (!occupied(i)) continue;
            cJSON *item=cJSON_CreateObject();
            cJSON_AddNumberToObject(item,"slot",i+1);
            if (gallery.slots[i].size) cJSON_AddNumberToObject(item,"crc32",gallery.slots[i].crc);
            cJSON_AddStringToObject(item,"id",pets[i].id);
            cJSON_AddStringToObject(item,"name",pets[i].name);
            cJSON_AddItemToArray(list,item);
        }
    }
    ui_unlock();
    return root;
}

static void show_home(lv_event_t *event) {
    (void)event;
    if (mode_page) lv_obj_set_hidden(mode_page,true);
    lv_obj_set_hidden(s_settings, true);
    lv_obj_set_hidden(s_home, false);
}

void gadget_ui_settings(void) {
    if (!ui_lock()) return;
    if (!setup_requested && !lv_obj_is_hidden(s_home)) {
        lv_obj_set_hidden(s_home, true);
        lv_obj_set_hidden(s_settings, false);
        ESP_LOGI(TAG, "double press settings");
    }
    ui_unlock();
}

static void pet_previous(lv_event_t *event) {
    (void)event;
    if (!occupied(pet_view_sel)) return;
    do { s_pet_index=(s_pet_index+PET_SLOTS-1)%PET_SLOTS; } while (!occupied(s_pet_index));
    set_pet_value();
}

static void pet_next(lv_event_t *event) {
    (void)event;
    if (!occupied(pet_view_sel)) return;
    do { s_pet_index=(s_pet_index+1)%PET_SLOTS; } while (!occupied(s_pet_index));
    set_pet_value();
}

static lv_obj_t *make_action(lv_obj_t *parent, const char *text,
                             lv_event_cb_t callback) {
    lv_obj_t *button = lv_button_create(parent);
    style_panel(button, 0x14243A, 12);
    lv_obj_set_style_bg_color(button, color(0x1D3450), LV_STATE_PRESSED);
    lv_obj_set_style_pad_hor(button, 12, 0);
    lv_obj_set_style_pad_ver(button, 8, 0);
    lv_obj_add_event_cb(button, callback, LV_EVENT_CLICKED, NULL);
    lv_obj_t *label = make_label(button, text, 0xF4F8FF,
                                 &lv_font_montserrat_14);
    lv_obj_center(label);
    return button;
}

static lv_obj_t *setup_page, *setup_hint, *setup_retry, *setup_close;
extern bool setup_ble_window_active(void);
static bool onboarding;
extern void setup_make_device_id(char *,size_t);
extern void setup_ble_finish(void);
extern bool setup_ble_ready(void);
extern bool setup_ble_authorized(void);

extern bool setup_ble_phone_verified(void);
extern int setup_ble_boot_bonds(void);
static bool check_bond_at_boot;
static bool paired_before;

/* The old og_pet/setup_seen flag was also written on Close, so it is
 * not evidence of pairing. Keep this independent of Wi-Fi and Hub setup. */
static bool agent_setup_saved(void)
{
    nvs_handle_t h;
    uint8_t ready = 0;
    if (nvs_open("xixi_setup", NVS_READONLY, &h) != ESP_OK) return false;
    esp_err_t rc = nvs_get_u8(h, "agent", &ready);
    nvs_close(h);
    return rc == ESP_OK && ready == 1;
}

static bool phone_pair_saved(void)
{
    nvs_handle_t h;
    uint8_t paired = 0;
    if (nvs_open("xixi_ble", NVS_READONLY, &h) != ESP_OK) return false;
    esp_err_t rc = nvs_get_u8(h, "phone_paired", &paired);
    nvs_close(h);
    return rc == ESP_OK && paired == 1;
}

static void remember_verified_phone(void)
{
    static bool attempted;
    if (paired_before || attempted || !setup_ble_phone_verified()) return;
    attempted = true;
    nvs_handle_t h;
    esp_err_t rc = nvs_open("xixi_ble", NVS_READWRITE, &h);
    if (rc == ESP_OK) {
        rc = nvs_set_u8(h, "phone_paired", 1);
        if (rc == ESP_OK) rc = nvs_commit(h);
        nvs_close(h);
    }
    paired_before = rc == ESP_OK;
    if (paired_before) ESP_LOGI(TAG, "phone pairing saved");
    else ESP_LOGW(TAG, "phone pairing not saved: %s", esp_err_to_name(rc));
}

static void dismiss_setup(lv_event_t *event)
{
    (void)event;
    onboarding=false;
    if (setup_requested) setup_ble_finish();
    lv_obj_set_hidden(setup_page,true);
    setup_requested=false;
    ESP_LOGI(TAG,"setup dismissed");
}

static void retry_setup(lv_event_t *event)
{
    (void)event;
    onboarding=true;
    lv_obj_set_hidden(setup_retry,true);
    lv_obj_align(setup_close,LV_ALIGN_TOP_MID,0,376);
    lv_label_set_text(setup_hint,"Starting Bluetooth...");
}

static void show_setup_qr(void)
{
    if (!setup_page) {
        char id[16], uri[64], name[26];
        setup_make_device_id(id,sizeof(id));
        snprintf(name,sizeof(name),"xixi-%s",id+6);
        snprintf(uri,sizeof(uri),"tavinconnects://gadget-hub/v1/%s",id);
        setup_page=lv_obj_create(lv_screen_active());
        lv_obj_set_size(setup_page,466,466);
        lv_obj_set_pos(setup_page,0,0);
        style_panel(setup_page,0x050B18,0);
        lv_obj_set_scrollable(setup_page,false);
        lv_obj_t *title=make_label(setup_page,"TavinConnects",0xffffff,&lv_font_montserrat_14);
        lv_obj_align(title,LV_ALIGN_TOP_MID,0,39);
        setup_hint=make_label(setup_page,"Starting Bluetooth...",0xafc0d9,&lv_font_montserrat_14);
        lv_obj_align(setup_hint,LV_ALIGN_TOP_MID,0,65);
        lv_obj_t *qr=lv_qrcode_create(setup_page);
        lv_qrcode_set_size(qr,222);
        lv_qrcode_set_quiet_zone(qr,true);
        lv_qrcode_set_dark_color(qr,lv_color_black());
        lv_qrcode_set_light_color(qr,lv_color_white());
        bool encoded=lv_qrcode_update(qr,uri,strlen(uri))==LV_RESULT_OK;
        lv_obj_align(qr,LV_ALIGN_TOP_MID,0,96);
        lv_obj_t *label=make_label(setup_page,name,0x77f0d9,&lv_font_montserrat_14);
        lv_obj_align(label,LV_ALIGN_TOP_MID,0,327);
        lv_obj_t *legacy=make_label(setup_page,"Or tap Find it nearby",0xafc0d9,&lv_font_montserrat_14);
        lv_obj_align(legacy,LV_ALIGN_TOP_MID,0,351);
        setup_close=make_action(setup_page,"Close",dismiss_setup);
        setup_retry=make_action(setup_page,"Retry",retry_setup);
        lv_obj_set_size(setup_close,108,48);
        lv_obj_set_size(setup_retry,108,48);
        lv_obj_align(setup_retry,LV_ALIGN_TOP_MID,-60,376);
        ESP_LOGI(TAG,"setup QR encoded=%d device=%s",encoded,id);
    }
    lv_obj_set_hidden(setup_page,false);
    lv_obj_move_foreground(setup_page);
    retry_setup(NULL);
}

static void phone_setup(lv_event_t *event)
{
    (void)event;
    if (paired_before) {
        if (!setup_ble_ready() || setup_ble_authorized()) return;
        setup_ble_open();
        setup_requested=true;
        lv_label_set_text(lv_obj_get_child(s_setup_button,0),"Waiting for app");
        return;
    }
    show_setup_qr();
}


static void build_home(lv_obj_t *root) {
    s_home = lv_obj_create(root);
    lv_obj_set_size(s_home, 466, 466);
    lv_obj_set_pos(s_home, 0, 0);
    style_panel(s_home, 0x050B18, 0);
    lv_obj_set_style_pad_all(s_home, 0, 0);
    lv_obj_set_style_border_width(s_home, 0, 0);

    s_connection = make_label(s_home, "WiFi OFF", 0xFF6868, &lv_font_montserrat_14);
    lv_obj_align(s_connection, LV_ALIGN_TOP_MID, -46, 34);
    lv_obj_t *divider = make_label(s_home, "|", 0xAFC0D9, &lv_font_montserrat_14);
    lv_obj_align(divider, LV_ALIGN_TOP_MID, 0, 34);
    s_hub_link = make_label(s_home, "Hub OFF", 0xFF6868, &lv_font_montserrat_14);
    lv_obj_align(s_hub_link, LV_ALIGN_TOP_MID, 48, 34);

    pet_view_create(s_home);
    if (pet_view_img) {
        lv_obj_set_clickable(pet_view_img, true);
        lv_obj_add_event_cb(pet_view_img, pet_interact, LV_EVENT_SHORT_CLICKED, NULL);
        lv_obj_add_event_cb(pet_view_img, pet_interact, LV_EVENT_LONG_PRESSED, NULL);
        lv_obj_add_event_cb(pet_view_img, pet_interact, LV_EVENT_RELEASED, NULL);
        lv_obj_add_event_cb(pet_view_img, pet_interact, LV_EVENT_PRESS_LOST, NULL);
    }
    lv_obj_t *bubble = lv_obj_create(s_home);
    lv_obj_set_size(bubble, 286, 68);
    lv_obj_set_pos(bubble, 90, 288);
    style_panel(bubble, 0x17263C, 18);
    s_bubble = make_label(bubble, "Connecting...", 0xF4F8FF,
                          &lv_font_montserrat_14);
    lv_obj_center(s_bubble);
    s_hold_label = make_label(bubble, "", 0x77F0D9, &lv_font_montserrat_14);
    lv_obj_center(s_hold_label);
    lv_obj_set_hidden(s_hold_label,true);

    s_reply_bar = lv_bar_create(s_home);
    lv_obj_set_size(s_reply_bar, 196, 8);
    lv_obj_align(s_reply_bar, LV_ALIGN_BOTTOM_MID, 0, -78);
    lv_bar_set_range(s_reply_bar, 0, 100);
    lv_bar_set_value(s_reply_bar, 0, LV_ANIM_OFF);
    lv_obj_set_style_bg_color(s_reply_bar, color(0x243550), LV_PART_MAIN);
    lv_obj_set_style_bg_color(s_reply_bar, color(0x58DCCB), LV_PART_INDICATOR);
    lv_obj_set_hidden(s_reply_bar, true);
    s_reply_time = make_label(s_home, "", 0xAFC0D9,
                              &lv_font_montserrat_14);
    lv_obj_align(s_reply_time, LV_ALIGN_BOTTOM_MID, 0, -56);
    lv_obj_set_hidden(s_reply_time, true);

    s_status = make_label(s_home, "Hold the physical button to talk",
                          0xAFC0D9, &lv_font_montserrat_14);
    lv_obj_align(s_status, LV_ALIGN_BOTTOM_MID, 0, -30);
}

static void make_setting_row(lv_obj_t *parent, int y, const char *heading,
                             const char *value) {
    lv_obj_t *row = lv_obj_create(parent);
    lv_obj_set_size(row, 342, 64);
    lv_obj_set_pos(row, 62, y);
    style_panel(row, 0x14243A, 15);
    lv_obj_t *title = make_label(row, heading, 0xAFC0D9,
                                 &lv_font_montserrat_14);
    lv_obj_align(title, LV_ALIGN_TOP_LEFT, 16, 12);
    lv_obj_t *detail = make_label(row, value, 0xF4F8FF,
                                  &lv_font_montserrat_14);
    lv_obj_align(detail, LV_ALIGN_BOTTOM_LEFT, 16, -12);
    if (y==202) s_audio_text=detail;
}

/* Serialised by the display lock, also held during LVGL timer callbacks. */
static bool screen_off;
static void power_locked(bool sleep)
{
    if (sleep) {
        /* Key2 drives SYS_OUT high via T1. Wait for release before arming wake. */
        if (gpio_get_level(GPIO_NUM_3) ||
            esp_sleep_enable_ext1_wakeup_io(1ULL << GPIO_NUM_3,
                                            ESP_EXT1_WAKEUP_ANY_HIGH) != ESP_OK) {
            ESP_LOGW(TAG, "power wake unavailable, staying awake");
            return;
        }
        ESP_LOGI(TAG, "deep sleep, wake with PWR");
        bsp_display_backlight_off();
        esp_deep_sleep_start();
        return;
    }
    esp_err_t rc = screen_off ? bsp_display_backlight_on() : bsp_display_backlight_off();
    if (rc == ESP_OK) {
        screen_off = !screen_off;
        ESP_LOGI(TAG, "power screen %s", screen_off ? "off" : "on");
    }
}

void gadget_ui_power(bool sleep)
{
    if (bsp_display_lock(500) != ESP_OK) return;
    power_locked(sleep);
    bsp_display_unlock();
}

static lv_obj_t *repair_panel;
static void answer_repair(lv_event_t *e)
{
    bool approve = lv_event_get_user_data(e) != NULL;
    bool accepted = setup_repair_decide(approve);
    lv_obj_set_hidden(repair_panel,true);
    if (accepted) show_setup_qr();
}

static void refresh_repair(void)
{
    if (!setup_repair_pending()) {
        if (repair_panel) lv_obj_set_hidden(repair_panel,true);
        return;
    }
    if (!repair_panel) {
        repair_panel=lv_obj_create(lv_layer_top());
        lv_obj_set_size(repair_panel,356,208);
        lv_obj_center(repair_panel);
        style_panel(repair_panel,0x122238,26);
        lv_obj_set_scrollable(repair_panel,false);
        lv_obj_t *label=make_label(repair_panel,"Pair this phone again?",
                                    0xffffff,&lv_font_montserrat_14);
        lv_obj_align(label,LV_ALIGN_TOP_MID,0,20);
        label=make_label(repair_panel,"Replace its saved Bluetooth key?\nOnly allow if you just tried to pair.\nThen reconnect within 60 seconds.",
                         0xafc0d9,&lv_font_montserrat_14);
        lv_obj_set_style_text_align(label,LV_TEXT_ALIGN_CENTER,0);
        lv_obj_align(label,LV_ALIGN_TOP_MID,0,54);
        lv_obj_t *cancel=make_action(repair_panel,"Cancel",answer_repair);
        lv_obj_t *allow=make_action(repair_panel,"Pair again",answer_repair);
        lv_obj_remove_event_cb(allow,answer_repair);
        lv_obj_add_event_cb(allow,answer_repair,LV_EVENT_CLICKED,repair_panel);
        lv_obj_set_size(cancel,128,48);
        lv_obj_set_size(allow,128,48);
        lv_obj_align(cancel,LV_ALIGN_BOTTOM_MID,-72,-16);
        lv_obj_align(allow,LV_ALIGN_BOTTOM_MID,72,-16);
    }
    lv_obj_set_hidden(repair_panel,false);
}

static lv_obj_t *reset_button, *reset_panel;

static void reset_answer(lv_event_t *e)
{
    lv_obj_set_hidden(reset_panel,true);
    if (paired_before && lv_event_get_user_data(e)) setup_ble_reset_local();
}

static void ask_reset(lv_event_t *e)
{
    (void)e;
    if (!paired_before) return;
    if (!reset_panel) {
        reset_panel=lv_obj_create(lv_layer_top());
        lv_obj_set_size(reset_panel,356,208);
        lv_obj_center(reset_panel);
        style_panel(reset_panel,0x122238,26);
        lv_obj_set_scrollable(reset_panel,false);
        lv_obj_t *label=make_label(reset_panel,
            "Reset phone pairing?\nDisconnect and forget the phone.\nWi-Fi, Hub and pets stay saved.",
            0xffffff,&lv_font_montserrat_14);
        lv_obj_set_style_text_align(label,LV_TEXT_ALIGN_CENTER,0);
        lv_obj_align(label,LV_ALIGN_TOP_MID,0,28);
        lv_obj_t *cancel=make_action(reset_panel,"Cancel",reset_answer);
        lv_obj_t *ok=make_action(reset_panel,"Reset",reset_answer);
        lv_obj_remove_event_cb(ok,reset_answer);
        lv_obj_add_event_cb(ok,reset_answer,LV_EVENT_CLICKED,reset_panel);
        lv_obj_set_size(cancel,128,48);
        lv_obj_set_size(ok,128,48);
        lv_obj_align(cancel,LV_ALIGN_BOTTOM_MID,-72,-16);
        lv_obj_align(ok,LV_ALIGN_BOTTOM_MID,72,-16);
    }
    lv_obj_set_hidden(reset_panel,false);
}

static void layout_phone(void)
{
    lv_obj_set_hidden(reset_button,!paired_before);
    lv_obj_set_size(s_setup_button,paired_before ? 148 : 190,44);
    lv_obj_align(s_setup_button,LV_ALIGN_BOTTOM_MID,paired_before ? -76 : 0,-60);
}

static bool hub_linked;
static void update_links(bool wifi)
{
    static int last = -1;
    int flags = (wifi ? 1 : 0) | (wifi && hub_linked ? 2 : 0);
    if (last == flags) return;
    last = flags;
    lv_label_set_text(s_connection, wifi ? "WiFi ON" : "WiFi OFF");
    lv_obj_set_style_text_color(s_connection, color(wifi ? 0x54E59B : 0xFF6868), LV_PART_MAIN);
    lv_label_set_text(s_hub_link, flags == 3 ? "Hub Link" : "Hub OFF");
    lv_obj_set_style_text_color(s_hub_link, color(flags == 3 ? 0x54E59B : 0xFF6868), LV_PART_MAIN);
}

static void ui_set_text(lv_obj_t *,const char *);
static void refresh_modes(void)
{
    if (!mode_page || lv_obj_is_hidden(mode_page)) return;
    uint8_t flags=og_board_mode_flags();
    for (unsigned i=0;i<2;i++) {
        bool voice=(flags & (1u<<i))!=0;
        ui_set_text(lv_obj_get_child(mode_buttons[i],0),voice?"Buttons + voice":"Buttons only");
        lv_obj_set_style_bg_color(mode_buttons[i],color(voice?0x156053:0x14243A),0);
    }
}

static void toggle_mode(lv_event_t *e)
{
    unsigned i=lv_event_get_target(e)==mode_buttons[1];
    bool ok=og_board_mode_save(i,!(og_board_mode_flags() & (1u<<i)));
    ui_set_text(mode_hint,ok?"Saved on gadget":"Could not save");
    refresh_modes();
}

static void open_modes(lv_event_t *e)
{
    (void)e;
    lv_obj_set_hidden(mode_page,false);
    lv_obj_move_foreground(mode_page);
    ui_set_text(mode_hint,"Tap a setting to change it");
    refresh_modes();
}

static void close_modes(lv_event_t *e)
{
    (void)e;
    lv_obj_set_hidden(mode_page,true);
}

static void build_modes(void)
{
    lv_obj_t *open=make_action(s_settings,"MODES",open_modes);
    lv_obj_set_size(open,88,38);
    lv_obj_set_pos(open,290,66);
    mode_page=lv_obj_create(s_settings);
    style_panel(mode_page,0x050B18,0);
    lv_obj_set_size(mode_page,466,466);
    lv_obj_set_pos(mode_page,0,0);
    lv_obj_set_hidden(mode_page,true);
    lv_obj_align(make_label(mode_page,"MODE CONTROLS",0xffffff,&lv_font_montserrat_14),LV_ALIGN_TOP_MID,0,44);
    mode_hint=make_label(mode_page,"",0xAFC0D9,&lv_font_montserrat_14);
    lv_obj_align(mode_hint,LV_ALIGN_TOP_MID,0,74);
    for (unsigned i=0;i<2;i++) {
        lv_obj_t *title=make_label(mode_page,i?"Translation (in development)":"Meeting",0x77F0D9,&lv_font_montserrat_14);
        lv_obj_align(title,LV_ALIGN_TOP_MID,0,112+i*112);
        mode_buttons[i]=make_action(mode_page,"Buttons only",toggle_mode);
        lv_obj_set_size(mode_buttons[i],270,52);
        lv_obj_align(mode_buttons[i],LV_ALIGN_TOP_MID,0,138+i*112);
    }
    lv_obj_align(make_label(mode_page,"Voice requests need a button tap",0xAFC0D9,&lv_font_montserrat_14),LV_ALIGN_TOP_MID,0,324);
    lv_obj_t *back=make_action(mode_page,"BACK",close_modes);
    lv_obj_set_size(back,116,44);
    lv_obj_align(back,LV_ALIGN_TOP_MID,0,364);
}

static void settings_tick(lv_timer_t *timer)
{
    (void)timer;
    refresh_modes();
    update_links(setup_wifi_online());
    refresh_repair();
    if (check_bond_at_boot && setup_ble_ready() && setup_ble_boot_bonds() >= 0) {
        check_bond_at_boot=false;
        if (!setup_ble_boot_bonds() && !setup_ble_phone_verified()) {
            paired_before=false;
            lv_label_set_text(lv_obj_get_child(s_setup_button,0),"Phone setup");
            ESP_LOGI(TAG,"setup recovering missing bond");
            show_setup_qr();
        }
    }
    bool just_verified = !paired_before && setup_ble_phone_verified();
    remember_verified_phone();
    layout_phone();
    if (paired_before && !setup_requested && setup_ble_ready() &&
        (setup_ble_boot_bonds()==1 || setup_ble_phone_verified()))
        setup_ble_resume_saved();
    if (onboarding && setup_ble_ready()) {
        setup_ble_open();
        if (setup_ble_window_active()) {
            onboarding=false;
            setup_requested=true;
            lv_label_set_text(setup_hint,"Add device  /  Scan QR");
        }
    }
    if (setup_requested && (setup_ble_authorized() || just_verified)) {
        if (setup_page) lv_obj_set_hidden(setup_page,true);
        lv_label_set_text(lv_obj_get_child(s_setup_button,0),"App connect");
        show_home(NULL);
        setup_requested=false;
    }
    if (!setup_ble_window_active() && setup_ble_take_idle_timeout() && setup_requested &&
        !paired_before && !setup_ble_phone_verified() && !onboarding)
        power_locked(true);
    if (setup_requested && !setup_ble_window_active()) {
        setup_requested=false;
        if (paired_before) {
            if (setup_page) lv_obj_set_hidden(setup_page,true);
            lv_label_set_text(lv_obj_get_child(s_setup_button,0),"App connect");
        } else if (setup_page) {
            lv_label_set_text(setup_hint,"Pairing paused");
            lv_obj_align(setup_close,LV_ALIGN_TOP_MID,60,376);
            lv_obj_set_hidden(setup_retry,false);
        }
    }
#ifdef OG_J26
    extern bool j26_active(void);
    const char *route=j26_active()?"SC-J26":"Built-in mic + speaker";
    if (strcmp(lv_label_get_text(s_audio_text),route)) lv_label_set_text(s_audio_text,route);
#endif
}

static void build_settings(lv_obj_t *root) {
    s_settings = lv_obj_create(root);
    lv_obj_set_size(s_settings, 466, 466);
    lv_obj_set_pos(s_settings, 0, 0);
    style_panel(s_settings, 0x050B18, 0);
    lv_obj_set_style_pad_all(s_settings, 0, 0);
    lv_obj_set_style_border_width(s_settings, 0, 0);
    lv_obj_set_hidden(s_settings, true);

    make_action(s_settings, "BACK", show_home);
    lv_obj_t *title = make_label(s_settings, "SETTINGS", 0xF4F8FF,
                                 &lv_font_montserrat_14);
    lv_obj_align(title, LV_ALIGN_TOP_MID, 0, 25);
    lv_obj_t *back = lv_obj_get_child(s_settings, 0);
    lv_obj_set_size(back, 58, 32);
    lv_obj_set_pos(back, 70, 68);

    lv_obj_t *pet_row = lv_obj_create(s_settings);
    lv_obj_set_size(pet_row, 342, 74);
    lv_obj_set_pos(pet_row, 62, 116);
    style_panel(pet_row, 0x14243A, 15);
    lv_obj_t *pet_heading = make_label(pet_row, "PET", 0xAFC0D9,
                                       &lv_font_montserrat_14);
    lv_obj_align(pet_heading, LV_ALIGN_TOP_LEFT, 16, 12);
    s_pet_value = make_label(pet_row, "", 0xF4F8FF,
                             &lv_font_montserrat_14);
    lv_obj_set_width(s_pet_value,158);
    lv_label_set_long_mode(s_pet_value,LV_LABEL_LONG_DOT);
    lv_obj_align(s_pet_value, LV_ALIGN_BOTTOM_LEFT, 16, -12);
    lv_obj_t *previous = make_action(pet_row, "PREV", pet_previous);
    lv_obj_set_size(previous, 68, 36);
    lv_obj_align(previous, LV_ALIGN_RIGHT_MID, -92, 6);
    lv_obj_t *next = make_action(pet_row, "NEXT", pet_next);
    lv_obj_set_size(next, 68, 36);
    lv_obj_align(next, LV_ALIGN_RIGHT_MID, -12, 6);

#ifdef OG_J26
    extern bool j26_active(void);
    make_setting_row(s_settings, 202, "AUDIO ROUTE", j26_active()?"SC-J26":"Built-in mic + speaker");
    make_setting_row(s_settings, 276, "SC-J26", "Pair via TavinConnects");
#else
    make_setting_row(s_settings, 202, "AUDIO ROUTE", "Built-in mic + speaker");
    make_setting_row(s_settings, 276, "SC-J26", "Scan only in TavinConnects");
#endif
    lv_obj_t *setup = make_action(s_settings, paired_before ? "App connect" : "Phone setup", phone_setup);
    s_setup_button=setup;
    build_modes();
    lv_timer_create(settings_tick,500,NULL);
    reset_button=make_action(s_settings,"Reset pairing",ask_reset);
    lv_obj_set_size(reset_button,144,44);
    lv_obj_align(reset_button,LV_ALIGN_BOTTOM_MID,76,-60);
    layout_phone();
}

// A missed CST9217 release IRQ otherwise leaves LVGL pressed indefinitely.
// Read via the registered input adapter, never a second I2C consumer.
static esp_err_t read_panel(esp_lcd_touch_handle_t tp, esp_lcd_touch_point_data_t *points,
                            uint8_t *count, uint8_t capacity, void *arg)
{
    (void)arg;
    static bool down;
    static unsigned reads, invalid, edges;
    *count=0;
    esp_err_t err=esp_lcd_touch_read_data(tp);
    if (err==ESP_OK) err=esp_lcd_touch_get_data(tp,points,count,capacity);
    if (screen_off) *count=0;
    if (err!=ESP_OK) ++invalid;
    ++reads;
    bool pressed=err==ESP_OK && *count;
    if (down!=pressed) {
        down=pressed;
        if (++edges<=24) ESP_LOGI("og-touch","%s x=%d y=%d",pressed?"press":"release",
                                  pressed?points[0].x:0,pressed?points[0].y:0);
    }
    if (reads==20 || reads==300 || reads==900)
        ESP_LOGI("og-touch","reads=%u invalid=%u edges=%u",reads,invalid,edges);
    return err;
}

static void touch_poll(lv_timer_t *timer)
{
    esp_lv_adapter_touch_notify_interrupt(bsp_display_get_input_dev());
}

void gadget_ui_init(void) {
    if (bsp_display_lock(1000) != ESP_OK) {
        ESP_LOGE(TAG, "could not lock display for UI setup");
        return;
    }
    const esp_lv_adapter_touch_callbacks_t callbacks={.custom_touch_read=read_panel};
    esp_err_t touch_err=esp_lv_adapter_set_touch_callbacks(bsp_display_get_input_dev(),&callbacks);
    ESP_LOGI("og-touch","input fallback %s",esp_err_to_name(touch_err));
    lv_timer_create(touch_poll,25,NULL);
    lv_obj_t *root = lv_screen_active();
    style_panel(root, 0x050B18, 0);
    build_home(root);
    paired_before = phone_pair_saved();
    check_bond_at_boot = paired_before;
    build_settings(root);
    if (!paired_before && !agent_setup_saved()) show_setup_qr();
    ESP_LOGI(TAG, "boot phone setup=%d", onboarding);
    update_pet_labels();
    lv_obj_set_scrollable(root, false);
    lv_obj_set_scrollable(s_home, false);
    lv_obj_set_scrollable(s_settings, false);
    bsp_display_unlock();
}

void gadget_ui_set_reply_progress(uint8_t percent, uint16_t seconds_left,
                                  bool estimated) {
    if (s_reply_bar == NULL || s_reply_time == NULL ||
        bsp_display_lock(1) != ESP_OK) return;
    if (percent > 100) percent = 100;
    lv_bar_set_value(s_reply_bar, percent, LV_ANIM_OFF);
    lv_obj_set_hidden(s_reply_bar, false);
    uint16_t minutes = seconds_left / 60;
    uint16_t seconds = seconds_left % 60;
    lv_label_set_text_fmt(s_reply_time, "%s%u:%02u",
                          estimated ? "~" : "", minutes, seconds);
    lv_obj_set_hidden(s_reply_time, false);
    bsp_display_unlock();
}

/* =============================================================================
 * gadget_ui_connection() / gadget_ui_code()  —  ui.c
 * LVGL 9 · ESP-IDF 5.5.2
 *
 * ui.c already provides lvgl.h, esp_err.h, bsp_display.h and stdio.h.
 * pet_view_state(unsigned) is provided by the pet widget module.
 * ========================================================================== */

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>

/* ---- state added by these callbacks ------------------------------------- */
static lv_obj_t * s_code_panel;      /* six digit overlay, parent = lv_layer_top */
static lv_obj_t * s_code_label;      /* the digits themselves                   */
static bool ui_lock(void)
{
    return bsp_display_lock(100) == ESP_OK;
}

static void ui_unlock(void)
{
    bsp_display_unlock();
}

static bool ui_streq(const char * a, const char * b)
{
    if (a == NULL || b == NULL) return false;
    while (*a != '\0' && *b != '\0') {
        char ca = *a;
        char cb = *b;
        if (ca >= 'A' && ca <= 'Z') ca = (char)(ca + 32);
        if (cb >= 'A' && cb <= 'Z') cb = (char)(cb + 32);
        if (ca != cb) return false;
        a++;
        b++;
    }
    return *a == *b;
}

/* returns the object itself when it is a label, else its first label child */
static lv_obj_t * ui_first_label(lv_obj_t * obj)
{
    if (obj == NULL) return NULL;
    if (lv_obj_check_type(obj, &lv_label_class)) return obj;

    uint32_t n = lv_obj_get_child_count(obj);
    for (uint32_t i = 0; i < n; i++) {
        lv_obj_t * child = lv_obj_get_child(obj, i);
        if (lv_obj_check_type(child, &lv_label_class)) return child;
    }
    return NULL;
}

static void ui_set_text(lv_obj_t * obj, const char * text)
{
    lv_obj_t * label = ui_first_label(obj);
    if (label == NULL) return;
    lv_label_set_text(label, (text != NULL) ? text : "");
}

static void ui_show(lv_obj_t * obj, bool visible)
{
    if (obj == NULL) return;
    lv_obj_set_hidden(obj, !visible);
}

/* ---- state table --------------------------------------------------------
 * pet: 0 idle · 1 waving · 2 waiting · 3 review · 4 failed
 *   offline    -> 0 idle      connecting -> 2 waiting
 *   ready      -> 0 idle      listening  -> 2 waiting
 *   thinking   -> 3 review · 4 failed   speaking   -> 1 waving (talking gesture)
 *   error      -> 0 idle
 * ---------------------------------------------------------------------- */
typedef struct {
    const char * key;
    const char * hint;    /* short bubble hint   */
    const char * hub;     /* brief hub tag       */
    uint8_t      pet;
    bool         speaking;
} ui_state_map_t;

static const ui_state_map_t s_states[] = {
    { "offline",    "Offline",    "Hub down", 0, false },
    { "connecting", "Connecting", "Hub link", 2, false },
    { "ready",      "Ready",      "Hub up",   0, false },
    { "listening",  "Listening",  "Hub live", 2, false },
    { "confirm_rec", "Start meeting?", "Hub live", 1, false },
    { "confirm_m0", "Meeting: buttons only?", "Hub live", 1, false },
    { "confirm_m1", "Meeting: add voice?", "Hub live", 1, false },
    { "confirm_t0", "Translate: buttons only?", "Hub live", 1, false },
    { "confirm_t1", "Translate: add voice?", "Hub live", 1, false },
    { "modes_saved", "Mode saved", "Hub live", 1, false },
    { "requesting", "Release now - waiting for Hub", "Hub live", 3, false },
    { "meeting", "REC  Meeting", "Hub live", 2, false },
    { "saving", "Saving meeting...", "Hub live", 3, false },
    { "mode_error", "Mode unavailable", "Hub live", 4, false },
    { "notes_busy", "Writing notes...", "Hub live", 3, false },
    { "meeting_error", "Check meeting storage", "Hub live", 4, false },
    { "buffering", "Loading reply", "Hub live", 3, false },
    { "thinking",   "Thinking",   "Hub live", 3, false },
    { "speaking",   "Speaking",   "Hub live", 1, true  },
    { "mic_error", "Mic error", "PTT error", 4, false },
    { "capture_error", "Recording too short or invalid", "PTT error", 4, false },
    { "asr_error", "ASR error", "PTT error", 4, false },
    { "no_speech", "No speech detected", "PTT error", 4, false },
    { "agent_error", "Agent error", "PTT error", 4, false },
    { "agent_timeout", "Agent timeout", "PTT error", 4, false },
    { "turn_timeout", "Turn timeout", "PTT error", 4, false },
    { "tts_error", "TTS error", "PTT error", 4, false },
    { "speaker_error", "Speaker error", "PTT error", 4, false },
    { "link_error", "Hub link error", "Hub err", 4, false },
    { "error", "Hub request failed", "PTT error", 4, false },
};

static const ui_state_map_t * ui_state_lookup(const char * state)
{
    const size_t count = sizeof(s_states) / sizeof(s_states[0]);

    if (state != NULL) {
        for (size_t i = 0; i < count; i++) {
            if (ui_streq(state, s_states[i].key)) return &s_states[i];
        }
    }
    for (size_t i = 0; i < count; i++) {          /* fallback */
        if (ui_streq("offline", s_states[i].key)) return &s_states[i];
    }
    return &s_states[0];
}

// Overlay the live status so an early release restores it without guessing.
void gadget_ui_meeting_countdown(unsigned seconds)
{
    if (!ui_lock()) return;
    if (seconds && !screen_off && !setup_requested && !lv_obj_is_hidden(s_home)) {
        lv_label_set_text_fmt(s_hold_label,"Hold for meeting   %u",seconds);
        lv_obj_set_hidden(s_bubble,true);
        lv_obj_set_hidden(s_hold_label,false);
    } else {
        lv_obj_set_hidden(s_hold_label,true);
        lv_obj_set_hidden(s_bubble,false);
    }
    ui_unlock();
}

/* ---- progress (reply bar) : visible only while speaking ------------------ */
void gadget_ui_connection(bool wifi, const char * state)
{
    bool confirm=state && !strncmp(state,"confirm_",8);
    bool meeting=state && !strcmp(state,"meeting");
    bool volume=(state && !strncmp(state, "Volume ", 7));
    const ui_state_map_t * map = ui_state_lookup(volume ? "ready" : state);

    if (!ui_lock()) return;
    lv_obj_set_hidden(s_hold_label,true);
    lv_obj_set_hidden(s_bubble,false);
    if (meeting || confirm) {
        if (screen_off) power_locked(false);
        show_home(NULL);
    }
    lv_obj_set_style_text_color(s_bubble,color(meeting?0xFF6868:0xF4F8FF),LV_PART_MAIN);
    pet_view_state(map->pet);
    hub_linked = strcmp(map->key, "connecting") && strcmp(map->key, "offline") &&
                 strcmp(map->key, "link_error") && strcmp(map->key, "error");
    update_links(wifi);
    ui_set_text(s_bubble, volume ? state : map->hint);           /* short state hint */
    ui_set_text(s_status, confirm ? "Tap lower key to confirm (10s)" : meeting ? "Double press to stop" : map->pet == 2 && wifi ? "Hold to talk, release to send" : "Hold PTT to talk");  /* physical PTT instruction */

    if (!map->speaking) {
        ui_show(s_reply_bar, false);
        ui_show(s_reply_time, false);
    }
    ui_unlock();
}

/* ---- callback : six digit code panel ------------------------------------ */
void gadget_ui_code(int code)
{
    if (!ui_lock()) return;

    if (code < 0) {                 /* -1 (or any negative) hides the panel */
        ui_show(s_code_panel, false);
        ui_unlock();
        return;
    }

    if (s_code_panel == NULL) {
        s_code_panel = lv_obj_create(lv_layer_top());
        lv_obj_remove_style_all(s_code_panel);
        lv_obj_set_size(s_code_panel, 220, 96);
        lv_obj_set_style_radius(s_code_panel, 14, LV_PART_MAIN);
        lv_obj_set_style_bg_opa(s_code_panel, LV_OPA_COVER, LV_PART_MAIN);
        lv_obj_set_style_bg_color(s_code_panel, lv_color_hex(0x10161C), LV_PART_MAIN);
        lv_obj_set_style_border_width(s_code_panel, 0, LV_PART_MAIN);
        lv_obj_set_style_shadow_width(s_code_panel, 0, LV_PART_MAIN);
        lv_obj_set_style_pad_all(s_code_panel, 12, LV_PART_MAIN);
        lv_obj_align(s_code_panel, LV_ALIGN_CENTER, 0, 0);

        s_code_label = lv_label_create(s_code_panel);
        lv_label_set_text(s_code_label, "000000");
#if LV_FONT_MONTSERRAT_28
        lv_obj_set_style_text_font(s_code_label, &lv_font_montserrat_28, LV_PART_MAIN);
#endif
        lv_obj_set_style_text_color(s_code_label, lv_color_hex(0xF2F6F8), LV_PART_MAIN);
        lv_obj_set_style_text_letter_space(s_code_label, 6, LV_PART_MAIN);
        lv_obj_set_width(s_code_label, LV_SIZE_CONTENT);
        lv_obj_center(s_code_label);

        lv_obj_set_hidden(s_code_panel, true);
    }

    int value = (code > 999999) ? 999999 : code;
    char digits[8];
    snprintf(digits, sizeof(digits), "%06d", value);
    ui_set_text(s_code_label, digits);

    ui_show(s_code_panel, true);
    lv_obj_move_foreground(s_code_panel);

    ui_unlock();
}

bool og_board_recording_visible(void)
{
    if (!ui_lock()) return false;
    bool shown = !screen_off && !setup_requested && !onboarding && s_home && s_bubble &&
                 !lv_obj_is_hidden(s_home) && !lv_obj_is_hidden(s_bubble) &&
                 (!s_code_panel || lv_obj_is_hidden(s_code_panel)) &&
                 !strcmp(lv_label_get_text(s_bubble), "REC  Meeting");
    ui_unlock();
    return shown;
}
