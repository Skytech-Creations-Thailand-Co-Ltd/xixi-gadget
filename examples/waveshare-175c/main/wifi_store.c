#include "wifi_store.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "esp_event.h"
#include "esp_timer.h"
#include "wifi_retry.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/event_groups.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "nvs.h"
#include "nvs_flash.h"

static const char *TAG = "wifi_store";

#define WIFI_MAX_PROFILES 8
#define WIFI_SCAN_PAGE_SIZE 6
#define WIFI_SSID_MAX_LEN 32
#define WIFI_PASS_MAX_LEN 64
#define WIFI_STORE_NAMESPACE "wifi_store"
#define WIFI_LEGACY_NAMESPACE "hgadget"
#define WIFI_LEGACY_SSID_KEY "wifi_ssid"
#define WIFI_LEGACY_PASS_KEY "wifi_pass"
#define WIFI_JOIN_TIMEOUT_MS 30000
#define WIFI_RECONNECT_INTERVAL_MS 500
#define WIFI_AUTO_TIMEOUT_MS 15000

#define WIFI_BIT_GOT_IP (1 << 0)
#define WIFI_BIT_DISCONNECTED (1 << 1)

typedef struct {
    char ssid[WIFI_SSID_MAX_LEN + 1];
    char pass[WIFI_PASS_MAX_LEN + 1];
    bool secure;
} wifi_profile_t;

static wifi_profile_t s_profiles[WIFI_MAX_PROFILES];
static int s_profile_count;
static bool s_has_store;
static char s_stored_current[WIFI_SSID_MAX_LEN + 1];
static char s_target_ssid[WIFI_SSID_MAX_LEN + 1];
static char s_ap_ssid[WIFI_SSID_MAX_LEN + 1];

static volatile bool s_online;
static volatile bool s_connected;
static volatile bool s_connecting;
static bool s_initialized;
static bool s_scanning;

static EventGroupHandle_t s_events;
static SemaphoreHandle_t s_lock;
/* The event loop only takes s_lock. Never wait for a driver event under it. */
static SemaphoreHandle_t s_radio;
static wifi_retry_t s_retry;
static int64_t s_deadline_ms;
static int64_t now_ms(void) { return esp_timer_get_time()/1000; }
static esp_event_handler_instance_t s_wifi_handler;
static esp_event_handler_instance_t s_ip_handler;

static void str_copy(char *dst, size_t size, const char *src) {
    if (dst == NULL || size == 0) {
        return;
    }
    if (src == NULL) {
        dst[0] = '\0';
        return;
    }
    size_t len = strlen(src);
    if (len >= size) {
        len = size - 1;
    }
    memcpy(dst, src, len);
    dst[len] = '\0';
}

static void lock(void) {
    if (s_lock != NULL) {
        xSemaphoreTake(s_lock, portMAX_DELAY);
    }
}

static void unlock(void) {
    if (s_lock != NULL) {
        xSemaphoreGive(s_lock);
    }
}

/* ---------------------------------------------------------------- storage */

static int profile_find(const char *ssid) {
    for (int i = 0; i < s_profile_count; i++) {
        if (strcmp(s_profiles[i].ssid, ssid) == 0) {
            return i;
        }
    }
    return -1;
}

static void profiles_load(void) {
    memset(s_profiles, 0, sizeof(s_profiles));
    s_profile_count = 0;
    s_stored_current[0] = '\0';

    nvs_handle_t handle;
    if (nvs_open(WIFI_STORE_NAMESPACE, NVS_READONLY, &handle) != ESP_OK) {
        return;
    }

    uint8_t count = 0;
    if (nvs_get_u8(handle, "n", &count) == ESP_OK) {
        s_has_store=true;
        if (count > WIFI_MAX_PROFILES) {
            count = WIFI_MAX_PROFILES;
        }
        for (int i = 0; i < count; i++) {
            char key[8];
            size_t len;

            snprintf(key, sizeof(key), "s%d", i);
            len = sizeof(s_profiles[i].ssid);
            if (nvs_get_str(handle, key, s_profiles[i].ssid, &len) != ESP_OK) {
                continue;
            }
            snprintf(key, sizeof(key), "p%d", i);
            len = sizeof(s_profiles[i].pass);
            if (nvs_get_str(handle, key, s_profiles[i].pass, &len) != ESP_OK) {
                s_profiles[i].pass[0] = '\0';
            }
            s_profiles[i].secure = s_profiles[i].pass[0] != '\0';
            s_profile_count++;
        }
    }

    size_t len = sizeof(s_stored_current);
    if (nvs_get_str(handle, "cur", s_stored_current, &len) != ESP_OK) {
        s_stored_current[0] = '\0';
    }
    nvs_close(handle);
}

