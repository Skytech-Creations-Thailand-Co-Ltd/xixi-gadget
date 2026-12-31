/*
 * setup_ble.c - BLE "setup" service for the xixi computer bridge (Waveshare 175C).
 *
 *   service  b6f30000-4d54-4c6a-a44b-0f774d640100   (advertised)
 *     info   b6f30001-...  read         JSON status produced by setup_command()
 *     cmd    b6f30002-...  write + rsp  request, queued to the setup worker
 *     reply  b6f30003-...  indicate     chunked command reply
 *     event  b6f30004-...  notify       asynchronous events
 *
 * Security: LE Secure Connections only, MITM protected, "display only" IO
 * capability.  The bridge renders a fresh random six digit passkey through the
 * display callback and injects that very value back into the security manager
 * with ble_sm_inject_io(); the peer types the code in.  Only an authenticated
 * and encrypted link may read or write the service.
 *
 * ESP-IDF 5.5.2 / NimBLE.
 */

#include "setup_ble.h"
#include "repair.h"
#include "setup_command.h"
#include "wifi_store.h"

#include <stdlib.h>
#include <stdatomic.h>
#include <string.h>

#include "esp_err.h"
#include "nvs.h"
#include "host/ble_hs_id.h"
#include "esp_log.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

#if __has_include("host/ble_att.h")
#include "host/ble_att.h"
#else
uint16_t ble_att_mtu(void);
#endif
#include "host/ble_hs.h"
#include "host/ble_sm.h"
#include "host/ble_store.h"

#ifndef CONFIG_BT_NIMBLE_NVS_PERSIST
#error "Enable CONFIG_BT_NIMBLE_NVS_PERSIST to retain phone bonds after reboot"
#endif
#include "host/ble_uuid.h"
#include "host/util/util.h"
#include "nimble/nimble_port.h"
#if __has_include("nimble/nimble_port_freertos.h")
#include "nimble/nimble_port_freertos.h"
#define SETUP_BLE_FREERTOS_WRAPPER 1
#endif
#include "services/gatt/ble_svc_gatt.h"
#if __has_include("os/os_mbuf.h")
#include "os/os_mbuf.h"
#endif

/* ESP-IDF NimBLE bleprph declares this store initializer directly. */
void ble_store_config_init(void);
static const char *TAG = "setup_ble";

/* ATT error codes returned by the access callbacks. */
#define SETUP_ATT_ERR_INVALID_LEN       0x0D
#define SETUP_ATT_ERR_UNLIKELY          0x0E
#define SETUP_ATT_ERR_INSUFFICIENT_AUTH 0x0F

#define SETUP_BLE_CONN_NONE             0xFFFF
#define SETUP_BLE_PASSKEY_DIGITS        6
#include "services/gap/ble_svc_gap.h"
#define SETUP_BLE_INFO_REQUEST "{\"id\":\"info\",\"op\":\"device.info\"}"
static int setup_ble_gap_event(struct ble_gap_event *,void *);
#include "esp_system.h"
#include "phone_reset.h"
static atomic_uint epoch;
static atomic_bool s_passive, s_local_reset;
static unsigned command_epoch;
static bool restart_after_reply;

static char SETUP_BLE_DEVICE_NAME[24];
extern void setup_make_device_id(char *, size_t);

/* ESP-IDF 5.5.2 NimBLE: the passkey action lives in passkey.params.action. */
#define SETUP_BLE_PASSKEY_ACTION(ev)    ((ev)->passkey.params.action)

/* ------------------------------------------------------------------ */
/* UUIDs.  NimBLE keeps 128 bit UUIDs little endian, i.e. the canonical */
/* string b6f30000-4d54-4c6a-a44b-0f774d640100 is stored byte reversed:*/
/*   00 01 64 4d 77 0f 4b a4 6a 4c 54 4d 00 00 f3 b6                 */
/* ------------------------------------------------------------------ */
static const ble_uuid128_t UUID_SERVICE =
    BLE_UUID128_INIT(0x00, 0x01, 0x64, 0x4d, 0x77, 0x0f, 0x4b, 0xa4,
                     0x6a, 0x4c, 0x54, 0x4d, 0x00, 0x00, 0xf3, 0xb6);
static const ble_uuid128_t UUID_INFO =
    BLE_UUID128_INIT(0x00, 0x01, 0x64, 0x4d, 0x77, 0x0f, 0x4b, 0xa4,
                     0x6a, 0x4c, 0x54, 0x4d, 0x01, 0x00, 0xf3, 0xb6);
static const ble_uuid128_t UUID_COMMAND =
    BLE_UUID128_INIT(0x00, 0x01, 0x64, 0x4d, 0x77, 0x0f, 0x4b, 0xa4,
                     0x6a, 0x4c, 0x54, 0x4d, 0x02, 0x00, 0xf3, 0xb6);
static const ble_uuid128_t UUID_REPLY =
    BLE_UUID128_INIT(0x00, 0x01, 0x64, 0x4d, 0x77, 0x0f, 0x4b, 0xa4,
                     0x6a, 0x4c, 0x54, 0x4d, 0x03, 0x00, 0xf3, 0xb6);
static const ble_uuid128_t UUID_EVENT =
    BLE_UUID128_INIT(0x00, 0x01, 0x64, 0x4d, 0x77, 0x0f, 0x4b, 0xa4,
                     0x6a, 0x4c, 0x54, 0x4d, 0x04, 0x00, 0xf3, 0xb6);

