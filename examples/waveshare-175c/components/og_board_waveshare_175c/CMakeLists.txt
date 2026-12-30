idf_component_register(
    SRCS "og_board_waveshare_175c.c"
    REQUIRES og_profile esp32_s3_touch_amoled_1_75c esp_codec_dev esp_driver_gpio esp_lcd esp_timer lvgl
)
