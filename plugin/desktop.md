# Linux and Windows voice setup

Follow steps 1 and 2 of the [Hub guide](README.md) first. Run the commands here from the plugin directory. The Hub launches one xixi-voice process per physical PTT turn. It receives the recording directly from the gadget. The computer microphone is unused.

## Select one agent

Choose a trusted, answer-only agent with no automatic approval of tools or side effects. The agent may use an external model. Check where it sends transcripts. Set the following variables in the shell that starts the Hub.

| Variable | Value |
| --- | --- |
| XIXI_AGENT | Absolute path to one executable. On Windows this must be an .exe. |
| XIXI_AGENT_MODE | Default **stdin** sends one UTF-8 question and newline on standard input. Windows **dsh** mode is described below. In stdin mode the process must exit after writing only its UTF-8 answer on standard output. **hermes** uses the Hermes one-shot CLI with a temporary query file and the clarify toolset. |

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

Run from the plugin directory on 64-bit Windows under the same account that will run the Hub. Build the included .NET Framework 4.x helper and the Go adapter together. The helper uses the installed Windows desktop dictation and voice components. No change to PowerShell execution policy is needed. Stop any old adapter before replacing its files. Preserve the existing device key and URL.

```powershell
$dir = Join-Path $env:LOCALAPPDATA 'xixi'
New-Item -ItemType Directory -Force -Path $dir | Out-Null
& .\windows\build-speech.cmd "$dir\xixi-speech.exe"
if ($LASTEXITCODE -ne 0) { throw 'Speech build failed' }
go build -trimpath -o "$dir\xixi-voice.exe" ./cmd/xixi-voice
if ($LASTEXITCODE -ne 0) { throw 'Adapter build failed' }
& "$dir\xixi-speech.exe" list
```

Choose an installed ASR culture with a matching TTS voice. The Windows display language alone is insufficient. Set `XIXI_VOICE` only to override automatic selection with an exact installed voice name. For an existing answer-only stdin executable, replace the example path below. For DSH use the next section instead.

```powershell
$env:XIXI_CULTURE = 'en-US'
$env:XIXI_AGENT = 'C:\Tools\my-agent.exe'
$env:XIXI_AGENT_MODE = 'stdin'
```

### DeepSeek Harness on Windows

Optional PTT-only support for the stock npm CLI `@deepseek-ai/dsh` version `0.1.1-rc.2`. A desktop window or the npm command shim cannot answer the stdin contract. The adapter invokes Node with the CLI entry point, a headless profile and one positional question. The [embedded overlay](cmd/xixi-voice/voice-only.yml) disables stock action tools and session titles. Other versions require review of their plugin IDs. Only use a dedicated, unmodified headless profile with no additional tools or MCP plugins. The overlay is not an OS sandbox.

**Privacy.** The CLI receives the transcript in a process argument, persists sessions and can send text to its configured model provider. Avoid confidential speech. Use the Hub account's own authenticated CLI. Do not put a provider key in the gadget, repository or setup prompt.

```powershell
$env:XIXI_CULTURE = 'zh-CN' # choose a culture listed above
$env:XIXI_AGENT_MODE = 'dsh'
$env:XIXI_AGENT = (Get-Command node.exe -ErrorAction Stop).Source
$env:XIXI_DSH_CLI = Join-Path (npm.cmd root -g) '@deepseek-ai\dsh\lib\bin.js'
& $env:XIXI_AGENT $env:XIXI_DSH_CLI --version
```

### Diagnose silent replies

Run these checks in the **same shell** that will start the Hub. The first test uses synthetic speech only. The second sends a fixed test question to your agent and may use provider quota. Neither uses a microphone or changes pairing.

```powershell
& "$dir\xixi-voice.exe" -check
if ($LASTEXITCODE -ne 0) { throw "Speech or setup failed ($LASTEXITCODE)" }
& "$dir\xixi-voice.exe" -check-agent
if ($LASTEXITCODE -ne 0) { throw "Agent failed ($LASTEXITCODE)" }
```

| Result | What to check |
| --- | --- |
| 1 | Verify executable paths, CLI version, helper, installed recognizer and voice. |
| 41 or 47 | Recognition failed or produced no text. Match ASR and voice languages. For other languages set `XIXI_TEST_PHRASE` to a short local test sentence. |
| 43 | Check headless authentication under the Hub account, correct mode, and nonempty UTF-8 stdout. A desktop login may use different credentials. |
| 44 | Confirm the selected voice can synthesize 16 kHz mono PCM. |
| 45 or 46 | Check temporary directory access, input format or agent timeout. |

A successful loopback checks for nonempty speech, not word accuracy. After both checks pass, start the Hub using [step 4](README.md#4-provision-one-device-key-and-start-locally). Preserve the environment for future logins. Never start a second listener on the same ports.

## Verify the complete path

1. Return to [Hub step 4](README.md#4-provision-one-device-key-and-start-locally). Start it in this shell. Use a separate private device key per installation. Keep the management listener local.
2. Configure the gadget's reachable WSS URL and matching key. For an existing gadget, preserve Wi-Fi and pairing. Verify Ready and ask a short question twice using physical PTT. Check the spoken replies, including after an idle interval.
3. Before enabling startup, ensure the same user, environment, tool paths and speech components are available. The check command validates configuration paths. It cannot certify speech recognition, agent permissions or hardware playback.

The adapter uses a temporary directory per turn, removed on normal completion or handled failure. Keep the host's temporary storage private. A forced process termination can leave files behind. Input is limited to 30 seconds. Keep answers short. The adapter allows 55 seconds overall, including at most 38 seconds for the agent. See the [stage errors](README.md) for diagnosis. The macOS status and volume shortcuts are specific to that adapter.