/* ------------------------------------------------------------------ */
/* Static state                                                        */
/* ------------------------------------------------------------------ */
static void (*s_display)(int code);
static bool s_initialized;
static bool s_services_registered;
static atomic_bool s_window_open;
static atomic_bool s_window_expired;
static atomic_bool s_close_requested;
static atomic_bool s_idle_timeout;      /* one shot idle timeout flag */
static atomic_bool s_pairing;           /* a link is being paired */
static atomic_int  s_idle_remaining_ms; /* suspended countdown, -1 when running */

static _Atomic uint16_t s_conn_handle = SETUP_BLE_CONN_NONE;
static atomic_bool s_connected;
static bool s_identity_ready;
static atomic_bool s_phone_verified;
static atomic_bool s_link_verified;
static atomic_int s_boot_bonds = -1;

int setup_ble_boot_bonds(void) { return atomic_load(&s_boot_bonds); }
static _Atomic uint32_t s_window_deadline_ms;

bool setup_ble_window_active(void)
{
    return atomic_load(&s_window_open) && !atomic_load(&s_close_requested);
}

bool setup_ble_waiting_for_phone(void)
{
    return !s_passive && atomic_load(&s_window_open) && !atomic_load(&s_link_verified);
}

bool setup_ble_phone_verified(void)
{
    return atomic_load(&s_phone_verified);
}
static portMUX_TYPE repair_lock=portMUX_INITIALIZER_UNLOCKED;
static repair_t repair;
bool setup_repair_pending(void) {
    portENTER_CRITICAL(&repair_lock);
    bool pending=repair_pending(&repair,esp_timer_get_time());
    portEXIT_CRITICAL(&repair_lock);
    return pending;
}
bool setup_repair_decide(bool approve) {
    portENTER_CRITICAL(&repair_lock);
    bool ok=approve && setup_ble_window_active() && !s_link_verified &&
        repair_confirm(&repair,esp_timer_get_time());
    if (!ok) repair_reset(&repair);
    portEXIT_CRITICAL(&repair_lock);
    if (ok) ESP_LOGI(TAG,"repair approved");
    return ok;
}
static atomic_bool s_reply_subscribed;
static atomic_bool s_event_subscribed;
static uint16_t s_reply_handle;
static uint16_t s_event_handle;

static QueueHandle_t s_msg_queue;
static SemaphoreHandle_t ack;

static esp_timer_handle_t s_window_timer;
unsigned setup_session_number(void) { return epoch; }

/* Milliseconds since boot, truncated to 32 bit.  The window is 900 s, so the
 * signed difference against the deadline stays far inside the 32 bit range
 * and the wrap around is harmless. */
static uint32_t setup_ble_now_ms(void)
{
    return (uint32_t)(esp_timer_get_time() / 1000);
}

/* Arm the idle countdown for ms milliseconds.  The countdown runs while the
 * setup window is idle; it is suspended while a link is being paired. */
static void setup_ble_timer_arm(uint32_t ms)
{
    if (s_window_timer == NULL) { s_close_requested=true; return; }
    atomic_store(&s_idle_remaining_ms, -1);
    s_window_deadline_ms = setup_ble_now_ms() + ms;
    esp_timer_stop(s_window_timer);   /* a running timer must be stopped first */
    if (esp_timer_start_once(s_window_timer, (uint64_t)ms * 1000ULL) != ESP_OK) {
        ESP_LOGE(TAG, "cannot start the setup window timer");
        s_window_deadline_ms = 0;
        s_close_requested=true;
    }
}

/* Stop the countdown.  Clearing the deadline also invalidates a timer
 * callback that is still queued. */
static void setup_ble_timer_disarm(void)
{
    s_window_deadline_ms = 0;
    atomic_store(&s_idle_remaining_ms, -1);
    if (s_window_timer != NULL) esp_timer_stop(s_window_timer);
}

/* Suspend the countdown and remember what is left of it.  The peer is busy
 * pairing, so the window must not expire.  A countdown that is already
 * suspended keeps the remainder it had. */
static void setup_ble_timer_pause(void)
{
    uint32_t deadline = s_window_deadline_ms;
    uint32_t remaining;

    if (deadline == 0) {
        /* already suspended: keep the remembered remainder */
        if (s_window_timer != NULL) esp_timer_stop(s_window_timer);
        return;
    }
    int32_t diff = (int32_t)(setup_ble_now_ms() - deadline);
    if (diff >= 0) {
        /* The countdown was due already: the peer is active, so the window
         * gets a fresh budget instead of expiring right away. */
        remaining = (uint32_t)SETUP_BLE_WINDOW_SECONDS * 1000U;
    } else {
        remaining = (uint32_t)(-diff);
    }
    atomic_store(&s_idle_remaining_ms, (int)remaining);
    s_window_deadline_ms = 0;
    if (s_window_timer != NULL) esp_timer_stop(s_window_timer);
}

/* Continue a suspended countdown.  Nothing happens when the countdown is
 * not suspended: it is already running. */
static void setup_ble_timer_resume(void)
{
    int remaining = atomic_exchange(&s_idle_remaining_ms, -1);

    if (remaining < 0) return;         /* not suspended: the countdown runs */
    if (remaining == 0) {
        s_window_deadline_ms = setup_ble_now_ms();   /* due right now */
        s_window_expired = true;
        return;
    }
    setup_ble_timer_arm((uint32_t)remaining);
}

/* True while an armed pairing timer has run out.  A timer that was stopped
 * or re-armed in the meantime has no (matching) deadline any more. */
