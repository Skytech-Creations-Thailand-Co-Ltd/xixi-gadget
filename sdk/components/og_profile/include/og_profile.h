#ifndef OG_PROFILE_H
#define OG_PROFILE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define OG_PROFILE_ABI_VERSION 1u
#define OG_PROFILE_ID_MAX 48u

typedef enum {
    OG_OK = 0,
    OG_ERR_INVALID_ARG = -1,
    OG_ERR_UNSUPPORTED = -2,
    OG_ERR_IO = -3,
} og_err_t;

typedef enum {
    OG_AUDIO_INPUT = 1u << 0,
    OG_AUDIO_OUTPUT = 1u << 1,
    OG_DISPLAY = 1u << 2,
    OG_TOUCH = 1u << 3,
    OG_BUTTONS = 1u << 4,
    OG_EXTERNAL_AUDIO = 1u << 5,
    OG_WIFI = 1u << 6,
    OG_BLE = 1u << 7,
} og_capability_t;

typedef struct {
    int16_t x;
    int16_t y;
    bool pressed;
    uint64_t timestamp_us;
} og_touch_event_t;

typedef struct {
    uint32_t sample_rate_hz;
    uint8_t channels;
    uint8_t bits_per_sample;
    uint32_t frame_duration_us;
} og_audio_format_t;

/* Drivers implement only the operations present in their capability mask. */
typedef struct {
    og_err_t (*init)(void *driver_ctx);
    void (*deinit)(void *driver_ctx);

    og_err_t (*read_touch)(void *driver_ctx, og_touch_event_t *event,
                             uint32_t timeout_ms);
    og_err_t (*read_buttons)(void *driver_ctx, uint32_t *pressed_mask,
                               uint32_t timeout_ms);

    og_err_t (*audio_start)(void *driver_ctx,
                              const og_audio_format_t *format);
    og_err_t (*audio_read)(void *driver_ctx, int16_t *samples,
                             size_t sample_capacity, size_t *samples_read,
                             uint32_t timeout_ms);
    og_err_t (*audio_write)(void *driver_ctx, const int16_t *samples,
                              size_t sample_count, uint32_t timeout_ms);
    void (*audio_stop)(void *driver_ctx);

    og_err_t (*display_blit_rgb565)(void *driver_ctx, uint16_t x,
                                      uint16_t y, uint16_t width,
                                      uint16_t height, const uint16_t *pixels,
                                      size_t pixel_count);
} og_driver_ops_t;

typedef struct {
    uint32_t abi_version;
    const char *profile_id; /* Stable, public identifier; no serial or secret. */
    uint32_t capabilities;
    uint16_t display_width;
    uint16_t display_height;
    uint16_t audio_frame_max_samples;
    const og_driver_ops_t *ops;
    void *driver_ctx;
} og_device_profile_t;

/* Validate a profile before any driver is initialized. */
og_err_t og_profile_validate(const og_device_profile_t *profile);

#ifdef __cplusplus
}
#endif

#endif /* OG_PROFILE_H */
