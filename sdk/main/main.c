#include "esp_log.h"
#include "og_profile.h"
#include "og_protocol.h"

static const char *TAG = "open-gadget";

/* A board package supplies this symbol. The core remains buildable by itself. */
extern const og_device_profile_t *og_board_profile(void) __attribute__((weak));

void app_main(void) {
    ESP_LOGI(TAG, "Open Gadget SDK core v%u", OG_PROTOCOL_VERSION);
    if (og_board_profile == NULL) {
        ESP_LOGW(TAG, "no board profile linked; add a board package to enable hardware");
        return;
    }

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
    ESP_LOGI(TAG, "board profile ready: %s (capabilities=0x%08lx)",
             profile->profile_id, (unsigned long)profile->capabilities);
}