static bool setup_ble_timer_due(void)
{
    uint32_t deadline = s_window_deadline_ms;
    if (deadline == 0) return false;
    return (int32_t)(setup_ble_now_ms() - deadline) >= 0;
}

void setup_extend_upload(void)
{
    if (s_passive) return;
    /* A verified link has no pairing timeout: never restart it for it. */
    if (s_link_verified) return;
    if (!s_window_open || s_close_requested || s_window_expired) return;
    /* While the peer is pairing the countdown stays suspended. */
    if (atomic_load(&s_pairing)) return;
    /* The peer is active: the idle budget starts over. */
    setup_ble_timer_arm((uint32_t)SETUP_BLE_WINDOW_SECONDS * 1000U);
}

typedef struct {
    uint8_t  type;
    unsigned session;
    char    *text;
} setup_msg_t;

enum { SETUP_MSG_REQUEST = 1 };

static void setup_ble_display(int code);
static void setup_ble_adv_start(void);
static void setup_ble_adv_stop(void);
static void setup_ble_close(void);

static int setup_ble_register_svcs(void);
static int setup_info_access(uint16_t conn_handle, uint16_t attr_handle,
                             struct ble_gatt_access_ctxt *ctxt, void *arg);
static int setup_command_access(uint16_t conn_handle, uint16_t attr_handle,
                                struct ble_gatt_access_ctxt *ctxt, void *arg);
static int setup_reply_access(uint16_t conn_handle, uint16_t attr_handle,
                              struct ble_gatt_access_ctxt *ctxt, void *arg);
static int setup_event_access(uint16_t conn_handle, uint16_t attr_handle,
                              struct ble_gatt_access_ctxt *ctxt, void *arg);

/* ------------------------------------------------------------------ */
/* GATT database                                                       */
/* ------------------------------------------------------------------ */
static struct ble_gatt_chr_def gatt_chrs[] = {
    {
        .uuid      = &UUID_INFO.u,
        .access_cb = setup_info_access,
        .flags = BLE_GATT_CHR_F_READ | BLE_GATT_CHR_F_READ_AUTHEN | BLE_GATT_CHR_F_READ_ENC,

    },
    {
        .uuid      = &UUID_COMMAND.u,
        .access_cb = setup_command_access,
        .flags = BLE_GATT_CHR_F_WRITE | BLE_GATT_CHR_F_WRITE_AUTHEN | BLE_GATT_CHR_F_WRITE_ENC,

    },
    {
        .uuid      = &UUID_REPLY.u,
        .access_cb = setup_reply_access,
        .val_handle = &s_reply_handle,
        .flags     = BLE_GATT_CHR_F_INDICATE,
    },
    {
        .uuid      = &UUID_EVENT.u,
        .access_cb = setup_event_access,
        .val_handle = &s_event_handle,
        .flags     = BLE_GATT_CHR_F_NOTIFY,
    },
    { 0 },
};

static struct ble_gatt_svc_def gatt_svcs[] = {
    {
        .type            = BLE_GATT_SVC_TYPE_PRIMARY,
        .uuid            = &UUID_SERVICE.u,
        .characteristics = gatt_chrs,
    },
    { 0 },
};

/* ------------------------------------------------------------------ */
/* Helpers                                                             */
/* ------------------------------------------------------------------ */
static void setup_ble_display(int code)
{
    if (s_display != NULL) {
        s_display(code);
    }
}

/* The setup service is only reachable over an authenticated, encrypted link. */
static bool setup_ble_link_authorized(uint16_t conn_handle)
{
    struct ble_gap_conn_desc conn;

    if (!s_connected || conn_handle != s_conn_handle) {
        return false;
    }
    if (ble_gap_conn_find(conn_handle, &conn) != 0) {
        return false;   /* the link is already gone */
    }
    return s_window_open && !s_close_requested && !s_window_expired && conn.sec_state.authenticated && conn.sec_state.encrypted && conn.sec_state.key_size==16;
}

// Fits the 20-byte notification payload even before an MTU exchange.
void setup_ble_mode_changed(unsigned flags)
{
    uint16_t h=s_conn_handle;
    if (!s_event_subscribed || !setup_ble_link_authorized(h)) return;
    char msg[21];
    int n=snprintf(msg,sizeof(msg),"{\"type\":\"mx\",\"v\":%u}",flags&3u);
    if (n<=0 || n>20) return;
    struct os_mbuf *om=ble_hs_mbuf_from_flat(msg,n);
    if (om) (void)ble_gatts_notify_custom(h,s_event_handle,om);
}

static void setup_ble_send_reply(const char *text, uint16_t len, unsigned session)
{
    uint16_t h = s_conn_handle;
    while (len && epoch == session && s_reply_subscribed && setup_ble_link_authorized(h)) {
        uint16_t mtu = ble_att_mtu(h);
        if (mtu < 23) return;
        uint16_t n = len < mtu-3 ? len : mtu-3;
        struct os_mbuf *om = ble_hs_mbuf_from_flat(text, n);
        xSemaphoreTake(ack, 0);
        if (!om || ble_gatts_indicate_custom(h,s_reply_handle,om)) return;
        if (xSemaphoreTake(ack,pdMS_TO_TICKS(3000)) != pdTRUE) return;
        text += n;
        len -= n;
    }
}

static int setup_info_access(uint16_t conn_handle, uint16_t attr_handle,
                             struct ble_gatt_access_ctxt *ctxt, void *arg)
{
    char *reply;
    size_t len;

    if (!setup_ble_link_authorized(conn_handle)) {
        return SETUP_ATT_ERR_INSUFFICIENT_AUTH;
    }

