#pragma once
#include "esp_err.h"
#include "og_profile.h"
esp_err_t og_voice_start(const og_device_profile_t *,const char *,const char *,void (*)(const char *),void (*)(uint8_t,uint16_t));
void og_voice_button(bool);
