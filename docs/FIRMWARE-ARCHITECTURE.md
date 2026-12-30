# Firmware architecture

The [Waveshare example](../examples/waveshare-175c) binds the portable profile and voice components to the display, touch panel, buttons and onboard codecs. Start at main/main.c for initialization and the button loop.

- **Setup** — setup_ble.c and setup_command.c implement the phone path. The optional USB helper prepares fresh NVS partitions for a blank board. Neither path configures agent tools.
- **Network** — wifi_store.c maintains up to eight networks. When Wi-Fi is online and Hub settings are available, og_voice opens the device session.
- **Audio** — A physical hold starts capture. Releasing the button ends the turn. The Hub returns speech and the display tracks playback. The default build uses onboard audio.
- **Display** — ui.c manages status and touch. pet_view.h reads XPT2 offsets and decodes frames on demand. User uploads override gallery slots. Back up a working catalog before replacement and never overwrite user slots.