    reply = (char *)malloc(SETUP_BLE_REPLY_MAX);
    if (reply == NULL) {
        return SETUP_ATT_ERR_UNLIKELY;
    }
    memset(reply, 0, SETUP_BLE_REPLY_MAX);

    if (!setup_compact_info(reply, 513)) {
        ESP_LOGW(TAG, "setup_command(info) failed");
        free(reply);
        return SETUP_ATT_ERR_UNLIKELY;
    }
    len = strnlen(reply, SETUP_BLE_REPLY_MAX);
    if (len == 0) {
        free(reply);
        return SETUP_ATT_ERR_UNLIKELY;
    }
    int bonds = 0;
    if (ble_store_util_count(BLE_STORE_OBJ_TYPE_OUR_SEC, &bonds) == 0)
        ESP_LOGI(TAG, "setup stored bonds=%d", bonds);
    ESP_LOGI(TAG, "setup authenticated info read");
    if (os_mbuf_append(ctxt->om, reply, (uint16_t)len) != 0) {
        free(reply);
        return SETUP_ATT_ERR_UNLIKELY;
    }
    /* Only a protected identity read counts, never a scan or a link alone. */
    atomic_store(&s_phone_verified, true);
    /* The live link proved that it can read protected data, so the idle
     * timeout does not apply to it any more.  Only this link is
     * affected: the next one has to read the protected info again. */
    if (conn_handle == s_conn_handle) {
        s_link_verified = true;
        setup_repair_decide(false);
        setup_ble_timer_disarm();
        ESP_LOGI(TAG, "verified link (handle=%u): idle timeout off", conn_handle);
    }
    free(reply);
    return 0;
}

static int setup_command_access(uint16_t conn_handle, uint16_t attr_handle,
                                struct ble_gatt_access_ctxt *ctxt, void *arg)
{
    setup_msg_t msg;
    uint16_t len;
    char *copy;

    if (!setup_ble_link_authorized(conn_handle)) {
        return SETUP_ATT_ERR_INSUFFICIENT_AUTH;
    }
    if (ctxt->op != BLE_GATT_ACCESS_OP_WRITE_CHR) {
        return SETUP_ATT_ERR_UNLIKELY;
    }
    len = OS_MBUF_PKTLEN(ctxt->om);
    if (len == 0 || len > SETUP_BLE_REQUEST_MAX) {
        return SETUP_ATT_ERR_INVALID_LEN;
    }

    copy = (char *)malloc((size_t)len + 1);
    if (copy == NULL) {
        return SETUP_ATT_ERR_UNLIKELY;
    }
    msg.session = epoch;
    if (os_mbuf_copydata(ctxt->om,0,len,copy)) {free(copy);return SETUP_ATT_ERR_UNLIKELY;}
    copy[len] = '\0';

    /* The write is acknowledged right away, the work happens in the worker. */
    msg.type = SETUP_MSG_REQUEST;
    msg.text = copy;
    if (xQueueSend(s_msg_queue, &msg, 0) != pdTRUE) {
        free(copy);
        return SETUP_ATT_ERR_UNLIKELY;
    }
    return 0;
}

static int setup_reply_access(uint16_t conn_handle, uint16_t attr_handle,
                              struct ble_gatt_access_ctxt *ctxt, void *arg)
{
    (void)conn_handle;
    (void)attr_handle;
    (void)ctxt;
    (void)arg;
    return SETUP_ATT_ERR_UNLIKELY;   /* indications only */
}

static int setup_event_access(uint16_t conn_handle, uint16_t attr_handle,
                              struct ble_gatt_access_ctxt *ctxt, void *arg)
{
    (void)conn_handle;
    (void)attr_handle;
    (void)ctxt;
    (void)arg;
    return SETUP_ATT_ERR_UNLIKELY;   /* notifications only */
}

/* ------------------------------------------------------------------ */
/* Service registration                                                */
/* ------------------------------------------------------------------ */
static int setup_ble_register_svcs(void)
{
    int rc;

    if (s_services_registered) {
        return 0;
    }
    rc = ble_gatts_count_cfg(gatt_svcs);
    if (!rc) rc = ble_gatts_add_svcs(gatt_svcs);
    if (rc == 0) {
        s_services_registered = true;
    }
    return rc;
}

/* ------------------------------------------------------------------ */
/* Advertising                                                         */
/* ------------------------------------------------------------------ */
static void setup_ble_adv_start(void)
{
    struct ble_hs_adv_fields adv_fields;
    struct ble_hs_adv_fields rsp_fields;
    int rc;

    memset(&adv_fields, 0, sizeof(adv_fields));
    adv_fields.flags               = BLE_HS_ADV_F_DISC_GEN | BLE_HS_ADV_F_BREDR_UNSUP;

    adv_fields.uuids128           = &UUID_SERVICE;
    adv_fields.num_uuids128       = 1;
    adv_fields.uuids128_is_complete = 1;

    memset(&rsp_fields, 0, sizeof(rsp_fields));
    rsp_fields.name           = (uint8_t *)SETUP_BLE_DEVICE_NAME;
    rsp_fields.name_len       = (uint8_t)strlen(SETUP_BLE_DEVICE_NAME);
    rsp_fields.name_is_complete = 1;
    rc = ble_gap_adv_set_fields(&adv_fields);
    if (!rc) rc = ble_gap_adv_rsp_set_fields(&rsp_fields);

    if (rc != 0) {
        ESP_LOGE(TAG, "ble_gap_adv_set_fields failed (rc=%d)", rc);
        return;
    }
    if (!s_identity_ready) return;
    uint8_t addr = BLE_OWN_ADDR_RANDOM;
    struct ble_gap_adv_params params={.conn_mode=BLE_GAP_CONN_MODE_UND,.disc_mode=BLE_GAP_DISC_MODE_GEN,
        .itvl_min=BLE_GAP_ADV_ITVL_MS(20), .itvl_max=BLE_GAP_ADV_ITVL_MS(30)};
    if (s_passive) {
        params.itvl_min=BLE_GAP_ADV_ITVL_MS(150);
        params.itvl_max=BLE_GAP_ADV_ITVL_MS(250);
    }
    rc = ble_gap_adv_start(addr,NULL,BLE_HS_FOREVER,&params,setup_ble_gap_event,NULL);
    if (rc != 0) {
        ESP_LOGE(TAG, "ble_gap_adv_start failed (rc=%d)", rc);
        return;
    }
    ESP_LOGI(TAG, "advertising the setup service");
}

