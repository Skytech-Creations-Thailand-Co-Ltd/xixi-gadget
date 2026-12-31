# Gadget Connections Hub · installation guide for local agents

Read the [feature and response guide](AGENT-GUIDE.md) before answering
device questions. Configure custom agents to use it for spoken support.

Give your local agent this request:

> Install the headless Gadget Connections Hub from the xixi-gadget repository on this computer. Follow plugin/README.md, preserve existing devices and use only my selected local agent. First provide the verified WSS URL and a private local copy action for the device key. After I transfer them, verify a real push-to-talk exchange. Report any missing adapter or permission. Keep credentials out of chat and ask before exposing a public endpoint.

The hub runs on the owner's computer. One gadget sends audio after a physical PTT press. The hub invokes one local voice adapter for ASR, one selected agent and TTS. TavinConnects handles gadget setup over Bluetooth. No Skytech account or cloud API is involved in this path.

**Developer preview.** Choose the [macOS adapter](macos/README.md) or the [Linux and Windows adapter](desktop.md). Speech models, language packs and the user's agent are installed separately. Verify a physical PTT exchange before reporting voice readiness.

For the opt-in recording workflow see [Meeting mode](MEETINGS.md). Keep recording disabled during ordinary setup.
When a user says “I have a meeting later”, explain the two taps and three-second
third press. When they explicitly request recording now, check the
[per-turn capability flags and commands](AGENT-GUIDE.md#agent-commands-for-the-current-ptt-turn).
A voice proposal always requires a physical tap before recording.

## 1. Inspect the host before making changes

- Identify OS, CPU, user, the selected agent and available local speech engines. Check for an existing hub, startup entry, adapter, device key and occupied TCP ports 8787 and 8790. Reuse a working installation. Back up changed settings privately. Avoid parallel instances.
- Work as the signed-in user. Use an approved checkout and record its commit. For a new checkout use the following commands with the owner's existing GitHub access. If access fails, report it without requesting a password or token in chat.

```sh
git clone https://github.com/Skytech-Creations-Thailand-Co-Ltd/xixi-gadget.git
cd xixi-gadget/plugin
git rev-parse HEAD
go version
go mod verify
go test ./...
```

Use Go 1.26 or a compatible newer toolchain. Inspect the selected revision and module changes before execution. Run subsequent commands from plugin/. Stop on any failed step. Keep binaries and configuration outside the checkout.

## 2. Build for the current computer

macOS or Linux, in a POSIX shell:

```sh
umask 077
mkdir -p "$HOME/bin" "$HOME/.config/xixi"
go build -trimpath -o "$HOME/bin/og-hub" ./cmd/og-hub
"$HOME/bin/og-hub" -help
```

Windows, in PowerShell:

```powershell
$dir = Join-Path $env:LOCALAPPDATA 'xixi'
New-Item -ItemType Directory -Force -Path $dir | Out-Null
go build -trimpath -o "$dir\og-hub.exe" ./cmd/og-hub
if ($LASTEXITCODE -ne 0) { throw 'Hub build failed' }
& "$dir\og-hub.exe" -help
```

## 3. Select exactly one voice adapter

- **macOS reference** – follow [macOS voice setup](macos/README.md). Check the installed Hong Kong Cantonese model, Sinji voice, Hermes executable and its configured provider. A local agent can still use a remote model. Explain where transcripts go before testing private speech.
- **Linux or Windows** — [Build and configure xixi-voice](desktop.md) in the same shell before continuing to step 4. Select one answer-only agent executable. Preserve the environment when starting the Hub.
- The adapter contract is mono signed PCM16 little-endian at 16 kHz in both directions. Emit only raw PCM to stdout, padded to 640-byte frames. No WAV header, prompts or debug output. Complete output within 60 seconds, maximum 1,920,000 bytes. Exit nonzero on failure. Keep the session PTT-only. Do not schedule agent polling, run commands from transcripts or grant file access.
- Prefer a direct answer for simple requests. The current adapter produces one complete reply. [Fast acknowledgement and background work](../docs/FAST-REPLY.md) is a proposal.

On Windows, [run the local voice loopback and the separate agent probe](desktop.md#diagnose-silent-replies) before provisioning. A Ready indicator alone does not verify the speech pipeline.

## 4. Provision one device key and start locally

Use a private, owner-readable file containing 32 random bytes encoded as 64 hexadecimal characters. Reuse the existing matching file. The reference firmware stores this credential until replaced. It is sensitive even when the UI calls it an enrollment code. Never place it in a URL, command argument, commit, log, screenshot or agent response. Generate only for a new unprovisioned device.

macOS or Linux with Python 3:

```sh
umask 077
key="$HOME/.config/xixi/device.hex"
if [ ! -e "$key" ]; then
  python3 -c 'import secrets,sys; open(sys.argv[1],"x").write(secrets.token_hex(32))' "$key"
fi
chmod 600 "$key"
"$HOME/bin/og-hub" -listen 127.0.0.1:8787 -device-listen 127.0.0.1:8790 \
  -secret-file "$key" -voice-command "$HOME/bin/xixi-voice"
```

Windows PowerShell, after confirming the directory ACL restricts access to the owner and trusted system principals:

```powershell
$key = Join-Path $dir 'device.hex'
if (-not (Test-Path -LiteralPath $key)) {
  $bytes = New-Object byte[] 32
  $rng = [Security.Cryptography.RandomNumberGenerator]::Create()
  try { $rng.GetBytes($bytes) } finally { $rng.Dispose() }
  $hex = [BitConverter]::ToString($bytes).Replace('-', '').ToLowerInvariant()
  $stream = [IO.File]::Open($key, [IO.FileMode]::CreateNew)
  try { $stream.Write([Text.Encoding]::ASCII.GetBytes($hex), 0, 64) } finally { $stream.Dispose() }
  Remove-Variable hex, bytes
}
& "$dir\og-hub.exe" -listen 127.0.0.1:8787 -device-listen 127.0.0.1:8790 -secret-file $key -voice-command "$dir\xixi-voice.exe"
```

Substitute the actual adapter path. Test in the foreground first. In a second terminal request GET /healthz (204) and GET /v1/status on http://127.0.0.1:8787. Use curl with --noproxy 127.0.0.1 or PowerShell Invoke-RestMethod. Expect mode single-voice-adapter and device_connected false until authentication.

## 5. Configure the reachable gadget URL

1. Keep both listeners on loopback. **Never expose port 8787**, the agent, or any management endpoint. Confirm the process listening on 8790 is the authenticated voice hub before routing it.
2. Check existing Tailscale status and routes locally. Keep hostnames and account details private. A gadget outside the tailnet needs a reachable gateway. Obtain the owner's approval before enabling public access, changing DNS or opening firewall rules. For Tailscale Funnel or an approved Cloudflare tunnel, route only the WebSocket path /gadget over TLS on port 443 to the local device listener at 127.0.0.1:8790. Preserve the path. Leave unrelated routes intact.
3. Verify TLS, routing and refusal of unauthenticated sessions. Confirm /v1/status and /v1/agent are inaccessible through the gateway. A tunnel hostname alone proves none of these. The reference URL is **wss://hub.example.org/gadget** with the actual DNS name substituted. Use fewer than 256 ASCII characters, no explicit port, IP literal, query, credentials or fragment.
4. **Hand off before waiting for PTT.** Give the owner two separate copy actions on their computer. **WSS URL** copies the verified URL. **Device key** copies only the existing 64 hex characters from the private file. If buttons are unavailable, provide a command the owner runs locally using the actual quoted file path. For example, use `tr -d '\r\n' < "$key" | pbcopy` on macOS, `tr -d '\r\n' < "$key" | wl-copy` on Wayland, or `(Get-Content -LiteralPath $key -Raw).Trim() | Set-Clipboard` on Windows. Never echo or embed the secret. Leave clipboard access to the owner. Mark device and PTT checks pending until the owner is ready.
5. In TavinConnects use Add device → Find it nearby for initial pairing. Select xixi-XXXXXX and verify the suffix on the display. For a saved device open its card under Devices Overview. Set Wi-Fi, select built-in audio or pair SC-J26, and enter the verified Hub URL. Let the owner transfer the key privately from its local file to the device key field over the authenticated setup flow. Send both fields to the gadget and restart it to load the settings. A save acknowledgement only confirms storage. The app never selects the local agent.

## 6. Verify, persist and report

- After handoff, confirm device_connected becomes true. Hold the lower PTT button, ask a harmless question, release and verify one audible answer. On the reference Mac also test a read-only status question. Confirm reconnection after a hub restart. Never unpair a working device for a test.
- Once foreground checks pass, use a per-user launchd LaunchAgent on macOS, a systemd user service on Linux or a Windows at-logon task to start the hub once at login. Use absolute paths and the same arguments. Reuse existing service names. Avoid shell prompts and timed polling. Verify one process, the same health result and a successful PTT turn. A sleeping computer cannot answer.
- Report OS, revision, installation paths, startup method, selected adapter, health, gateway checks, device connection and PTT outcome separately. Mark every skipped check as unverified. Redact secrets and personal network details.
- To upgrade, stop the owned service, retain the previous binary and configuration, then rebuild and repeat the checks. Restore them if verification fails. To uninstall, stop and unregister only this hub, remove its dedicated route and binaries, and keep keys and settings unless the owner requests deletion.

## Optional development mode

Starting og-hub without either device flag selects the separate [HTTP agent interface](../docs/AGENT-CONNECTOR.md). It cannot handle gadget audio. The example agent uses port 8790, so keep all tunnels off and stop voice mode before using it. Never use this example as a production agent.

## 7. PTT diagnostics

After a successful capture the Hub resets the 31-second capture deadline. The next turn can start on the same idle WebSocket. If a turn fails, check the displayed stage and the adapter's exit status. The optional macOS stage log in `~/.config/xixi/ptt-stages.log` uses a private directory when present. It records timing, stage, byte count and exception class only. A stage entry marks the start of work. Only a failure entry indicates an error.

| Exit | TURN_END flags | Meaning |
|---|---|---|
| 41 | 0x0101 | ASR failed |
| 42 | 0x0201 | Turn timeout, also used by the Hub on its response deadline |
| 43 | 0x0301 | Local agent failed |
| 44 | 0x0401 | Speech synthesis or conversion failed |
| 45 | 0x0501 | Recording invalid or cancelled |
| 46 | 0x0601 | Agent timed out |
| 47 | 0x0701 | No speech detected |

Other failures retain flag 1. Older firmware can ignore the high byte. The device also checks its local microphone and speaker. Playback progress measures PCM writes. Confirm audible output with the listener.

## 8. Buffered playback and local speaker control

A device can opt into unpaced audio frames with HELLO flag 0x02 if it buffers audio and applies backpressure. With flags 0x02 and 0x08, READY echoes 0x08 to accept groups of one to six 640-byte PCM frames per WebSocket message in either direction. The last group may be shorter. Without that acknowledgement the board sends one frame per message. Legacy clients still receive one 640-byte frame every 20 ms. HELLO flag 0x04 advertises built-in speaker control. The Hub then sets `XIXI_GADGET_VOLUME=1` for that adapter process.

The macOS adapter checks complete volume requests immediately after ASR. Say “大聲啲”, “細聲啲”, “音量八十” or “volume 75”. The board changes its own speaker and displays the new level. It never changes host volume. The reference board starts at 80 on reboot. Relative requests change the current level by 10, clamped to 0–100.

For this optional control only, the adapter exits 48 with exactly four ASCII bytes `XIV1` and one byte in 0–102. The Hub validates both and sends a terminal frame of kind 26 with that one byte. Values 0–100 set a level, 101 steps up and 102 steps down. There is no PCM reply or TURN_END for that command. Other utterances retain the standard voice flow.

For boards with reply storage, HELLO flag 0x10 together with 0x02 and 0x08 opts into IMA ADPCM playback. The response length frame still gives the original PCM byte count. Flag 0x10 on that frame signals a raw IMA stream with predictor and index reset to zero, low nibble first. Collect exactly ceil(PCM bytes / 4) bytes across output frames and verify the end marker before decoding locally. The reference firmware reserves 480,000 bytes in external RAM for up to 60 seconds. It shows Loading reply while receiving audio and starts the playback timer only when the complete reply is available. This adds waiting time on slower networks.
