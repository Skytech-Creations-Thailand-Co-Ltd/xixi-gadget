#!/usr/bin/env python3
"""Read-only iMac status answers for the xixi voice assistant.

Scope is deliberately tiny and read-only:

  * system uptime            -> /usr/sbin/sysctl -n kern.boottime
  * free disk space on /     -> os.statvfs("/")
  * CPU usage                -> /usr/bin/top -l 1 -n 0
  * load average             -> os.getloadavg()
  * voice hub device state   -> http://127.0.0.1:8787/v1/status (loopback)

Public API::

    answer(text) -> str | None

``answer`` returns a short Cantonese sentence for explicit iMac / 電腦 status
questions and reports unavailable readings without inventing values.
Unrelated questions return None.  Nothing is written, no shell is used,
no process is spawned other than the two fixed OS commands above, and no
network call leaves 127.0.0.1.
"""

from __future__ import annotations

import json
import os
import re
import subprocess
import time
import http.client
from typing import Optional, Tuple

# --- fixed, non-configurable endpoints and commands ------------------------

_SYSCTL = "/usr/sbin/sysctl"
_TOP = "/usr/bin/top"
CMD_TIMEOUT = 5.0          # seconds, hard bound for every OS command
HTTP_TIMEOUT = 3.0         # seconds, hard bound for the loopback read
MAX_REPLY_CHARS = 120      # keep replies short enough to be spoken

_BOOTTIME_RE = re.compile(r"sec\s*=\s*(\d+)")
_CPU_RE = re.compile(
    r"CPU usage:\s*([\d.]+)%\s*user,\s*([\d.]+)%\s*sys,\s*([\d.]+)%\s*idle"
)

# --- query detection ------------------------------------------------------
# Latin keywords are matched on the space-separated form so that e.g.
# "download" does not trigger the "load" keyword.  CJK keywords are matched
# on the whitespace-stripped form so "i Mac" (ASR output) becomes "imac".
_DEVICE_CJK = ("電腦", "计算机", "电脑")
_DEVICE_WORD_RE = re.compile(r"\b(imac|mac|computer|pc)\b")

_DISK_CJK = ("硬碟", "硬盤", "硬盘", "磁碟", "磁盘", "空間", "空间", "容量", "剩餘", "剩余")
_DISK_WORD_RE = re.compile(r"\b(disk|storage|space|free)\b")

_UPTIME_CJK = ("運行", "运行", "運作", "运作", "開機", "开机", "開咗機", "啟動",
               "启动", "幾耐", "几耐", "做咗", "開咗", "重啟", "重启")
_UPTIME_WORD_RE = re.compile(r"\b(uptime|up\s+time|running|reboot|booted)\b")

_CPU_CJK = ("cpu", "處理器", "处理器", "效能", "负载", "負載", "快慢", "速度")
_CPU_WORD_RE = re.compile(r"\b(cpu|processor|load|performance)\b")

_GENERAL_CJK = ("狀態", "状态", "狀況", "状况", "情況", "情况", "點樣", "点样",
                "點呀", "点呀", "正常", "健康", "有冇問題", "有没问题", "如何", "點睇")
_GENERAL_WORD_RE = re.compile(r"\b(status|health|how\s+is|going)\b")

_FILLER_RE = re.compile(
    r"[^\w㐀-䶿一-鿿]"      # punctuation and other non-word noise
    r"|呢|啊|呀|喎|啦|咗|嗎|吗|嘅|咁|啫|㗎|嘞|冇|无|我|你|你哋"
)


def _cjk(text: str) -> str:
    """Lowercased text with all whitespace removed (for CJK + ASR forms)."""
    return re.sub(r"\s+", "", text.lower())


def _words(text: str) -> str:
    """Lowercased text with single spaces (for Latin word boundaries)."""
    return re.sub(r"\s+", " ", text.lower()).strip()


def _mentions_device(cjk: str, words: str) -> bool:
    if "imac" in cjk:
        return True
    if any(k in cjk for k in _DEVICE_CJK):
        return True
    return bool(_DEVICE_WORD_RE.search(words))


def _has_disk(cjk: str, words: str) -> bool:
    return any(k in cjk for k in _DISK_CJK) or bool(_DISK_WORD_RE.search(words))


def _has_uptime(cjk: str, words: str) -> bool:
    return any(k in cjk for k in _UPTIME_CJK) or bool(_UPTIME_WORD_RE.search(words))


def _has_cpu(cjk: str, words: str) -> bool:
    return any(k in cjk for k in _CPU_CJK) or bool(_CPU_WORD_RE.search(words))


def _has_general(cjk: str, words: str) -> bool:
    return any(k in cjk for k in _GENERAL_CJK) or bool(_GENERAL_WORD_RE.search(words))


def _residual_is_empty(text: str) -> bool:
    """True when the question says nothing beyond naming the device."""
    stripped = re.sub(r"i\s*mac", "", text, flags=re.IGNORECASE)
    stripped = re.sub(r"\b(imac|mac|computer|pc)\b", "", stripped, flags=re.IGNORECASE)
    for kw in _DEVICE_CJK:
        stripped = stripped.replace(kw, "")
    stripped = _FILLER_RE.sub("", stripped)
    return stripped.strip() == ""


