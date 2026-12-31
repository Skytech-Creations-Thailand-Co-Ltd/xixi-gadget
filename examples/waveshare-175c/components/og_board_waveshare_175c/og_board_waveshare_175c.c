#include "og_profile.h"

#include "bsp/esp-bsp.h"
#include "bsp/touch.h"
#include "driver/gpio.h"
#include "esp_heap_caps.h"
#include "esp_codec_dev.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "lvgl.h"
#include <string.h>

#define PANEL_WIDTH 466u
#define PANEL_HEIGHT 466u
#define AUDIO_RATE_HZ 16000u
#define AUDIO_FRAME_SAMPLES 320u
#define BUTTON_PTT_MASK (1u << 0)
#define BUTTON_POWER_MASK (1u << 1)

static const char *TAG = "og-board-175c";
static lv_obj_t *s_canvas;
static uint16_t *s_framebuffer;
static lv_indev_t *s_touch;
static esp_codec_dev_handle_t s_speaker;
static esp_codec_dev_handle_t s_microphone;
static bool s_audio_open;
static volatile int s_level = 80;
int xixi_speaker_level(void){return s_level;}
int xixi_speaker_set(uint8_t command);

// Optional board hook, independent of the version 1 profile ABI.
// Commands affect only the current session, never stored pairing data.
int og_board_speaker_volume(uint8_t command)
{
    return xixi_speaker_set(command);
}
int xixi_speaker_set(uint8_t command) {
    if(command>102) return -1;
    int level = command == 101 ? s_level + 10 : command == 102 ? s_level - 10 : command;
    if (level < 0) level = 0;
    if (level > 100) level = 100;
    if (!s_audio_open) {s_level=level; return level;}
    if (esp_codec_dev_set_out_vol(s_speaker, level) != ESP_CODEC_DEV_OK ||
        esp_codec_dev_set_out_mute(s_speaker, level == 0) != ESP_CODEC_DEV_OK) return -1;
    s_level = level;
    ESP_LOGI(TAG, "speaker volume=%d muted=%d", level, level == 0);
    return level;
}

