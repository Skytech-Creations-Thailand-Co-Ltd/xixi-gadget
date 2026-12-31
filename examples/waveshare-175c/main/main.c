#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "esp_err.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "nvs.h"
#include "nvs_flash.h"

#include "og_profile.h"
#include "og_voice.h"
#include "setup_ble.h"
#include "ui.h"
#include "power_keys.h"
#include "wifi_store.h"


static const char *TAG = "open-gadget-175c";

/* Button masks as reported by the board driver read_buttons() operation. */
#define BUTTON_MASK_PTT (1u << 0)  /* physical talk button */
#define BUTTON_MASK_POWER (1u << 1) /* upper PWR key */

#define HUB_PARTITION "bootstrap"
#define HUB_NAMESPACE "hub"
#define HUB_URL_MAX 256
#define HUB_SECRET_MAX 136

extern const og_device_profile_t *og_board_profile(void);

static char s_hub_url[HUB_URL_MAX];
static char s_hub_secret[HUB_SECRET_MAX];
static bool s_hub_ready;
static bool s_voice_started;

/* Reads the hub URL and device secret from the protected "bootstrap"
 * partition, namespace "hub". Values are never logged. */
static bool hub_load_credentials(void) {
    esp_err_t err = nvs_flash_init_partition(HUB_PARTITION);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "bootstrap partition unavailable (%s)",
                 esp_err_to_name(err));
        return false;
    }

    nvs_handle_t handle;
    err = nvs_open_from_partition(HUB_PARTITION, HUB_NAMESPACE, NVS_READONLY,
                                  &handle);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "hub namespace unavailable (%s)", esp_err_to_name(err));
        return false;
    }

    bool ok = true;
    size_t url_len = sizeof(s_hub_url);
    size_t secret_len = sizeof(s_hub_secret);
    if (nvs_get_str(handle, "url", s_hub_url, &url_len) != ESP_OK) ok = false;
    if (nvs_get_str(handle, "secret", s_hub_secret, &secret_len) != ESP_OK) {
        ok = false;
    }
    nvs_close(handle);

    if (!ok) {
        s_hub_url[0] = '\0';
        s_hub_secret[0] = '\0';
        ESP_LOGW(TAG, "hub credentials incomplete");
        return false;
    }
    return true;
}

/* Voice session state reported by the og_voice component. */
#include <stdatomic.h>
static atomic_bool audio_busy;
// Capture and playback stacks live in PSRAM. Flash-backed animation frames
// must only be read on an internal stack. Copy transient volume strings too.
static portMUX_TYPE voice_mux = portMUX_INITIALIZER_UNLOCKED;
static char pending_state[64];
static bool voice_dirty;
static void render_voice(void) {
    char state[sizeof pending_state];
    portENTER_CRITICAL(&voice_mux);
    bool update=voice_dirty;
    if (update) {
        memcpy(state,pending_state,sizeof state);
        voice_dirty=false;
    }
    portEXIT_CRITICAL(&voice_mux);
    if (update) gadget_ui_connection(setup_wifi_online(),state);
}
bool xixi_audio_busy(void) { return atomic_load(&audio_busy) || og_voice_mode_active(); }
static void voice_state(const char *state) {
    atomic_store(&audio_busy,state && (!strcmp(state,"listening") || !strcmp(state,"thinking") ||
      !strcmp(state,"buffering") || !strcmp(state,"speaking") || !strcmp(state,"meeting")));
    portENTER_CRITICAL(&voice_mux);
    strlcpy(pending_state,state ? state : "",sizeof pending_state);
    voice_dirty=true;
    portEXIT_CRITICAL(&voice_mux);
}

/* Reply progress reported by the og_voice component. */
static void voice_progress(uint8_t percent, uint16_t seconds_left) {
    gadget_ui_set_reply_progress(percent, seconds_left, false);
}

const char *configured_hub_url(void) { return s_hub_url; }

bool configure_hub(const char *url, const char *enrollment_code)
{
    static const char kScheme[] = "wss://";
    nvs_handle_t h;
    esp_err_t err;
    const char *host, *slash, *p;
    size_t host_len, i, labels = 0, label_start = 0, ls;

    if (url == NULL || enrollment_code == NULL) {
        return false;
    }

    /* enrollment code: exactly 64 hex characters */
    if (strlen(url) >= HUB_URL_MAX || strlen(enrollment_code) != 64) {
        return false;
    }
    for (i = 0; i < 64; i++) {
        char c = enrollment_code[i];
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F'))) {
            return false;
        }
    }

    /* no whitespace / control bytes */
    for (p = url; *p != '\0'; p++) {
        unsigned char c = (unsigned char)*p;
        if (c <= 0x20 || c == 0x7f) {
            return false;
        }
    }

    /* scheme and exact path */
    if (strncmp(url, kScheme, sizeof(kScheme) - 1) != 0) {
        return false;
    }
    host = url + (sizeof(kScheme) - 1);
    slash = strchr(host, '/');
    if (slash == NULL || strcmp(slash, "/gadget") != 0) {
        return false;
    }
    host_len = (size_t)(slash - host);
    if (host_len == 0 || host_len > 253) {
        return false;
    }

    /* DNS labels */
    for (i = 0; i <= host_len; i++) {
        char c = (i < host_len) ? host[i] : '.';
        if (c == '.') {
            size_t len = i - label_start;
            if (len == 0 || len > 63) {              /* empty (trailing dot) or too long */
                return false;
            }
            if (host[label_start] == '-' || host[i - 1] == '-') {
                return false;
            }
            labels++;
            label_start = i + 1;
        } else if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                     (c >= '0' && c <= '9') || c == '-')) {
            return false;   /* also rejects '@', ':', '?', '#', '[', ']' */
        }
    }
    if (labels < 2) {
        return false;       /* require a dotted FQDN */
    }

    /* reject IPv4 literals: all-digit final label */
    ls = host_len;
    while (ls > 0 && host[ls - 1] != '.') {
        ls--;
    }
    for (i = ls; i < host_len; i++) {
        if (host[i] < '0' || host[i] > '9') {
            break;
        }
    }
    if (i == host_len) {
        return false;
    }

    /* persist */
    err = nvs_open_from_partition("bootstrap", "hub", NVS_READWRITE, &h);
    if (err != ESP_OK) {
        return false;       /* partition/namespace missing or unwritable */
    }
    err = nvs_set_str(h, "url", url);
    if (err == ESP_OK) {
        err = nvs_set_str(h, "secret", enrollment_code);
    }
    if (err == ESP_OK) {
        err = nvs_commit(h);
    }
    nvs_close(h);
    return err == ESP_OK;
}

