#include "bsp/esp-bsp.h"
#include "esp_lcd_panel_ops.h"
#include "esp_heap_caps.h"
#include "esp_log.h"

// The BSP defaults to two 50-line PSRAM buffers. On this S3 SPI may then
// allocate a 46,600-byte internal DMA staging block for every transfer.
// Keep a single 10-line draw buffer in internal RAM before starting radios.
lv_display_t *__real_esp_lv_adapter_register_display(const esp_lv_adapter_display_config_t *);
lv_display_t *__wrap_esp_lv_adapter_register_display(const esp_lv_adapter_display_config_t *cfg)
{
    if (!cfg) return NULL;
    esp_lv_adapter_display_config_t local=*cfg;
    local.profile.use_psram=false;
    local.profile.require_double_buffer=false;
    local.profile.buffer_height=10;
    ESP_LOGI("og-lcd","internal display buffer, 10 rows");
    return __real_esp_lv_adapter_register_display(&local);
}

esp_err_t __real_esp_lcd_panel_draw_bitmap(esp_lcd_panel_handle_t,int,int,int,int,const void *);
esp_err_t __wrap_esp_lcd_panel_draw_bitmap(esp_lcd_panel_handle_t panel,int x,int y,int x2,int y2,const void *data)
{
    static unsigned sent,failed;
    esp_err_t err=__real_esp_lcd_panel_draw_bitmap(panel,x,y,x2,y2,data);
    if (err==ESP_OK) ++sent; else ++failed;
    if ((sent+failed)%100==0 && sent+failed<=1200)
        ESP_LOGI("og-lcd","sent=%u failed=%u largest_dma=%u",sent,failed,
                 (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_DMA|MALLOC_CAP_INTERNAL));
    return err;
}
