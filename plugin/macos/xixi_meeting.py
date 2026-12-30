"""Owner-enabled meeting commands, only after an explicit PTT utterance."""
import os
import re
import subprocess
import unicodedata
from pathlib import Path


def requested(text):
    value = unicodedata.normalize("NFKC", text).lower().strip(" .!。!")
    value = re.sub(r"[\s,，]", "", value)
    return bool(re.fullmatch(
        r"(?:(?:而家|現在|现在|依家)(?:要|開始|开始|準備|准备)?|準備|准备)(?:開會|开会)|"
        r"(?:進入|进入|啟動|启动|開啟|开启)(?:會議|会议)(?:功能|模式)|"
        r"startmeeting|startthemeeting|entermeetingmode", value))


def handler():
    path = Path(os.environ.get("XIXI_MEETING_HANDLER", ""))
    if not path.is_absolute() or not path.is_file() or not os.access(path, os.X_OK):
        raise ValueError("Configure a local handler for this agent")
    return path


def finish(folder):
    folder = Path(folder).resolve(strict=True)
    root = Path(os.environ["XIXI_MEETING_WORKSPACE"]).resolve(strict=True)
    if (os.environ.get("XIXI_MEETINGS") != "1" or folder.parent != root
            or not (folder / "COMPLETE").is_file()
            or any((folder / m).exists() for m in ("INTERRUPTED", "HANDLED"))):
        raise ValueError("Meeting unavailable")
    env = os.environ.copy()
    env.pop("XIXI_COMPLETED_MEETING", None)
    subprocess.run([str(handler()), str(folder)], cwd=folder, env=env, check=True,
                   stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL,
                   stderr=subprocess.DEVNULL, timeout=7000)