static bool profiles_store(void) {
    nvs_handle_t handle;
    esp_err_t err = nvs_open(WIFI_STORE_NAMESPACE, NVS_READWRITE, &handle);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "nvs open failed (%d)", (int)err);
        return false;
    }

    err = nvs_set_u8(handle, "n", (uint8_t)s_profile_count);
    for (int i = 0; i < s_profile_count; i++) {
        char key[8];
        snprintf(key, sizeof(key), "s%d", i);
        err |= nvs_set_str(handle, key, s_profiles[i].ssid);
        snprintf(key, sizeof(key), "p%d", i);
        if (s_profiles[i].pass[0] != '\0') {
            err |= nvs_set_str(handle, key, s_profiles[i].pass);
        } else {
            const esp_err_t erased = nvs_erase_key(handle, key);
            if (erased != ESP_OK && erased != ESP_ERR_NVS_NOT_FOUND) {
                err |= erased;
            }
        }
    }
    // Remove vacated keys after compaction, including the previous password.
    for (int i=s_profile_count; i<WIFI_MAX_PROFILES && err==ESP_OK; ++i) {
        char key[8];
        for (const char *prefix="sp"; *prefix; ++prefix) {
            snprintf(key,sizeof(key),"%c%u",*prefix,(unsigned char)i);
            esp_err_t status=nvs_erase_key(handle,key);
            if (status!=ESP_OK && status!=ESP_ERR_NVS_NOT_FOUND) err=status;
        }
    }
    err |= nvs_set_str(handle, "cur", s_stored_current);
    if (err == ESP_OK) {
        err = nvs_commit(handle);
    }
    nvs_close(handle);

    if (err != ESP_OK) {
        ESP_LOGE(TAG, "nvs write failed (%d)", (int)err);
        return false;
    }
    return true;
}

/* Import credentials written by the previous firmware layout, once. */
static void legacy_import_once(void) {
    nvs_handle_t handle;
    if (nvs_open(WIFI_LEGACY_NAMESPACE, NVS_READONLY, &handle) != ESP_OK) {
        ESP_LOGI(TAG, "no legacy credentials namespace present");
        return;
    }

    char ssid[WIFI_SSID_MAX_LEN + 1] = {0};
    char pass[WIFI_PASS_MAX_LEN + 1] = {0};
    size_t len = sizeof(ssid);
    const esp_err_t ssid_err = nvs_get_str(handle, WIFI_LEGACY_SSID_KEY, ssid, &len);
    len = sizeof(pass);
    const esp_err_t pass_err = nvs_get_str(handle, WIFI_LEGACY_PASS_KEY, pass, &len);
    nvs_close(handle);

    if (ssid_err != ESP_OK || ssid[0] == '\0') {
        ESP_LOGI(TAG, "legacy namespace holds no usable credentials");
        return;
    }
    if (pass_err != ESP_OK) {
        pass[0] = '\0';
    }

    if (s_profile_count > 0) {
        ESP_LOGI(TAG, "legacy credentials skipped, profiles already present");
        return;
    }

    int index = profile_find(ssid);
    if (index < 0) {
        if (s_profile_count >= WIFI_MAX_PROFILES) {
            return;
        }
        index = s_profile_count;
        s_profile_count++;
    }
    str_copy(s_profiles[index].ssid, sizeof(s_profiles[index].ssid), ssid);
    str_copy(s_profiles[index].pass, sizeof(s_profiles[index].pass), pass);
    s_profiles[index].secure = s_profiles[index].pass[0] != '\0';
    str_copy(s_stored_current, sizeof(s_stored_current), ssid);
    profiles_store();

    /* The credentials themselves are never printed. */
    ESP_LOGI(TAG, "legacy credentials imported (%d profile)", s_profile_count);
}

