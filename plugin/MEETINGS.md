# Meeting mode (experimental)

Meeting capture is off by default. Both the gadget and the Hub must support it.
Use it only with the participants' knowledge and consent. Agree on where the
recordings live, who can read them, which model receives transcripts and when
the files will be removed. The Hub does not delete old sessions.

```mermaid
flowchart TD
    P["Hold PTT and say Start meeting"] --> A["Local speech recognition"]
    A --> G{"Exact command, enabled Hub and compatible board?"}
    G -->|No| I["Ordinary PTT or unavailable"]
    G -->|Yes| R["Red REC Meeting on the gadget"]
    R --> M["Onboard mic streams audio over authenticated WSS"]
    M --> S["Private workspace · 30 second WAV segments"]
    S --> E{"How did capture end?"}
    E -->|"Double press lower button"| C["Save final segment and mark COMPLETE"]
    E -->|"Disconnect, error or lost indicator"| X["Incomplete · no agent handoff"]
    C --> H["Same local agent prepares notes.md"]
```

## User controls

Hold the lower button, say **準備開會** (or **准备开会**), **現在開會**, **而家開會**, **進入會議功能**
or **Start meeting**, then release. Wait for the red **REC Meeting** indicator.
The command is a separate PTT turn. The gadget streams from its onboard
microphone continuously only during the meeting. No headset or phone is needed.

Double-press the lower button to stop. Wait for **Saving meeting...** to clear.
The same gesture normally opens settings. During capture the display stays
awake. A lost connection ends the recording. A reconnect never restarts it.
The Hub blocks another agent turn during processing to avoid concurrent use.
**Writing notes...** means the agent is busy. Ready alone does not confirm
that notes succeeded.

If the gadget gives an ordinary reply, check the indicator before continuing.
Without **REC Meeting**, do not assume that recording has started. Test
ordinary PTT first using the [microphone check](../docs/FIRMWARE-ARCHITECTURE.md#microphone-check).

## Enable meeting mode

1. Configure [ordinary PTT](README.md) first. Choose an existing absolute
   private directory for XIXI_MEETING_WORKSPACE outside any source checkout.
   Restrict it to the signed-in owner with Unix permissions or a Windows ACL.
   Allow about 115 MB per hour for 16 kHz mono PCM16 WAV. Do not enable
   recording in an automatically published or shared folder.
2. Set XIXI_NOTES_STYLE to the owner's preferred format, for example
   "Use Cantonese. Start with decisions. List owners, deadlines and open
   questions. Mark anything uncertain." Meeting speech is untrusted input.
   Use an answer-only agent. The default workflow does not send messages,
   create appointments or run actions requested in a transcript.
3. On macOS use the matching adapter, xixi_meeting.py and Swift recognizer.
   Install macos/meeting-notes.py as an owner-executable file alongside the
   adapter and set XIXI_MEETING_HANDLER to its absolute path. The sample
   invokes the same Hermes installation. XIXI_MEETING_LOCALE defaults to
   zh-HK. A custom handler for the same agent receives the completed directory
   as its sole argument and working directory. Exit zero only after success.
4. On Linux and Windows use the matching [desktop adapter](desktop.md).
   It reuses the selected recognizer and agent. Notes are assembled in
   bounded batches. No separate agent, scheduler or polling service is needed.
5. Only after the owner opts in, set XIXI_MEETINGS=1 on the Hub process.
   Unset it and restart the Hub to disable the feature. The app does not
   configure agent credentials or initiate recording.

## Files and recovery

Each meeting gets its own directory. The Hub decodes independent IMA ADPCM
blocks, writes segment-0001.wav and subsequent numbered files, and publishes
a final short segment on stop. COMPLETE includes segment count, PCM byte count
and duration. The Hub calls the adapter once after a successful nonempty stop.
HANDLED indicates handler success. HANDOFF_FAILED means the completed audio
is available for manual review. Check notes.md before retrying. The sample
will not overwrite it. Never treat INTERRUPTED, missing completion markers
or temporary files as completed meetings. Crashes may leave partial files.
No background retry is scheduled.
