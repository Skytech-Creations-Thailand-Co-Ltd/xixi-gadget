#include "mode_settings.h"
#include "nvs.h"

extern void setup_ble_mode_changed(unsigned flags);
static const char *keys[]={"meeting","translation"};

uint8_t og_board_mode_flags(void)
{
    nvs_handle_t h;
    uint8_t flags=0;
    if (nvs_open("xixi_modes",NVS_READONLY,&h)!=ESP_OK) return 0;
    for (unsigned i=0;i<2;i++) {
        uint8_t value=0;
        if (nvs_get_u8(h,keys[i],&value)==ESP_OK && value==1) flags|=1u<<i;
    }
    nvs_close(h);
    return flags;
}

bool og_board_mode_save(unsigned index, bool voice)
{
    nvs_handle_t h;
    if (index>=2 || nvs_open("xixi_modes",NVS_READWRITE,&h)!=ESP_OK) return false;
    bool ok=nvs_set_u8(h,keys[index],voice?1:0)==ESP_OK && nvs_commit(h)==ESP_OK;
    nvs_close(h);
    if (ok) setup_ble_mode_changed(og_board_mode_flags());
    return ok;
}