void app_main(void) {
    const og_device_profile_t *profile = og_board_profile();
    const og_err_t result = og_profile_validate(profile);
    if (result != OG_OK) {
        ESP_LOGE(TAG, "board profile rejected (%d)", (int)result);
        return;
    }
    if (profile->ops->init(profile->driver_ctx) != OG_OK) {
        ESP_LOGE(TAG, "board driver initialization failed");
        return;
    }

    /* NVS must be up before the credential store is touched; never erase. */
    const esp_err_t nvs_err = nvs_flash_init();
    if (nvs_err != ESP_OK) {
        ESP_LOGE(TAG, "nvs_flash_init failed (%s)", esp_err_to_name(nvs_err));
    }

    gadget_ui_init();
    gadget_ui_connection(false, "offline");
    if (setup_wifi_init() != ESP_OK) {
        ESP_LOGE(TAG, "wifi setup failed");
    }

    s_hub_ready = hub_load_credentials();
    setup_ble_init(gadget_ui_code);

    power_keys_t keys = {0};
    bool confirm_key=false;
    unsigned hold_seconds=0;
    while (true) {
        render_voice();
        uint32_t pressed = 0;
        if (profile->ops->read_buttons(profile->driver_ctx, &pressed, 0) == OG_OK) {
            bool was_pressed=keys.pressed;
            int64_t now=esp_timer_get_time();
            unsigned edges = power_keys_step(&keys, pressed & BUTTON_MASK_POWER,
                                             pressed & BUTTON_MASK_PTT, now);
            if (!was_pressed && keys.pressed && og_voice_confirming()) confirm_key=true;
            if (confirm_key) {
                edges &= ~(KEY_SETTINGS | KEY_MEETING | KEY_PTT_DOWN | KEY_PTT_UP);
                keys.tap_until=keys.double_until=0;
                if (!keys.pressed) {
                    if (esp_timer_get_time()-keys.press_at < 800000 && !(pressed & BUTTON_MASK_POWER))
                        og_voice_confirm();
                    confirm_key=false;
                }
            }
            // During a meeting the second release stops capture immediately.
            if (keys.double_until && og_voice_double_press()) keys.double_until=0;
            unsigned left = confirm_key || og_voice_mode_active() ? 0 : meeting_countdown(&keys,now);
            if (left != hold_seconds) {
                ESP_LOGI(TAG,"meeting countdown=%u",left);
                gadget_ui_meeting_countdown(left);
                hold_seconds=left;
            }
            if ((edges & KEY_CARE) && !confirm_key && !og_voice_mode_active() && !og_voice_confirming()){
                extern void companion_key(void);
                companion_key();
            }
            if (edges & KEY_MEETING) {
                ESP_LOGI(TAG,"meeting hold_ms=%u",(unsigned)((now-keys.press_at)/1000));
                og_voice_request_meeting();
            }
            if ((edges & KEY_SETTINGS) && !og_voice_double_press()) gadget_ui_settings();
            if (edges & KEY_PTT_DOWN) {
                ESP_LOGI(TAG, "function down");
                og_voice_button(true);
            }
            if (edges & KEY_PTT_UP) {
                og_voice_button(false);
                ESP_LOGI(TAG, "function up");
            }
            if ((edges & (KEY_TOGGLE | KEY_SLEEP)) && !og_voice_mode_active())
                gadget_ui_power((edges & KEY_SLEEP) != 0);
        }

        if (!s_voice_started && s_hub_ready && setup_wifi_online()) {
            s_voice_started = true;
            const esp_err_t voice_err =
                og_voice_start(profile, s_hub_url, s_hub_secret, voice_state,
                               voice_progress);
            if (voice_err != ESP_OK) {
                ESP_LOGE(TAG, "og_voice_start failed (%s)",
                         esp_err_to_name(voice_err));
            }
        }

        vTaskDelay(pdMS_TO_TICKS(30));
    }
}
