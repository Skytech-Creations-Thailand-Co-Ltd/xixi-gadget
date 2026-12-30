#include <string.h>
#include <stdbool.h>
#include <stdint.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#include "esp_log.h"
#include "esp_timer.h"

#include "host/ble_hs.h"
#include "host/ble_gap.h"

#include "cJSON.h"

#define J26_MFG_LEN        10
#define J26_MFG_CO_LO      0x57
#define J26_MFG_CO_HI      0x7e
#define J26_MFG_VER        0x01
#define J26_PAIR_LEN       6
#define J26_ID_LEN         (J26_PAIR_LEN * 2)
#define J26_NAME_BASE      "SKYCHERS_MuseLEA"
#define J26_NAME_BASE_LEN  (sizeof(J26_NAME_BASE) - 1)
#define J26_LABEL          "SC-J26"
#define J26_MAX_ENTRIES    16
#define J26_SCAN_MS        10000
#define J26_SCAN_WAIT_MS   13000
#define J26_SELECT_WIN_MS  90000
#define J26_SIDE_L         1
#define J26_SIDE_R         2

static unsigned s_reports,s_rejected;
static const char *TAG = "j26_scan";

/* Pairing layer, implemented outside this file. */
extern bool j26_pair(const ble_addr_t ears[2]);

typedef struct {
    ble_addr_t addr;
    bool      used;
    bool      have_mfg;
    bool      have_name;
    uint8_t   side;                    /* 1 = left, 2 = right */
    uint8_t   pair_id[J26_PAIR_LEN];
    int8_t    rssi;
} j26_ent_t;

static j26_ent_t        s_ent[J26_MAX_ENTRIES];
static SemaphoreHandle_t s_disc_sem;
static bool             s_sem_ready;
static volatile bool    s_scanning;
static volatile bool    s_disc_done;
static volatile uint32_t s_scan_end_ms;   /* esp_timer ms of last DISC_COMPLETE */

static uint32_t j26_now_ms(void)
{
    return (uint32_t)(esp_timer_get_time() / 1000);
}

static size_t j26_strnlen(const char *s, size_t max)
{
    size_t n = 0;
    while (n < max && s[n] != '\0') {
        n++;
    }
    return n;
}

static void j26_sem_init(void)
{
    if (!s_sem_ready) {
        s_disc_sem = xSemaphoreCreateBinary();
        s_sem_ready = (s_disc_sem != NULL);
    }
}

/* ---- entry table (merge by ble_addr_t) ------------------------------- */

static j26_ent_t *j26_find_addr(const ble_addr_t *addr)
{
    for (int i = 0; i < J26_MAX_ENTRIES; i++) {
        if (s_ent[i].used && ble_addr_cmp(&s_ent[i].addr, addr) == 0) {
            return &s_ent[i];
        }
    }
    return NULL;
}

static j26_ent_t *j26_alloc(const ble_addr_t *addr)
{
    j26_ent_t *e = j26_find_addr(addr);
    int idx = -1;

    if (e != NULL) {
        return e;
    }
    for (int i = 0; i < J26_MAX_ENTRIES; i++) {
        if (!s_ent[i].used) {
            idx = i;
            break;
        }
    }
    if (idx < 0) { /* evict a name-only entry first, else the weakest rssi */
        for (int i = 0; i < J26_MAX_ENTRIES; i++) {
            if (!s_ent[i].have_mfg) {
                idx = i;
                break;
            }
        }
    }
    if (idx < 0) {
        idx = 0;
        for (int i = 1; i < J26_MAX_ENTRIES; i++) {
            if (s_ent[i].rssi < s_ent[idx].rssi) {
                idx = i;
            }
        }
    }
    memset(&s_ent[idx], 0, sizeof(s_ent[idx]));
    s_ent[idx].used = true;
    s_ent[idx].addr = *addr;
    s_ent[idx].rssi = -127;
    return &s_ent[idx];
}

/* ---- AD parsing ------------------------------------------------------ */

static bool j26_mfg_match(const struct ble_hs_adv_fields *f,
                           uint8_t *side, uint8_t *pair)
{
    if (f->mfg_data == NULL || f->mfg_data_len != J26_MFG_LEN) {
        return false;
    }
    if (f->mfg_data[0] != J26_MFG_CO_LO || f->mfg_data[1] != J26_MFG_CO_HI) {
        return false;
    }
    if (f->mfg_data[2] != J26_MFG_VER) {
        return false;
    }
    if (f->mfg_data[3] != J26_SIDE_L && f->mfg_data[3] != J26_SIDE_R) {
        return false;
    }
    *side = f->mfg_data[3];
    memcpy(pair, &f->mfg_data[4], J26_PAIR_LEN);
    return true;
}

