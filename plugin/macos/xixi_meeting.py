"""Local handoff after a completed physical-button meeting."""
import os
import subprocess
from pathlib import Path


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


COMMANDS = {
    "XIXI/1 MEETING START": 2, "XIXI/1 MEETING BUTTON": 3,
    "XIXI/1 MEETING BOTH": 4, "XIXI/1 TRANSLATION BUTTON": 5,
    "XIXI/1 TRANSLATION BOTH": 6, "XIXI/1 TRANSLATION START": 7,
}


def guidance():
    guide = "目前連線未支援會議錄音，唔好聲稱已經開始錄音。"
    if os.getenv("XIXI_BUTTON_MEETINGS") == "1":
        guide = ("用戶提到即將開會或想錄音，就用佢嘅語言簡短提醒。"
                 "例如「我等下要開會」就答「快撳兩下下鍵，第三下按住三秒，見到紅色 REC 就開始錄音。」"
                 "錄音中雙擊停止。唔好聲稱已經開始錄音。")
    if os.getenv("XIXI_MODE_CONTROLS") == "1":
        guide += ("翻譯音訊開發中。只喺用戶明確要求更改啟動方式時，單獨輸出 XIXI/1 MEETING BUTTON，"
                  "翻譯用 TRANSLATION 代替 MEETING，按鍵加語音用 BOTH 代替 BUTTON。"
                  "否定、轉述、假設或將來計劃一律唔好輸出指令。")
        if os.getenv("XIXI_BUTTON_MEETINGS") == os.getenv("XIXI_MEETING_VOICE") == "1":
            guide += "只有明確要求而家即刻開始錄音，先單獨輸出 XIXI/1 MEETING START，等用戶按掣確認。"
    return guide


def propose(reply):
    code = COMMANDS.get(reply.strip())
    if code is None:
        return
    if os.getenv("XIXI_MODE_CONTROLS") != "1":
        raise SystemExit(51)
    import sys
    sys.stdout.buffer.write(b"XIC1" + bytes([code]))
    sys.stdout.buffer.flush()
    raise SystemExit(52)
