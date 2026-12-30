# Fast replies for one local agent

Design proposal only. The current device voice adapter returns one complete PCM recording per PTT turn. The hub waits for that recording before sending PCMLEN, PCM and DONE. Changing the agent prompt alone cannot shorten that wait.

## Recommended first step

Keep one authenticated gadget, one agent endpoint and one active turn. The hub owns the turn ID, cancellation and audio playback order. The agent receives work on demand and never polls.

1. On PTT release the hub sends the captured speech to local ASR. Do not acknowledge empty or rejected input.
2. Route allowlisted read-only status queries to the existing local handler. Send general questions once to the configured passive agent. An internal worker may run a permitted slow lookup without opening another agent connection.
3. Start a short grace period after dispatch. If a final result arrives during that period, speak it directly. Otherwise play a short acknowledgement such as “收到，等我睇吓。” only when the request is accepted. Cache synthesized acknowledgements locally per voice and language. Suppress a queued acknowledgement if the result arrives before playback.
4. Serialize TTS. Deliver the final answer, an honest failure, or a timeout. Never infer completion from acceptance. Drop stale events by turn ID, cancel on disconnect and do not replay work automatically.
5. Preserve read-only permissions. Do not enable shell actions, account changes or device control through a voice prompt.

## Compatibility and verification

Negotiate segmented playback before sending multiple audio segments. Each segment needs its own PCM length for the screen countdown. Show working between segments and send one terminal DONE per turn. Keep the current single-recording behavior for legacy clients. Only release the single-turn lock on completion or cancellation. An independent durable job queue for work spanning multiple turns is a separate design decision.

Measure PTT release to ASR final, request acceptance, first audible sample and final playback end separately. Compare median and p95 for quick status, fast answers and delayed answers. Test cancellation before acknowledgement, result arriving during acknowledgement, timeouts, disconnect, duplicate completion and both speakers. Record timings without transcripts or audio.