static bool j26_name_match(const struct ble_hs_adv_fields *f)
{
    if (f->name == NULL || f->name_len == 0) {
        return false;
    }
    const char *n = (const char *)f->name;
    size_t l = j26_strnlen(n, f->name_len);

    if (l < J26_NAME_BASE_LEN ||
        memcmp(n, J26_NAME_BASE, J26_NAME_BASE_LEN) != 0) {
        return false;
    }
    if (l == J26_NAME_BASE_LEN) {
        return true;                       /* SKYCHERS_MuseLEA      */
    }
    return (l == J26_NAME_BASE_LEN + 1 && n[J26_NAME_BASE_LEN] == '1');
}

/* ---- scan callbacks --------------------------------------------------- */

static int j26_disc_cb(struct ble_gap_event *ev, void *arg)
{
    (void)arg;

    switch (ev->type) {
    case BLE_GAP_EVENT_DISC_COMPLETE:
        s_scanning = false;
        s_disc_done = true;
        s_scan_end_ms = j26_now_ms();
        if (s_sem_ready) {
            xSemaphoreGive(s_disc_sem);
        }
        return 0;

    case BLE_GAP_EVENT_DISC: {
        ++s_reports;
        struct ble_hs_adv_fields f={0};
        uint8_t side = 0;
        uint8_t pair[J26_PAIR_LEN];

        if (ble_hs_adv_parse_fields(&f, ev->disc.data, ev->disc.length_data) != 0) {
            ++s_rejected;
            return 0;
        }
        bool mfg_ok = j26_mfg_match(&f, &side, pair);
        bool name_ok = j26_name_match(&f);
        if (!mfg_ok && !name_ok) {
            return 0;
        }
        j26_ent_t *e = j26_alloc(&ev->disc.addr);
        if (e == NULL) {
            return -1;
        }
        if (mfg_ok) {
            e->have_mfg = true;
            e->side = side;
            memcpy(e->pair_id, pair, J26_PAIR_LEN);
        }
        if (name_ok) {
            e->have_name = true;
        }
        if (ev->disc.rssi > e->rssi) {
            e->rssi = ev->disc.rssi;
        }
        return 0;
    }

    default:
        return 0;
    }
}



/* ---- helpers ---------------------------------------------------------- */

static void j26_hex(const uint8_t *pair, char *out)   /* out: 12 uppercase hex */
{
    static const char h[] = "0123456789ABCDEF";
    for (int i = 0; i < J26_PAIR_LEN; i++) {
        out[2 * i]     = h[(pair[i] >> 4) & 0x0f];
        out[2 * i + 1] = h[pair[i] & 0x0f];
    }
    out[J26_ID_LEN] = '\0';
}

static int j26_hexval(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    return -1;
}

static bool j26_parse_id(const char *id, uint8_t *pair)
{
    if (id == NULL || strlen(id) != J26_ID_LEN) {
        return false;
    }
    for (int i = 0; i < J26_PAIR_LEN; i++) {
        int hi = j26_hexval(id[2 * i]);
        int lo = j26_hexval(id[2 * i + 1]);
        if (hi < 0 || lo < 0) {
            return false;
        }
        pair[i] = (uint8_t)((hi << 4) | lo);
    }
    return true;
}

static j26_ent_t *j26_partner(const j26_ent_t *e)
{
    for (int i = 0; i < J26_MAX_ENTRIES; i++) {
        j26_ent_t *o = &s_ent[i];
        if (!o->used || !o->have_mfg || o == e || o->side == e->side) {
            continue;
        }
        if (memcmp(o->pair_id, e->pair_id, J26_PAIR_LEN) != 0) {
            continue;
        }
        return o;
    }
    return NULL;
}

/* ---- public API ------------------------------------------------------- */

int j26_scan_start(void)   /* background scan; j26_scan() waits on this */
{
    uint8_t own;
    struct ble_gap_disc_params params;
    int rc;

    j26_sem_init();
    memset(&own, 0, sizeof(own));
    if (ble_hs_id_infer_auto(0, &own) != 0) {
        ESP_LOGE(TAG, "ble_hs_id_infer_auto failed");
        return -1;
    }
    memset(&params, 0, sizeof(params));
    params.passive = 0;
    params.filter_duplicates = 0;          /* keep duplicates: we track peak rssi */
    params.limited = 0;
    params.filter_policy = BLE_HCI_SCAN_FILT_NO_WL;

    s_disc_done = false;
    s_reports=s_rejected=0;
    params.itvl=0x50;
    params.window=0x40;
    s_scanning = true;
    /* own_addr_type comes from the address inferred above */
    rc = ble_gap_disc(own, J26_SCAN_MS, &params, j26_disc_cb, NULL);
    if (rc != 0) {
        s_scanning = false;
        ESP_LOGE(TAG, "ble_gap_disc failed rc=%d", rc);
    }
    return rc;
}

