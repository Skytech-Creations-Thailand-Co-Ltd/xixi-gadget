#ifndef OG_WAVESHARE_UI_H
#define OG_WAVESHARE_UI_H

#include <stdbool.h>
#include <stdint.h>

void gadget_ui_power(bool sleep);
void gadget_ui_init(void);
void gadget_ui_settings(void);
void gadget_ui_meeting_countdown(unsigned seconds);
void gadget_ui_connection(bool wifi, const char *state);
void gadget_ui_code(int code);
void gadget_ui_set_reply_progress(uint8_t percent, uint16_t seconds_left,
                                  bool estimated);

#endif
