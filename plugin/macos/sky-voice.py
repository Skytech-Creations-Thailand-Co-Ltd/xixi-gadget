#!/usr/bin/python3
"""Single PTT request. Raw mono PCM16 at 16 kHz in and out."""
import os
import xixi_meeting
from imac_status import answer as local_status
from xixi_volume import volume_request
import subprocess
import sys
import tempfile
import wave
import time
from pathlib import Path

home = Path.home()

def run(args, data=None, timeout=20):
    return subprocess.run(args, input=data or b"", stdout=subprocess.PIPE,
                          stderr=subprocess.DEVNULL, check=True, timeout=timeout).stdout

# Log only fixed stage names, timing and byte counts. No audio or text.
stage = 45
started = time.monotonic()

def mark(code, label, count=0):
    global stage
    stage = code
    directory = home / ".config/xixi"
    if not directory.is_dir():
        return
    try:
        path = directory / "ptt-stages.log"
        if path.exists() and path.stat().st_size >= 262144:
            path.replace(directory / "ptt-stages.previous.log")
        fd = os.open(path, os.O_WRONLY | os.O_CREAT | os.O_APPEND | os.O_NOFOLLOW, 0o600)
        with os.fdopen(fd, "a") as log:
            elapsed = int((time.monotonic() - started) * 1000)
            log.write(f"{int(time.time())} pid={os.getpid()} {label} code={code} ms={elapsed} bytes={count}\n")
    except OSError:
        pass

def turn(folder):
    os.chdir(folder)
    audio = sys.stdin.buffer.read(960001)
    mark(45, "capture", len(audio))
    if not 3200 <= len(audio) <= 960000 or len(audio) % 2:
        raise ValueError()
    with wave.open("input.wav", "wb") as f:
        f.setparams((1, 2, 16000, 0, "NONE", "NONE"))
        f.writeframes(audio)
    mark(41, "asr")
    text = run([home / "bin/xixi-asr", "input.wav"]).decode().strip()
    if not text:
        mark(47, "no_speech")
        raise ValueError()
    if len(text) > 2000 or text.startswith(("[", "(")):
        raise ValueError()
    # Keep host status local. The agent receives only general questions.
    if xixi_meeting.requested(text):
        if os.getenv("XIXI_MEETING_ALLOWED") != "1":
            sys.exit(51)
        try:
            xixi_meeting.handler()
        except ValueError:
            sys.exit(50)
        sys.stdout.buffer.write(b"XIM1")
        sys.stdout.buffer.flush()
        sys.exit(49)
    if os.environ.get("XIXI_GADGET_VOLUME") == "1":
        request = volume_request(text)
        if request is not None:
            mark(48, "speaker_control")
            sys.stdout.buffer.write(b"XIV1" + bytes([request]))
            sys.stdout.buffer.flush()
            sys.exit(48)
    mark(43, "status_check")
    reply = local_status(text)
    if reply is None:
        mark(43, "agent")
        Path("prompt").write_text("你係 Sky。用簡短廣東話口語回答以下語音問題，最多 120 字。只回答，唔執行操作。你無法查閱電腦即時資料，唔好估計或聲稱已執行操作。\n" + text)
        reply = run([home / ".local/bin/hermes", "chat", "-Q", "--oneshot",
                     "--query-file", "prompt", "--toolsets", "clarify",
                     "--max-turns", "1"], timeout=45).decode().strip()
    if not reply or len(reply) > 1500:
        raise ValueError()
    mark(44, "tts")
    run(["/usr/bin/say", "-v", "Sinji", "-o", "answer.aiff"], reply.encode())
    mark(44, "convert")
    run(["/usr/bin/afconvert", "-f", "WAVE", "-d", "LEI16@16000",
         "-c", "1", "answer.aiff", "output.wav"])
    with wave.open("output.wav", "rb") as f:
        pcm = f.readframes(960000)
    if not pcm:
        raise ValueError()
    sys.stdout.buffer.write(pcm + bytes(-len(pcm) % 640))
    sys.stdout.buffer.flush()
    mark(0, "audio_sent", len(pcm))

if __name__ == "__main__":
    os.umask(0o077)
    if os.getenv("XIXI_COMPLETED_MEETING"):
        try:
            xixi_meeting.finish(os.environ["XIXI_COMPLETED_MEETING"])
        except Exception:
            sys.exit(43)
        sys.exit(0)
    try:
        with tempfile.TemporaryDirectory() as folder:
            turn(folder)
    except Exception as exc:
        if stage == 43 and isinstance(exc, (TimeoutError, subprocess.TimeoutExpired)):
            stage = 46
        mark(stage, "failed_" + type(exc).__name__)
        sys.exit(stage)
