set(headset_src "j26_scan.c")
if(J26_COMPONENT)
    set(headset_src "j26_tws.c" "j26_link.c" "j26_router.c" "j26_compat.c")
    set(headset_dep j26_vendor)
endif()
idf_component_register(
    WHOLE_ARCHIVE
    SRCS "main.c" "mode_settings.c" "lcd_buffers.c" "ui.c" "setup_command.c" "setup_ble.c" "wifi_store.c" ${headset_src}
    INCLUDE_DIRS "."
    REQUIRES ${headset_dep} og_profile og_protocol og_board_waveshare_175c esp_system mbedtls lvgl og_voice bt nvs_flash esp_wifi esp_netif esp_event json esp_timer esp_app_format
)
if(J26_COMPONENT)
    target_link_libraries(${COMPONENT_LIB} PUBLIC idf::j26_vendor)
    target_compile_definitions(${COMPONENT_LIB} PRIVATE OG_J26=1)
endif()
target_link_options(${COMPONENT_LIB} INTERFACE "-Wl,--wrap=esp_lv_adapter_register_display" "-Wl,--wrap=esp_lcd_panel_draw_bitmap")