/* --------------------------------------------------------------- wifi ops */

static bool apply_config_and_connect(const char *ssid, const char *pass) {
    wifi_config_t config;
    memset(&config, 0, sizeof(config));

    size_t len = strlen(ssid);
    if (len > WIFI_SSID_MAX_LEN) {
        len = WIFI_SSID_MAX_LEN;
    }
    memcpy(config.sta.ssid, ssid, len);

    len = strlen(pass);
    if (len > WIFI_PASS_MAX_LEN) {
        len = WIFI_PASS_MAX_LEN;
    }
    memcpy(config.sta.password, pass, len);

    config.sta.threshold.authmode = (pass[0] != '\0') ? WIFI_AUTH_WPA2_PSK : WIFI_AUTH_OPEN;
    config.sta.pmf_cfg.capable = true;
    config.sta.pmf_cfg.required = false;

    esp_err_t err = esp_wifi_set_config(WIFI_IF_STA, &config);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "wifi config failed (%d)", (int)err);
        return false;
    }
    err = esp_wifi_connect();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "wifi connect failed (%d)", (int)err);
        return false;
    }
    return true;
}

static void wifi_event_handler(void *arg, esp_event_base_t base, int32_t id,
                              void *event_data) {
    if (base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED) {
        const wifi_event_sta_disconnected_t *event = event_data;
        lock();
        if (event && event->ssid_len && (strlen(s_target_ssid)!=event->ssid_len ||
            memcmp(event->ssid,s_target_ssid,event->ssid_len))) {
            unlock();
            return; /* late event from the previous target */
        }
        s_connected = s_connecting = s_online = false;
        s_ap_ssid[0] = 0;
        xEventGroupClearBits(s_events, WIFI_BIT_GOT_IP);
        xEventGroupSetBits(s_events, WIFI_BIT_DISCONNECTED);
        unlock();
        ESP_LOGW(TAG, "disconnected (reason %d)", event != NULL ? event->reason : -1);
        return;
    }

    if (base == WIFI_EVENT && id == WIFI_EVENT_STA_CONNECTED) {
        const wifi_event_sta_connected_t *event = event_data;
        lock();
        if (!event || !event->ssid_len || strlen(s_target_ssid)!=event->ssid_len ||
            memcmp(event->ssid,s_target_ssid,event->ssid_len)) {
            unlock();
            return;
        }
        s_connected = true;
        s_connecting = false;
        str_copy(s_ap_ssid,sizeof(s_ap_ssid),s_target_ssid);
        s_deadline_ms = now_ms() + WIFI_AUTO_TIMEOUT_MS; /* DHCP */
        unlock();
        ESP_LOGI(TAG, "associated with access point");
        return;
    }

    if (base == IP_EVENT && id == IP_EVENT_STA_LOST_IP) {
        lock();
        s_online=false;
        xEventGroupClearBits(s_events,WIFI_BIT_GOT_IP);
        unlock();
        return;
    }
    if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
        lock();
        const bool matches = s_connected && s_ap_ssid[0] != '\0' &&
                             strcmp(s_ap_ssid, s_target_ssid) == 0;
        if (!matches) {
            unlock();
            ESP_LOGW(TAG, "ip event for an unexpected network");
            return;
        }
        s_online = true;
        wifi_retry_reset(&s_retry);
        xEventGroupSetBits(s_events, WIFI_BIT_GOT_IP);
        unlock();
        ESP_LOGI(TAG, "got ip");
    }
}

extern bool setup_ble_waiting_for_phone(void);

/* esp_wifi_connect performs a directed scan for the configured SSID.
 * Rotate RAM configs only. Do not replace the phone's paginated scan or
 * persist a different preferred network just because it was reachable. */
