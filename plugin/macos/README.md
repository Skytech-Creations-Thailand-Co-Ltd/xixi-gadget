# macOS voice adapter

This reference adapter runs once per completed push-to-talk turn. It expects
16 kHz mono signed 16-bit little-endian PCM on stdin and returns the same
format in 20 ms frames. It uses the installed Hong Kong Cantonese speech
model and the Sinji voice. Confirm the speech model and voice are present
on the target Mac.

From plugin/ check for a Swift toolchain with SpeechAnalyzer and SpeechTranscriber,
a working /usr/bin/python3, /usr/bin/say, /usr/bin/afconvert and the selected
Hermes installation. Check existing paths before installing. Use a private build
directory for the temporary executable. Run these steps as the user.

```sh
umask 077
mkdir -p "$HOME/bin"
work=$(mktemp -d)
xcrun swiftc -parse-as-library -O macos/SkyASR.swift -o "$work/xixi-asr"
(cd macos && python3 -B -m unittest test_imac_status test_volume test_meeting test_meeting_pipeline)
install -m 700 "$work/xixi-asr" "$HOME/bin/xixi-asr"
install -m 700 macos/sky-voice.py "$HOME/bin/xixi-voice"
install -m 600 macos/xixi_meeting.py "$HOME/bin/xixi_meeting.py"
install -m 600 macos/xixi_volume.py "$HOME/bin/xixi_volume.py"
install -m 600 macos/imac_status.py "$HOME/bin/imac_status.py"
```

Stop on error. The Swift helper exits with status 3 when the zh_HK speech
model is unavailable. Verify the selected voice with `/usr/bin/say -v '?'`.
Return to [the host guide](../README.md) for device mode and gateway checks.

Place the compiled SkyASR.swift executable at `~/bin/xixi-asr`. Install
`sky-voice.py` as `~/bin/xixi-voice` and keep `imac_status.py` and `xixi_volume.py` next to it.
Use this executable with the hub's `-voice-command` flag and provide a private
`-secret-file` outside this repository. The reference adapter expects Hermes
at `~/.local/bin/hermes`. Do not expose the control API outside loopback.

- Ask 「電腦運行咗幾耐」 for uptime, 「電腦仲有幾多硬碟空間」 for free space
  or 「電腦狀態」 for an overview including CPU, load and the hub connection.
  These readings are taken on demand and spoken locally. Connection status
  uses the default loopback control port 8787.
- Other speech goes to a fresh Hermes question in answer-only mode. Each
  turn is independent. The user's configured model provider may receive
  the transcript. Device control, arbitrary commands and file edits are
  unavailable. The adapter uses temporary files during a turn.
- Run `python3 -m unittest test_imac_status.py` on the Mac. For a hardware
  check, leave setup, hold the physical talk button, ask a short question
  and release. Verify listening, processing and audible playback.

The adapter processes the complete utterance after release. The hub sends
the total reply length before pacing the audio back to the gadget.
