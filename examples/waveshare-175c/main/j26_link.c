/* j26_link.c - ESP-IDF 5.5.2 / NimBLE: pair two TWS ears while the phone link stays up */
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "host/ble_hs.h"
#include "muse_ble_audio.h"

#define J26_TMO_MS   6000
#define J26_ITVL_MIN 12
#define J26_ITVL_MAX 16
#define J26_SUPSV    400

typedef struct {
    ble_addr_t addr;
    uint16_t  handle;
    volatile bool up;    /* link established */
    volatile bool done;  /* connect event seen */
} j26_ear_t;

static struct {
    SemaphoreHandle_t req, done, ev;
    j26_ear_t ear[2];
    uint8_t own;
    volatile bool ready;
    bool result;
} j26;

static int gap_cb(struct ble_gap_event *e,void *arg)
{
    j26_ear_t *ear=arg;
    if(e->type==BLE_GAP_EVENT_CONNECT) {
        if(!e->connect.status) {
            ear->handle=e->connect.conn_handle;
            ear->up=true;
            muse_ble_audio_gap_connected(ear->handle);
        }
        ear->done=true;
        xSemaphoreGive(j26.ev);
    } else if(e->type==BLE_GAP_EVENT_DISCONNECT) {
        ear->up=false;
        bool was_ready=j26.ready;
        j26.ready=false;
        if (was_ready) {
            for(int i=0;i<2;i++) if(j26.ear[i].up)
                ble_gap_terminate(j26.ear[i].handle,BLE_ERR_REM_USER_CONN_TERM);
        }
        muse_ble_audio_gap_disconnected(e->disconnect.conn.conn_handle);
        xSemaphoreGive(j26.ev);
    }
    return 0;
}

static void j26_teardown(void)
{
    for (int i = 0; i < 2; i++) {
        if (j26.ear[i].up) {
            ble_gap_terminate(j26.ear[i].handle, BLE_ERR_REM_USER_CONN_TERM);
            j26.ear[i].handle = 0;
            j26.ear[i].up = false;
        }
    }
    j26.ready = false;
}

static bool j26_run(void)
{
    for (int i = 0; i < 2; i++) {          /* sequential: left then right */
        if (ble_gap_connect(j26.own, &j26.ear[i].addr, J26_TMO_MS, NULL, gap_cb, &j26.ear[i]) != 0)
            return false;
        TickType_t dl = xTaskGetTickCount() + pdMS_TO_TICKS(J26_TMO_MS + 1500);
        while (!j26.ear[i].done) {
            if ((int)(xTaskGetTickCount() - dl) >= 0)
                return false;              /* timeout */
            xSemaphoreTake(j26.ev, pdMS_TO_TICKS(500));
        }
        if (!j26.ear[i].up)
            return false;                  /* connect status != 0 */
        struct ble_gap_upd_params p = {
            .itvl_min = J26_ITVL_MIN, .itvl_max = J26_ITVL_MAX,
            .latency = 0, .supervision_timeout = J26_SUPSV,
            .min_ce_len = 0, .max_ce_len = 0
        };
        ble_gap_update_params(j26.ear[i].handle, &p);
    }
    /* same-pair verification comes from the audio stack, not from this module */
    muse_ble_audio_status_t st;
    for(int i=0;i<100;i++) {
        muse_ble_audio_status(&st);
        if(st.pair_bound && st.tws_links==2 && st.opus_downlink && st.state==MUSE_BLE_AUDIO_READY) return true;
        vTaskDelay(pdMS_TO_TICKS(100));
    }
    return false;
}

static void j26_worker(void *arg)
{
    for (;;) {
        if (xSemaphoreTake(j26.req, portMAX_DELAY) != pdTRUE)
            continue;
        j26.result = j26_run();
        if (!j26.result)
            j26_teardown();                /* drop partial pair */
        j26.ready = j26.result;
        xSemaphoreGive(j26.done);
    }
}

bool j26_pair(const ble_addr_t ears[2])
{
    static bool inited;

    if (!ears || j26.ear[0].up || j26.ear[1].up)
        return false;
    if (ble_hs_id_infer_auto(0, &j26.own) != 0)
        return false;
    if (!inited) {
        j26.req = xSemaphoreCreateBinary();
        j26.done = xSemaphoreCreateBinary();
        j26.ev = xSemaphoreCreateBinary();
        if (!j26.req || !j26.done || !j26.ev)
            return false;
        if (xTaskCreate(j26_worker, "j26", 3072, NULL, 5, NULL) != pdPASS)
            return false;
        inited = true;
    }
    memset(j26.ear, 0, sizeof(j26.ear));
    j26.ear[0].addr = ears[0];
    j26.ear[1].addr = ears[1];
    j26.result = false;
    j26.ready = false;
    xSemaphoreGive(j26.req);
    if (xSemaphoreTake(j26.done, pdMS_TO_TICKS(2 * J26_TMO_MS + 15500)) != pdTRUE)
        return false;
    return j26.result;
}

bool j26_ready(void)
{
    if (!j26.ready) return false;
    muse_ble_audio_status_t st;

    memset(&st, 0, sizeof(st));
    muse_ble_audio_status(&st);
    return j26.ready && st.pair_bound && st.tws_links == 2 && st.opus_downlink &&
           (st.state == MUSE_BLE_AUDIO_READY || st.state == MUSE_BLE_AUDIO_STREAMING);
}