static void wifi_retry_step(void) {
    if (xSemaphoreTake(s_radio, 0) != pdTRUE) return;
    int64_t now = now_ms();
    bool cancel = false;
    int index = -1;
    wifi_profile_t ap = {0};
    lock();
    if (!s_online && !s_scanning && s_profile_count > 0) {
        if (s_connected || s_connecting) {
            if (now >= s_deadline_ms) {
                s_connecting = s_connected = false;
                s_ap_ssid[0] = 0;
                cancel = true;
            }
        } else if (!setup_ble_waiting_for_phone()) {
            /* Passive BLE advertising does not block saved network recovery. */
            int preferred = profile_find(s_target_ssid);
            index = wifi_retry_next(&s_retry, s_profile_count, preferred, now);
            if (index >= 0) {
                ap = s_profiles[index];
                str_copy(s_target_ssid, sizeof(s_target_ssid), ap.ssid);
                s_connecting = true;
                s_deadline_ms = now + WIFI_AUTO_TIMEOUT_MS;
            }
        }
    }
    unlock();
    if (cancel) esp_wifi_disconnect();
    if (index >= 0 && !apply_config_and_connect(ap.ssid, ap.pass)) {
        lock();
        s_connecting = false;
        unlock();
    }
    xSemaphoreGive(s_radio);
}

static void wifi_monitor_task(void *arg) {
    while (true) {
        vTaskDelay(pdMS_TO_TICKS(WIFI_RECONNECT_INTERVAL_MS));
        wifi_retry_step();
    }
}

esp_err_t setup_wifi_init(void) {
    if (s_initialized) {
        return ESP_OK;
    }

    esp_err_t err = esp_netif_init();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "netif init failed (%d)", (int)err);
        return err;
    }

    err = esp_event_loop_create_default();
    if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) {
        ESP_LOGE(TAG, "event loop failed (%d)", (int)err);
        return err;
    }

    wifi_init_config_t init_config = WIFI_INIT_CONFIG_DEFAULT();
    err = esp_wifi_init(&init_config);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "wifi init failed (%d)", (int)err);
        return err;
    }

    err = esp_wifi_set_storage(WIFI_STORAGE_RAM);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "wifi storage failed (%d)", (int)err);
        return err;
    }

    err = esp_wifi_set_mode(WIFI_MODE_STA);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "wifi mode failed (%d)", (int)err);
        return err;
    }

    if (esp_netif_create_default_wifi_sta() == NULL) {
        ESP_LOGE(TAG, "station netif creation failed");
        return ESP_FAIL;
    }

    s_events = xEventGroupCreate();
    s_lock = xSemaphoreCreateMutex();
    s_radio = xSemaphoreCreateMutex();
    if (s_events == NULL || s_lock == NULL || s_radio == NULL) {
        ESP_LOGE(TAG, "sync objects allocation failed");
        return ESP_ERR_NO_MEM;
    }

    err = esp_event_handler_instance_register(WIFI_EVENT, ESP_EVENT_ANY_ID,
                                              wifi_event_handler, NULL,
                                              &s_wifi_handler);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "wifi event registration failed (%d)", (int)err);
        return err;
    }
    err = esp_event_handler_instance_register(IP_EVENT, ESP_EVENT_ANY_ID,
                                              wifi_event_handler, NULL,
                                              &s_ip_handler);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "ip event registration failed (%d)", (int)err);
        return err;
    }

    err = esp_wifi_start();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "wifi start failed (%d)", (int)err);
        return err;
    }


    lock();
    profiles_load();
    if (!s_has_store) legacy_import_once();
    str_copy(s_target_ssid, sizeof(s_target_ssid), s_stored_current);
    unlock();

    s_initialized = true;
    wifi_retry_step();

    if (xTaskCreate(wifi_monitor_task, "wifi_mon", 4096, NULL, 4, NULL) != pdPASS) {
        ESP_LOGE(TAG, "monitor task creation failed");
        return ESP_ERR_NO_MEM;
    }

    ESP_LOGI(TAG, "ready (%d stored profiles)", s_profile_count);
    return ESP_OK;
}

bool setup_wifi_online(void) {
    return s_online;
}

