#pragma once
#include "esp_err.h"
#include "og_profile.h"
esp_err_t og_voice_start(const og_device_profile_t *,const char *,const char *,void (*)(const char *),void (*)(uint8_t,uint16_t));
void og_voice_button(bool);

// The profile owns persistent settings. A mode remains local to one WSS session.
bool og_voice_mode_active(void);
bool og_voice_double_press(void);
void og_voice_request_meeting(void);
bool og_voice_confirming(void);
void og_voice_confirm(void);