# --- readers (each fails softly to None) ----------------------------------
def _read_uptime_seconds() -> Optional[float]:
    """Seconds since boot, or None if it cannot be measured."""
    try:
        proc = subprocess.run(
            [_SYSCTL, "-n", "kern.boottime"],
            stdout=subprocess.PIPE,
            stderr=subprocess.DEVNULL,
            timeout=CMD_TIMEOUT,
            check=False,
        )
    except Exception:
        return None
    if proc.returncode != 0:
        return None
    match = _BOOTTIME_RE.search(proc.stdout.decode("utf-8", "replace"))
    if not match:
        return None
    try:
        booted = int(match.group(1))
    except ValueError:
        return None
    uptime = time.time() - booted
    return uptime if uptime >= 0 else None


def _read_disk_free_bytes() -> Optional[int]:
    """Bytes available to the user on the root volume, or None."""
    try:
        stat = os.statvfs("/")
    except Exception:
        return None
    try:
        free = int(stat.f_bavail) * int(stat.f_frsize)
    except Exception:
        return None
    return free if free > 0 else None


def _read_cpu_percent() -> Optional[float]:
    """Busy CPU percent (user + system) from a single fixed top sample."""
    try:
        proc = subprocess.run(
            [_TOP, "-l", "1", "-n", "0"],
            stdout=subprocess.PIPE,
            stderr=subprocess.DEVNULL,
            timeout=CMD_TIMEOUT,
            check=False,
        )
    except Exception:
        return None
    if proc.returncode != 0:
        return None
    match = _CPU_RE.search(proc.stdout.decode("utf-8", "replace"))
    if not match:
        return None
    try:
        busy = float(match.group(1)) + float(match.group(2))
    except ValueError:
        return None
    return round(busy, 1) if busy >= 0 else None


def _read_load_average() -> Optional[Tuple[float, float, float]]:
    """1/5/15 minute load averages, or None."""
    try:
        averages = os.getloadavg()
    except Exception:
        return None
    try:
        one, five, fifteen = (float(a) for a in averages)
    except Exception:
        return None
    return (one, five, fifteen)


def _read_hub_connected() -> Optional[bool]:
    """device_connected from the loopback hub, or None when unavailable."""
    conn = http.client.HTTPConnection("127.0.0.1", 8787, timeout=HTTP_TIMEOUT)
    try:
        conn.request("GET", "/v1/status")
        response = conn.getresponse()
        if response.status != 200:
            return None
        payload = response.read(4096)
    except (OSError, http.client.HTTPException):
        return None
    finally:
        conn.close()
    try:
        data = json.loads(payload.decode("utf-8", "replace"))
    except Exception:
        return None
    if not isinstance(data, dict):
        return None
    connected = data.get("device_connected")
    return connected if isinstance(connected, bool) else None


# --- formatting -----------------------------------------------------------
def _format_duration(seconds: float) -> str:
    total = int(max(0, seconds))
    days, rest = divmod(total, 86400)
    hours, rest = divmod(rest, 3600)
    minutes = rest // 60
    if days:
        return f"{days} 日 {hours} 個鐘"
    if hours:
        return f"{hours} 個鐘 {minutes} 分"
    return f"{minutes} 分"


def _format_bytes(size: int) -> str:
    gigabytes = size / 1e9
    if gigabytes >= 10:
        return f"{gigabytes:.1f} GB"
    return f"{gigabytes:.2f} GB"


def _format_load(averages: Tuple[float, float, float]) -> str:
    return f"一分鐘平均負載 {averages[0]:.2f}"


# --- public API -----------------------------------------------------------
def answer(text: str) -> Optional[str]:
    """Answer an explicit Cantonese/Chinese iMac status question.

    Returns a short Cantonese reply, or None when the question is not about
    the iMac's status or when the request cannot be identified.
    """
    try:
        if not isinstance(text, str):
            return None
        stripped = text.strip()
        if not stripped:
            return None

        cjk = _cjk(stripped)
        words = _words(stripped)
        if not _mentions_device(cjk, words):
            return None

        if any(word in cjk for word in ("重啟電腦", "重新啟動電腦", "關機", "关机", "重啟imac", "重启电脑", "刪除", "删除")):
            return "只可以查詢電腦狀態，冇執行任何操作。"
        want_disk = _has_disk(cjk, words)
        want_uptime = _has_uptime(cjk, words)
        want_cpu = _has_cpu(cjk, words)
        want_general = _has_general(cjk, words)

        if not (want_disk or want_uptime or want_cpu or want_general):
            # "i Mac" on its own is a request for the machine's status;
            # anything else without a status keyword is out of scope.
            if not _residual_is_empty(stripped):
                return None
            want_general = True

        parts = []
        if want_uptime or want_general:
            uptime = _read_uptime_seconds()
            if uptime is not None:
                parts.append(f"運行咗 {_format_duration(uptime)}")
        if want_disk or want_general:
            free = _read_disk_free_bytes()
            if free is not None:
                parts.append(f"硬碟仲有 {_format_bytes(free)}")
        if want_cpu or want_general:
            cpu = _read_cpu_percent()
            if cpu is not None:
                parts.append(f"CPU 使用率 {cpu}%")
            load = _read_load_average()
            if load is not None:
                parts.append(_format_load(load))
        if want_general:
            connected = _read_hub_connected()
            if connected is True:
                parts.append("語音裝置已接上")
            elif connected is False:
                parts.append("語音裝置未接上")

        if not parts:
            return "暫時讀唔到電腦狀態，請稍後再試。"

        reply = "呢部電腦"
        for part in parts:
            candidate = reply + part + "，"
            if len(candidate) > MAX_REPLY_CHARS:
                break
            reply = candidate
        reply = reply.rstrip("，") + "。"
        return reply if len(reply) <= MAX_REPLY_CHARS + 1 else None
    except Exception:
        return None


__all__ = ["answer"]