static bool wifi_save_owned(const char *ssid, const char *password) {
    if (ssid == NULL || ssid[0] == '\0' || strlen(ssid) > WIFI_SSID_MAX_LEN) {
        return false;
    }
    if (password == NULL) {
        password = "";
    }
    if (strlen(password) > WIFI_PASS_MAX_LEN) {
        return false;
    }

    lock();
    int index = profile_find(ssid);
    if (index < 0) {
        if (s_profile_count >= WIFI_MAX_PROFILES) {
            unlock();
            ESP_LOGW(TAG, "profile table full");
            return false;
        }
        index = s_profile_count;
        s_profile_count++;
        str_copy(s_profiles[index].ssid, sizeof(s_profiles[index].ssid), ssid);
    }
    str_copy(s_profiles[index].pass, sizeof(s_profiles[index].pass), password);
    s_profiles[index].secure = s_profiles[index].pass[0] != '\0';
    str_copy(s_stored_current, sizeof(s_stored_current), ssid);
    wifi_retry_reset(&s_retry);
    const bool stored = profiles_store();
    unlock();

    if (!stored) {
        return false;
    }
    ESP_LOGI(TAG, "profile %d of %d stored", index + 1, WIFI_MAX_PROFILES);
    return true;
}

bool wifi_save(const char *ssid, const char *password) {
    if (!s_initialized || xSemaphoreTake(s_radio, portMAX_DELAY) != pdTRUE) return false;
    bool ok = wifi_save_owned(ssid, password);
    xSemaphoreGive(s_radio);
    return ok;
}

static bool wifi_join_owned(const char *ssid) {
    if (ssid == NULL || ssid[0] == '\0' || strlen(ssid) > WIFI_SSID_MAX_LEN) {
        return false;
    }
    if (!s_initialized) {
        ESP_LOGE(TAG, "join before init");
        return false;
    }

    char pass[WIFI_PASS_MAX_LEN + 1];
    lock();
    const int index = profile_find(ssid);
    if (index < 0) {
        unlock();
        ESP_LOGW(TAG, "join rejected, profile not stored");
        return false;
    }
    str_copy(pass, sizeof(pass), s_profiles[index].pass);
    str_copy(s_target_ssid, sizeof(s_target_ssid), ssid);
    str_copy(s_stored_current, sizeof(s_stored_current), ssid);
    s_online = false;
    s_connected = false;
    s_connecting = true;
    if (s_events != NULL) {
        xEventGroupClearBits(s_events, WIFI_BIT_GOT_IP);
    }
    wifi_retry_reset(&s_retry);
    profiles_store();
    s_deadline_ms = now_ms() + WIFI_JOIN_TIMEOUT_MS;
    unlock();

    esp_wifi_disconnect();
    if (!apply_config_and_connect(ssid, pass)) {
        lock();
        s_connecting=false;
        unlock();
        return false;
    }

    if (s_events != NULL) {
        const EventBits_t bits = xEventGroupWaitBits(
            s_events, WIFI_BIT_GOT_IP, pdFALSE, pdTRUE,
            pdMS_TO_TICKS(WIFI_JOIN_TIMEOUT_MS));
        if (bits & WIFI_BIT_GOT_IP) {
            return setup_wifi_online();
        }
    }
    ESP_LOGW(TAG, "join timed out");
    return false;
}

bool wifi_join(const char *ssid) {
    if (!s_initialized || xSemaphoreTake(s_radio, portMAX_DELAY) != pdTRUE) return false;
    bool ok = wifi_join_owned(ssid);
    xSemaphoreGive(s_radio);
    return ok;
}

static bool wifi_forget_owned(const char *ssid) {
    if (!s_initialized || !ssid || !*ssid || strlen(ssid)>WIFI_SSID_MAX_LEN) return false;
    lock();
    int index=profile_find(ssid);
    if (index<0) {
        unlock();
        return false;
    }
    bool target=!strcmp(s_target_ssid,ssid);
    wifi_profile_t old=s_profiles[index];
    char current[sizeof(s_stored_current)];
    str_copy(current,sizeof(current),s_stored_current);
    if (!strcmp(current,ssid)) s_stored_current[0]='\0';
    --s_profile_count;
    if (index<s_profile_count) s_profiles[index]=s_profiles[s_profile_count];
    memset(&s_profiles[s_profile_count],0,sizeof(old));
    if (!profiles_store()) {
        if (index<s_profile_count) s_profiles[s_profile_count]=s_profiles[index];
        s_profiles[index]=old;
        ++s_profile_count;
        str_copy(s_stored_current,sizeof(s_stored_current),current);
        profiles_store();
        unlock();
        return false;
    }
    wifi_retry_reset(&s_retry);
    if (target) {
        s_target_ssid[0]='\0';
        s_online=s_connecting=s_connected=false;
        xEventGroupClearBits(s_events,WIFI_BIT_GOT_IP);
    }
    unlock();
    if (target) {
        esp_wifi_disconnect();
        wifi_config_t blank={0};
        esp_wifi_set_config(WIFI_IF_STA,&blank);
    }
    return true;
}