static void setup_ble_adv_stop(void)
{
    ble_gap_adv_stop();
}

/* ------------------------------------------------------------------ */
/* GAP events                                                          */
/* ------------------------------------------------------------------ */
/* This profile has a different GATT database from earlier firmware.
 * Persist a separate static random address, independent of the factory ID. */
static bool setup_load_identity(void)
{
    nvs_handle_t nvs;
    if (nvs_open("xixi_ble", NVS_READWRITE, &nvs) != ESP_OK) return false;
    ble_addr_t address = {0};
    size_t len = sizeof(address.val);
    esp_err_t err = nvs_get_blob(nvs, "static_addr", address.val, &len);
    if (err == ESP_ERR_NVS_NOT_FOUND) {
        if (ble_hs_id_gen_rnd(0, &address) == 0) {
            err = nvs_set_blob(nvs, "static_addr", address.val, sizeof(address.val));
            if (err == ESP_OK) err = nvs_commit(nvs);
        }
    }
    nvs_close(nvs);
    return err == ESP_OK && len == sizeof(address.val) &&
           (address.val[5] & 0xc0) == 0xc0 && ble_hs_id_set_rnd(address.val) == 0;
}

static void setup_ble_on_sync(void)
{
    /* The services are registered before the host starts; register them here
     * as well if the early registration was refused. */
    if (!s_services_registered) {
        int rc = setup_ble_register_svcs();
        if (rc != 0) {
            ESP_LOGE(TAG, "service registration failed (rc=%d)", rc);
        }
    }
    s_identity_ready = setup_load_identity();
    if (!s_identity_ready) ESP_LOGE(TAG, "setup identity unavailable");
    else ESP_LOGI(TAG, "setup identity ready");
    int bonds = 0;
    if (ble_store_util_count(BLE_STORE_OBJ_TYPE_OUR_SEC, &bonds) == 0) {
        atomic_store(&s_boot_bonds,bonds);
        ESP_LOGI(TAG, "setup stored bonds=%d", bonds);
    }
    ESP_LOGI(TAG, "host synced");
}

static void setup_ble_on_reset(int reason)
{
    s_identity_ready = false;
    ESP_LOGW(TAG, "host reset (reason=%d)", reason);
    s_connected        = false;
    s_link_verified    = false;
    s_reply_subscribed = false;
    s_event_subscribed = false;
    s_conn_handle      = SETUP_BLE_CONN_NONE;
    epoch++;
}

