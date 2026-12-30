# Firmware architecture

The [Waveshare example](../examples/waveshare-175c) binds the portable profile and voice components to the display, touch panel, buttons and onboard codecs. Start at main/main.c for initialization and the button loop.

- **Setup** — setup_ble.c and setup_command.c implement the phone path. The optional USB helper prepares fresh NVS partitions for a blank board. Neither path configures agent tools.
- **Network** — wifi_store.c maintains up to eight networks. When Wi-Fi is online and Hub settings are available, og_voice opens the device session.
- **Audio** — A physical hold starts capture. Releasing the button ends the turn. The Hub returns speech and the display tracks playback. The default build uses onboard audio.
- **Display** — ui.c manages status and touch. pet_view.h reads XPT2 offsets and decodes frames on demand. User uploads override gallery slots. Back up a working catalog before replacement and never overwrite user slots.

## Microphone check

The Waveshare profile sets the microphone gain to 24 dB after the codec opens.
In the buffered build, a separate task sends queued PTT audio in order so
network writes do not block microphone reads. A full queue cancels the turn.
The same sender supports [experimental meeting mode](../plugin/MEETINGS.md),
which is disabled by default.

Hold the lower button, wait for **Listening**, count aloud from one to five,
then release. Look for `ptt stats` on the serial console. Compare `elapsed`
and `pcm` in milliseconds. They should be close. For 16 kHz mono PCM16,
divide the Hub input byte count by 32 to get milliseconds. A large mismatch
indicates missing audio. Check `max_read` (milliseconds), `blocked` (queue
failure), `peak` (absolute sample level) and `clips` (full-scale samples).
These counters contain no audio or transcript.

## Activation settings

On the Waveshare display, double-tap the lower button and select **Modes**.
Meeting and Translation each have an independent voice switch. Both default
to buttons only. Translation saves the choice for future audio support.

The authenticated BLE setup service advertises `modes.get` and `modes.set`.
A compatible TavinConnects build reads them on connection and refresh.
For example, send `{"id":"m1","op":"modes.set","mode":"meeting","voice":true}`.
The result contains both booleans, `meeting` and `translation`. On a change
the gadget also notifies subscribed clients with `{"type":"mx","v":1}`.
The low two bits of `v` are meeting and translation, respectively.
The saved gadget values are authoritative. Re-read after reconnecting.