bool wifi_forget(const char *ssid) {
    if (!s_initialized || xSemaphoreTake(s_radio, portMAX_DELAY) != pdTRUE) return false;
    bool ok = wifi_forget_owned(ssid);
    xSemaphoreGive(s_radio);
    return ok;
}

cJSON *wifi_list_json(void) {
    cJSON *root = cJSON_CreateObject();
    if (root == NULL) {
        return NULL;
    }
    cJSON *networks = cJSON_AddArrayToObject(root, "networks");
    if (networks == NULL) {
        cJSON_Delete(root);
        return NULL;
    }

    lock();
    for (int i = 0; i < s_profile_count; i++) {
        cJSON *item = cJSON_CreateObject();
        if (item == NULL) {
            continue;
        }
        cJSON_AddStringToObject(item, "ssid", s_profiles[i].ssid);
        cJSON_AddBoolToObject(item, "secure", s_profiles[i].secure);
        cJSON_AddItemToArray(networks, item);
    }
    char current[WIFI_SSID_MAX_LEN + 1];
    str_copy(current, sizeof(current), s_online ? s_ap_ssid : "");
    unlock();

    cJSON_AddNumberToObject(root, "max", WIFI_MAX_PROFILES);
    cJSON_AddStringToObject(root, "current", current);
    return root;
}

/* One visible access point of the scan snapshot. */
typedef struct {
    char ssid[WIFI_SSID_MAX_LEN + 1];
    int8_t rssi;
    uint8_t channel;
    bool secure;
} wifi_scan_entry_t;

/* Snapshot of the last scan, served page by page. */
extern unsigned setup_session_number(void);
static unsigned scan_session;
static wifi_scan_entry_t *s_scan_entries;
static uint16_t s_scan_count;
static bool s_scan_valid;

/* Releases the cached snapshot. */
static void scan_cache_clear(void) {
    s_scan_count = 0;
    s_scan_valid = false;
    free(s_scan_entries);
    s_scan_entries=NULL;
}

/*
 * Runs one scan and copies every visible access point into the snapshot.
 * The driver replaces its result list on the next scan, so the copy is what
 * keeps the pages of one pagination run consistent.
 */
static bool scan_snapshot_once(bool passive) {
    lock();
    scan_cache_clear();
    unlock();

    wifi_scan_config_t scan_config;
    memset(&scan_config, 0, sizeof(scan_config));
    scan_config.show_hidden = false;
    if (passive) {
        scan_config.scan_type=WIFI_SCAN_TYPE_PASSIVE;
        scan_config.scan_time.passive=360;
    }

    esp_err_t err = esp_wifi_scan_start(&scan_config, true);
    if (err == ESP_ERR_WIFI_STATE && !s_online) {
        esp_wifi_disconnect();
        vTaskDelay(pdMS_TO_TICKS(150));
        err = esp_wifi_scan_start(&scan_config, true);
    }
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "scan start failed (%d)", (int)err);
        return false;
    }

    uint16_t total = 0;
    err=esp_wifi_scan_get_ap_num(&total);
    ESP_LOGI(TAG,"probe passive=%d err=%d total=%u",passive,(int)err,total);
    if (err!=ESP_OK) {
        esp_wifi_clear_ap_list();
        return false;
    }
    if (total == 0) {
        lock();
        s_scan_valid = true;
        unlock();
        return true;
    }

    wifi_ap_record_t *records = calloc(total, sizeof(wifi_ap_record_t));
    if (records == NULL) {
        esp_wifi_clear_ap_list();
        return false;
    }

    uint16_t count = total;
    err=esp_wifi_scan_get_ap_records(&count, records);
    ESP_LOGI(TAG,"probe records=%u err=%d",count,(int)err);
    if (err!=ESP_OK) {
        esp_wifi_clear_ap_list();
        free(records);
        return false;
    }

    s_scan_entries=calloc(total,sizeof(*s_scan_entries));
    if (!s_scan_entries) { free(records);return false; }
    lock();
    for (uint16_t i = 0; i < count; i++) {
        const uint8_t len = strnlen((const char *)records[i].ssid,sizeof(records[i].ssid));
        if (len == 0 || len > WIFI_SSID_MAX_LEN) {
            continue;
        }
        memcpy(s_scan_entries[s_scan_count].ssid, records[i].ssid, len);
        s_scan_entries[s_scan_count].ssid[len] = '\0';
        s_scan_entries[s_scan_count].rssi = records[i].rssi;
        s_scan_entries[s_scan_count].channel = records[i].primary;
        s_scan_entries[s_scan_count].secure = records[i].authmode != WIFI_AUTH_OPEN;
        s_scan_count++;
    }
    s_scan_valid = true;
    unlock();

    ESP_LOGI(TAG,"probe visible=%u strongest=%d",s_scan_count,(int)records[0].rssi);
    free(records);
    return true;
}