static int setup_ble_gap_event(struct ble_gap_event *event, void *arg)
{
    int rc;

    (void)arg;

    switch (event->type) {
    case BLE_GAP_EVENT_CONNECT:
        if (event->connect.status) {
            ESP_LOGW(TAG, "setup connect failed status=%d", event->connect.status);
            if (s_window_open && !s_close_requested && !s_window_expired)
                setup_ble_adv_start();
            break;
        }
        epoch++;
        s_conn_handle = event->connect.conn_handle;
        s_connected        = true;
        s_link_verified    = false;   /* a new link has to verify again */
        s_reply_subscribed = false;
        s_event_subscribed = false;
        /* The peer is at the door: that is activity, so the idle budget
         * starts over.  The countdown is suspended as soon as the link is
         * really paired. */
        setup_extend_upload();
        ESP_LOGI(TAG, "connected (handle=%u)", s_conn_handle);
        break;

    case BLE_GAP_EVENT_DISCONNECT:
        ESP_LOGI(TAG, "disconnected (reason=%d)", event->disconnect.reason);
        {
            bool was_verified = s_link_verified;
            atomic_store(&s_pairing, false);
            s_connected        = false;
            s_link_verified    = false;
            s_reply_subscribed = false;
            s_event_subscribed = false;
            s_conn_handle      = SETUP_BLE_CONN_NONE;
            epoch++;
            setup_ble_display(-1);
            if (was_verified || s_passive) {
                /* The verified session is over: close the window instead of
                 * advertising a new setup session.  The session ended on
                 * purpose, so no idle timeout is reported. */
                setup_ble_close();
            } else if (s_window_open && !s_close_requested && !s_window_expired) {
                /* The phone left before the session was verified: the window
                 * keeps the time it had left and stays open.  The countdown
                 * is resumed, so the window never hangs without a timer. */
                setup_ble_timer_resume();
                setup_ble_adv_start();     /* keep the setup window open */
            }
        }
        break;

    case BLE_GAP_EVENT_MTU:
        ESP_LOGI(TAG, "setup MTU=%u", event->mtu.value);
        break;
    case BLE_GAP_EVENT_REPEAT_PAIRING: {
        const struct ble_gap_repeat_pairing *rp=&event->repeat_pairing;
        struct ble_gap_conn_desc desc;
        ESP_LOGI(TAG,"repair requested sc=%d auth=%d size=%d bond=%d",
                 rp->new_sc,rp->new_authenticated,rp->new_key_size,rp->new_bonding);
        if (s_passive || !setup_ble_window_active() || s_window_expired || s_link_verified ||
            rp->conn_handle!=s_conn_handle || !rp->new_sc || !rp->new_authenticated ||
            rp->new_key_size!=16 || !rp->new_bonding ||
            ble_gap_conn_find(rp->conn_handle,&desc)!=0 ||
            ble_addr_cmp(&desc.peer_id_addr,BLE_ADDR_ANY)==0)
            return BLE_GAP_REPEAT_PAIRING_IGNORE;
        uint8_t peer[7]={desc.peer_id_addr.type};
        memcpy(peer+1,desc.peer_id_addr.val,6);
        portENTER_CRITICAL(&repair_lock);
        bool allowed=repair_request(&repair,peer,esp_timer_get_time());
        portEXIT_CRITICAL(&repair_lock);
        if (allowed && setup_ble_window_active() && !s_link_verified) {
            int deleted=ble_store_util_delete_peer(&desc.peer_id_addr);
            ESP_LOGI(TAG,"repair peer removal=%d",deleted);
            if (!deleted) return BLE_GAP_REPEAT_PAIRING_RETRY;
        }
        // Never wait for a touch on the NimBLE host task.
        ble_gap_terminate(rp->conn_handle,BLE_ERR_REM_USER_CONN_TERM);
        return BLE_GAP_REPEAT_PAIRING_IGNORE;
    }
    case BLE_GAP_EVENT_ENC_CHANGE:
        ESP_LOGI(TAG, "setup encryption status=%d", event->enc_change.status);
        setup_ble_display(-1);
        /* The pairing is over.  The link is either usable now or it is
         * dropped, so the idle countdown runs again (a verified session has
         * no countdown at all). */
        atomic_store(&s_pairing, false);
        if (!event->enc_change.status && s_window_open && !s_close_requested && !s_window_expired)
            setup_ble_timer_resume();
        if(event->enc_change.status || !setup_ble_link_authorized(event->enc_change.conn_handle))
            ble_gap_terminate(event->enc_change.conn_handle,BLE_ERR_REM_USER_CONN_TERM);

        break;

    case BLE_GAP_EVENT_PASSKEY_ACTION: {
        // Saved reconnect must use the stored key, never start pairing.
        if (s_passive) {
            ble_gap_terminate(s_conn_handle,BLE_ERR_REM_USER_CONN_TERM);
            break;
        }
        uint32_t passkey;
        struct ble_sm_io io;

        ESP_LOGI(TAG, "setup pairing action=%d", SETUP_BLE_PASSKEY_ACTION(event));
        if (SETUP_BLE_PASSKEY_ACTION(event) != BLE_SM_IOACT_DISP) {
            break;      /* display only: nothing else to answer */
        }

        /* Fresh random six digit passkey, the peer types it in. */
        do {
            passkey = esp_random() % 1000000U;
        } while (passkey == 0);

        ESP_LOGI(TAG, "setup passkey requested");
        /* The link is being paired: the window must not expire while the
         * peer types the passkey in. */
        atomic_store(&s_pairing, true);
        setup_ble_timer_pause();
        setup_ble_display((int)passkey);

        memset(&io, 0, sizeof(io));
        io.action      = BLE_SM_IOACT_DISP;
        io.passkey     = passkey;
        rc = ble_sm_inject_io(event->passkey.conn_handle,&io);

        if (rc != 0) {
            ESP_LOGE(TAG, "ble_sm_inject_io failed (rc=%d)", rc);
        }
        break;
    }

    case BLE_GAP_EVENT_SUBSCRIBE:
        if (event->subscribe.attr_handle == s_reply_handle) {
            s_reply_subscribed = event->subscribe.cur_indicate;
            ESP_LOGI(TAG, "setup indications=%d", s_reply_subscribed);
            if (s_reply_subscribed && event->subscribe.conn_handle == s_conn_handle &&
                event->subscribe.reason == BLE_GAP_SUBSCRIBE_REASON_WRITE &&
                setup_ble_window_active() && !s_window_expired &&
                !setup_ble_link_authorized(s_conn_handle)) {
                /* The link is being paired: suspend the countdown before
                 * the peer is asked for the passkey. */
                atomic_store(&s_pairing, true);
                setup_ble_timer_pause();
                int security_rc = ble_gap_security_initiate(s_conn_handle);
                ESP_LOGI(TAG, "setup security request=%d", security_rc);
                if (security_rc != 0) {
                    /* No pairing will happen: the countdown runs again. */
                    atomic_store(&s_pairing, false);
                    setup_ble_timer_resume();
                }
            }
        } else if (event->subscribe.attr_handle == s_event_handle) {
            s_event_subscribed = event->subscribe.cur_notify != 0;
        }
        break;

    case BLE_GAP_EVENT_NOTIFY_TX:
        if (event->notify_tx.status == BLE_HS_EDONE && event->notify_tx.attr_handle == s_reply_handle &&
            event->notify_tx.conn_handle == s_conn_handle) xSemaphoreGive(ack);

        break;

    default:
        break;
    }
    return 0;
}

