idf_component_register(SRCS "og_voice.c" INCLUDE_DIRS "include" REQUIRES og_protocol og_profile esp_websocket_client mbedtls esp_netif esp_timer lwip)
if(J26_COMPONENT)
    target_compile_definitions(${COMPONENT_LIB} PRIVATE OG_J26=1)
endif()
