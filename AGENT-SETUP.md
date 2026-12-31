# Set up xixi with your own agent

Copy this request to the agent on your macOS, Linux or Windows computer.

> Use https://github.com/Skytech-Creations-Thailand-Co-Ltd/xixi-gadget and follow AGENT-SETUP.md, plugin/README.md and plugin/AGENT-GUIDE.md. Use the feature guide when answering gadget questions. Check for an existing installation. Configure the headless Hub, one local agent, local ASR and TTS for this operating system, and verify the Tailscale route. Ask before opening a public gateway. Keep keys and Wi-Fi credentials in private local files and out of chat. Prepare the Waveshare firmware, my chosen pet and connection settings. Identify the board and ask before writing flash. Preserve an existing board's pairing and settings. Leave experimental [meeting mode](plugin/MEETINGS.md) disabled unless I explicitly request it. Verify a physical PTT turn and report any untested steps.

## Desktop Hub

Follow the [Hub guide](plugin/README.md) through endpoint verification. Use a reachable TLS hostname. Tailscale Serve requires a working route into the tailnet. For a gadget on ordinary Wi-Fi, a user-approved Funnel can expose the authenticated device listener. Keep the control listener on loopback. For USB provisioning use the same local key file as the Hub. For phone setup use the guide's private copy actions.

## New blank board only (macOS or Linux provisioning host)

The USB helper uses POSIX file permissions. A Windows Hub can use TavinConnects for an already flashed board or a separate macOS or Linux machine for initial USB provisioning.

Check the board profile, flash size and partition table first. Never write these two NVS images to an existing installation. They replace Wi-Fi, pairing and Hub storage. For an existing board use its settings and TavinConnects instead.

1. Activate ESP-IDF 5.5.2 and install Pillow and NumPy in the Python environment. Set PRIVATE to a new owner-only directory outside any checkout. Use a private editor to create settings.json there with mode 0600. Supply four string fields.

| Field | Value |
| --- | --- |
| ssid | 2.4 GHz SSID, 1–32 UTF-8 bytes |
| password | Wi-Fi passphrase, 8–63 bytes |
| url | Verified wss://hub.example.org/gadget with your own DNS name |
| key_file | Absolute path to the Hub's owner-only 64-character lowercase hex key file |

2. From the repository root, render the factory image in the new private output directory. Use an absolute path for PRIVATE. Generating artwork takes a few minutes. The phone ZIP cannot be written directly to flash.

```sh
umask 077
: "${PRIVATE:?Choose a private directory first}"
python3 tools/prepare_device.py "$PRIVATE/settings.json" "$PRIVATE/images"
renderer="$PWD/sdk/assets/pets/qibao.py"
(cd "$PRIVATE/images" && python3 "$renderer") || exit 1
idf.py -C examples/waveshare-175c -D IDF_TARGET=esp32s3 build
```

3. These commands only generate files. Treat NVS images as plaintext secrets. Confirm the serial port and owner approval before flashing. Use the board build's generated flash arguments for bootloader, partition table and application. For this blank 32 MB layout add nvs.bin at 0x9000, bootstrap.bin at 0x410000 and pets.bin at 0x500000 in the same write. For phone setup omit both NVS images so the initial QR opens.
4. Verify Ready, hold the lower button, ask a short question and release. Check both the reply and speaker. The USB setup flag skips initial pairing without creating a phone bond. Double-press the button to reach phone setup later. Keep secrets out of reports, screenshots and source control.