/* ------------------------------------------------------------------ */
/* Worker: runs setup_command() and pushes the replies out            */
/* ------------------------------------------------------------------ */
static void setup_ble_close(void)
{
    s_window_open = false;
    setup_repair_decide(false);
    atomic_store(&s_pairing, false);
    setup_ble_timer_disarm();
    setup_ble_adv_stop();
    if (s_connected) {
        ble_gap_terminate(s_conn_handle,BLE_ERR_REM_USER_CONN_TERM);
    }
    setup_ble_display(-1);
    ESP_LOGI(TAG, "setup window closed");
}

void setup_ble_reset_local(void) { s_local_reset=true; }

bool setup_ble_unpair_current(void)
{
    struct ble_gap_conn_desc desc;
    uint16_t h=s_conn_handle;
    if (!s_reply_subscribed || !s_link_verified || !setup_ble_link_authorized(h) ||
        ble_gap_conn_find(h,&desc) || command_epoch!=epoch) return false;
    restart_after_reply=phone_reset(&desc.peer_id_addr);
    return restart_after_reply;
}

void setup_ble_resume_saved(void)
{
    if (s_close_requested || s_connected || s_pairing || s_window_expired ||
        (s_window_open && !s_passive) || ble_gap_adv_active()) return;
    s_passive=true;
    s_window_open=true;
    setup_ble_adv_start();
    ESP_LOGI(TAG,"saved reconnect advertising");
}

static void setup_ble_worker_task(void *arg)
{
    setup_msg_t msg;
    char *reply;

    (void)arg;
    reply = (char *)malloc(SETUP_BLE_REPLY_MAX);
    if (reply == NULL) {
        ESP_LOGE(TAG, "no memory for the reply buffer");
        vTaskDelete(NULL);
        return;
    }

    int64_t probe_due=esp_timer_get_time()+3500000;
#ifdef OG_J26
    int64_t ear_probe=esp_timer_get_time()+9000000;
#endif
    for (;;) {
        if (probe_due && esp_timer_get_time()>=probe_due) {
            probe_due=0;
            if (!s_connected && !s_pairing && !setup_wifi_online()) {
                bool info=setup_command("{\"id\":\"probe\",\"op\":\"device.info\"}",reply,SETUP_BLE_REPLY_MAX);
                ESP_LOGI(TAG,"probe info=%d serial_match=%d",info,info && strstr(reply,"ST112-")!=NULL);
                bool done=setup_command("{\"id\":\"probe\",\"op\":\"wifi.scan\"}",reply,SETUP_BLE_REPLY_MAX);
                ESP_LOGI(TAG,"probe reply=%d first_page=%d",done,done && strstr(reply,"\"ssid\":")!=NULL);
                memset(reply,0,SETUP_BLE_REPLY_MAX);
            }
        }
#ifdef OG_J26
        if(ear_probe && esp_timer_get_time()>=ear_probe){
            ear_probe=0;
            if(!s_connected && !s_pairing && s_passive){
                ESP_LOGI(TAG,"ear scan diagnostic started");
                bool ok=setup_command("{\"id\":\"probe\",\"op\":\"j26.scan\"}",reply,SETUP_BLE_REPLY_MAX);
                ESP_LOGI(TAG,"ear scan diagnostic serialized=%d",ok);
                memset(reply,0,SETUP_BLE_REPLY_MAX);
            }
        }
#endif
        if (xQueueReceive(s_msg_queue, &msg, pdMS_TO_TICKS(200)) == pdTRUE) {
            switch (msg.type) {
            case SETUP_MSG_REQUEST:
                memset(reply, 0, SETUP_BLE_REPLY_MAX);
#ifdef OG_J26
                ear_probe=0;
#endif
                command_epoch=msg.session;
                if (msg.session==epoch && setup_ble_link_authorized(s_conn_handle) &&
                    setup_command(msg.text, reply, SETUP_BLE_REPLY_MAX))
                    setup_ble_send_reply(reply,strlen(reply),msg.session);

                free(msg.text);
                break;

            default:
                free(msg.text);
                break;
            }
        }

        if (restart_after_reply || (atomic_exchange(&s_local_reset,false) &&
                                    !s_pairing && phone_reset(NULL))) {
            vTaskDelay(pdMS_TO_TICKS(500));
            esp_restart();
        }
        if (atomic_exchange(&s_window_expired, false)) {
            /* The expiry can be stale: the timer was stopped or re-armed
             * after it fired.  Only an expiry that still matches the armed
             * deadline may close the window. */
            if (!s_close_requested && !s_pairing && !s_link_verified && setup_ble_timer_due()) {
                /* The idle budget is used up: report it once to the UI. */
                s_idle_timeout = true;
                setup_ble_close();
            }
        }
        if (s_close_requested) {
            s_close_requested = false;
            setup_ble_close();     /* the explicit close always wins */
        }
    }
}

/* ------------------------------------------------------------------ */
/* Setup window timer (idle countdown)                                 */
/* ------------------------------------------------------------------ */
static void setup_ble_window_timer_cb(void *arg)
{
    (void)arg;
    /* A stopped or re-armed timer can still deliver a queued callback:
     * only an expiry that matches the armed deadline counts. */
    if (!setup_ble_timer_due()) return;
    if (s_link_verified) return;
    if (atomic_load(&s_pairing)) {
        /* The link is busy pairing: the window must not expire now.  The
         * countdown starts over and is suspended properly until the
         * pairing is over. */
        setup_ble_timer_arm((uint32_t)SETUP_BLE_WINDOW_SECONDS * 1000U);
        return;
    }
    s_window_expired = true;
}

