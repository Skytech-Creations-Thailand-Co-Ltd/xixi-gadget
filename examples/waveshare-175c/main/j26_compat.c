#include "wifi_store.h"
#include "muse_state.h"
#include "muse_ble_audio.h"

// Vendor audio hooks only. The physical button owns every Hub turn.
bool muse_wifi_connected(void) { return setup_wifi_online(); }
void muse_state_set_mode(muse_mode_t mode) { (void)mode; }
void muse_state_set_caption(const char *fmt, ...) { (void)fmt; }
void muse_state_nudge(void) {}
void muse_ai_init(void) {}
void muse_ai_start(void) { muse_ble_audio_request_recording(false); }
void muse_ai_stop(void) {}
void muse_ai_abort(void) {}
