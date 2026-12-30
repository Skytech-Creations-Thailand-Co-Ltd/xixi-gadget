# Project instructions

- Build an open, hardware-adaptable ESP-IDF gadget SDK and cross-platform
  computer plugin. Keep the connected Waveshare board as a reference profile,
  not a limit on user-defined hardware. Use Hermes Gadget
  only as a UX/PTT reference; do not import its SDK, protocol, implementation,
  or unrelated features. Keep TavinConnects changes in its existing app repo.
- This personal-computer accessory is explicitly outside the Skytech
  subscription backend: no Skytech API, account, device key, `SPV1` blob, or
  Muse token. TavinConnects handles local BLE setup and pet management.
- For xixi, OTA always means TavinConnects transfers the firmware to the
  gadget over BLE. The phone must carry the image, not just trigger a Wi-Fi
  download. Keep the Hub and local agent out of the OTA transport path.
  USB provisioning and recovery are separate operations. Do not advertise
  OTA on a build that lacks support.
- The gadget connects to the user's plugin URL. The hub initiates and owns a
  connection to exactly one passive local agent endpoint, and brokers all
  gadget/agent messages. Agents never connect directly to the ESP32 or initiate
  hub sessions. Agent turns are PTT-triggered; do not use scheduled tasks,
  periodic polling, or background reads.
- Treat the computer plugin as a headless connections hub. Its loopback control
  API/CLI is the primary configuration surface; a graphical UI is optional.
  The hub initiates Agent work and keeps its control API loopback-only by
  default.
- Treat every commit as if it could be public immediately. Never add real
  credentials, Tailscale/Cloudflare auth material, OpenAI API keys, tunnel IDs,
  device secrets, personal endpoints, account identifiers, or customer data to
  source files, logs, examples, or test fixtures.
- Keep the first conversation path push-to-talk only.
- Support exactly one configured local agent connection at a time. Voice input
  must not automatically approve shell commands, file edits, or other side
  effects.
- Keep audio, display, touch, network, and SC-J26 dependencies minimal. Package
  pet sprites separately from firmware code and decode only the selected pet.
- Tailscale is user-configured per gadget. Authenticate every device
  independently, and minimize retained audio and transcript data.
- Firmware changes and flashing require a reviewable build and explicit task
  authorization.
- This repository is public. Keep private development history separate.
  Review secrets, licenses, dependencies, docs and setup before publishing.
- Before each release, scan the complete Git history for secrets and
  private data, not only the current working tree. Use obvious dummy values in
  examples, and keep local credentials in macOS Keychain or ignored local files.
- For host installation follow [plugin/README.md](plugin/README.md). Verify
  the adapter and permissions before starting a service. No personal host
  paths, credentials or tunnel configuration belong in this checkout.