cJSON *j26_scan(void)
{
    cJSON *root;
    cJSON *arr;
    uint8_t emitted[J26_MAX_ENTRIES][J26_PAIR_LEN];
    int n_emitted = 0;

    j26_sem_init();

    if (!s_disc_sem) return NULL;
    if (!s_scanning) {
        s_scan_end_ms = 0;
        /* fresh cycle: drop stale hits and any pending semaphore token */
        memset(s_ent, 0, sizeof(s_ent));
        s_disc_done = false;
        if (s_disc_sem != NULL) {
            (void)xSemaphoreTake(s_disc_sem, 0);
        }
        if (j26_scan_start() != 0) {
            return NULL;
        }
    }
    if (!s_disc_done && s_disc_sem != NULL) {
        if (xSemaphoreTake(s_disc_sem, pdMS_TO_TICKS(J26_SCAN_WAIT_MS)) != pdTRUE) {
            ble_gap_disc_cancel(); s_scanning=false; return NULL;
        }
    }

    root = cJSON_CreateObject();
    arr = cJSON_CreateArray();
    if (root == NULL || arr == NULL) {
        cJSON_Delete(root);
        cJSON_Delete(arr);
        return NULL;
    }
    cJSON_AddItemToObject(root, "devices", arr);

    for (int i = 0; i < J26_MAX_ENTRIES; i++) {
        j26_ent_t *e = &s_ent[i];
        j26_ent_t *p;
        char id[J26_ID_LEN + 1];
        cJSON *dev;
        bool dup = false;

        if (!e->used || !e->have_mfg || e->side != J26_SIDE_L) {
            continue;                       /* one entry per pair, from the left */
        }
        p = j26_partner(e);                /* both sides must be present */
        if (p == NULL || (!p->have_name && !e->have_name)) {
            continue;
        }
        for (int k = 0; k < n_emitted; k++) {
            if (memcmp(emitted[k], e->pair_id, J26_PAIR_LEN) == 0) {
                dup = true;
                break;
            }
        }
        if (dup) {
            continue;
        }
        memcpy(emitted[n_emitted++], e->pair_id, J26_PAIR_LEN);

        j26_hex(e->pair_id, id);
        dev = cJSON_CreateObject();
        if (dev == NULL) {
            continue;
        }
        cJSON_AddStringToObject(dev, "device_id", id);
        cJSON_AddStringToObject(dev, "name", J26_LABEL);
        cJSON_AddNumberToObject(dev, "rssi",
                                (double)((e->rssi > p->rssi) ? e->rssi : p->rssi));
        cJSON_AddItemToArray(arr, dev);
    }
    unsigned left=0,right=0,named=0;
    bool matched=false;
    for(int i=0;i<J26_MAX_ENTRIES;++i){
        j26_ent_t *e=&s_ent[i];
        if(!e->used) continue;
        named+=e->have_name;
        if(!e->have_mfg) continue;
        left+=e->side==J26_SIDE_L;
        right+=e->side==J26_SIDE_R;
        if(j26_partner(e)) matched=true;
    }
    const char *state=n_emitted?"found":left&&right?(matched?"incomplete":"mismatch"):
        left?"left_only":right?"right_only":named?"incomplete":"none";
    cJSON_AddStringToObject(root,"scan_state",state);
    ESP_LOGI(TAG,"j26 reports=%u rejected=%u names=%u left=%u right=%u pairs=%d",
             s_reports,s_rejected,named,left,right,n_emitted);
    return root;
}

bool j26_select(const char *id)
{
    uint8_t want[J26_PAIR_LEN];
    ble_addr_t ears[2];
    bool got[J26_SIDE_R + 1] = { false, false, false };
    uint32_t now;

    if (!j26_parse_id(id, want)) {
        return false;
    }
    if (s_scan_end_ms == 0) {
        return false;                       /* no scan has completed yet */
    }
    now = j26_now_ms();
    if ((uint32_t)(now - s_scan_end_ms) > J26_SELECT_WIN_MS) {
        ESP_LOGW(TAG, "selection window expired");
        return false;
    }
    for (int i = 0; i < J26_MAX_ENTRIES; i++) {
        j26_ent_t *e = &s_ent[i];
        if (!e->used || !e->have_mfg) {
            continue;
        }
        if (memcmp(e->pair_id, want, J26_PAIR_LEN) != 0) {
            continue;
        }
        if (e->side != J26_SIDE_L && e->side != J26_SIDE_R) {
            continue;
        }
        if (got[e->side]) {
            continue;
        }
        ears[e->side - 1] = e->addr;
        got[e->side] = true;
    }
    if (!got[J26_SIDE_L] || !got[J26_SIDE_R]) {
        return false;                       /* need both sides of the same pair */
    }
    /* No connect happens here: j26_pair() owns the two-side connection. */
    return j26_pair(ears);
}