static bool scan_snapshot_refresh_owned(void) {
    lock();
    s_scanning=true;
    unlock();
    bool ok=scan_snapshot_once(false);
    if (!ok || !s_scan_count) {
        vTaskDelay(pdMS_TO_TICKS(200));
        ok=scan_snapshot_once(true);
    }
    lock();
    s_scanning=false;
    unlock();
    return ok;
}

static bool scan_snapshot_refresh(void) {
    if (!s_initialized || xSemaphoreTake(s_radio, portMAX_DELAY) != pdTRUE) return false;
    bool ok=scan_snapshot_refresh_owned();
    xSemaphoreGive(s_radio);
    return ok;
}

/*
 * Paginated scan. Offset 0 starts a new scan, an offset above 0 continues the
 * snapshot of that scan. At most WIFI_SCAN_PAGE_SIZE records are returned per
 * page and "next" carries the offset of the following page while access
 * points remain. The snapshot is released on the last page.
 */
cJSON *wifi_scan_json(int offset) {
    cJSON *root = cJSON_CreateObject();
    if (root == NULL) {
        return NULL;
    }
    cJSON *networks = cJSON_AddArrayToObject(root, "networks");
    if (networks == NULL) {
        cJSON_Delete(root);
        return NULL;
    }
    unsigned session=setup_session_number();
    if (!s_initialized || offset<0 || (offset>0 && (!s_scan_valid ||
        session!=scan_session || offset>=s_scan_count))) {
        cJSON_Delete(root);
        return NULL;
    }
    if (!offset) {
        scan_session=session;
        if (!scan_snapshot_refresh() || session!=setup_session_number()) {
            scan_cache_clear();
            cJSON_Delete(root);
            return NULL;
        }
    }

    lock();
    const size_t available = s_scan_count;
    const size_t start = (size_t)offset;
    size_t emitted = 0;
    if (start < available) {
        size_t end = available;
        if (end - start > WIFI_SCAN_PAGE_SIZE) {
            end = start + WIFI_SCAN_PAGE_SIZE;
        }
        for (size_t i = start; i < end; i++) {
            cJSON *item = cJSON_CreateObject();
            if (!item || !cJSON_AddStringToObject(item,"ssid",s_scan_entries[i].ssid) ||
                !cJSON_AddNumberToObject(item,"rssi",s_scan_entries[i].rssi) ||
                !cJSON_AddNumberToObject(item,"channel",s_scan_entries[i].channel) ||
                !cJSON_AddBoolToObject(item,"secure",s_scan_entries[i].secure) ||
                !cJSON_AddItemToArray(networks,item)) {
                cJSON_Delete(item);
                scan_cache_clear();
                unlock();
                cJSON_Delete(root);
                return NULL;
            }
            emitted++;
        }
    }
    const size_t next_offset = start + emitted;
    const bool more = (emitted > 0 && next_offset < available);
    if (!more) {
        /* Last page: the snapshot is not needed any more. */
        scan_cache_clear();
    }
    unlock();

    if (more && !cJSON_AddNumberToObject(root,"next",(double)next_offset)) {
        scan_cache_clear();
        cJSON_Delete(root);
        return NULL;
    }
    return root;
}