static og_err_t init(void *driver_ctx) {
    (void)driver_ctx;
    lv_display_t *display = bsp_display_start();
    if (display == NULL) return OG_ERR_IO;
    s_touch = bsp_display_get_input_dev();
    if (s_touch == NULL) return OG_ERR_IO;

    s_framebuffer = heap_caps_calloc(PANEL_WIDTH * PANEL_HEIGHT,
                                     sizeof(uint16_t),
                                     MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (s_framebuffer == NULL) return OG_ERR_IO;
    if (bsp_display_lock(1000) != ESP_OK) return OG_ERR_IO;
    s_canvas = lv_canvas_create(lv_screen_active());
    lv_canvas_set_buffer(s_canvas, s_framebuffer, PANEL_WIDTH, PANEL_HEIGHT,
                         LV_COLOR_FORMAT_RGB565);
    lv_obj_set_pos(s_canvas, 0, 0);
    lv_canvas_fill_bg(s_canvas, lv_color_hex(0x050B18), LV_OPA_COVER);
    bsp_display_unlock();

    s_speaker = bsp_audio_codec_speaker_init();
    s_microphone = bsp_audio_codec_microphone_init();
    if (s_speaker == NULL || s_microphone == NULL) return OG_ERR_IO;

    const gpio_config_t button_cfg = {
        .pin_bit_mask = (1ULL << GPIO_NUM_0) | (1ULL << GPIO_NUM_3),
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_ENABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    if (gpio_config(&button_cfg) != ESP_OK) return OG_ERR_IO;
    ESP_LOGI(TAG, "Waveshare 1.75C display, touch, buttons, and audio ready");
    return OG_OK;
}

static void deinit(void *driver_ctx) {
    (void)driver_ctx;
    if (s_audio_open) {
        esp_codec_dev_close(s_microphone);
        esp_codec_dev_close(s_speaker);
        s_audio_open = false;
    }
}

static og_err_t read_touch(void *driver_ctx, og_touch_event_t *event,
                           uint32_t timeout_ms) {
    (void)driver_ctx;
    (void)timeout_ms;
    if (event == NULL || s_touch == NULL) return OG_ERR_INVALID_ARG;
    lv_point_t point = {0};
    if (bsp_display_lock(100) != ESP_OK) return OG_ERR_IO;
    lv_indev_get_point(s_touch, &point);
    event->pressed = lv_indev_get_state(s_touch) == LV_INDEV_STATE_PRESSED;
    bsp_display_unlock();
    event->x = (int16_t)point.x;
    event->y = (int16_t)point.y;
    event->timestamp_us = (uint64_t)esp_timer_get_time();
    return OG_OK;
}

static og_err_t read_buttons(void *driver_ctx, uint32_t *pressed_mask,
                             uint32_t timeout_ms) {
    (void)driver_ctx;
    (void)timeout_ms;
    if (pressed_mask == NULL) return OG_ERR_INVALID_ARG;
    uint32_t value = 0;
    /* 1.75C top PWR signal is inverted and high while held; BOOT is active low. */
    if (gpio_get_level(GPIO_NUM_3) == 1) value |= BUTTON_POWER_MASK;
    if (gpio_get_level(GPIO_NUM_0) == 0) value |= BUTTON_PTT_MASK;
    *pressed_mask = value;
    return OG_OK;
}

static og_err_t audio_start(void *driver_ctx,
                            const og_audio_format_t *format) {
    (void)driver_ctx;
    if (format == NULL || format->sample_rate_hz != AUDIO_RATE_HZ ||
        format->channels != 1 || format->bits_per_sample != 16 ||
        format->frame_duration_us != 20000) {
        return OG_ERR_UNSUPPORTED;
    }
    if (s_audio_open) return OG_OK;
    esp_codec_dev_sample_info_t sample = {
        .bits_per_sample = format->bits_per_sample,
        .channel = format->channels,
        .channel_mask = 1,
        .sample_rate = format->sample_rate_hz,
        .mclk_multiple = 0,
    };
    if (esp_codec_dev_open(s_microphone, &sample) != ESP_CODEC_DEV_OK) {
        return OG_ERR_IO;
    }
    if (esp_codec_dev_open(s_speaker, &sample) != ESP_CODEC_DEV_OK) {
        esp_codec_dev_close(s_microphone);
        return OG_ERR_IO;
    }
    // Opening the codec restores the zero-initialized input gain.
    if (esp_codec_dev_set_in_gain(s_microphone, 24.0f) != ESP_CODEC_DEV_OK) {
        ESP_LOGE(TAG, "microphone gain setup failed");
        esp_codec_dev_close(s_speaker);
        esp_codec_dev_close(s_microphone);
        return OG_ERR_IO;
    }
    // esp_codec_dev_open restores a zero-initialized volume (-50 dB).
    int volume = 0;
    bool muted = true;
    if (esp_codec_dev_set_out_vol(s_speaker, s_level) != ESP_CODEC_DEV_OK ||
        esp_codec_dev_set_out_mute(s_speaker, s_level==0) != ESP_CODEC_DEV_OK ||
        esp_codec_dev_get_out_vol(s_speaker, &volume) != ESP_CODEC_DEV_OK ||
        esp_codec_dev_get_out_mute(s_speaker, &muted) != ESP_CODEC_DEV_OK ||
        muted != (s_level==0) || volume != s_level) {
        ESP_LOGE(TAG, "speaker setup failed");
        esp_codec_dev_close(s_speaker);
        esp_codec_dev_close(s_microphone);
        return OG_ERR_IO;
    }
    ESP_LOGI(TAG, "speaker volume=%d muted=%d", volume, (int)muted);
    s_audio_open = true;
    return OG_OK;
}

static og_err_t audio_read(void *driver_ctx, int16_t *samples,
                           size_t sample_capacity, size_t *samples_read,
                           uint32_t timeout_ms) {
    (void)driver_ctx;
    (void)timeout_ms;
    if (samples == NULL || samples_read == NULL || !s_audio_open) {
        return OG_ERR_INVALID_ARG;
    }
    const size_t count = sample_capacity < AUDIO_FRAME_SAMPLES
                             ? sample_capacity
                             : AUDIO_FRAME_SAMPLES;
    const int result = esp_codec_dev_read(s_microphone, samples,
                                          (int)(count * sizeof(int16_t)));
    if (result != ESP_CODEC_DEV_OK) return OG_ERR_IO;
    *samples_read = count;
    return OG_OK;
}

static og_err_t audio_write(void *driver_ctx, const int16_t *samples,
                            size_t sample_count, uint32_t timeout_ms) {
    (void)driver_ctx;
    (void)timeout_ms;
    if (samples == NULL || !s_audio_open || sample_count > AUDIO_FRAME_SAMPLES) {
        return OG_ERR_INVALID_ARG;
    }
    return esp_codec_dev_write(s_speaker, (void *)samples,
                               (int)(sample_count * sizeof(int16_t))) ==
                   ESP_CODEC_DEV_OK
               ? OG_OK
               : OG_ERR_IO;
}

static void audio_stop(void *driver_ctx) {
    (void)driver_ctx;
    if (!s_audio_open) return;
    esp_codec_dev_close(s_microphone);
    esp_codec_dev_close(s_speaker);
    s_audio_open = false;
}

static og_err_t display_blit_rgb565(void *driver_ctx, uint16_t x, uint16_t y,
                                    uint16_t width, uint16_t height,
                                    const uint16_t *pixels,
                                    size_t pixel_count) {
    (void)driver_ctx;
    if (s_canvas == NULL || s_framebuffer == NULL || pixels == NULL || width == 0 || height == 0 ||
        pixel_count < (size_t)width * height ||
        (uint32_t)x + width > PANEL_WIDTH ||
        (uint32_t)y + height > PANEL_HEIGHT) {
        return OG_ERR_INVALID_ARG;
    }
    if (bsp_display_lock(100) != ESP_OK) return OG_ERR_IO;
    for (uint16_t row = 0; row < height; ++row) {
        memcpy(&s_framebuffer[(size_t)(y + row) * PANEL_WIDTH + x],
               &pixels[(size_t)row * width], (size_t)width * sizeof(uint16_t));
    }
    lv_obj_invalidate(s_canvas);
    bsp_display_unlock();
    return OG_OK;
}

static const og_driver_ops_t s_ops = {
    .init = init,
    .deinit = deinit,
    .read_touch = read_touch,
    .read_buttons = read_buttons,
    .audio_start = audio_start,
    .audio_read = audio_read,
    .audio_write = audio_write,
    .audio_stop = audio_stop,
    .display_blit_rgb565 = display_blit_rgb565,
};

static const og_device_profile_t s_profile = {
    .abi_version = OG_PROFILE_ABI_VERSION,
    .profile_id = "waveshare.esp32-s3-touch-amoled-1.75c",
    .capabilities = OG_AUDIO_INPUT | OG_AUDIO_OUTPUT | OG_DISPLAY | OG_TOUCH |
                    OG_BUTTONS | OG_WIFI | OG_BLE,
    .display_width = PANEL_WIDTH,
    .display_height = PANEL_HEIGHT,
    .audio_frame_max_samples = AUDIO_FRAME_SAMPLES,
    .ops = &s_ops,
    .driver_ctx = NULL,
};

const og_device_profile_t *og_board_profile(void) {
    return &s_profile;
}
