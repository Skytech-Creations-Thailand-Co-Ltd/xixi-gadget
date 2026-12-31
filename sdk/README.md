# Open Gadget SDK

The core project is hardware independent. `components/og_profile` defines the
board ABI and `components/og_protocol` implements the portable v1 frame
header. Community boards provide a separate ESP-IDF component implementing a
profile; the core has no Hermes dependency.

## Build the generic core

```sh
idf.py -C sdk build
```

## Build the first reference board

The first board profile lives in `examples/waveshare-175c` and uses the
official Waveshare BSP through ESP Component Manager:

```sh
idf.py -C examples/waveshare-175c build
```

It targets the 32 MB flash / 8 MB PSRAM Waveshare ESP32-S3 Touch AMOLED 1.75C.
The board adapter initializes display, touch, buttons, and its built-in audio
codecs. The reference app includes Wi-Fi, BLE setup, authenticated WSS audio
and a [growing companion](assets/pets/README.md). See [initial provisioning](../AGENT-SETUP.md). SC-J26 is
experimental and excluded from the default build.

Custom hardware can add a component with its own profile ID and driver ops.
It does not need to modify the core ABI or use this example's BSP.
