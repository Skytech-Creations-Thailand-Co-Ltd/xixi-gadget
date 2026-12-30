# SC-J26 · under development

The supported build uses only physical Gadget PTT and onboard audio.
See the [independent ESP32 SDK](https://github.com/Skytech-Creations-Thailand-Co-Ltd/ows4gadget-esp32-sdk) for the discovery example and driver interface.

The following engineering notes require a separately supplied vendor driver.
They do not enable translation or headset PTT in the supported firmware.


The reference board uses the built-in microphone and speaker by default.
The optional development build expects a local ESP-IDF component named
`j26_vendor`, supplied separately. Keep vendor code and local provisioning
files outside Git. The component must expose the vendor BLE audio API,
dual-ear status, ADPCM decode and Opus encode. It needs the vendor audio
transport only. No cloud service, test audio or server configuration is
required.

Build from this directory with ESP-IDF 5.5.2 and a fresh configuration.

```sh
idf.py -B build-j26 -D SDKCONFIG="$PWD/build-j26-config" \
  -D SDKCONFIG_DEFAULTS="sdkconfig.defaults;sdkconfig.j26" \
  -D J26_COMPONENT="$J26_COMPONENT" -D IDF_TARGET=esp32s3 build
```

1. Double-press the lower button, open **Phone setup**, then use **Find it nearby** in TavinConnects.
2. Confirm the passkey and configure Wi-Fi. Check that the Hub is online.
3. Put both earbuds in discovery mode and tap search under **SC-J26 accessories**.
   Only matching left and right advertisements are listed together.
4. Choose **Pair** within 90 seconds of scanning. Both transport links must
   be ready before the headset becomes active. Refresh device information
   to see the available routes. Hold the physical gadget button to talk.
5. Choose built-in audio to switch back. Power cycling requires a new
   headset connection. Test both routes and recovery from a dropped link
   before relying on this development build.