/* ------------------------------------------------------------------ */
/* NimBLE host task (used when the FreeRTOS wrapper is unavailable)    */
/* ------------------------------------------------------------------ */
static void setup_ble_host_task(void *arg)
{
    (void)arg;
    nimble_port_run();      /* never returns */
}

/* ------------------------------------------------------------------ */
/* Public API                                                          */
/* ------------------------------------------------------------------ */
esp_err_t setup_ble_init(void (*display)(int code))
{
    esp_timer_create_args_t timer_args;
    int rc;

    if (s_initialized) {
        return ESP_OK;
    }
    s_display = display;

    s_msg_queue = xQueueCreate(4, sizeof(setup_msg_t));
    ack=xSemaphoreCreateBinary();
    if (!s_msg_queue || !ack) {

        ESP_LOGE(TAG, "out of queues");
        return ESP_ERR_NO_MEM;
    }

    /* 1. NimBLE stack. */
    if(nimble_port_init()!=ESP_OK) return ESP_FAIL;

    /* 2. Security policy: Secure Connections only, MITM protected, and a
     *    display only IO capability (the bridge shows the passkey). */
    ble_hs_cfg.sync_cb = setup_ble_on_sync;
    ble_hs_cfg.reset_cb = setup_ble_on_reset;
    ble_hs_cfg.sm_io_cap = BLE_HS_IO_DISPLAY_ONLY;
    /* Keep the phone and gadget in sync across resets and iOS private addresses. */
    ble_hs_cfg.sm_bonding = 1;
    ble_hs_cfg.sm_our_key_dist = BLE_SM_PAIR_KEY_DIST_ENC | BLE_SM_PAIR_KEY_DIST_ID;
    ble_hs_cfg.sm_their_key_dist = BLE_SM_PAIR_KEY_DIST_ENC | BLE_SM_PAIR_KEY_DIST_ID;
    ble_hs_cfg.sm_sc = 1;
    ble_hs_cfg.sm_mitm = 1;
    ble_hs_cfg.sm_sc_only = 1;
    /* A missing store returns ENOTSUP instead of ENOENT when the SMP
     * responder checks a new peer. Initialise before starting the host. */
    ble_hs_cfg.store_status_cb = ble_store_util_status_rr;
    ble_store_config_init();
    if (!ble_hs_cfg.store_read_cb || !ble_hs_cfg.store_write_cb) return ESP_FAIL;
    ESP_LOGI(TAG, "setup pairing store ready");
    ble_svc_gap_init();
    char serial[16];
    setup_make_device_id(serial,sizeof(serial));
    snprintf(SETUP_BLE_DEVICE_NAME,sizeof(SETUP_BLE_DEVICE_NAME),"xixi-%s",serial+6);
    ble_svc_gap_device_name_set(SETUP_BLE_DEVICE_NAME);

    ble_svc_gatt_init();

    /* 3. Register the services before the host starts serving. */
    rc = setup_ble_register_svcs();
    if (rc != 0) {
        ESP_LOGW(TAG, "early service registration failed (rc=%d), retrying on sync", rc);
    }

    /* 4. The setup window timer. */
    memset(&timer_args, 0, sizeof(timer_args));
    timer_args.callback = setup_ble_window_timer_cb;
    timer_args.name     = "setup_ble_window";
    esp_timer_create(&timer_args, &s_window_timer);

    /* 5. The worker runs setup_command() off the host task. */
    if (xTaskCreate(setup_ble_worker_task, "setup_ble", 9216, NULL, 4, NULL) != pdPASS) {
        ESP_LOGE(TAG, "cannot create the worker task");
        return ESP_ERR_NO_MEM;
    }

    /* 6. Run the NimBLE host on its own FreeRTOS task. */
    nimble_port_freertos_init(setup_ble_host_task);

    s_initialized = true;
    ESP_LOGI(TAG, "setup BLE service ready");
    return ESP_OK;
}

bool setup_ble_ready(void) { return s_initialized && s_identity_ready && ble_hs_synced(); }
bool setup_ble_authorized(void) { return s_link_verified && setup_ble_link_authorized(s_conn_handle); }
void setup_ble_finish(void) { s_close_requested=true; }

/*
 * One shot idle timeout flag.
 *
 * It is raised only when a setup window was closed because its idle budget
 * ran out.  An explicit close (setup_ble_finish) and the end of a verified
 * session never raise it.  The call that returns true clears the flag, so
 * the caller sees the timeout exactly once.
 */
bool setup_ble_take_idle_timeout(void)
{
    return !s_window_open && atomic_exchange(&s_idle_timeout, false);
}

void setup_ble_open(void)
{
    if (!s_initialized) {
        ESP_LOGW(TAG, "setup_ble_open() before setup_ble_init()");
        return;
    }

    if (s_link_verified || s_close_requested || s_pairing) return;
    if (s_passive && s_connected) return;
    if (atomic_exchange(&s_passive,false)) setup_ble_adv_stop();
    s_window_open   = true;
    s_window_expired = false;
    /* A new window: an idle timeout of an earlier window must not be
     * delivered any more. */
    s_idle_timeout = false;
    atomic_store(&s_pairing, false);

    if (!s_connected && !ble_gap_adv_active()) setup_ble_adv_start();

    setup_ble_timer_arm((uint32_t)SETUP_BLE_WINDOW_SECONDS * 1000U);
    ESP_LOGI(TAG, "setup window open for %d s of idle time", SETUP_BLE_WINDOW_SECONDS);
}
bool xixi_phone_connected(void){return s_connected;}
