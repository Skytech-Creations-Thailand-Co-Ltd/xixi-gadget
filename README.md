# xixi-gadget

**Developer preview** · ESP32-S3 · macOS / Linux / Windows · Physical push-to-talk

**Hold the lower button to speak. Release it to hear one local agent answer.**

An open-source voice companion for people who want a physical push-to-talk button for an agent running on their own computer. **Star the project to support development; watch the repo for updates, and use Issues to shape the roadmap.**

## Download TavinConnects · 下載 App

Set up Wi-Fi, connect your Hub and customize your pet over Bluetooth. Tap a link or scan a QR code. The app is optional.

| [**iOS · Join TestFlight**](https://testflight.apple.com/join/44PnQeqK) | [**Android · Download APK**](https://github.com/Skytech-Creations-Thailand-Co-Ltd/xixi-gadget/releases/download/tavinconnects-android-1.0.2-71/TavinConnects-Android-1.0.2-71.apk) |
| :---: | :---: |
| [<img src="docs/assets/ios.png" width="148" alt="Scan to join the TavinConnects iOS beta">](https://testflight.apple.com/join/44PnQeqK) | [<img src="docs/assets/android.png" width="148" alt="Scan to download the TavinConnects Android APK">](https://github.com/Skytech-Creations-Thailand-Co-Ltd/xixi-gadget/releases/download/tavinconnects-android-1.0.2-71/TavinConnects-Android-1.0.2-71.apk) |

**[▶ Watch the walkthrough · 觀看功能介紹](https://skytech-creations-thailand-co-ltd.github.io/xixi-gadget/)** · [English (1:30)](https://skytech-creations-thailand-co-ltd.github.io/xixi-gadget/?lang=en) · [普通話・繁體字幕 (1:20)](https://skytech-creations-thailand-co-ltd.github.io/xixi-gadget/?lang=zh)

[![Watch xixi in English or Mandarin · 觀看英文或中文介紹](docs/assets/social-preview.png)](https://skytech-creations-thailand-co-ltd.github.io/xixi-gadget/)

The player opens in Mandarin for Chinese browser languages and English otherwise. You can switch languages at any time.

The simulated walkthrough covers phone setup, push-to-talk, the desktop Hub and pet growth. The map example uses a custom agent integration. Meeting mode is experimental and off by default.

[Instagram Reel](https://www.instagram.com/reel/Dhj6Xx8vENq/) · [Facebook video](https://facebook.com/reel/1498996534965572/)

xixi is a round ESP32-S3 voice companion for your own computer. The gadget handles the button, microphone, speaker and animated pet. The headless **Gadget Connections Hub** on your computer handles speech and calls your chosen agent. You can put the phone away after setup.

![Qi Bao Bao grows from left to right, runs and makes a rainbow](docs/qibao.png)

**Qi Bao Bao (奇宝宝)** hatches from an egg and grows through seven stages. Tap the screen or talk to your agent to care for it. Progress lives on the gadget. [Get the seven-sheet ZIP](sdk/assets/pets/QiBaoBao.zip) or [render your own](sdk/assets/pets/README.md).

## How a conversation works

```mermaid
flowchart TD
    subgraph Board["Waveshare ESP32-S3"]
        P["Hold physical PTT"] --> M["Onboard microphone"]
        S["Onboard speaker and progress bar"]
    end
    subgraph Host["Your computer · Gadget Connections Hub"]
        H["Authenticated device endpoint"] --> A["Speech to text"]
        A --> L["Hub invokes one local agent"]
        L --> T["Text to speech"]
    end
    M -->|"Wi-Fi · WSS audio"| H
    T -->|"WSS reply"| S
```

The Hub starts a turn on demand. There is no scheduled agent polling. The agent runs with the permissions and tools you choose. Check any external services it uses before sending sensitive material. The voice path requires no Skytech account or Skytech API.

## xixi-gadget + SC-J26 · 耳機模式預覽

At a shared desk, you may want to hear your assistant’s reply without playing it
through xixi’s speaker. The **SC-J26** open-ear earbuds from **Tavin Devices
(泰维德)** are designed to handle both sides of the conversation while you keep
using xixi’s physical button.

![SC-J26 and xixi-gadget integration preview. Hold xixi’s lower button to speak through the earbuds, release to send the question to the computer Hub, then hear the answer in the earbuds.](docs/assets/SC-J26.gif)

1. **Hold xixi’s lower button.** The SC-J26 microphone sends your voice to xixi over Bluetooth Low Energy.
2. **Release to send.** The microphone switches off. xixi sends the question over Wi-Fi to the Hub on your computer, which calls your configured agent.
3. **Listen through the earbuds.** xixi routes the spoken reply back to SC-J26. The microphone stays off until you press again.

> **Integration preview.** The current public build uses the onboard microphone and speaker. The headset workflow shown above requires compatible firmware and a separate SC-J26 driver.

[Explore the Skychers ESP32 SDK](https://github.com/Skychers/ows4gadget-esp32-sdk)
· [Ask Tavin Devices about SC-J26 pricing and availability](https://tavindevices.myshopify.com/pages/contact)

## Choose a host

| Host | Local speech | Setup |
| --- | --- | --- |
| macOS | Apple Speech and system voices | [macOS adapter](plugin/macos/README.md) |
| Linux | whisper.cpp, eSpeak NG and SoX | [Linux adapter](plugin/desktop.md#linux) |
| Windows | Native .NET Framework System.Speech with installed desktop language packs · [DSH setup](plugin/desktop.md#deepseek-harness-on-windows) | [Windows adapter](plugin/desktop.md#windows) |

Start with the [Hub installation guide](plugin/README.md). Each host uses the same firmware, WSS endpoint and one selected local agent. Check that your preferred spoken language is available on that host.

## Set up your board

The reference build targets the **Waveshare ESP32-S3-Touch-AMOLED-1.75C**, with a 1.75-inch round 466 × 466 touchscreen, 32 MB flash and 8 MB PSRAM. Use [ESP-IDF 5.5.2 and the board profile](sdk/README.md). Double-press the lower button to open settings.

| Front | Rear | Side controls and ports |
| --- | --- | --- |
| ![Waveshare ESP32-S3-Touch-AMOLED-1.75C showing the xixi speaking UI](docs/assets/vendor/waveshare/esp32-s3-touch-amoled-1.75c-xixi-ui.png) | ![Rear of the Waveshare ESP32-S3-Touch-AMOLED-1.75C](docs/assets/vendor/waveshare/esp32-s3-touch-amoled-1.75c-rear.jpg) | ![Side view showing controls and ports](docs/assets/vendor/waveshare/esp32-s3-touch-amoled-1.75c-side.jpg) |

The front view is an edited reference rendering based on [Waveshare’s official product photo](https://www.waveshare.com/esp32-s3-touch-amoled-1.75c.htm); its screen shows a representative xixi Speaking state based on the firmware UI. Rear and side views are unchanged Waveshare product photos. Vendor imagery remains Waveshare property and is not covered by this repository’s Apache-2.0 license; see [image attribution](docs/assets/vendor/waveshare/README.md).

```mermaid
flowchart TD
    A["Local agent installs the desktop Hub"] --> V["Verify WSS route and create a private device key"]
    V --> Q{"How do you want to configure xixi?"}
    Q -->|"New blank board"| U["Agent prepares Wi-Fi, Hub and pet images for USB"]
    Q -->|"Optional phone setup"| B["TavinConnects pairs over Bluetooth"]
    B --> C["Choose Wi-Fi, enter Hub URL and key, preview your companion"]
    U --> G["Gadget connects to Hub over Wi-Fi"]
    C --> G
    G --> P["Check Ready and test a spoken reply"]
```

- **With your own agent** — [Copy the setup request](AGENT-SETUP.md). A new board can be prepared over USB without a phone. Keep private files outside the checkout.
- **With TavinConnects** — Install the [desktop Hub](plugin/README.md) and flash the firmware and pet pack first. Use **Add device → Find it nearby**, verify the device suffix and pair. The app can scan for 2.4 GHz networks, add or forget saved networks (up to eight), set the Hub WSS URL and device key, and sync the current preview and upload a replacement ZIP on compatible versions. The agent is selected on the computer.
- **Beta access** — [Join the public iOS TestFlight group](https://testflight.apple.com/join/44PnQeqK). Build 71 includes updated expressions and agent prompt instructions for all seven stages.
- **Android** — [Download TavinConnects 1.0.2 (71) APK](https://github.com/Skytech-Creations-Thailand-Co-Ltd/xixi-gadget/releases/download/tavinconnects-android-1.0.2-71/TavinConnects-Android-1.0.2-71.apk). Package `com.skytech.skytech_setup`. SHA-256 `d86fa0d6206e206ed30bc10f2944429d98f1319d475797b0a90e5766a26155ce`. A physical Android handset smoke test is pending. USB setup works without the app.

## Firmware updates · planned

TavinConnects is optional for initial USB setup and everyday voice use.
It will be required for OTA updates. The phone sends the firmware itself
over Bluetooth Low Energy. The Hub stays out of the update path.

```mermaid
flowchart LR
    A["TavinConnects · select update"] -->|"Firmware over BLE"| B["xixi · verify image"]
    B -->|"Valid"| C["Restart and check new version"]
    B -->|"Invalid or interrupted"| D["Keep current firmware"]
    C -->|"Version and result over BLE"| A
```

The current Waveshare build has a single factory application partition
and no BLE firmware receiver. Existing boards need a migration plan before
their first OTA. Pet uploads are a separate operation.

## Release scope

| Feature | Status |
| --- | --- |
| Physical Gadget PTT | Current voice input. Uses the onboard microphone and speaker. |
| [Growing companion](sdk/assets/pets/README.md) | One pet with seven stages. The factory artwork includes 882 frames. A compatible app can replace its appearance without restarting growth. |
| [SC-J26 ESP32 SDK](https://github.com/Skychers/ows4gadget-esp32-sdk) | Under development in a separate repository. Earbud pairing, headset PTT and audio routing are outside this release. |
| [Meeting mode](plugin/MEETINGS.md) | Experimental and off by default. Tap the lower button twice, hold the third press for 3 seconds and check for red REC. Double-tap to stop. [Agent guide](plugin/AGENT-GUIDE.md) |
| Two-way translation | Deferred until the new headset controls and separate audio paths are available. No translation mode in this build. |

## Community

Read the [contributing guide](CONTRIBUTING.md), [code of conduct](CODE_OF_CONDUCT.md), [changelog](CHANGELOG.md) and [security policy](SECURITY.md). Open an [issue](https://github.com/Skytech-Creations-Thailand-Co-Ltd/xixi-gadget/issues) to report a problem or propose a change.

We opened xixi because the hardware, firmware and computer-side hub should be inspectable and adaptable by the people who use them. The reference build shows how a physical control, local voice services and an original pet interface can work together without a Skytech account or subscription backend. Skytech also builds hardware for other teams; see [tavindevices.com](https://tavindevices.com/) for our manufacturing work.

See [architecture](docs/FIRMWARE-ARCHITECTURE.md), [design decisions](docs/DECISIONS.md), [security](SECURITY.md) and [Apache-2.0 license](LICENSE).
