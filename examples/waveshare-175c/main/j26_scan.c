/* j26_scan.c - ESP-IDF 5.5.2 / NimBLE host: find Muse LE headphones.
 * Returns {"devices":[{"name","device_id","rssi"}]} or NULL; no logging/pairing/files. */
#include <stdio.h>
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "cJSON.h"
#include "host/ble_hs.h"
#ifndef BLE_HCI_SCAN_TYPE_ACTIVE
#define BLE_HCI_SCAN_TYPE_ACTIVE 0x01
#endif
#define J26_MAX_DEV 6
#define J26_SCAN_MS 5000
#define J26_WAIT_MS (J26_SCAN_MS + 3000)
#define J26_NAME_1 "SKYCHERS_MuseLEA1"
#define J26_NAME_2 "SKYCHERS_MuseLEA"
typedef struct { char name[20]; uint8_t addr[6]; int rssi; } j26_dev_t;
static j26_dev_t s_devs[J26_MAX_DEV];
static uint32_t s_n;
static portMUX_TYPE s_mux = portMUX_INITIALIZER_UNLOCKED;
static SemaphoreHandle_t s_done;
static int j26_ev(struct ble_gap_event *ev, void *arg)
{
    struct ble_gap_disc_desc *d;
    struct ble_hs_adv_fields f;
    const uint8_t *nm = NULL;
    uint8_t len = 0, i;
    switch (ev->type) {
    case BLE_GAP_EVENT_DISC:
        d=&ev->disc;
        memset(&f,0,sizeof(f));
        if (!ble_hs_adv_parse_fields(&f,d->data,d->length_data)) {nm=f.name;len=f.name_len;}
        if (!nm || !((len == sizeof(J26_NAME_1) - 1 && !memcmp(nm, J26_NAME_1, len)) ||
                     (len == sizeof(J26_NAME_2) - 1 && !memcmp(nm, J26_NAME_2, len)))) return 0;
        portENTER_CRITICAL(&s_mux);
        for (i = 0; i < s_n; i++)
            if (!memcmp(s_devs[i].addr, d->addr.val, 6)) { s_devs[i].rssi = d->rssi; portEXIT_CRITICAL(&s_mux); return 0; }
        if (s_n < J26_MAX_DEV) { memcpy(s_devs[s_n].addr, d->addr.val, 6); memcpy(s_devs[s_n].name, nm, len);
                                 s_devs[s_n].name[len] = '\0'; s_devs[s_n].rssi = d->rssi; s_n++; }
        portEXIT_CRITICAL(&s_mux);
        break;
    case BLE_GAP_EVENT_DISC_COMPLETE:
        if (s_done) xSemaphoreGive(s_done);
        break;
    default:
        break;
    }
    return 0;
}
cJSON *j26_scan(void)
{
    struct ble_gap_disc_params dp;
    cJSON *root, *arr, *it;
    SemaphoreHandle_t sem;
    uint8_t own_type;
    uint32_t i;
    if (ble_hs_id_infer_auto(0,&own_type)) return NULL;
    if (!s_done) s_done=xSemaphoreCreateBinary();
    sem=s_done;
    if (!sem) return NULL;
    xSemaphoreTake(sem,0);
    portENTER_CRITICAL(&s_mux); s_n=0; portEXIT_CRITICAL(&s_mux);
    memset(&dp,0,sizeof(dp));
    dp.passive=0;
    if(ble_gap_disc(own_type,J26_SCAN_MS,&dp,j26_ev,NULL)) return NULL;
    if(xSemaphoreTake(sem,pdMS_TO_TICKS(J26_WAIT_MS))!=pdTRUE) {
        ble_gap_disc_cancel();
        return NULL;
    }
    root = cJSON_CreateObject();
    arr = cJSON_CreateArray();
    if (!root || !arr) { cJSON_Delete(root); cJSON_Delete(arr); return NULL; }
    cJSON_AddItemToObject(root, "devices", arr);
    for (i = 0; i < s_n; i++) {
        char id[20];
        snprintf(id, sizeof(id), "%02X:%02X:%02X:%02X:%02X:%02X", s_devs[i].addr[5], s_devs[i].addr[4], s_devs[i].addr[3], s_devs[i].addr[2], s_devs[i].addr[1], s_devs[i].addr[0]);
        it = cJSON_CreateObject();
        if (!it) break;
        cJSON_AddStringToObject(it, "name", s_devs[i].name);
        cJSON_AddStringToObject(it, "device_id", id);
        cJSON_AddNumberToObject(it, "rssi", s_devs[i].rssi);
        cJSON_AddItemToArray(arr, it);
    }
    return root;
}
