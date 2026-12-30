# Linux and Windows voice setup

Follow steps 1 and 2 of the [Hub guide](README.md) first. Run the commands here from the plugin directory. The Hub launches one xixi-voice process per physical PTT turn. It receives the recording directly from the gadget. The computer microphone is unused.

## Select one agent

Choose a trusted, answer-only agent with no automatic approval of tools or side effects. The agent may use an external model. Check where it sends transcripts. Set the following variables in the shell that starts the Hub.

| Variable | Value |
| --- | --- |
| XIXI_AGENT | Absolute path to one executable. On Windows this must be an .exe. |
| XIXI_AGENT_MODE | Default **stdin** sends one UTF-8 question and newline on standard input. The process must exit after writing only its UTF-8 answer on standard output. **hermes** uses the Hermes one-shot CLI with a temporary query file and the clarify toolset. |

A desktop chat window or an interactive terminal is insufficient. Check the selected executable's interface before enabling it. Never put a shell command, arguments or credentials into XIXI_AGENT. Standard input mode expects the executable to enforce its own tool permissions.

## Linux

Install eSpeak NG, SoX and the [whisper.cpp](https://github.com/ggml-org/whisper.cpp) whisper-cli executable. Supply a compatible local model file. Use a multilingual model for languages other than English. The adapter never downloads a model. On Debian or Ubuntu the speech output packages are available via `sudo apt-get install espeak-ng sox`. Check the chosen voice with `espeak-ng --voices`.

Example for an existing Hermes installation and English output. Adjust the model and agent paths before running.

```sh
go build -trimpath -o "$HOME/bin/xixi-voice" ./cmd/xixi-voice
export XIXI_AGENT="$HOME/.local/bin/hermes"
export XIXI_AGENT_MODE=hermes
export XIXI_MODEL="$HOME/models/ggml-base.bin"
export XIXI_LANGUAGE=auto
export XIXI_VOICE=en
"$HOME/bin/xixi-voice" -check
```

XIXI_LANGUAGE selects the whisper.cpp input language. XIXI_VOICE selects the eSpeak NG output voice independently. SoX converts its audio to signed, little-endian mono PCM at 16 kHz. A model loads on each turn. Pick a model that fits the host's response budget.

## Windows

Use Windows PowerShell 5.1 with System.Speech and locally installed desktop speech components. Review the helper before running it. Respect the machine's script policy. A blocked script, missing dictation recognizer or unavailable voice needs attention before setup can finish.

```powershell
$dir = Join-Path $env:LOCALAPPDATA 'xixi'
go build -trimpath -o "$dir\xixi-voice.exe" ./cmd/xixi-voice
if ($LASTEXITCODE -ne 0) { throw 'Adapter build failed' }
Copy-Item -LiteralPath .\cmd\xixi-voice\speech.ps1 -Destination $dir
powershell.exe -NoProfile -NonInteractive -File "$dir\speech.ps1" -Action check
```

Choose a listed recognizer and compatible voice. The following example assumes an installed en-US recognizer and an existing answer-only agent that implements the stdin contract. Replace the example path with the real executable.

```powershell
$env:XIXI_CULTURE = 'en-US'
$env:XIXI_AGENT = 'C:\Tools\my-agent.exe'
$env:XIXI_AGENT_MODE = 'stdin'
& "$dir\xixi-voice.exe" -check
if ($LASTEXITCODE -ne 0) { throw 'Check the agent and speech components' }
```

Set XIXI_VOICE to an exact installed voice name to override automatic matching. A display language alone does not establish dictation support. The default voice must match the selected culture. Keep speech.ps1 alongside xixi-voice.exe.

## Verify the complete path

1. Return to [Hub step 4](README.md#4-provision-one-device-key-and-start-locally). Start it in this shell. Use a separate private device key per installation. Keep the management listener local.
2. Configure the gadget's reachable WSS URL and matching key. For an existing gadget, preserve Wi-Fi and pairing. Verify Ready and ask a short question twice using physical PTT. Check the spoken replies, including after an idle interval.
3. Before enabling startup, ensure the same user, environment, tool paths and speech components are available. The check command validates configuration paths. It cannot certify speech recognition, agent permissions or hardware playback.

The adapter uses a temporary directory per turn, removed on normal completion or handled failure. Keep the host's temporary storage private. A forced process termination can leave files behind. Input is limited to 30 seconds. Keep answers short. The adapter allows 55 seconds overall, including at most 38 seconds for the agent. See the [stage errors](README.md) for diagnosis. The macOS status and volume shortcuts are specific to that adapter.
